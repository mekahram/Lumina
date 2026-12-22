#include <lat/lat.hpp>
#include <climits>
#include <cstdio>

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); ++failures; \
} } while (0)

static bool pinned_to(int cpu) {
#if defined(__linux__)
    cpu_set_t mask;
    return pthread_getaffinity_np(pthread_self(), sizeof(mask), &mask) == 0 &&
           CPU_COUNT(&mask) == 1 && CPU_ISSET(cpu, &mask);
#elif defined(_WIN32)
    GROUP_AFFINITY mask{};
    return GetThreadGroupAffinity(GetCurrentThread(), &mask) &&
           mask.Group == cpu / 64 && mask.Mask == (KAFFINITY{1} << (cpu % 64));
#elif defined(LAT_VXWORKS_HAS_CPUSET)
    cpuset_t mask;
    return taskCpuAffinityGet(taskIdSelf(), &mask) == OK && CPUSET_ISSET(mask, cpu);
#else
    (void)cpu;
    return false;
#endif
}

int main() {
    CHECK(!lat::pin_to_cpu(-1));
    CHECK(!lat::pin_to_cpu(INT_MAX));
    const int cpu = lat::current_cpu();
#if defined(__linux__) || defined(_WIN32) || defined(LAT_VXWORKS_HAS_CPU_INDEX)
    CHECK(cpu >= 0);
#endif
    if (cpu >= 0) {
        lat::BenchOptions opt;
        opt.pin_cpu = cpu;
        opt.iterations = 1000;
        opt.warmup_iterations = 10;
        lat::Bench bench(opt);
        CHECK(bench.pinned_cpu() == cpu);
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
