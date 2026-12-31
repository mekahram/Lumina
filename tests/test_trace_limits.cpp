// State transitions and capacity failures must leave the recorder usable.
#include <lat/trace.hpp>
#include <lat/metrics.hpp>
#include <lat/counters.hpp>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <thread>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #expr);                      \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

namespace recorder = lat::profiler;
using lat::ErrorCode;
using lat::last_error;

static std::string read_capture() {
    std::ifstream file("trace-limits.json");
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

int main() {
    recorder::reset();
    recorder::resume();
    CHECK(!recorder::running());
    CHECK(!recorder::save("trace-limits.json") && last_error() == ErrorCode::InvalidState);
    CHECK(!lat::set_thread_name("early") && last_error() == ErrorCode::InvalidState);

    CHECK(!lat::register_label("early") && last_error() == ErrorCode::InvalidState);
    const lat::Config config{1, 3, 2, 16};
    const auto estimate = lat::estimate_storage(config);
    CHECK(estimate.fits() && estimate.total_bytes == estimate.per_thread_bytes);
    CHECK(last_error() == ErrorCode::InvalidState);
    auto overflow = config;
    overflow.label_bytes = std::numeric_limits<std::size_t>::max();
    CHECK(!lat::estimate_storage(overflow).fits());
    CHECK(lat::estimate_storage(overflow).total_bytes == 0);
    for (auto field : {&lat::Config::max_threads, &lat::Config::max_functions,
                       &lat::Config::max_stack_depth, &lat::Config::events_per_thread}) {
        auto invalid = config;
        invalid.*field = 0;
        CHECK(lat::estimate_storage(invalid).error == ErrorCode::InvalidConfig);
        CHECK(!lat::initialize(invalid) && last_error() == ErrorCode::InvalidConfig);
        if (sizeof(std::size_t) > 4 && field != &lat::Config::events_per_thread) {
            invalid.*field = std::numeric_limits<std::size_t>::max();
            CHECK(!lat::initialize(invalid) && last_error() == ErrorCode::InvalidConfig);
        }
    }

    CHECK(lat::initialize(config));
    const auto bytes = recorder::storage_bytes();
    CHECK(!lat::register_label("none") && last_error() == ErrorCode::LabelCapacityExceeded);
    CHECK(bytes == estimate.total_bytes && bytes > 0);
    // Fit the lane and function table but exhaust the budget on frames.
    for (auto field : {&lat::Config::max_functions, &lat::Config::max_stack_depth}) {
        auto impossible = config;
        impossible.memory_limit = bytes;
        impossible.*field = 100000;
        CHECK(!lat::initialize(impossible) && last_error() == ErrorCode::MemoryLimitExceeded);
        CHECK(recorder::storage_bytes() == bytes);
    }
    auto tight = config;
    tight.memory_limit = bytes;
    CHECK(lat::initialize(tight));
    --tight.memory_limit;
    const auto shortfall = lat::estimate_storage(tight);
    CHECK(!shortfall.fits() && shortfall.total_bytes == bytes);
    CHECK(shortfall.error == ErrorCode::MemoryLimitExceeded);
    CHECK(!lat::initialize(tight) && last_error() == ErrorCode::MemoryLimitExceeded);
    tight.events_per_thread = std::numeric_limits<std::size_t>::max();
    CHECK(!lat::estimate_storage(tight).fits() && lat::estimate_storage(tight).total_bytes == 0);
    CHECK(!lat::initialize(tight) && last_error() == ErrorCode::MemoryLimitExceeded);
    CHECK(recorder::storage_bytes() == bytes);

    CHECK(!lat::set_thread_name(nullptr) && last_error() == ErrorCode::InvalidConfig);
    CHECK(lat::set_thread_name("owner"));
    CHECK(recorder::start());
    CHECK(!lat::initialize(config) && last_error() == ErrorCode::InvalidState);
    recorder::resume();
    { LAT_TRACE_SCOPE("discarded"); }
    recorder::pause();
    recorder::pause();
    recorder::reset();
    CHECK(!recorder::running());
    CHECK(recorder::save("trace-limits.json"));
    CHECK(read_capture().find("\"events\":[]") != std::string::npos);
    recorder::resume();

    bool rejected = false;
    std::thread worker([&] {
        rejected = !lat::set_thread_name("extra") && last_error() == ErrorCode::ThreadLimitExceeded;
        LAT_TRACE_SCOPE("no lane");
    });
    worker.join();
    CHECK(rejected && last_error() == ErrorCode::Success);

    // One label with different budgets occupies distinct slots. Losing a new
    // label must not prevent recording an existing one in the full table.
    static const char shared[] = "work";
    { recorder::Scope ignored(nullptr); }
    { recorder::Scope normal(shared); }
    { recorder::Scope limited(shared, std::chrono::seconds(60)); }
    { LAT_TRACE_SCOPE("third"); }
    { LAT_TRACE_SCOPE("over capacity"); }
    { recorder::Scope repeat(shared); }
    recorder::stop();
    CHECK(recorder::save("trace-limits.json"));
    const auto data = read_capture();
    CHECK(data.find("\"rejected\":2,") != std::string::npos);
    CHECK(data.find("\"dropped\":1,") != std::string::npos);
    CHECK(data.find("\"budget_ns\":60000000000,\"violations\":0,\"value\":0,\"calls\":1,") !=
          std::string::npos);
    CHECK(data.find("\"budget_ns\":0,\"violations\":0,\"value\":0,\"calls\":2,") !=
          std::string::npos);
    CHECK(data.find("\"function_table_overflows\":1,") != std::string::npos);
    CHECK(data.find("\"event_buffer_overflows\":0,") != std::string::npos);
    CHECK(data.find("\"rejected_threads\":1,") != std::string::npos);
    CHECK(data.find("\"suggested\":{\"max_threads\":2,\"max_functions\":4,") != std::string::npos);
    for (auto label : {"discarded", "no lane", "over capacity"})
        CHECK(data.find(label) == std::string::npos);

    // A failed start must leave the coordinator free to start another capture.
    std::thread other(
        [&] { rejected = !recorder::start() && last_error() == ErrorCode::ThreadLimitExceeded; });
    other.join();
    CHECK(rejected && recorder::start());
    { LAT_TRACE_SCOPE("fresh"); }
    recorder::stop();
    CHECK(recorder::save("trace-limits.json"));
    const auto fresh = read_capture();
    CHECK(fresh.find("\"rejected\":0,") != std::string::npos);
    CHECK(fresh.find("\"dropped\":0,") != std::string::npos);
    CHECK(fresh.find("\"name\":\"fresh\"") != std::string::npos);
    CHECK(fresh.find("\"name\":\"work\"") == std::string::npos);
    CHECK(fresh.find("\"function_table_overflows\":0,") != std::string::npos);
    CHECK(fresh.find("\"rejected_threads\":0,") != std::string::npos);
    // Event loss does not truncate the aggregate or the active call stack.
    CHECK(recorder::start());
    for (int i = 0; i < 2; ++i) {
        LAT_TRACE_SCOPE("parent");
        for (int j = 0; j < 10; ++j) {
            LAT_TRACE_SCOPE("child");
        }
    }
    recorder::stop();
    CHECK(recorder::save("trace-limits.json"));
    const auto nested = read_capture();
    CHECK(nested.find("\"dropped\":6,") != std::string::npos);
    CHECK(nested.find("\"child_calls\":20,\"descendant_calls\":20,") != std::string::npos);
    CHECK(nested.find("\"corrected_durations_ns\":[") != std::string::npos);
    CHECK(nested.find("\"percentiles_exact\":false") != std::string::npos);
    CHECK(nested.find("\"percentiles_exact\":true") != std::string::npos);

    CHECK(nested.find("\"event_buffer_overflows\":6,") != std::string::npos);
    CHECK(nested.find("\"function_table_overflows\":0,") != std::string::npos);
    CHECK(nested.find("\"events_used\":16,\"functions_used\":2,\"peak_depth\":2,") !=
          std::string::npos);
    auto larger = config;
    larger.events_per_thread = 22;
    const auto bytes_needed = std::to_string(lat::estimate_storage(larger).total_bytes);
    CHECK(nested.find("\"events_per_thread\":22,\"storage_bytes\":" + bytes_needed) !=
          std::string::npos);

    // 990 equal jitter samples followed by ten larger ones. The p99 values
    // straddle a bucket boundary, then share one bucket despite a 12% change.
    CHECK(lat::initialize({1, 1, 1, 1000}));
    for (int jitter : {1023, 1024, 1151}) {
        CHECK(recorder::start());
        lat::PeriodicMonitor loop("tick", std::chrono::nanoseconds(5000));
        std::uint64_t t = 0;
        loop.tick_at(t);
        for (int i = 0; i < 1000; ++i) {
            t += 5000 - (i < 990 ? jitter : 2000);
            loop.tick_at(t);
        }
        recorder::stop();
        CHECK(recorder::save("trace-limits.json"));
        const auto exact = read_capture();
        CHECK(exact.find("\"percentiles_exact\":true") != std::string::npos);
        CHECK(exact.find("\"p99_ns\":" + std::to_string(jitter) + ",") != std::string::npos);
        CHECK(exact.find("\"p999_ns\":2000") != std::string::npos);
    }
    // Exercise every link at a non-power-of-two capacity.
    // Force identical hash inputs for different labels using the pointer delta.
    CHECK(lat::initialize({1, 3, 1, 16}) && recorder::start());
    static char labels[3][16] = {"first", "second", "third"};
    for (int i = 0; i < 3; ++i) {
        for (auto& label : labels) {
            const auto key = reinterpret_cast<std::uintptr_t>(label);
            const auto base = reinterpret_cast<std::uintptr_t>(labels[0]);
            recorder::Scope collision(label, std::chrono::nanoseconds(key ^ base));
        }
        LAT_TRACE_SCOPE("full");
    }
    recorder::stop();
    CHECK(recorder::save("trace-limits.json"));
    const auto collisions = read_capture();
    CHECK(collisions.find("\"dropped\":3,") != std::string::npos);
    for (auto& label : labels) {
        const auto at = collisions.find(std::string("\"name\":\"") + label + "\"");
        CHECK(at != std::string::npos);
        CHECK(collisions.find("\"calls\":3,", at) < collisions.find('}', at));
    }

    // A paused export must not consume retained samples or double count them
    // when new values arrive after saturation.
    CHECK(lat::initialize({1, 2, 1, 2}) && recorder::start());
    lat::PeriodicMonitor period("period", std::chrono::nanoseconds(100));
    period.tick_at(0);
    period.tick_at(90);
    static const char cycles[] = "cycles";
    lat::CounterValue{7, 0, 0, true}.record(cycles);
    recorder::pause();
    CHECK(recorder::save("trace-limits.json"));
    const auto partial = read_capture();
    CHECK(recorder::save("trace-limits.json") && read_capture() == partial);
    recorder::resume();
    period.tick_at(200);
    period.tick_at(320);
    lat::CounterValue{11, 0, 0, true}.record(cycles);
    recorder::stop();
    CHECK(recorder::save("trace-limits.json"));
    const auto combined = read_capture();
    CHECK(combined.find("\"dropped\":2,") != std::string::npos);
    CHECK(combined.find("\"violations\":1,\"value\":210,\"calls\":2,\"total_ns\":30,") !=
          std::string::npos);
    CHECK(combined.find("\"value\":18,\"calls\":2,\"total_ns\":0,") != std::string::npos);
    CHECK(combined.find("\"interval_min_ns\":90,\"interval_max_ns\":120") != std::string::npos);
    CHECK(recorder::save("trace-limits.json") && read_capture() == combined);
    std::remove("trace-limits.json");
    return 0;
}
