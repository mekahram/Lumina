// Mode B compiler hooks. Compile this file without instrumentation.
// Histograms store inclusive time. Folded paths store exclusive time.

#include <lat/clock.hpp>
#include <lat/storage.hpp>
#ifdef LAT_HAS_TRACE
#include <lat/trace.hpp>
#endif
#include <lat/cpu.hpp>
#include <lat/histogram.hpp>
#include <lat/overhead.hpp>
#include <lat/profile_report.hpp>
#include <lat/export.hpp>

#include "paged_histogram.hpp"
#include "symbols.hpp"
using lat::symbols::filtered_name;

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#define LAT_NO_INSTR __attribute__((no_instrument_function))

namespace {

constexpr int kMaxDepth = 1024;
constexpr int kMaxFlameDepth = 64;
constexpr std::size_t kTableBits = 12;
constexpr std::size_t kTableSize = std::size_t{1} << kTableBits;
constexpr std::size_t kStackTableBits = 12;
constexpr std::size_t kStackTableSize = std::size_t{1} << kStackTableBits;

struct Frame {
    void* fn;
    std::uintptr_t stack_mark;
    lat::ticks_t t0;
    lat::detail::NestedTiming timing;
    std::uint64_t path_hash;  // Hash of the path from the root.
};

struct FunctionSamples {
    lat::detail::PagedHistogram corrected, raw;
    lat::detail::TimingTotals totals;

    void record(const lat::detail::NestedTiming& frame, lat::detail::DurationSample sample) {
        corrected.record(sample.corrected);
        raw.record(sample.raw);
        totals.add(frame, sample);
    }
};

struct FnSlot {
    void* fn = nullptr;
    std::unique_ptr<FunctionSamples> hist;
};

struct StackSlot {
    std::uint64_t hash = 0;           // Zero denotes a free slot.
    std::unique_ptr<void*[]> frames;  // Allocated on first use.
    int depth = 0;
    std::uint64_t calls = 0;
    lat::ticks_t self_ticks = 0;
};

struct ThreadState {
    bool active = false;
    Frame stack[kMaxDepth];
    int depth = 0;
    FnSlot table[kTableSize];
    StackSlot stacks[kStackTableSize];
    std::uint64_t dropped = 0;
    std::uint64_t dropped_stacks = 0;
    lat::ticks_t clock_cost = 0;
};

struct Global {
    std::mutex mu;
    std::vector<ThreadState*> threads;
    std::size_t rejected = 0;
};

// Static destructors can invoke hooks until the process exits.
LAT_NO_INSTR Global& global() {
    static Global* g = new Global;
    return *g;
}

std::atomic<bool> g_disabled{false};
std::atomic<bool> g_reported{false};

thread_local ThreadState* t_state = nullptr;
// Prevent recursive hooks during allocation, calibration and reporting.
thread_local bool t_busy = false;

#ifndef LAT_INSTRUMENT_MAX_THREADS
#define LAT_INSTRUMENT_MAX_THREADS 0
#endif

thread_local bool t_rejected = false;
struct RetireWorker {
    LAT_NO_INSTR ~RetireWorker() {
        // Ignore later TLS callbacks. The exit report can still run its synthetic hooks.
        t_busy = true;
        std::lock_guard<std::mutex> lk(global().mu);
        t_state->depth = 0;
        t_state->active = false;
        t_state = nullptr;
    }
};

LAT_NO_INSTR lat::ticks_t clock_cost() {
    static const auto cost = lat::measure_overhead().min;
    return cost;
}

LAT_NO_INSTR ThreadState* state() {
    if (t_state || t_rejected) return t_state;
    lat::prepare_measurement_thread();
    auto& g = global();
    std::lock_guard<std::mutex> lk(g.mu);
    // Classic reports already sum by function and call path across threads.
    // Reuse those totals in place. Never inherit a previous worker's open stack.
    for (auto* s : g.threads) {
        if (!s->active) {
            t_state = s;
            break;
        }
    }
    if (!t_state) {
#if LAT_INSTRUMENT_MAX_THREADS > 0
        if (g.threads.size() >= LAT_INSTRUMENT_MAX_THREADS) {
            t_rejected = true;
            ++g.rejected;
            return nullptr;
        }
#endif
        t_state = new ThreadState;
        g.threads.push_back(t_state);
    }
    t_state->clock_cost = clock_cost();
    t_state->active = true;
    static thread_local RetireWorker cleanup;
    (void)cleanup;
    return t_state;
}

// Open addressing keeps repeated lookups local to the worker.
LAT_NO_INSTR FunctionSamples* lookup(ThreadState* s, void* fn) {
    auto key = reinterpret_cast<std::uintptr_t>(fn);
    std::size_t i = static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ULL) >> (64 - kTableBits));
    for (std::size_t probe = 0; probe < kTableSize; ++probe, i = (i + 1) & (kTableSize - 1)) {
        FnSlot& slot = s->table[i];
        if (slot.fn == fn) return slot.hist.get();
        if (slot.fn == nullptr) {
            slot.hist = std::make_unique<FunctionSamples>();
            slot.fn = fn;
            return slot.hist.get();
        }
    }
    return nullptr;  // Table full.
}

LAT_NO_INSTR std::uint64_t mix_stack_hash(std::uint64_t prev, void* fn) {
    std::uint64_t x = prev ^ (reinterpret_cast<std::uintptr_t>(fn) + 0x9E3779B97F4A7C15ULL);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x ^= (x >> 31);
    return x ? x : 1ULL;  // Reserve zero for empty slots.
}

// Copy a path on first use, then accumulate exclusive ticks in its slot.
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
            slot.frames = std::make_unique<void*[]>(static_cast<std::size_t>(n));
            for (int k = 0; k < n; ++k)
                slot.frames[k] = s->stack[k].fn;
            slot.depth = n;
            slot.self_ticks = self_ticks;
            slot.calls = 1;
            slot.hash = hash;
            return;
        }
    }
    ++s->dropped_stacks;
}

}  // namespace

extern "C" {

// Keep the recursion guard active around clock and histogram calls.
// The linker may select inline definitions from an instrumented translation unit.
LAT_NO_INSTR __attribute__((noinline)) void __cyg_profile_func_enter(void* fn, void* /*caller*/) {
    if (t_busy || g_disabled.load(std::memory_order_relaxed)) return;
    t_busy = true;
    const auto outer = lat::Clock::start();
    // Clang can omit exits on a throw. With post-inlining hooks on a downward
    // stack, re-entering at the same or a shallower address proves unwinding.
    // GCC may instrument inline functions sharing a physical frame.
#if defined(__clang__) && !defined(LAT_INLINE_HOOKS) &&                                            \
    (defined(__x86_64__) || defined(__aarch64__))
    const auto mark = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#else
    constexpr std::uintptr_t mark = 0;
#endif
#ifdef LAT_HAS_TRACE
    if (lat::profiler::detail::hook(fn, true, filtered_name, mark, outer)) {
        t_busy = false;
        return;
    }
#endif
    ThreadState* s = state();
    if (!s) {
        t_busy = false;
        return;
    }
    while (mark && s->depth > 0 && s->depth <= kMaxDepth &&
           s->stack[s->depth - 1].stack_mark <= mark) {
        --s->depth;
        ++s->dropped;
    }
    int d = s->depth++;
    if (d < kMaxDepth) {
        std::uint64_t parent_hash = (d > 0) ? s->stack[d - 1].path_hash : 0xCBF29CE484222325ULL;
        s->stack[d].fn = fn;
        s->stack[d].stack_mark = mark;
        s->stack[d].timing = {outer};
        s->stack[d].path_hash = mix_stack_hash(parent_hash, fn);
        s->stack[d].t0 = lat::Clock::start();  // Start timing last.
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
    lat::ticks_t t1 = lat::Clock::stop();  // Stop timing first.
    ThreadState* s = t_state;
    if (s && s->depth > 0) {
        int d = s->depth - 1;
        if (d >= kMaxDepth) {
            --s->depth;
            ++s->dropped;
        } else {
            // Preserve the stack for unrelated exits, discard only frames
            // above a known returning caller after exception unwinding.
            while (d >= 0 && s->stack[d].fn != fn)
                --d;
            if (d < 0) {
                ++s->dropped;
                t_busy = false;
                return;
            }
            s->dropped += s->depth - d - 1;
            s->depth = d;
            lat::ticks_t total = t1 > s->stack[d].t0 ? (t1 - s->stack[d].t0) : 0;
            const auto& frame = s->stack[d].timing;
            const auto sample = frame.finish(total, s->clock_cost);
            if (auto* h = lookup(s, fn))
                h->record(frame, sample);
            else
                ++s->dropped;
            record_stack(s, d + 1, s->stack[d].path_hash, sample.self);
            if (d > 0) {
                const auto outer =
                    lat::detail::NestedTiming::difference(lat::Clock::stop(), frame.outer_start);
                s->stack[d - 1].timing.add_child(sample, outer, frame.descendants);
            }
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
    symbols::configure(hide_stdlib, includes, excludes);
    t_busy = busy;
}
}  // namespace detail

LAT_NO_INSTR StorageStats instrument_storage() {
    const bool busy = t_busy;
    t_busy = true;
    StorageStats stats;
    {
        auto& g = global();
        std::lock_guard<std::mutex> lk(g.mu);
        stats.retained_slots = g.threads.size();
        stats.rejected_threads = g.rejected;
        for (auto* s : g.threads) {
            stats.active_threads += s->active;
            stats.storage_bytes += sizeof(*s);
            for (const auto& f : s->table) {
                if (!f.hist) continue;
                stats.storage_bytes += sizeof(*f.hist) + f.hist->corrected.page_bytes();
                stats.storage_bytes += f.hist->raw.page_bytes();
            }
            for (const auto& path : s->stacks)
                stats.storage_bytes += path.depth * sizeof(void*);
        }
    }
    t_busy = busy;
    return stats;
}

LAT_NO_INSTR void instrument_report(std::FILE* out) {
#ifdef LAT_HAS_TRACE
    if (profiler::detail::managed()) return;
#endif
    if (g_reported.exchange(true, std::memory_order_acq_rel)) return;
    Global& g = global();

    // Estimate the full cost of one nested call with an empty enter/exit pair.
    t_busy = true;
    auto tax_hist = std::make_unique<Histogram<>>();
    // Isolate calibration from full tables, live caller frames and worker quotas.
    auto scratch = std::make_unique<ThreadState>();
    auto* previous = t_state;
    scratch->clock_cost = clock_cost();
    t_state = scratch.get();
    void* dummy = scratch.get();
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

    t_busy = true;
    g_disabled.store(true, std::memory_order_release);
    t_state = previous;
    scratch.reset();
    auto conv = calibrate();
    const Overhead ov{clock_cost()};
    double tax_ns = conv.to_ns(ov.correct(tax_hist->percentile(50)));

    std::lock_guard<std::mutex> lk(g.mu);
    // Resolve and demangle each address once per report.
    std::unordered_map<void*, std::string> sym_cache;
    auto resolve = [&](void* fn) -> const std::string& {
        auto it = sym_cache.find(fn);
        if (it == sym_cache.end()) {
            it = sym_cache.emplace(fn, filtered_name(fn)).first;
        }
        return it->second;
    };

    // Merge directly into the final report. Filtered symbols need no dense copy.
    std::unordered_map<void*, std::size_t> indices;
    std::vector<ProfileEntry> entries;
    std::uint64_t dropped = 0, dropped_stacks = 0;
    for (ThreadState* s : g.threads) {
        dropped += s->dropped;
        dropped_stacks += s->dropped_stacks;
        for (const auto& slot : s->table) {
            if (!slot.fn) continue;
            const auto& name = resolve(slot.fn);
            if (name.empty()) continue;
            auto [it, inserted] = indices.emplace(slot.fn, entries.size());
            if (inserted) {
                auto hist = std::make_unique<Histogram<>>();
                auto raw = std::make_unique<Histogram<>>();
                entries.push_back({name, std::move(hist), {}, std::move(raw)});
            }
            auto& entry = entries[it->second];
            slot.hist->corrected.merge_into(*entry.hist);
            slot.hist->raw.merge_into(*entry.raw);
            entry.timing.merge(slot.hist->totals);
        }
    }

    std::fprintf(out, "\n== lat profil (-finstrument-functions) | saat: %s, %.3f GHz ==\n",
                 Clock::name, conv.ghz());
    std::fprintf(out, "Corrected inclusive times. Reference empty hook pair: %.1f ns.\n", tax_ns);
    print_profile(entries, conv, 0, out);
    write_profile_from_env(entries, conv, 0,
                           ProfileMeta{"instrument", Clock::name, conv.ghz(), conv.to_ns(ov.min),
                                       tax_ns, g.rejected, dropped, dropped_stacks});

    // Write folded stacks weighted by exclusive time in nanoseconds.
    if (const char* fg_path = std::getenv("LAT_FLAMEGRAPH"); fg_path && *fg_path) {
        std::map<std::string, ticks_t> folded;
        for (ThreadState* s : g.threads) {
            for (const auto& slot : s->stacks) {
                if (slot.hash == 0 || slot.depth <= 0 || slot.self_ticks == 0) continue;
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

    if (g.rejected) std::fprintf(out, "lat: %zu worker registrations rejected\n", g.rejected);
    if (dropped || dropped_stacks) {
        std::fprintf(out, "(%llu olcum, %llu yigin yolu atlandi: derinlik/tablo limiti)\n",
                     static_cast<unsigned long long>(dropped),
                     static_cast<unsigned long long>(dropped_stacks));
    }
    t_busy = false;
}

}  // namespace lat

namespace {
// Request the default report during normal shutdown.
struct AutoReport {
    LAT_NO_INSTR ~AutoReport() {
        const char* q = std::getenv("LAT_INSTRUMENT_QUIET");
        if (!(q && q[0] == '1')) lat::instrument_report(stderr);
    }
} g_auto_report;
}  // namespace
