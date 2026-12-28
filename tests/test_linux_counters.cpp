// Simulate perf_event_open and ioctl, but read real descriptor payloads.
// These cases do not require a PMU, root or changes to perf_event_paranoid.
#include <lat/counters.hpp>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #x);                         \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

enum class Response { denied, enable_failed, disable_failed, truncated, unscheduled, ok };
static Response response;
static int descriptor = -1;
static std::uint64_t expected;

extern "C" long __wrap_syscall(long number, ...) {
    CHECK(number == SYS_perf_event_open);
    va_list args;
    va_start(args, number);
    const auto* attr = va_arg(args, perf_event_attr*);
    va_end(args);
    CHECK(attr->type == PERF_TYPE_HARDWARE && attr->config == expected);
    CHECK(attr->disabled && attr->exclude_kernel && attr->exclude_hv);
    CHECK(attr->read_format == (PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING));
    if (response == Response::denied) return -1;
    int fds[2];
    CHECK(pipe(fds) == 0);
    const std::uint64_t values[] = {417, 91, response == Response::unscheduled ? 0u : 52u};
    const auto bytes = response == Response::truncated ? sizeof(values[0]) : sizeof(values);
    CHECK(write(fds[1], values, bytes) == static_cast<ssize_t>(bytes));
    CHECK(close(fds[1]) == 0);
    return descriptor = fds[0];
}

extern "C" int __wrap_ioctl(int fd, unsigned long request, ...) {
    CHECK(fd == descriptor);
    if (request == PERF_EVENT_IOC_ENABLE) return response == Response::enable_failed ? -1 : 0;
    CHECK(request == PERF_EVENT_IOC_DISABLE);
    return response == Response::disable_failed ? -1 : 0;
}

int main() {
    using lat::Counter;
    using lat::HardwareCounter;
    struct Event {
        Counter kind;
        std::uint64_t config;
    };
    const Event events[] = {{Counter::cycles, PERF_COUNT_HW_CPU_CYCLES},
                            {Counter::instructions, PERF_COUNT_HW_INSTRUCTIONS},
                            {Counter::cache_misses, PERF_COUNT_HW_CACHE_MISSES},
                            {Counter::branch_misses, PERF_COUNT_HW_BRANCH_MISSES}};
    for (const auto& e : events) {
        expected = e.config;
        HardwareCounter counter(e.kind);
        for (auto r : {Response::denied, Response::enable_failed, Response::disable_failed,
                       Response::truncated, Response::unscheduled, Response::ok}) {
            descriptor = -1;
            response = r;
            CHECK(counter.start() == (r != Response::denied && r != Response::enable_failed));
            const auto value = counter.stop();
            CHECK(value.valid == (r == Response::ok));
            if (value.valid)
                CHECK(value.count == 417 && value.enabled_ns == 91 && value.running_ns == 52);
            CHECK(!counter.stop().valid);
            if (descriptor >= 0) CHECK(fcntl(descriptor, F_GETFD) == -1 && errno == EBADF);
        }
    }
}
