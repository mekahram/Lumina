#include <lat/lat.hpp>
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
int main() {
    lat::CachePadded<int> data[2]{};
    if (lat::shares_cache_line(data, data + 1) || !lat::shares_cache_line(data, &data[0].value))
        return 1;
    if (!lat::profiler::start()) return 1;
    lat::SampleBuffer<2, 2> samples;
    const std::uintptr_t frames[] = {1, 2, 3};
    if (!samples.record_pc(42) || !samples.record(frames, 3, 2) || samples.record_pc(8) ||
        samples.size() != 2 || samples.dropped() != 1 || samples.truncated() != 1 ||
        !samples.save_csv("samples.csv"))
        return 1;
    samples.reset();
    if (samples.size() || samples.dropped()) return 1;
    lat::HardwareCounter cycles(lat::Counter::cycles, bsp);
    if (!cycles.start() || cycles.start()) return 1;
    const auto value = cycles.stop();
    if (!value.valid || value.count != 100 || cycles.stop().valid) return 1;
    value.record("cycles");
    lat::HardwareCounter native(lat::Counter::cycles);
    const bool supported = native.start();
    for (volatile int i = 0; i < 10000; ++i) {
    }
    const auto result = native.stop();
    if (!supported && result.valid) return 1;
#ifdef _WIN32
    if (!result.valid) return 1;
#endif
    lat::PeriodicMonitor m("period", 100ns);
    for (auto n : {0, 90, 200, 300})
        m.tick_at(n);
    m.reset();
    m.tick_at(1000);
    lat::profiler::pause();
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
    for (auto key : {"\"kind\":\"counter\"", "\"kind\":\"allocation\"", "\"kind\":\"release\"",
                     "\"value\":512", "\"violations\":1,\"value\":300,\"calls\":3,\"total_ns\":20",
                     "\"interval_min_ns\":90,\"interval_max_ns\":110",
                     "\"kind\":\"lock\",\"budget_ns\":0,\"violations\":0,\"value\":1"})
        if (s.str().find(key) == std::string::npos) return 1;
    return 0;
}
