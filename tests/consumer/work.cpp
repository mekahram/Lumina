#include <lat/lat.hpp>
#include <array>
#include "vendor.hpp"

LAT_NOINLINE int work(int x) {
    LAT_FUNCTION();
    lat::do_not_optimize(x);
    return vendor_call(x);
}

// Filtering std:: must not drop application functions with STL parameters.
LAT_NOINLINE int process_values(const std::array<int, 2>& values) {
    return work(values.at(0));
}

int run_workload() {
    for (int i = 0; i < 100; ++i) process_values({i, i + 1});
    return 0;
}
