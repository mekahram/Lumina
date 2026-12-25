// Use the same workload for the PR base and candidate on one runner.
#include <lat/lat.hpp>
#include <cstdint>

int main() {
    lat::BenchOptions options;
    options.iterations = 400000;
    options.warmup_iterations = 20000;
    options.batch = 16;
    lat::Bench bench(options);
    lat::Histogram<> hist;
    std::uint64_t tick = 0;
    bench.run("histogram.record", [&] { hist.record(++tick); });
    bench.run("manual scope", [] { LAT_SCOPE("probe"); });
    bench.report();
    return hist.count() == 0;
}
