#include <lat/lat.hpp>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <thread>

static int failures = 0;
#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);                      \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

static bool pinned_to(int cpu) {
#if defined(__linux__)
    cpu_set_t mask;
    return pthread_getaffinity_np(pthread_self(), sizeof(mask), &mask) == 0 &&
           CPU_COUNT(&mask) == 1 && CPU_ISSET(cpu, &mask);
#elif defined(_WIN32)
    GROUP_AFFINITY mask{};
    return GetThreadGroupAffinity(GetCurrentThread(), &mask) && mask.Group == cpu / 64 &&
           mask.Mask == (KAFFINITY{1} << (cpu % 64));
#elif defined(LAT_VXWORKS_HAS_CPUSET)
    cpuset_t mask;
    return taskCpuAffinityGet(taskIdSelf(), &mask) == OK && CPUSET_ISSET(mask, cpu);
#else
    (void)cpu;
    return false;
#endif
}

#if defined(__linux__) || defined(_WIN32)
static void set_policy(const char* value) {
#if defined(_WIN32)
    CHECK(_putenv_s("LAT_PIN_CPU", value) == 0);
#else
    CHECK(setenv("LAT_PIN_CPU", value, 1) == 0);
#endif
}

static void test_environment(int cpu) {
    // Use a fresh worker for each mode so it cannot reuse a previous pin.
    set_policy(std::to_string(cpu).c_str());
    std::thread([cpu] {
        LAT_SCOPE("worker");
        CHECK(pinned_to(cpu));
        CHECK(lat::current_cpu() == cpu);
    }).join();
    std::thread([cpu] {
        lat::TimeSeries<> series("test", lat::TickConverter(1.0), 1.0, 1);
        series.start();
        CHECK(pinned_to(cpu));
    }).join();
    std::thread([cpu] {
        auto r = lat::run_at_rate(
            "test", 1000.0, 1, [cpu] { CHECK(pinned_to(cpu)); }, lat::TickConverter(1.0));
        CHECK(r.service->count() == 1);
    }).join();

    set_policy("current");
    std::thread([] {
        lat::Bench bench;
        CHECK(bench.pinned_cpu() >= 0);
        CHECK(bench.pinned_cpu() == lat::current_cpu());
        CHECK(pinned_to(bench.pinned_cpu()));
    }).join();

    for (const char* value : {"-1", "0x1", "2oops", "9999999999999999999999"}) {
        set_policy(value);
        std::thread([] { CHECK(lat::prepare_measurement_thread() == -1); }).join();
    }
    // A malformed environment setting must not override an explicit request.
}
#endif

int main() {
    CHECK(!lat::reserve_cpu(-1) && !lat::unreserve_cpu(-1));
    CHECK(!lat::reserve_and_pin_cpu(-1));
    CHECK(lat::last_error() == lat::ErrorCode::InvalidCpu);
    std::thread([] { CHECK(lat::last_error() == lat::ErrorCode::Success); }).join();
    CHECK(lat::last_error() == lat::ErrorCode::InvalidCpu);
    CHECK(!lat::is_cpu_reserved(-1));
#if defined(__linux__)
    CHECK(lat::detail::cpu_list_contains("0-3,5,7-9", 8));
    CHECK(!lat::detail::cpu_list_contains("0-3,5,7-9", 6));
    CHECK(!lat::detail::cpu_list_contains("", 0));
    setenv("LAT_CPUSET_DIR", "/tmp", 1);
    CHECK(!lat::supports_cpu_reservation());
    CHECK(!lat::reserve_cpu(3));
    unsetenv("LAT_CPUSET_DIR");
#elif !defined(LAT_VXWORKS_CPU_RESERVATION)
    CHECK(!lat::supports_cpu_reservation());
    lat::ScopedCpuReservation unsupported(3);
    CHECK(!unsupported.valid());
    CHECK(lat::last_error() == lat::ErrorCode::UnsupportedPlatform);
#endif
    CHECK(!lat::pin_to_cpu(-1));
    CHECK(!lat::pin_to_cpu(INT_MAX));
    const int cpu = lat::current_cpu();
#if defined(__linux__) || defined(_WIN32) || defined(LAT_VXWORKS_HAS_CPU_INDEX)
    CHECK(cpu >= 0);
#endif
    if (cpu >= 0) {
#if defined(__linux__) || defined(_WIN32)
        test_environment(cpu);
#endif
        lat::BenchOptions opt;
        opt.pin_cpu = cpu;
        opt.iterations = 1000;
        opt.warmup_iterations = 10;
        lat::Bench bench(opt);
        CHECK(bench.pinned_cpu() == cpu);
        CHECK(lat::prepare_measurement_thread() == cpu);
        CHECK(pinned_to(cpu));
        int calls = 0;
        const auto& result = bench.run("affinity", [&] {
            CHECK(lat::current_cpu() == cpu);
            ++calls;
        });
        CHECK(calls == 1010);
        CHECK(result.migrated == 0);
    } else {
#if !defined(LAT_VXWORKS_HAS_CPUSET)
        CHECK(!lat::pin_to_cpu(0));
#endif
    }

    lat::BenchOptions invalid;
    invalid.pin_cpu = INT_MAX;
    lat::Bench failed(invalid);
    CHECK(failed.pinned_cpu() == -1);
    if (cpu >= 0) CHECK(pinned_to(cpu));
    return failures ? 1 : 0;
}
