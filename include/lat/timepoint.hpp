#pragma once

#include "clock.hpp"
#include <array>
#include <cstddef>
#include <cstdio>

namespace lat {

// Warm this up before a timing loop if it will convert durations in the loop.
inline const TickConverter& time_converter() {
    static const TickConverter converter = calibrate();
    return converter;
}

/// A tick interval with a distinct invalid state for reversed timestamps.
class Duration {
    ticks_t ticks_ = 0;
    bool valid_ = false;

public:
    constexpr Duration() noexcept = default;
    explicit constexpr Duration(ticks_t ticks) noexcept : ticks_(ticks), valid_(true) {}
    constexpr bool valid() const noexcept { return valid_; }
    constexpr ticks_t ticks() const noexcept { return ticks_; }
    double ns(const TickConverter& conv = time_converter()) const noexcept {
        return conv.to_ns(ticks_);
    }
    double us(const TickConverter& conv = time_converter()) const noexcept {
        return ns(conv) / 1e3;
    }
    double ms(const TickConverter& conv = time_converter()) const noexcept {
        return ns(conv) / 1e6;
    }
};

/// Timestamp in the current clock domain. Subtract points before converting units.
class TimePoint {
    ticks_t ticks_ = 0;

public:
    constexpr TimePoint() noexcept = default;
    explicit constexpr TimePoint(ticks_t ticks) noexcept : ticks_(ticks) {}
    constexpr ticks_t ticks() const noexcept { return ticks_; }
    friend constexpr Duration operator-(TimePoint end, TimePoint start) noexcept {
        return end.ticks_ >= start.ticks_ ? Duration(end.ticks_ - start.ticks_) : Duration{};
    }
};

// A point can end one interval and start the next. Use the two-sided fence.
inline TimePoint now() noexcept {
    return TimePoint(Clock::start());
}

/// Record ordered marks. Borrowed names must outlive the marks.
template <std::size_t N> class Checkpoints {
    struct Mark {
        const char* name;
        TimePoint at;
    };
    std::array<Mark, N> marks_{};
    std::size_t size_ = 0;

public:
    bool mark(const char* name, TimePoint at = now()) noexcept {
        if (!name || size_ == N || (size_ && at.ticks() < marks_[size_ - 1].at.ticks()))
            return false;
        marks_[size_++] = {name, at};
        return true;
    }
    std::size_t size() const noexcept { return size_; }
    void reset() noexcept { size_ = 0; }
    Duration previous(std::size_t i) const noexcept {
        if (i >= size_) return {};
        return marks_[i].at - marks_[i ? i - 1 : 0].at;
    }
    Duration total(std::size_t i) const noexcept {
        if (i >= size_) return {};
        return marks_[i].at - marks_[0].at;
    }
    void report(std::FILE* out = stdout, const TickConverter& conv = time_converter()) const {
        std::fprintf(out, "%-26s %16s %16s\n", "Checkpoint", "Previous (ns)", "Total (ns)");
        for (std::size_t i = 0; i < size_; ++i) {
            std::fprintf(out, "%-26s %16.2f %16.2f\n", marks_[i].name, previous(i).ns(conv),
                         total(i).ns(conv));
        }
    }
};

}  // namespace lat
