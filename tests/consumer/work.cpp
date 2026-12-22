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

namespace fmt {
LAT_NOINLINE int format(int i) {
    return i;
}
}  // namespace fmt

namespace engine_extra {
LAT_NOINLINE int call(int i) {
    return fmt::format(i);
}
}  // namespace engine_extra

namespace trading {
template <class T> LAT_NOINLINE T price(T i) {
    return engine_extra::call(i);
}
}  // namespace trading

namespace engine {
namespace detail {
LAT_NOINLINE int prepare(int i) {
    return trading::price(i);
}
}  // namespace detail
LAT_NOINLINE int run(int i) {
    return detail::prepare(i);
}
}  // namespace engine

int run_workload() {
    for (int i = 0; i < 100; ++i)
        process_values({engine::run(i), i + 1});
    return 0;
}
