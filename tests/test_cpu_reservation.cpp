// Exercise the production VxWorks adapter with a deterministic SMP substitute.
// No test changes the host's scheduler configuration.
#include <lat/cpu.hpp>
#include <cstdlib>
#include <cstdio>
#include <type_traits>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #cond);                                \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

using STATUS = int;
using cpuset_t = unsigned;
constexpr STATUS OK = 0;
#define CPUSET_ZERO(mask) ((mask) = 0)
#define CPUSET_SET(mask, cpu) ((mask) |= 1u << (cpu))
#define CPUSET_ISSET(mask, cpu) ((mask) & (1u << (cpu)))

static cpuset_t reserved = 2;  // CPU 1 belongs to a different task.
static int acquired = 0, released = 0;
static bool deny_release = false;
static cpuset_t vxCpuEnabledGet() {
    return 15;
}
static cpuset_t vxCpuReservedGet() {
    return reserved;
}
static STATUS vxCpuReserve(cpuset_t mask, cpuset_t* changed) {
    if (mask == 1 || (reserved & mask)) return -1;
    *changed = mask;
    reserved |= mask;
    ++acquired;
    return OK;
}
static STATUS vxCpuUnreserve(cpuset_t mask) {
    CHECK(mask == 4 || mask == 8);
    if (deny_release) return -1;
    reserved &= ~mask;
    ++released;
    return OK;
}

#define LAT_VXWORKS_HAS_CPU_INDEX 1
#define LAT_VXWORKS_CPU_RESERVATION 1
#include <lat/cpu_reservation.hpp>

int main() {
    // Registered before the process owner is initialized, so this runs after cleanup.
    CHECK(std::atexit([] {
              CHECK(reserved == 2);
              CHECK(acquired == 7 && released == 7);
          }) == 0);
    static_assert(!std::is_copy_constructible_v<lat::ScopedCpuReservation>);
    CHECK(lat::supports_cpu_reservation());
    // SDKs ship both change signatures. Partial success cannot grant a lease.
    CHECK(lat::detail::vx_change([](cpuset_t) -> STATUS { return OK; }, 4));
    CHECK(!lat::detail::vx_change([](cpuset_t) -> STATUS { return -1; }, 4));
    CHECK(!lat::detail::vx_change(
        [](cpuset_t, cpuset_t* changed) -> STATUS {
            *changed = 2;
            return OK;
        },
        4));
    lat::detail::VxReservation backend;
    CHECK(!backend.acquire(-1) && lat::last_error() == lat::ErrorCode::InvalidCpu);
    CHECK(backend.release(3) && released == 0);
    CHECK(lat::reserved_cpus() == std::vector<int>{1});
    CHECK((lat::available_cpus() == std::vector<int>{0, 2, 3}));
    for (int cpu : {-1, 0, 1, 4, INT_MAX}) {
        CHECK(!lat::reserve_cpu(cpu));
        CHECK(!lat::unreserve_cpu(cpu));
    }
    CHECK(acquired == 0 && released == 0);
    {
        lat::ScopedCpuReservation guard(3);
        CHECK(guard.valid() && lat::is_cpu_reserved(3));
        lat::ScopedCpuReservation duplicate(3);
        CHECK(!duplicate.valid() && !duplicate.release());
        CHECK(!lat::unreserve_cpu(3) && !lat::reserve_cpu(2));
    }
    CHECK(released == 1 && reserved == 2);
    CHECK(lat::reserve_cpu(2));
    CHECK(!lat::unreserve_cpu(3));
    deny_release = true;
    CHECK(!lat::unreserve_cpu(2) && !lat::reserve_cpu(3));
    deny_release = false;
    CHECK(lat::unreserve_cpu(2) && !lat::unreserve_cpu(2));
    CHECK(!lat::detail::reservation_owner().acquire(3, false, [](int) noexcept { return false; }));
    CHECK(lat::last_error() == lat::ErrorCode::PinFailed);
    CHECK(reserved == 2 && released == 3);
    // Failed pinning and failed rollback must leave a recoverable reservation.
    deny_release = true;
    CHECK(!lat::detail::reservation_owner().acquire(2, false, [](int) noexcept { return false; }));
    CHECK(lat::last_error() == lat::ErrorCode::ReleaseFailed && reserved == 6);
    CHECK(!lat::reserve_cpu(3) && lat::last_error() == lat::ErrorCode::CpuAlreadyReserved);
    deny_release = false;
    CHECK(lat::unreserve_cpu(2) && reserved == 2);
    {
        lat::ScopedCpuReservation guard(3);
        CHECK(guard.valid() && guard.release() && !guard.valid());
        CHECK(!guard.release() && lat::last_error() == lat::ErrorCode::NotOwner);
    }
    CHECK(reserved == 2 && released == 5);
    {
        lat::ScopedCpuReservation guard(3);
        CHECK(guard.valid());
        deny_release = true;
        CHECK(!guard.release() && guard.valid());
        CHECK(lat::last_error() == lat::ErrorCode::ReleaseFailed);
        CHECK(!lat::unreserve_cpu(3) && lat::last_error() == lat::ErrorCode::NotOwner);
    }
    CHECK(lat::last_error() == lat::ErrorCode::ReleaseFailed);
    CHECK(!lat::unreserve_cpu(3));
    deny_release = false;
    CHECK(lat::unreserve_cpu(3) && lat::last_error() == lat::ErrorCode::Success);
    CHECK(lat::reserve_cpu(3));
    CHECK(reserved == 10 && released == 6);
    return 0;
}
