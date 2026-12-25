#pragma once
#include "trace.hpp"
#include <memory>
#include <mutex>

namespace lat {
/// Align an object to a cache line to isolate adjacent writes.
template <class T, std::size_t Line = 64> struct alignas(Line) CachePadded {
    T value;
};

template <std::size_t Line = 64> bool shares_cache_line(const void* a, const void* b) noexcept {
    static_assert(Line > 0, "Invalid cache line size");
    return reinterpret_cast<std::uintptr_t>(a) / Line == reinterpret_cast<std::uintptr_t>(b) / Line;
}

/// Record interval jitter against a target period. Use one monitor per loop.
class PeriodicMonitor {
    const char* name_;
    std::uint64_t period_, previous_ = 0;
    std::uint64_t session_ = 0;

public:
    PeriodicMonitor(const char* name, std::chrono::nanoseconds period) noexcept
        : name_(name), period_(period.count() > 0 ? period.count() : 0) {}
    void reset() noexcept { session_ = 0; }
    void tick_at(std::uint64_t timestamp_ns) noexcept {
        const auto current = profiler::detail::capture_epoch();
        if (current && current == session_ && timestamp_ns >= previous_ && period_)
            profiler::detail::point(name_, profiler::detail::Kind::period, timestamp_ns - previous_,
                                    period_);
        previous_ = timestamp_ns;
        session_ = current;
    }
    void tick() noexcept {
        using namespace std::chrono;
        tick_at(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
    }
};

/// Track requested bytes on allocation and release, including container rebinds.
template <class T> struct TrackedAllocator {
    using value_type = T;
    const char* name;
    explicit TrackedAllocator(const char* label = "heap") noexcept : name(label) {}
    template <class U>
    TrackedAllocator(const TrackedAllocator<U>& other) noexcept : name(other.name) {}
    T* allocate(std::size_t n) {
        using namespace profiler::detail;
        MetricSpan span(name, Kind::allocation);
        auto p = std::allocator<T>{}.allocate(n);
        span.value = n * sizeof(T);
        return p;
    }
    void deallocate(T* p, std::size_t n) noexcept {
        profiler::detail::MetricSpan span(name, profiler::detail::Kind::release);
        span.value = n * sizeof(T);
        std::allocator<T>{}.deallocate(p, n);
    }
    template <class U> bool operator==(const TrackedAllocator<U>& rhs) const noexcept {
        return name == rhs.name;
    }
    template <class U> bool operator!=(const TrackedAllocator<U>& rhs) const noexcept {
        return !(*this == rhs);
    }
};

/// Measure acquisition time and count failed initial try_lock attempts.
class ProfiledMutex {
    std::mutex mutex_;
    const char* name_;

public:
    explicit ProfiledMutex(const char* name) noexcept : name_(name) {}
    void lock() {
        using namespace profiler::detail;
        MetricSpan span(name_, Kind::lock);
        if (!mutex_.try_lock()) {
            span.value = 1;
            mutex_.lock();
        }
    }
    bool try_lock() {
        using namespace profiler::detail;
        auto token = enter(name_, 0, Kind::lock);
        const bool acquired = mutex_.try_lock();
        leave(token, !acquired);
        return acquired;
    }
    void unlock() { mutex_.unlock(); }
};
}  // namespace lat
