// src/instrument.cpp — Adım 4, Mod B: kodu değiştirmeden "keşif haritası".
//
// Derleyiciye -finstrument-functions verince, derlenen HER fonksiyonun
// girişine ve çıkışına şu iki çağrıyı ekler:
//     __cyg_profile_func_enter(fonksiyon_adresi, çağıran_adresi);
//     __cyg_profile_func_exit (fonksiyon_adresi, çağıran_adresi);
// Biz bu iki fonksiyonu burada tanımlıyoruz. Bu dosyanın KENDİSİ bu bayrakla
// derlenmemeli (yoksa kanca kendini çağırır -> sonsuz özyineleme).
//
// Her thread'in bir çağrı yığını var: girişte (fonksiyon, t0) it, çıkışta
// çek ve süreyi o fonksiyonun histogramına yaz. Bu süre KAPSAYICI (inclusive):
// çağırdığı alt fonksiyonlar ve onların kanca vergileri de içinde.
//
// Bedeli (neden hassas ölçüm için Mod A'yı öneriyoruz):
//   - her çağrıya ~onlarca ns vergi (küçük fonksiyonları tamamen domine eder),
//   - GCC'de inline edilen fonksiyonlar da kanca alır, optimizasyon bozulur
//     (Clang'da -finstrument-functions-after-inlining bunu azaltır),
//   - sadece adres verir; isim için dladdr + demangle kullanıyoruz.

#include <lat/clock.hpp>
#ifdef LAT_HAS_TRACE
#include <lat/trace.hpp>
#endif
#include <lat/cpu.hpp>
#include <lat/histogram.hpp>
#include <lat/overhead.hpp>
#include <lat/profile_report.hpp>
#include <lat/export.hpp>

#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#define LAT_HAS_CXXABI 1
#endif

#if (defined(__VXWORKS__) || defined(__vxworks)) && defined(_WRS_KERNEL) &&                        \
    __has_include(<symLib.h>) && __has_include(<sysSymTbl.h>)
#include <vxWorks.h>
#include <symLib.h>
#include <sysSymTbl.h>
#define LAT_SYMBOL_VXWORKS_DKM 1
#elif __has_include(<dlfcn.h>)
#include <dlfcn.h>
#define LAT_SYMBOL_DLADDR 1
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#define LAT_NO_INSTR __attribute__((no_instrument_function))

namespace {

constexpr int kMaxDepth = 1024;
constexpr int kMaxFlameDepth = 64;
constexpr std::size_t kTableBits = 12;
constexpr std::size_t kTableSize = std::size_t{1} << kTableBits;  // thread başına 4096 fonksiyon
constexpr std::size_t kStackTableBits = 12;
constexpr std::size_t kStackTableSize = std::size_t{1}
                                        << kStackTableBits;  // 4096 benzersiz yığın yolu

struct Frame {
    void* fn;
    lat::ticks_t t0;
    lat::ticks_t child_ticks;  // alt çağrılarda harcanan toplam tick (self_ticks hesabı için)
    std::uint64_t path_hash;   // kök -> bu frame'e kadar çağrı yolu hash'i
};

struct FnSlot {
    void* fn = nullptr;
    lat::Histogram<>* hist = nullptr;
};

struct StackSlot {
    std::uint64_t hash = 0;   // 0 = boş slot
    void** frames = nullptr;  // ilk görülüşte bir kez ayrılır
    int depth = 0;
    std::uint64_t calls = 0;
    lat::ticks_t self_ticks = 0;
};

struct ThreadState {
    Frame stack[kMaxDepth];
    int depth = 0;
    FnSlot table[kTableSize];
    StackSlot stacks[kStackTableSize];
    std::uint64_t dropped = 0;
    std::uint64_t dropped_stacks = 0;
};

struct Global {
    std::mutex mu;
    std::vector<ThreadState*> threads;
    std::vector<std::string> includes, excludes;
};

// Kasıtlı sızıntı: program kapanırken bile kancalar çağrılabilir.
LAT_NO_INSTR Global& global() {
    static Global* g = new Global;
    return *g;
}

std::atomic<bool> g_disabled{false};
std::atomic<bool> g_reported{false};
bool g_exclude_stdlib = false;

thread_local ThreadState* t_state = nullptr;
// Yeniden giriş koruması: kanca içindeyken (ör. ilk kayıtta new çağırırken)
// tetiklenen başka kancaları yok say.
thread_local bool t_busy = false;

LAT_NO_INSTR ThreadState* state() {
    if (!t_state) {
        lat::prepare_measurement_thread();
        auto* s = new ThreadState;
        std::lock_guard<std::mutex> lk(global().mu);
        global().threads.push_back(s);
        t_state = s;
    }
    return t_state;
}

// Adres -> histogram. Açık adresleme (open addressing) hash tablosu:
// sıcak yolda kilit yok, çakışmada bir sonraki hücreye bak.
LAT_NO_INSTR lat::Histogram<>* lookup(ThreadState* s, void* fn) {
    auto key = reinterpret_cast<std::uintptr_t>(fn);
    std::size_t i = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ULL) >> (64 - kTableBits));
    for (std::size_t probe = 0; probe < kTableSize; ++probe, i = (i + 1) & (kTableSize - 1)) {
        FnSlot& slot = s->table[i];
        if (slot.fn == fn) return slot.hist;
        if (slot.fn == nullptr) {  // ilk görülüş: bir kerelik ayırma
            slot.hist = new lat::Histogram<>;
            slot.fn = fn;
            return slot.hist;
        }
    }
    return nullptr;  // tablo dolu
}

LAT_NO_INSTR std::uint64_t mix_stack_hash(std::uint64_t prev, void* fn) {
    std::uint64_t x = prev ^ (reinterpret_cast<std::uintptr_t>(fn) + 0x9E3779B97F4A7C15ULL);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x ^= (x >> 31);
    return x ? x : 1ULL;  // 0 = boş slot işareti
}

// Çağrı yolu -> exclusive (self) tick kaydı. Aynı yığın yolu ilk kez
// görüldüğünde bir kez kopyalanır; sonraki geçişler O(1) toplamadır.
LAT_NO_INSTR void record_stack(ThreadState* s, int depth, std::uint64_t hash,
                               lat::ticks_t self_ticks) {
    int n = depth < kMaxFlameDepth ? depth : kMaxFlameDepth;
    std::size_t i = static_cast<std::size_t>(hash & (kStackTableSize - 1));
    for (std::size_t probe = 0; probe < kStackTableSize;
         ++probe, i = (i + 1) & (kStackTableSize - 1)) {
        StackSlot& slot = s->stacks[i];
        if (slot.hash == hash && slot.depth == n && slot.frames[n - 1] == s->stack[n - 1].fn) {
            slot.self_ticks += self_ticks;
            ++slot.calls;
            return;
        }
        if (slot.hash == 0) {
            auto* arr = new void*[static_cast<std::size_t>(n)];
            for (int k = 0; k < n; ++k)
                arr[k] = s->stack[k].fn;
            slot.frames = arr;
            slot.depth = n;
            slot.self_ticks = self_ticks;
            slot.calls = 1;
            slot.hash = hash;
            return;
        }
    }
    ++s->dropped_stacks;
}

LAT_NO_INSTR std::string sanitize_frame(std::string s) {
    for (char& c : s) {
        if (c == ';' || c == '\n' || c == '\r') c = '_';
    }
    return s;
}

// Find the qualified function name after a possible template return type.
// Ignore namespaces inside parameter lists and template arguments.
LAT_NO_INSTR std::string_view qualified_name(std::string_view name) {
    std::size_t start = 0;
    int depth = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (!depth && (c == '(' || name.substr(i, 8) == "operator")) break;
        if (c == '<') ++depth;
        if (c == '>' && depth) --depth;
        if (!depth && (c == ' ' || c == '*' || c == '&')) start = i + 1;
    }
    return name.substr(start);
}

LAT_NO_INSTR bool matches_namespace(std::string_view name, const std::vector<std::string>& rules) {
    for (const auto& prefix : rules)
        if (name.substr(0, prefix.size()) == prefix) return true;
    return false;
}

// Match the enclosing namespace in the Itanium ABI name so an application
// function taking std::string remains visible. St encodes std:: and the
// other substitutions below cover allocator, strings and stream classes.
LAT_NO_INSTR bool stdlib_symbol(std::string_view name) {
    if (name.substr(0, 2) != "_Z") return false;
    name.remove_prefix(2);
    if (!name.empty() && name.front() == 'N') {
        name.remove_prefix(1);
        while (!name.empty() &&
               std::string_view("rVKRO").find(name.front()) != std::string_view::npos)
            name.remove_prefix(1);
    }
    return name.size() >= 2 && name[0] == 'S' &&
           std::string_view("tabsiod").find(name[1]) != std::string_view::npos;
}

LAT_NO_INSTR std::string demangle_name(const char* raw) {
    if (g_exclude_stdlib && stdlib_symbol(raw)) return {};
#if defined(LAT_HAS_CXXABI)
    int status = 0;
    char* dem = abi::__cxa_demangle(raw, nullptr, nullptr, &status);
    std::string name = (status == 0 && dem) ? dem : raw;
    std::free(dem);
    return name;
#else
    return raw;
#endif
}

LAT_NO_INSTR std::string symbol_name(void* fn) {
#if defined(LAT_SYMBOL_VXWORKS_DKM)
    SYMBOL_DESC desc{};
    desc.mask = SYM_FIND_BY_VALUE;
    desc.value = reinterpret_cast<SYM_VALUE>(fn);
    if (symFind(sysSymTbl, &desc) == OK && desc.name && desc.name[0] != '\0') {
        return demangle_name(desc.name);
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "?? 0x%llx",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(fn)));
    return buf;
#elif defined(LAT_SYMBOL_DLADDR)
    Dl_info info{};
    if (dladdr(fn, &info) && info.dli_sname) {
        return demangle_name(info.dli_sname);
    }
    // İsim yok (static fonksiyon ya da -rdynamic yok): modül + offset ver,
    // Linux'ta `addr2line -fCe <program> 0xOFFSET`, macOS'ta `atos` ile çözülür.
    char buf[64];
    auto off =
        reinterpret_cast<std::uintptr_t>(fn) - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
    std::snprintf(buf, sizeof buf, "?? +0x%llx", static_cast<unsigned long long>(off));
    return buf;
#else
    // Sembol tablosu yok (statik RTP / bare-metal): ham adresi bas (addr2line / llvm-symbolizer).
    char buf[64];
    std::snprintf(buf, sizeof buf, "?? 0x%llx",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(fn)));
    return buf;
#endif
}

LAT_NO_INSTR std::string filtered_name(void* fn) {
    auto& g = global();
    auto name = sanitize_frame(symbol_name(fn));
    if (!g.includes.empty() || !g.excludes.empty()) {
        auto qualified = qualified_name(name);
        if ((!g.includes.empty() && !matches_namespace(qualified, g.includes)) ||
            matches_namespace(qualified, g.excludes))
            return {};
    }
    return name;
}

char g_dummy_fn;  // kanca vergisini ölçmek için sahte "fonksiyon adresi"

}  // namespace

extern "C" {

// Not: Clock/Histogram'ın inline fonksiyonları, enstrümante edilmiş bir
// TU'da da derlenmiş olabilir ve linker o (kancalı) kopyayı seçebilir. Bu
// yüzden saat okumaları da t_busy=true iken yapılıyor; aksi halde kanca
// kendini sonsuza kadar çağırabilirdi.
LAT_NO_INSTR void __cyg_profile_func_enter(void* fn, void* /*caller*/) {
    if (t_busy || g_disabled.load(std::memory_order_relaxed)) return;
    t_busy = true;
#ifdef LAT_HAS_TRACE
    if (lat::profiler::detail::hook(fn, true, filtered_name)) {
        t_busy = false;
        return;
    }
#endif
    ThreadState* s = state();
    int d = s->depth++;
    if (d < kMaxDepth) {
        std::uint64_t parent_hash = (d > 0) ? s->stack[d - 1].path_hash : 0xCBF29CE484222325ULL;
        s->stack[d].fn = fn;
        s->stack[d].child_ticks = 0;
        s->stack[d].path_hash = mix_stack_hash(parent_hash, fn);
        s->stack[d].t0 = lat::Clock::start();  // saat EN SON okunur
    }
    t_busy = false;
}

LAT_NO_INSTR void __cyg_profile_func_exit(void* fn, void* /*caller*/) {
    if (t_busy || g_disabled.load(std::memory_order_relaxed)) return;
    t_busy = true;
#ifdef LAT_HAS_TRACE
    if (lat::profiler::detail::hook(fn, false, filtered_name)) {
        t_busy = false;
        return;
    }
#endif
    lat::ticks_t t1 = lat::Clock::stop();  // saat EN ÖNCE okunur
    ThreadState* s = state();
    if (s->depth > 0) {
        int d = --s->depth;
        if (d < kMaxDepth && s->stack[d].fn == fn) {
            lat::ticks_t total = t1 > s->stack[d].t0 ? (t1 - s->stack[d].t0) : 0;
            lat::ticks_t self =
                total > s->stack[d].child_ticks ? (total - s->stack[d].child_ticks) : 0;
            if (d > 0) s->stack[d - 1].child_ticks += total;
            if (auto* h = lookup(s, fn))
                h->record(total);
            else
                ++s->dropped;
            record_stack(s, d + 1, s->stack[d].path_hash, self);
        } else {
            ++s->dropped;  // eşleşmeyen çıkış (longjmp vb.)
        }
    }
    t_busy = false;
}

}  // extern "C"

namespace lat {

namespace detail {
LAT_NO_INSTR void configure_report_filters(bool hide_stdlib, const char* includes,
                                           const char* excludes) noexcept {
    // A final executable can link multiple instrumented static libraries.
    const bool busy = t_busy;
    t_busy = true;
    auto& g = global();
    g_exclude_stdlib |= hide_stdlib;
    auto append = [](std::vector<std::string>& rules, std::string_view list) {
        while (!list.empty()) {
            auto pos = list.find(',');
            rules.emplace_back(std::string(list.substr(0, pos)) + "::");
            if (pos == std::string_view::npos) break;
            list.remove_prefix(pos + 1);
        }
    };
    append(g.includes, includes);
    append(g.excludes, excludes);
    t_busy = busy;
}
}  // namespace detail

LAT_NO_INSTR void instrument_report(std::FILE* out) {
#ifdef LAT_HAS_TRACE
    if (profiler::detail::managed()) return;
#endif
    if (g_reported.exchange(true, std::memory_order_acq_rel)) return;
    Global& g = global();

    // Kanca vergisi: boş bir enter+exit çiftinin DIŞTAN ölçülen toplam süresi
    // (stack, saat okumaları, lookup ve histogram kaydı dahil). Her alt çağrı
    // ebeveynine bu kadar vergi ekler.
    t_busy = true;  // dış yardımcı çağrılar kancaya takılmasın
    auto tax_hist = std::make_unique<Histogram<>>();
    void* dummy = &g_dummy_fn;
    constexpr int kTaxWarmup = 10000;
    constexpr int kTaxIters = 200000;
    t_busy = false;
    for (int i = 0; i < kTaxWarmup; ++i) {
        __cyg_profile_func_enter(dummy, nullptr);
        __cyg_profile_func_exit(dummy, nullptr);
    }
    for (int i = 0; i < kTaxIters; ++i) {
        t_busy = true;
        ticks_t a = Clock::start();
        t_busy = false;
        __cyg_profile_func_enter(dummy, nullptr);
        __cyg_profile_func_exit(dummy, nullptr);
        t_busy = true;
        ticks_t b = Clock::stop();
        tax_hist->record(b > a ? b - a : 0);
    }

    t_busy = true;  // rapor kodunun kendisi ölçülmesin
    g_disabled.store(true, std::memory_order_release);
    auto conv = calibrate();
    auto ov = measure_overhead();
    double tax_ns = conv.to_ns(ov.correct(tax_hist->percentile(50)));

    std::lock_guard<std::mutex> lk(g.mu);
    std::unordered_map<void*, std::unique_ptr<Histogram<>>> merged;
    std::uint64_t dropped = 0;
    std::uint64_t dropped_stacks = 0;
    for (ThreadState* s : g.threads) {
        dropped += s->dropped;
        dropped_stacks += s->dropped_stacks;
        for (auto& slot : s->table) {
            if (!slot.fn) continue;
            auto& m = merged[slot.fn];
            if (!m) m = std::make_unique<Histogram<>>();
            m->merge(*slot.hist);
        }
    }
    merged.erase(dummy);

    // Sembol önbelleği: dladdr + demangle her fonksiyon için bir kez çalışsın.
    std::unordered_map<void*, std::string> sym_cache;
    auto resolve = [&](void* fn) -> const std::string& {
        auto it = sym_cache.find(fn);
        if (it == sym_cache.end()) {
            it = sym_cache.emplace(fn, filtered_name(fn)).first;
        }
        return it->second;
    };

    std::vector<ProfileEntry> entries;
    for (auto& [fn, h] : merged) {
        const auto& name = resolve(fn);
        if (!name.empty()) entries.push_back({name, std::move(h)});
    }

    std::fprintf(out, "\n== lat profil (-finstrument-functions) | saat: %s, %.3f GHz ==\n",
                 Clock::name, conv.ghz());
    std::fprintf(
        out, "Dikkat: sureler KAPSAYICI. Her alt cagri ebeveyne ~%.1f ns kanca vergisi ekler.\n",
        tax_ns);
    print_profile(entries, conv, ov.min, out);
    write_profile_from_env(
        entries, conv, ov.min,
        ProfileMeta{"instrument", Clock::name, conv.ghz(), conv.to_ns(ov.min), tax_ns});

    // LAT_FLAMEGRAPH=stacks.folded verilmişse Brendan Gregg folded-stack çıktısı yaz.
    if (const char* fg_path = std::getenv("LAT_FLAMEGRAPH"); fg_path && *fg_path) {
        std::map<std::string, ticks_t> folded;
        for (ThreadState* s : g.threads) {
            for (const auto& slot : s->stacks) {
                if (slot.hash == 0 || slot.depth <= 0 || slot.self_ticks == 0) continue;
                bool has_dummy = false;
                for (int k = 0; k < slot.depth; ++k) {
                    if (slot.frames[k] == dummy) {
                        has_dummy = true;
                        break;
                    }
                }
                if (has_dummy) continue;
                std::string path;
                for (int k = 0; k < slot.depth; ++k) {
                    const auto& name = resolve(slot.frames[k]);
                    if (name.empty()) continue;
                    if (!path.empty()) path += ';';
                    path += name;
                }
                // Attribute hidden work to the nearest visible caller.
                if (!path.empty()) folded[path] += slot.self_ticks;
            }
        }
        std::FILE* fg = std::fopen(fg_path, "w");
        bool ok = false;
        if (fg) {
            for (const auto& [path, ticks] : folded) {
                auto ns = static_cast<unsigned long long>(conv.to_ns(ticks) + 0.5);
                if (ns > 0) std::fprintf(fg, "%s %llu\n", path.c_str(), ns);
            }
            ok = std::fclose(fg) == 0;
        }
        std::fprintf(stderr,
                     ok ? "lat: flamegraph (folded) yazildi -> %s\n"
                        : "lat: HATA, flamegraph yazilamadi -> %s\n",
                     fg_path);
    }

    if (dropped || dropped_stacks) {
        std::fprintf(out, "(%llu olcum, %llu yigin yolu atlandi: derinlik/tablo limiti)\n",
                     static_cast<unsigned long long>(dropped),
                     static_cast<unsigned long long>(dropped_stacks));
    }
    t_busy = false;
}

}  // namespace lat

namespace {
// Program biterken raporu otomatik bas (stderr). LAT_INSTRUMENT_QUIET=1 kapatır.
struct AutoReport {
    LAT_NO_INSTR ~AutoReport() {
        const char* q = std::getenv("LAT_INSTRUMENT_QUIET");
        if (!(q && q[0] == '1')) lat::instrument_report(stderr);
    }
} g_auto_report;
}  // namespace
