// Standalone A/B probe. Compile the same file against both runtimes without
// compiler instrumentation. The classic workload drives the hooks directly.
#include <lat/instrument.hpp>
#include <lat/lat.hpp>
#include <chrono>
#include <cstdio>

extern "C" void __cyg_profile_func_enter(void*, void*);
extern "C" void __cyg_profile_func_exit(void*, void*);

alignas(64) static char labels[1000][64];

template <class F> static void measure(const char* name, int iterations, F work) {
    using namespace std::chrono;
    const auto start = steady_clock::now();
    for (int i = 0; i < iterations; ++i)
        work(i);
    const auto elapsed = duration<double, std::nano>(steady_clock::now() - start);
    std::printf("%s %.3f ns/call\n", name, elapsed.count() / iterations);
}

int main() {
    if (!lat::pin_to_cpu(lat::current_cpu())) std::fprintf(stderr, "Running without affinity\n");
    for (int i = 0; i < 1000; ++i)
        std::snprintf(labels[i], sizeof(labels[i]), "label%d", i);
#ifndef LAT_REALTIME_SAFE
    auto hook = [](int i) {
        auto* fn = labels[i % 1000];
        __cyg_profile_func_enter(fn, nullptr);
        __cyg_profile_func_exit(fn, nullptr);
    };
    for (int i = 0; i < 1000; ++i)
        hook(i);
    measure("classic-warm", 100000, hook);
    std::printf("classic-bytes %zu\n", lat::instrument_storage().storage_bytes);
#endif
    if (!lat::initialize({1, 128, 32, 120000, 16000000}) || !lat::set_thread_name("probe"))
        return 1;
    std::printf("trace-bytes %zu\n", lat::profiler::storage_bytes());
    auto single = [](int) { lat::profiler::Scope scope(labels[0]); };
    measure("disabled", 100000, single);
    if (!lat::profiler::start()) return 1;
    measure("retained", 100000, single);
    lat::profiler::reset();
    auto rotate = [](int i) { lat::profiler::Scope scope(labels[i % 128]); };
    auto miss = [](int i) { lat::profiler::Scope scope(labels[128 + i % 128]); };
    measure("128-labels", 100000, rotate);
    measure("saturated-miss", 20000, miss);
    measure("saturated-hit", 100000, single);
    lat::profiler::stop();
}
