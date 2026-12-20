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
#include <lat/histogram.hpp>
#include <lat/overhead.hpp>
#include <lat/profile_report.hpp>
#include <lat/export.hpp>

#include <cxxabi.h>
#include <dlfcn.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define LAT_NO_INSTR __attribute__((no_instrument_function))

namespace {

constexpr int kMaxDepth = 1024;
constexpr std::size_t kTableBits = 12;
constexpr std::size_t kTableSize = std::size_t{1} << kTableBits;  // thread başına 4096 fonksiyon

struct Frame {
    void* fn;
    lat::ticks_t t0;
};

struct FnSlot {
    void* fn = nullptr;
    lat::Histogram<>* hist = nullptr;
};

struct ThreadState {
    Frame stack[kMaxDepth];
    int depth = 0;
    FnSlot table[kTableSize];
    std::uint64_t dropped = 0;
};

struct Global {
    std::mutex mu;
    std::vector<ThreadState*> threads;
};

// Kasıtlı sızıntı: program kapanırken bile kancalar çağrılabilir.
LAT_NO_INSTR Global& global() {
    static Global* g = new Global;
    return *g;
}

std::atomic<bool> g_disabled{false};
std::atomic<bool> g_reported{false};

thread_local ThreadState* t_state = nullptr;
// Yeniden giriş koruması: kanca içindeyken (ör. ilk kayıtta new çağırırken)
// tetiklenen başka kancaları yok say.
thread_local bool t_busy = false;

LAT_NO_INSTR ThreadState* state() {
    if (!t_state) {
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
        if (slot.fn == nullptr) {               // ilk görülüş: bir kerelik ayırma
            slot.hist = new lat::Histogram<>;
            slot.fn = fn;
            return slot.hist;
        }
    }
    return nullptr;  // tablo dolu
}

LAT_NO_INSTR std::string symbol_name(void* fn) {
    Dl_info info{};
    if (dladdr(fn, &info) && info.dli_sname) {
        int status = 0;
        char* dem = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
        std::string name = (status == 0 && dem) ? dem : info.dli_sname;
        std::free(dem);
        return name;
    }
    // İsim yok (static fonksiyon ya da -rdynamic yok): modül + offset ver,
    // Linux'ta `addr2line -fCe <program> 0xOFFSET`, macOS'ta `atos` ile çözülür.
    char buf[64];
    auto off = reinterpret_cast<std::uintptr_t>(fn) - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
    std::snprintf(buf, sizeof buf, "?? +0x%llx", static_cast<unsigned long long>(off));
    return buf;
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
    ThreadState* s = state();
    int d = s->depth++;
    if (d < kMaxDepth) {
        s->stack[d].fn = fn;
        s->stack[d].t0 = lat::Clock::start();  // saat EN SON okunur
    }
    t_busy = false;
}

LAT_NO_INSTR void __cyg_profile_func_exit(void* fn, void* /*caller*/) {
    if (t_busy || g_disabled.load(std::memory_order_relaxed)) return;
    t_busy = true;
    lat::ticks_t t1 = lat::Clock::stop();      // saat EN ÖNCE okunur
    ThreadState* s = state();
    if (s->depth > 0) {
        int d = --s->depth;
        if (d < kMaxDepth && s->stack[d].fn == fn) {
            if (auto* h = lookup(s, fn)) h->record(t1 - s->stack[d].t0);
            else ++s->dropped;
        } else {
            ++s->dropped;  // eşleşmeyen çıkış (longjmp vb.)
        }
    }
    t_busy = false;
}

}  // extern "C"

namespace lat {

LAT_NO_INSTR void instrument_report(std::FILE* out) {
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
    for (ThreadState* s : g.threads) {
        dropped += s->dropped;
        for (auto& slot : s->table) {
            if (!slot.fn) continue;
            auto& m = merged[slot.fn];
            if (!m) m = std::make_unique<Histogram<>>();
            m->merge(*slot.hist);
        }
    }
    merged.erase(dummy);

    std::vector<ProfileEntry> entries;
    for (auto& [fn, h] : merged) entries.push_back({symbol_name(fn), std::move(h)});

    std::fprintf(out, "\n== lat profil (-finstrument-functions) | saat: %s, %.3f GHz ==\n",
                 Clock::name, conv.ghz());
    std::fprintf(out, "Dikkat: sureler KAPSAYICI. Her alt cagri ebeveyne ~%.1f ns kanca vergisi ekler.\n",
                 tax_ns);
    print_profile(entries, conv, ov.min, out);
    write_profile_from_env(entries, conv, ov.min,
                           ProfileMeta{"instrument", Clock::name, conv.ghz(), conv.to_ns(ov.min), tax_ns});
    if (dropped) std::fprintf(out, "(%llu olcum atlandi: derinlik/tablo limiti)\n",
                              static_cast<unsigned long long>(dropped));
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
