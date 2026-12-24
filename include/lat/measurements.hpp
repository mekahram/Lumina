#pragma once

#include "timepoint.hpp"
#include "export.hpp"
#include "report.hpp"
#include <initializer_list>
#include <utility>

namespace lat {

class Measurements;
inline bool save_measurements(const std::string& path,
                              std::initializer_list<const Measurements*> series,
                              const TickConverter& conv = time_converter());

// The histogram covers every accepted measurement. Optional history retains
// the first N samples in order, with storage allocated before recording starts.
class Measurements {
    std::string name_;
    Histogram<> hist_;
    std::vector<ticks_t> history_;

public:
    explicit Measurements(std::string name, std::size_t history_capacity = 0)
        : name_(std::move(name)), history_(history_capacity) {}

    bool record(Duration d) noexcept {
        if (!d.valid()) return false;
        if (hist_.count() < history_.size()) history_[hist_.count()] = d.ticks();
        hist_.record(d.ticks());
        return true;
    }
    bool record(TimePoint start, TimePoint end) noexcept { return record(end - start); }
    void reset() noexcept { hist_.reset(); }
    std::uint64_t count() const noexcept { return hist_.count(); }
    std::size_t retained() const noexcept {
        return count() < history_.size() ? static_cast<std::size_t>(count()) : history_.size();
    }
    Duration sample(std::size_t i) const noexcept {
        return i < retained() ? Duration(history_[i]) : Duration{};
    }
    const Histogram<>& histogram() const noexcept { return hist_; }
    Summary summary(const TickConverter& conv = time_converter()) const {
        return summarize(hist_, conv);
    }
    void report(std::FILE* out = stdout, const TickConverter& conv = time_converter()) const {
        lat::report(name_.c_str(), hist_, conv, out);
    }
    bool save(const std::string& path, const TickConverter& conv = time_converter()) const {
        return save_measurements(path, {this}, conv);
    }

    friend bool save_measurements(const std::string&, std::initializer_list<const Measurements*>,
                                  const TickConverter&);
};

inline bool save_measurements(const std::string& path,
                              std::initializer_list<const Measurements*> series,
                              const TickConverter& conv) {
    if (!series.size() || !conv.ticks_per_ns()) return false;
    std::vector<ProfileEntry> entries;
    entries.reserve(series.size());
    for (const auto* s : series) {
        if (!s) return false;
        entries.push_back({s->name_,
                           std::make_unique<Histogram<>>(s->hist_),
                           {s->history_.begin(), s->history_.begin() + s->retained()}});
    }
    return write_profile(entries, conv, 0, {"measurements", Clock::name, conv.ghz(), 0}, path);
}

class Stopwatch {
    Measurements laps_;
    TimePoint start_, last_;
    Duration stopped_;
    bool running_ = false;

public:
    explicit Stopwatch(std::string name = "Lap", std::size_t history_capacity = 0)
        : laps_(std::move(name), history_capacity) {}

    void reset() noexcept {
        laps_.reset();
        stopped_ = {};
        running_ = false;
    }
    void start(TimePoint at) noexcept {
        reset();
        start_ = last_ = at;
        running_ = true;
    }
    void start() noexcept {
        // Clear the histogram before reading the first timestamp.
        reset();
        start_ = last_ = now();
        running_ = true;
    }
    bool running() const noexcept { return running_; }
    Duration lap(TimePoint at = now()) noexcept {
        if (!running_) return {};
        const auto d = at - last_;
        if (laps_.record(d)) last_ = at;
        return d;
    }
    Duration elapsed(TimePoint at = now()) const noexcept {
        if (!running_) return stopped_;
        return at.ticks() < last_.ticks() ? Duration{} : at - start_;
    }
    // Only explicit lap() calls contribute samples.
    Duration stop(TimePoint at = now()) noexcept {
        const auto d = elapsed(at);
        if (d.valid()) {
            stopped_ = d;
            running_ = false;
        }
        return d;
    }
    const Measurements& laps() const noexcept { return laps_; }
    void report(std::FILE* out = stdout, const TickConverter& conv = time_converter()) const {
        laps_.report(out, conv);
    }
    bool save(const std::string& path, const TickConverter& conv = time_converter()) const {
        return laps_.save(path, conv);
    }
};

}  // namespace lat
