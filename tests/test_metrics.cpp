#include <lat/lat.hpp>
#include <thread>
#include <fstream>
#include <sstream>
#include <vector>
using namespace std::chrono_literals;

int main() {
    lat::CachePadded<int> data[2]{};
    if (lat::shares_cache_line(data, data+1) || !lat::shares_cache_line(data, &data[0].value)) return 1;
    if (!lat::profiler::start()) return 1;
    lat::PeriodicMonitor m("period", 100ns);
    for (auto n : {0, 90, 200, 300}) m.tick_at(n);
    m.reset();
    m.tick_at(1000);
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
    for (auto key : {"\"kind\":\"allocation\"", "\"kind\":\"release\"", "\"value\":512",
                     "\"violations\":1,\"value\":300,\"calls\":3,\"total_ns\":20",
                     "\"interval_min_ns\":90,\"interval_max_ns\":110",
                     "\"kind\":\"lock\",\"budget_ns\":0,\"violations\":0,\"value\":1"})
        if (s.str().find(key) == std::string::npos) return 1;
    return 0;
}
