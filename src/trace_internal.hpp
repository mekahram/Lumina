// Shared layout for the bounded recorder and its offline writer.
#pragma once
#include <lat/trace.hpp>
#include <lat/detail/nested.hpp>
#include <lat/clock.hpp>
#include <lat/histogram.hpp>
#include <atomic>
#include <memory>

namespace lat::recording {
using profiler::detail::Kind;
using profiler::detail::Resolver;
using profiler::detail::Token;

using TraceHistogram = Histogram<3>;

// Bucket heads and links share an array. Indices are one-based so zero
// terminates a chain, even when every function slot is occupied.
struct IndexEntry {
    std::uint32_t head = 0, next = 0;
    std::uint64_t hash = 0;
};

struct Event {
    ticks_t start = 0, end = 0, corrected = 0;
    std::uint64_t value = 0;
    std::uint32_t slot = 0, depth = 0;  // Both limits are checked at initialization.
    int cpu = -1, end_cpu = -1;
    ticks_t raw_self = 0, self = 0;
};

struct Durations {
    std::uint64_t corrected = 0, raw = 0;
};

struct CounterTotals {
    std::uint64_t count = 0, windows = 0, unavailable = 0;
    std::uint64_t enabled_ns = 0, running_ns = 0;
};

struct CounterSummary {
    CounterTotals counters[4]{};
    std::uint64_t paired_cycles = 0, paired_instructions = 0, paired_windows = 0;
};

struct Slot {
    CounterSummary* hardware = nullptr;
    std::uint64_t enabled_ns = 0, running_ns = 0;
    const char* name = nullptr;
    const void* fn = nullptr;
    Kind kind{};
    std::uint64_t budget = 0, violations = 0, sum = 0;
    std::uint64_t interval_min = UINT64_MAX, interval_max = 0;
    TraceHistogram hist, raw;
    lat::detail::TimingTotals timing;

    // Replay retained events at export. Only events beyond capacity use this
    // path while recording, so every completed call contributes exactly once.
    Durations account(const Event& e, const TickConverter& clock) noexcept {
        const auto ns = [&](ticks_t t) { return static_cast<std::uint64_t>(clock.to_ns(t)); };
        Durations d;
        if (kind == Kind::period) {
            d.corrected = e.value > budget ? e.value - budget : budget - e.value;
            violations += e.value > budget;
            if (e.value < interval_min) interval_min = e.value;
            if (e.value > interval_max) interval_max = e.value;
        } else if (kind != Kind::counter) {
            d.corrected = ns(e.corrected);
            d.raw = ns(lat::detail::NestedTiming::difference(e.end, e.start));
            violations += budget && d.corrected > budget;
            raw.record(d.raw);
            timing.raw_self += ns(e.raw_self);
            timing.self += ns(e.self);
        }
        hist.record(d.corrected);
        sum += e.value;
        return d;
    }
};
struct Frame {
    std::uint64_t sequence = 0;
    lat::detail::NestedTiming timing;
    Event event;
    Event* output = nullptr;
    std::uintptr_t stack_mark = 0;
    const void* fn = nullptr;  // Keep identity even if the function table is full.
};
struct alignas(64) Lane {
    std::atomic<std::uint64_t> owner{0};
    char name[64]{};
    IndexEntry* index = nullptr;
    Slot* slots = nullptr;
    Event* events = nullptr;
    Frame* stack = nullptr;
    std::size_t depth = 0, used = 0, functions = 0;
    std::uint64_t epoch = 0, event_overflows = 0, function_overflows = 0;
    std::uint64_t overflow = 0, migrations = 0;
    std::size_t peak_depth = 0;
    Resolver resolver = nullptr;
    CounterSummary* summaries = nullptr;
    std::size_t counter_series = 0;
};
struct Recorder {
    // Odd epochs record. Each transition invalidates open spans.
    std::atomic<std::uint64_t> epoch{0};
    bool stopped = true;
    bool running() const noexcept { return (epoch.load(std::memory_order_acquire) & 1) != 0; }
    void pause() noexcept {
        if (running()) epoch.fetch_add(1);
    }
    void resume() noexcept {
        if (!stopped && !running()) epoch.fetch_add(1);
    }
    void stop() noexcept {
        pause();
        stopped = true;
    }

    Label intern(const char* name) noexcept;
    const char* resolve(Label label) const noexcept {
        if (label.owner_ != registry || label.offset_ >= label_used) return nullptr;
        return labels.get() + label.offset_;
    }

    std::uint64_t registry = 0;
    std::unique_ptr<char[]> labels;
    std::size_t label_used = 0;
    Config config;
    TickConverter clock{1.0};
    ticks_t origin = 0;
    std::size_t bytes = 0;
    ticks_t clock_cost = 0;
    std::unique_ptr<Lane[]> lanes;
    std::unique_ptr<Frame[]> frames;
    std::unique_ptr<IndexEntry[]> index;
    std::unique_ptr<Slot[]> slots;
    std::unique_ptr<CounterSummary[]> summaries;
    std::unique_ptr<Event[]> events;
    std::atomic<std::size_t> claimed{0}, rejected{0}, failed_registrations{0};
};

bool write_capture(const Recorder& recorder, const std::string& path);
}  // namespace lat::recording
