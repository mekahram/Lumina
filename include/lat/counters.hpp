// Thread-local counter windows. Start and stop from the same thread.
#pragma once
#include "detail/platform.hpp"
#include "cpu.hpp"
#include "trace.hpp"
#include <cstdint>
#include <array>
#include <initializer_list>
#include <optional>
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
    void record(const char* name) const noexcept;
};

#if defined(LAT_PLATFORM_LINUX)
namespace detail {
inline int open_counter(Counter event, int leader) noexcept {
    perf_event_attr attr{};
    attr.size = sizeof(attr);
    attr.type = PERF_TYPE_HARDWARE;
    attr.disabled = attr.exclude_kernel = attr.exclude_hv = 1;
    attr.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
    switch (event) {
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
    default:
        return -1;
    }
    return static_cast<int>(
        ::syscall(SYS_perf_event_open, &attr, 0, -1, leader, PERF_FLAG_FD_CLOEXEC));
}

inline CounterValue read_counter(int fd) noexcept {
    std::uint64_t data[3]{};
    if (::read(fd, data, sizeof(data)) != static_cast<ssize_t>(sizeof(data)) || !data[2] ||
        data[2] > data[1])
        return {};
    return {data[0], data[1], data[2], true};
}
}  // namespace detail
#endif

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
        fd_ = detail::open_counter(event_, -1);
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
        CounterValue result;
        if (::ioctl(fd_, PERF_EVENT_IOC_DISABLE, 0) == 0) result = detail::read_counter(fd_);
        ::close(fd_);
        return result;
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

namespace detail {
// A perf group counts on the same hardware scheduling intervals. Custom
// readers sample extended monotonic values at the two scope boundaries.
class CounterGroup {
    std::array<std::optional<HardwareCounter>, 4> portable_;
#if defined(LAT_PLATFORM_LINUX) && !defined(LAT_REALTIME_SAFE)
    std::array<int, 4> fds_{{-1, -1, -1, -1}};
    int leader_ = -1;
    bool enabled_ = false;
#endif

public:
    std::array<bool, 4> requested{};
    std::array<CounterValue, 4> readings{};

    void start(std::initializer_list<Counter> events, HardwareCounter::Reader reader) noexcept {
        for (const auto event : events) {
            const auto i = static_cast<unsigned>(event);
            if (i >= requested.size() || requested[i]) continue;
            requested[i] = true;
#if defined(LAT_PLATFORM_LINUX) && !defined(LAT_REALTIME_SAFE)
            if (!reader) {
                fds_[i] = open_counter(event, leader_);
                if (leader_ < 0) leader_ = fds_[i];
                continue;
            }
#elif defined(LAT_REALTIME_SAFE)
            if (!reader) continue;
#endif
            portable_[i].emplace(event, reader).start();
        }
#if defined(LAT_PLATFORM_LINUX) && !defined(LAT_REALTIME_SAFE)
        if (leader_ >= 0)
            enabled_ = ::ioctl(leader_, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP) == 0;
#endif
    }

    void stop() noexcept {
#if defined(LAT_PLATFORM_LINUX) && !defined(LAT_REALTIME_SAFE)
        if (leader_ >= 0) {
            if (enabled_ && ::ioctl(leader_, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP) == 0) {
                for (unsigned i = 0; i < fds_.size(); ++i)
                    if (fds_[i] >= 0) readings[i] = read_counter(fds_[i]);
            }
            for (auto& fd : fds_) {
                if (fd >= 0) ::close(fd);
                fd = -1;
            }
            leader_ = -1;
        }
#endif
        for (unsigned i = 0; i < portable_.size(); ++i)
            if (portable_[i]) readings[i] = portable_[i]->stop();
    }
};
}  // namespace detail

/// Timed scope with optional raw hardware counts. Close on the creating
/// thread and keep the borrowed name alive through export.
class CounterScope {
    recording::Recorder* recorder_;
    recording::Lane* lane_ = nullptr;
    profiler::detail::Token token_{};
    detail::CounterGroup group_;

    void begin(const char* name, std::initializer_list<Counter> events,
               HardwareCounter::Reader reader) noexcept;

public:
    CounterScope(const char* name, std::initializer_list<Counter> events,
                 HardwareCounter::Reader reader = nullptr) noexcept;
    CounterScope(Session& session, const char* name, std::initializer_list<Counter> events,
                 HardwareCounter::Reader reader = nullptr) noexcept;
    ~CounterScope();
    CounterScope(const CounterScope&) = delete;
    CounterScope& operator=(const CounterScope&) = delete;
};
}  // namespace lat
