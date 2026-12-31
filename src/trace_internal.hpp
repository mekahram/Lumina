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

struct Slot {
    const char* name = nullptr;
    const void* fn = nullptr;
    Kind kind{};
    std::uint64_t budget = 0, violations = 0, sum = 0;
    std::uint64_t interval_min = UINT64_MAX, interval_max = 0;
    TraceHistogram hist, raw;
    lat::detail::TimingTotals timing;
};
struct Event {
    ticks_t start = 0, end = 0, corrected = 0;
    std::uint64_t value = 0;
    std::size_t slot = 0, depth = 0;
    int cpu = -1, end_cpu = -1;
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
    char name[64]{};
    Slot* slots = nullptr;
    Event* events = nullptr;
    Frame* stack = nullptr;
    std::size_t depth = 0, used = 0, functions = 0;
    std::uint64_t epoch = 0, dropped = 0, overflow = 0, migrations = 0;
    Resolver resolver = nullptr;
};
struct Recorder {
    Config config;
    TickConverter clock{1.0};
    ticks_t origin = 0;
    std::size_t bytes = 0;
    ticks_t clock_cost = 0;
    std::unique_ptr<Lane[]> lanes;
    std::unique_ptr<Frame[]> frames;
    std::unique_ptr<Slot[]> slots;
    std::unique_ptr<Event[]> events;
    std::atomic<std::size_t> claimed{0}, rejected{0};
};

bool write_capture(const Recorder& recorder, const std::string& path);
}  // namespace lat::recording
