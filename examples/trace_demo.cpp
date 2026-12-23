#include <lat/lat.hpp>
#include <thread>
#include <vector>
using namespace std::chrono_literals;

int main() {
    if (!lat::initialize() || !lat::set_thread_name("Market data") || !lat::profiler::start())
        return 1;
    lat::ProfiledMutex queue("Shared feed");
    auto process = [&](bool producer) {
        lat::PeriodicMonitor loop("Update period", 1ms);
        for (int i = 0; i < 24; ++i) {
            loop.tick();
            LAT_SCOPE_BUDGET(producer ? "Decode packet" : "Update book", 1ms);
            {
                LAT_SCOPE("Prepare orders");
                std::vector<int, lat::TrackedAllocator<int>> buffer(1024);
                std::this_thread::sleep_for(120us);
            }
            std::lock_guard<lat::ProfiledMutex> guard(queue);
            LAT_SCOPE("Commit");
            std::this_thread::sleep_for(i == 15 && producer ? 2ms : 180us);
        }
    };
    std::thread consumer([&] {
        lat::set_thread_name("Order book");
        process(false);
    });
    process(true);
    consumer.join();
    lat::profiler::stop();
    return !(lat::profiler::save("session.json") && lat::profiler::save("session.lat"));
}
