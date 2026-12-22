#include "pipeline.hpp"
#include <lat/lat.hpp>
#include <cstdio>
#include <future>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {
constexpr unsigned packets = 128;
using Total = lat::CachePadded<std::uint64_t>;

void replay(feed::Book& book, Total& total, bool slow_journal) {
    lat::PeriodicMonitor period("Packet interval", 1ms);
    // Track a real container allocation outside the periodic processing loop.
    std::vector<unsigned, lat::TrackedAllocator<unsigned>> batch(
        packets, lat::TrackedAllocator<unsigned>("Replay buffer"));
    for (unsigned i = 0; i < packets; ++i)
        batch[i] = i;

    auto next = std::chrono::steady_clock::now();
    for (auto sequence : batch) {
        std::this_thread::sleep_until(next);
        period.tick();
        total.value += feed::process_packet(book, sequence, slow_journal);
        next += 1ms;
    }
}

struct Window {
    const char* name;
    lat::HardwareCounter counter;
    lat::CounterValue value{};
};

bool capture(const std::string& name, bool slow_journal) {
    // Each run creates a new worker, so reserve a fresh set of thread slots.
    lat::Config config;
    config.max_threads = 2;
    config.max_functions = 128;
    config.max_stack_depth = 32;
    config.events_per_thread = 16384;
    config.memory_limit = 4 * 1024 * 1024;
    if (!lat::initialize(config) || !lat::set_thread_name("Primary") || !lat::profiler::start())
        return false;

    {
        LAT_SCOPE("Warmup");
        feed::Book scratch;
        feed::process_packet(scratch, 0, false);
    }
    lat::profiler::reset();
    lat::profiler::pause();

    feed::Book book;
    Total totals[2]{};
    Window windows[] = {
        {"Cycles", lat::HardwareCounter(lat::Counter::cycles)},
        {"Instructions", lat::HardwareCounter(lat::Counter::instructions)},
        {"Cache misses", lat::HardwareCounter(lat::Counter::cache_misses)},
        {"Branch misses", lat::HardwareCounter(lat::Counter::branch_misses)},
    };

    // Register the second thread while paused, including in LAT_REALTIME_SAFE builds.
    std::promise<bool> ready, go;
    auto registered = ready.get_future();
    auto start = go.get_future();
    std::thread secondary([&] {
        ready.set_value(lat::set_thread_name("Secondary"));
        if (start.get()) replay(book, totals[1], false);
    });
    if (!registered.get()) {
        go.set_value(false);
        secondary.join();
        lat::profiler::stop();
        return false;
    }
    for (auto& window : windows)
        window.counter.start();

    lat::profiler::resume();
    go.set_value(true);
    replay(book, totals[0], slow_journal);
    for (auto& window : windows) {
        window.value = window.counter.stop();
        window.value.record(window.name);  // Unavailable counters are skipped.
    }
    secondary.join();
    lat::profiler::stop();

    if (book.total != totals[0].value + totals[1].value) return false;
    std::printf("%s: %u packets, checksum %llu, %zu recorder bytes, shared cache line: %s\n",
                name.c_str(), 2 * packets, static_cast<unsigned long long>(book.total),
                lat::profiler::storage_bytes(),
                lat::shares_cache_line(&totals[0], &totals[1]) ? "yes" : "no");
    for (const auto& window : windows) {
        const auto& v = window.value;
        if (v.valid)
            std::printf("  %s: %llu%s\n", window.name, static_cast<unsigned long long>(v.count),
                        v.running_ns < v.enabled_ns ? " (multiplexed)" : "");
        else
            std::printf("  %s: unavailable\n", window.name);
    }
    return lat::profiler::save(name + ".json") && lat::profiler::save(name + ".lat");
}
}  // namespace

int main() {
    if (!capture("baseline", false) || !capture("candidate", true)) {
        std::fprintf(stderr,
                     "Capture failed. Check registration, storage limits and output directory.\n");
        return 1;
    }
    return 0;
}
