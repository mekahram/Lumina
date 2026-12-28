#include <lat/lat.hpp>
#include <fstream>
#include <sstream>
#include <thread>
#include <cstdlib>
#include <new>

static bool forbid_allocations = false;
void* operator new(std::size_t n) {
    if (forbid_allocations) std::abort();
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "Failed line %d\n", __LINE__);                                    \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)
using namespace std::chrono_literals;
static std::string saved() {
    std::ifstream file("trace-test.json");
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

int main() {
    lat::Config c;
    c.max_threads = 2;
    c.max_functions = 8;
    c.events_per_thread = 3;
    c.max_stack_depth = 2;
    c.memory_limit = 100;
    CHECK(!lat::initialize(c));
    CHECK(lat::last_error() == lat::ErrorCode::MemoryLimitExceeded);
    c.memory_limit = 160000;  // Two histograms per slot (raw and corrected).
    CHECK(lat::initialize(c));
    CHECK(lat::profiler::storage_bytes() <= c.memory_limit);
    CHECK(lat::set_thread_name("Main"));
    CHECK(lat::profiler::start());
    CHECK(!lat::profiler::start());
    CHECK(!lat::profiler::save("bad.json"));
    CHECK(lat::last_error() == lat::ErrorCode::InvalidState);
    { LAT_SCOPE("warmup"); }
    lat::profiler::reset();
    {
        LAT_SCOPE("crosses_pause");
        lat::profiler::pause();
        { LAT_SCOPE("hidden"); }
        lat::profiler::resume();
    }
    forbid_allocations = true;
    {
        LAT_SCOPE_BUDGET("parent", 1ns);
        // Keep useful time in the parent even on low-resolution clocks.
        auto start = lat::Clock::start();
        while (lat::Clock::stop() - start < 1024) {
        }
        LAT_SCOPE("child");
        LAT_SCOPE("overflow");
        auto t = lat::Clock::start();
        while (lat::Clock::stop() == t) {
        }
    }
    for (int i = 0; i < 8; ++i) {
        LAT_SCOPE("repeat");
    }
    forbid_allocations = false;
#ifdef LAT_REALTIME_SAFE
    std::thread([] { LAT_SCOPE("unregistered"); }).join();
#endif
    std::thread([] {
        lat::set_thread_name("Worker");
        LAT_SCOPE("work");
    }).join();
    lat::profiler::stop();
    CHECK(!lat::profiler::save(""));
    CHECK(lat::last_error() == lat::ErrorCode::IoError);
    CHECK(lat::profiler::save("trace-test.json"));
    CHECK(lat::last_error() == lat::ErrorCode::Success);
    CHECK(lat::profiler::save("trace-test.lat"));
    auto data = saved();
#ifdef LAT_REALTIME_SAFE
    CHECK(data.find("\"rejected\":1") != std::string::npos);
    CHECK(data.find("unregistered") == std::string::npos);
#endif
    for (auto key : {"\"name\":\"parent\"", "\"name\":\"child\"", "Worker", "\"violations\":1",
                     "\"dropped\":8", "\"overflow\":1", "\"incomplete\":1", "\"calls\":8"})
        CHECK(data.find(key) != std::string::npos);
    for (auto key : {"warmup", "crosses_pause", "hidden"})
        CHECK(data.find(key) == std::string::npos);
    std::string prefix(62, 'a');
    CHECK(lat::set_thread_name((prefix + "\xc5\x9f").c_str()));
    CHECK(lat::profiler::start());
    { LAT_SCOPE("second"); }
    lat::profiler::stop();
    CHECK(lat::profiler::save("trace-second.json"));
    CHECK(lat::profiler::save("trace-second.lat"));
    for (auto path : {"trace-second.json", "trace-second.lat"}) {
        std::ifstream file(path, std::ios::binary);
        std::ostringstream bytes;
        bytes << file.rdbuf();
        CHECK(bytes.str().find("\"name\":\"" + prefix + "\"") != std::string::npos);
    }
    return 0;
}
