// Delay exactly the tracked delete. Keep the replacement operators in this test only.
#include <lat/metrics.hpp>
#include <cstdlib>
#include <fstream>
#include <new>
#include <sstream>
#include <thread>

static void* watched = nullptr;
void* operator new(std::size_t n) {
    if (auto p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    if (p && p == watched) {
        watched = nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    ::operator delete(p);
}

int main() {
    lat::TrackedAllocator<int> allocator;
    auto* data = allocator.allocate(42);
    if (!lat::profiler::start()) return 1;
    watched = data;
    allocator.deallocate(data, 42);
    lat::profiler::stop();
    if (watched || !lat::profiler::save("release.json")) return 1;
    std::ifstream file("release.json");
    std::ostringstream out;
    out << file.rdbuf();
    const auto json = out.str();
    const auto entry = json.find("\"kind\":\"release\"");
    const std::string key = "\"total_ns\":";
    const auto pos = json.find(key, entry);
    return pos == std::string::npos || std::stoull(json.substr(pos + key.size())) < 5000000;
}
