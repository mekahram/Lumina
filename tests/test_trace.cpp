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
static std::string saved(const char* path = "trace-test.json") {
    std::ifstream file(path);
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
    c.label_bytes = 14;
    c.memory_limit = 100;
    CHECK(!lat::initialize(c));
    CHECK(lat::last_error() == lat::ErrorCode::MemoryLimitExceeded);
    c.memory_limit = 160000;  // Two histograms per slot (raw and corrected).
    CHECK(lat::initialize(c));
    const auto storage = lat::estimate_storage(c);
    CHECK(storage.fits() && storage.total_bytes == lat::profiler::storage_bytes());
    CHECK(storage.total_bytes == c.max_threads * storage.per_thread_bytes + c.label_bytes);
    const auto global_label = lat::register_label("global");
    CHECK(global_label);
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
    lat::Session invalid({0});
    CHECK(!invalid.valid() && lat::last_error() == lat::ErrorCode::InvalidConfig);
    lat::Session a(c), b(c);
    CHECK(a.valid() && b.valid() && a.storage_bytes() == lat::profiler::storage_bytes());
    CHECK(!invalid.register_label("bad") && lat::last_error() == lat::ErrorCode::InvalidState);
    CHECK(!a.register_label(nullptr) && lat::last_error() == lat::ErrorCode::InvalidConfig);
    CHECK(!a.register_label(""));
    char input[] = "decode";
    const auto decode = a.register_label(input);
    input[0] = 'X';
    const auto encode = a.register_label("encode");
    CHECK(decode && encode);
    CHECK(!a.register_label("over") && lat::last_error() == lat::ErrorCode::LabelCapacityExceeded);
    const auto repeated = a.register_label("decode");
    CHECK(repeated && b.register_label("other"));
    CHECK(a.start() && b.start() && lat::profiler::start());
    CHECK(!a.register_label("decode") && lat::last_error() == lat::ErrorCode::InvalidState);
    CHECK(!a.start() && !a.save("bad.json"));
    forbid_allocations = true;
    {
        LAT_SCOPE("default_only");
        auto outer = b.scope("beta_only");
        auto stale = a.scope("stale");
        a.reset();
        a.pause();
        { auto hidden = a.scope("hidden"); }
        a.resume();
        auto budget = a.scope("alpha_only", 20us);
        auto inner = b.scope("beta_inner");
    }
    forbid_allocations = false;
    a.stop();
    CHECK(!a.running() && b.running() && lat::profiler::running());
    CHECK(a.save("alpha.json"));
    auto alpha = saved("alpha.json");
    CHECK(alpha.find("alpha_only") != std::string::npos);
    CHECK(alpha.find("\"budget_ns\":20000") != std::string::npos);
    for (auto key : {"beta_only", "default_only", "hidden", "stale"})
        CHECK(alpha.find(key) == std::string::npos);
    CHECK(a.start());
    bool registered = false;
    std::thread([&] {
#ifdef LAT_REALTIME_SAFE
        { auto unregistered = a.scope("unregistered"); }
#endif
        registered = a.set_thread_name("worker-a") && b.set_thread_name("worker-b");
        auto first = a.scope("worker_alpha");
        auto shared = a.scope(decode);
        auto second = b.scope("worker_beta");
    }).join();
    CHECK(registered);
    std::thread([&] { registered = a.set_thread_name("excess"); }).join();
    CHECK(!registered);
    a.stop();
    b.stop();
    lat::profiler::stop();
    CHECK(a.save("alpha.json") && b.save("beta.json") && lat::profiler::save("default.json"));
    alpha = saved("alpha.json");
    auto beta = saved("beta.json");
    auto global = saved("default.json");
    CHECK(alpha.find("worker_alpha") != std::string::npos);
    CHECK(alpha.find("worker-a") != std::string::npos);
    CHECK(alpha.find("decode") != std::string::npos);
    for (auto key : {"alpha_only", "worker_beta", "unregistered"})
        CHECK(alpha.find(key) == std::string::npos);
    for (auto key : {"beta_only", "beta_inner", "worker_beta", "worker-b"})
        CHECK(beta.find(key) != std::string::npos);
    CHECK(beta.find("alpha") == std::string::npos);
    CHECK(beta.find("default_only") == std::string::npos);
    CHECK(global.find("default_only") != std::string::npos);
    CHECK(global.find("alpha") == std::string::npos && global.find("beta") == std::string::npos);
    CHECK(a.start() && lat::profiler::start());
    forbid_allocations = true;
    {
        auto wrong = a.scope(global_label);
        auto first = a.scope(decode);
        auto second = a.scope(encode, 10us);
        LAT_SCOPE(global_label);
        LAT_SCOPE(decode);
    }
    { auto third = a.scope(repeated); }
    forbid_allocations = false;
    a.stop();
    lat::profiler::stop();
    CHECK(a.save("owned.json") && lat::profiler::save("owned-default.json"));
    const auto owned = saved("owned.json");
    CHECK(owned.find("\"name\":\"decode\"") != std::string::npos);
    CHECK(owned.find("\"calls\":2,") != std::string::npos);
    CHECK(owned.find("\"budget_ns\":10000,") != std::string::npos);
    CHECK(owned.find("Xecode") == std::string::npos && owned.find("global") == std::string::npos);
    CHECK(owned.find("\"dropped\":0,") != std::string::npos);
    auto normal = saved("owned-default.json");
    CHECK(normal.find("global") != std::string::npos && normal.find("decode") == std::string::npos);

    // A new pool may reuse an offset, but cannot accept an old handle.
    CHECK(lat::initialize(c));
    const auto replacement = lat::register_label("new");
    CHECK(replacement && lat::profiler::start());
    { LAT_SCOPE(global_label); }
    { LAT_SCOPE(replacement); }
    lat::profiler::stop();
    CHECK(lat::profiler::save("new.json"));
    const auto fresh = saved("new.json");
    CHECK(fresh.find("\"name\":\"new\"") != std::string::npos);
    CHECK(fresh.find("\"calls\":1,") != std::string::npos);
    return 0;
}
