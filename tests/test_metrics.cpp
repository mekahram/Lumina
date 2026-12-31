#include <lat/lat.hpp>
#include <cstdlib>
#include <iterator>
#include <thread>
#include <fstream>
#include <sstream>
#include <vector>
using namespace std::chrono_literals;

static bool bsp(lat::Counter, std::uint64_t& value) noexcept {
    static std::uint64_t n = 0;
    value = n += 100;
    return true;
}

// Each read consumes one entry. Negative entries simulate a failed device read.
static std::size_t reads = 0;
static bool scripted_reader(lat::Counter event, std::uint64_t& value) noexcept {
    static constexpr int sequence[] = {-1, 10, -1, 30, 20, 40, 40, 50, 57};
    if (event != lat::Counter::instructions || reads >= std::size(sequence)) std::abort();
    const auto next = sequence[reads++];
    if (next < 0) return false;
    value = static_cast<std::uint64_t>(next);
    return true;
}

static unsigned samples_read[4]{};
static bool counters(lat::Counter event, std::uint64_t& value) noexcept {
    const auto i = static_cast<unsigned>(event);
    const auto n = ++samples_read[i];
    if (event == lat::Counter::branch_misses) return false;
    if (event == lat::Counter::instructions && n == 4) return false;
    value = n * (i + 1) * 100;
    return true;
}

int main() {
    lat::CachePadded<int> data[2]{};
    if (lat::shares_cache_line(data, data + 1) || !lat::shares_cache_line(data, &data[0].value))
        return 1;
    if (!lat::profiler::start()) return 1;
    lat::SampleBuffer<2, 2> samples;
    const std::uintptr_t frames[] = {1, 2, 3};
    if (samples.record(nullptr, 1) || samples.record(frames, 0) || samples.size() ||
        samples.dropped() != 2 || samples.truncated())
        return 1;
    samples.reset();
    if (!samples.record_pc(42) || !samples.record(frames, 3, 2) || samples.record_pc(8) ||
        samples.size() != 2 || samples.dropped() != 1 || samples.truncated() != 1 ||
        !samples.save_csv("samples.csv"))
        return 1;
    {
        std::ifstream csv("samples.csv");
        std::string row;
        if (!std::getline(csv, row) || row != "CPU,Stack,Count" || !std::getline(csv, row) ||
            row != "-1,0x2a,1" || !std::getline(csv, row) || row != "2,0x2;0x3,1" ||
            std::getline(csv, row))
            return 1;
    }
    samples.reset();
    if (samples.size() || samples.dropped() || samples.truncated() ||
        samples.save_csv("samples.csv/bad.csv"))
        return 1;
    {
        lat::HardwareCounter counter(lat::Counter::instructions, scripted_reader);
        if (counter.start() || counter.stop().valid) return 1;
        // Failed and decreasing final readings must not create counter events.
        for (int i = 0; i < 2; ++i) {
            if (!counter.start()) return 1;
            const auto invalid = counter.stop();
            if (invalid.valid) return 1;
            invalid.record("bad reading");
        }
        if (!counter.start()) return 1;
        const auto unchanged = counter.stop();
        if (!unchanged.valid || unchanged.count != 0) return 1;
        if (!counter.start()) return 1;
    }
    if (reads != 9) return 1;  // Destruction closes the last active measurement.
    lat::HardwareCounter cycles(lat::Counter::cycles, bsp);
    if (!cycles.start() || cycles.start()) return 1;
    const auto value = cycles.stop();
    if (!value.valid || value.count != 100 || cycles.stop().valid) return 1;
    value.record("cycles");
    lat::CounterValue{3, 100, 80, true}.record("partial");
    {
        lat::CounterScope scope("timed", {lat::Counter::cycles, lat::Counter::instructions}, bsp);
    }
    lat::HardwareCounter native(lat::Counter::cycles);
    const bool supported = native.start();
    for (volatile int i = 0; i < 10000; ++i) {
    }
    const auto result = native.stop();
    if (!supported && result.valid) return 1;
    for (auto event :
         {lat::Counter::instructions, lat::Counter::cache_misses, lat::Counter::branch_misses}) {
        lat::HardwareCounter other(event);
        const bool started = other.start();
        const auto measured = other.stop();
        if ((!started && measured.valid) || other.stop().valid) return 1;
    }
#ifdef _WIN32
    if (!result.valid) return 1;
#endif
    lat::PeriodicMonitor m("period", 100ns);
    lat::PeriodicMonitor disabled("zero period", 0ns);
    disabled.tick_at(0);
    disabled.tick_at(100);
    m.tick_at(500);  // The rollback to zero must start a fresh interval.
    for (auto n : {0, 90, 200, 300})
        m.tick_at(n);
    m.reset();
    m.tick_at(1000);
    lat::profiler::pause();
    m.tick_at(2000);
    lat::profiler::resume();
    m.tick_at(3000);
    {
        std::vector<char, lat::TrackedAllocator<char>> a;
        a.reserve(512);
    }
    lat::ProfiledMutex lock("queue");
    lock.lock();
    std::thread t([&] {
        lat::set_thread_name("worker");
        if (lock.try_lock()) std::abort();
    });
    t.join();
    lock.unlock();
    lat::profiler::stop();
    if (!lat::profiler::save("metrics.json")) return 1;
    std::ifstream file("metrics.json");
    std::ostringstream s;
    s << file.rdbuf();
    if (s.str().find("bad reading") != std::string::npos ||
        s.str().find("zero period") != std::string::npos)
        return 1;
    for (auto key : {"\"kind\":\"counter\"", "\"kind\":\"allocation\"", "\"kind\":\"release\"",
                     "\"value\":512", "\"violations\":1,\"value\":300,\"calls\":3,\"total_ns\":20",
                     "\"interval_min_ns\":90,\"interval_max_ns\":110",
                     "\"kind\":\"lock\",\"budget_ns\":0,\"violations\":0,\"value\":1"})
        if (s.str().find(key) == std::string::npos) return 1;
    if (s.str().find("\"enabled_ns\":100,\"running_ns\":80") == std::string::npos ||
        s.str().find("\"ipc_windows\":1,\"ipc\":1") == std::string::npos)
        return 1;

    using lat::Counter;
    const auto events = {Counter::cycles, Counter::instructions, Counter::cycles,
                         Counter::cache_misses, Counter::branch_misses};
    lat::Session session({1, 2, 2, 1});
    if (!session.valid()) return 1;
    { lat::CounterScope idle(session, "idle", events, counters); }
    if (samples_read[0] || !session.start()) return 1;
    for (int i = 0; i < 2; ++i) {
        lat::CounterScope measured(session, "work", events, counters);
    }
    // Only the first window has both cycles and instructions. The second is
    // beyond event capacity, but its valid counts still belong to the series.
    if (samples_read[0] != 4 || samples_read[3] != 2) return 1;
    session.pause();
    if (!session.save("correlated.json") || !session.save("correlated.lat")) return 1;
    for (auto path : {"correlated.json", "correlated.lat"}) {
        std::ifstream capture(path, std::ios::binary);
        std::ostringstream bytes;
        bytes << capture.rdbuf();
        const auto text = bytes.str();
        for (auto field : {"\"kind\":\"counter_scope\"", "\"event_buffer_overflows\":1,",
                           "\"cycles\":{\"windows\":2,\"unavailable\":0,\"count\":200}",
                           "\"instructions\":{\"windows\":1,\"unavailable\":1,\"count\":200}",
                           "\"cache_misses\":{\"windows\":2,\"unavailable\":0,\"count\":600}",
                           "\"branch_misses\":{\"windows\":0,\"unavailable\":2}",
                           "\"ipc_windows\":1,\"ipc\":2"})
            if (text.find(field) == std::string::npos) return 1;
    }
    session.resume();
    {
        lat::CounterScope stale(session, "work", events, counters);
        session.reset();
    }
    { lat::CounterScope only(session, "work", {Counter::cycles}, counters); }
    session.stop();
    if (!session.save("reset-counters.json")) return 1;
    std::ifstream reset("reset-counters.json");
    std::ostringstream bytes;
    bytes << reset.rdbuf();
    if (bytes.str().find("\"ipc_windows\":0") == std::string::npos ||
        bytes.str().find("\"ipc\":") != std::string::npos ||
        bytes.str().find("\"instructions\"") != std::string::npos)
        return 1;
    lat::Config config{1, 2, 2, 4};
    config.max_counter_scopes = 0;
    const auto plain = lat::estimate_storage(config);
    config.max_counter_scopes = 1;
    lat::Session limited(config);
    if (!limited.valid() || limited.storage_bytes() <= plain.total_bytes ||
        limited.storage_bytes() != lat::estimate_storage(config).total_bytes || !limited.start())
        return 1;
    { lat::CounterScope first(limited, "A", {Counter::cycles}, bsp); }
    { lat::CounterScope second(limited, "B", {Counter::cycles}, bsp); }
    limited.stop();
    if (!limited.save("counter-capacity.json")) return 1;
    std::ifstream capacity("counter-capacity.json");
    std::ostringstream report;
    report << capacity.rdbuf();
    for (auto field : {"\"counter_scope_overflows\":1,", "\"max_counter_scopes\":2,",
                       "\"name\":\"B\",\"kind\":\"counter_scope\"", "\"dropped\":0,"})
        if (report.str().find(field) == std::string::npos) return 1;
    return 0;
}
