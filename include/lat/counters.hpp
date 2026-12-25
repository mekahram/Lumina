// Thread-local counter windows. Start and stop from the same thread.
#pragma once
#include "detail/platform.hpp"
#include "cpu.hpp"
#include "trace.hpp"
#include <cstdint>
#if defined(LAT_PLATFORM_LINUX)
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace lat {
enum class Counter { cycles, instructions, cache_misses, branch_misses };
/// Raw count and optional kernel timing metadata. Check valid before use.
struct CounterValue {
    std::uint64_t count = 0;
    std::uint64_t enabled_ns = 0, running_ns = 0;
    bool valid = false;

    // Explicitly opt into recording raw counts in a lat::trace session.
    void record(const char* name) const noexcept {
        if (valid) profiler::detail::point(name, profiler::detail::Kind::counter, count);
    }
};

/// Measure one counter on the calling thread or use a monotonic BSP reader.
class HardwareCounter {
public:
    // BSP adapters return a monotonically increasing, extended counter value.
    using Reader = bool (*)(Counter, std::uint64_t&) noexcept;
    explicit HardwareCounter(Counter event, Reader reader = nullptr) noexcept
        : event_(event), reader_(reader) {}
    HardwareCounter(const HardwareCounter&) = delete;
    HardwareCounter& operator=(const HardwareCounter&) = delete;
    ~HardwareCounter() {
        if (active_) stop();
    }

    bool start() noexcept {
        if (active_) return false;
        if (reader_) return active_ = reader_(event_, initial_);
#if defined(LAT_PLATFORM_LINUX)
        perf_event_attr attr{};
        attr.size = sizeof(attr);
        attr.type = PERF_TYPE_HARDWARE;
        attr.disabled = attr.exclude_kernel = attr.exclude_hv = 1;
        attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        switch (event_) {
        case Counter::cycles:
            attr.config = PERF_COUNT_HW_CPU_CYCLES;
            break;
        case Counter::instructions:
            attr.config = PERF_COUNT_HW_INSTRUCTIONS;
            break;
        case Counter::cache_misses:
            attr.config = PERF_COUNT_HW_CACHE_MISSES;
            break;
        case Counter::branch_misses:
            attr.config = PERF_COUNT_HW_BRANCH_MISSES;
            break;
        }
        fd_ = static_cast<int>(
            ::syscall(SYS_perf_event_open, &attr, 0, -1, -1, PERF_FLAG_FD_CLOEXEC));
        if (fd_ < 0) return false;
        if (::ioctl(fd_, PERF_EVENT_IOC_ENABLE, 0) != 0) {
            ::close(fd_);
            return false;
        }
        active_ = true;
#elif defined(LAT_PLATFORM_WINDOWS)
        active_ =
            event_ == Counter::cycles && ::QueryThreadCycleTime(::GetCurrentThread(), &initial_);
#endif
        return active_;
    }

    CounterValue stop() noexcept {
        if (!active_) return {};
        active_ = false;
        std::uint64_t last = 0;
        if (reader_) {
            if (!reader_(event_, last) || last < initial_) return {};
            return {last - initial_, 0, 0, true};
        }
#if defined(LAT_PLATFORM_LINUX)
        std::uint64_t data[3]{};
        const bool ok = ::ioctl(fd_, PERF_EVENT_IOC_DISABLE, 0) == 0 &&
                        ::read(fd_, data, sizeof(data)) == static_cast<ssize_t>(sizeof(data));
        ::close(fd_);
        if (ok && data[2]) return {data[0], data[1], data[2], true};
#elif defined(LAT_PLATFORM_WINDOWS)
        if (::QueryThreadCycleTime(::GetCurrentThread(), &last) && last >= initial_)
            return {last - initial_, 0, 0, true};
#endif
        return {};
    }

private:
    Counter event_;
    Reader reader_;
    std::uint64_t initial_ = 0;
    bool active_ = false;
#if defined(LAT_PLATFORM_LINUX)
    int fd_ = -1;
#endif
};
}  // namespace lat
