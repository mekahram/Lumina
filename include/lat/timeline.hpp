#pragma once

#include "export.hpp"
#include "timepoint.hpp"
#include <cstring>
#include <optional>

namespace lat {

// One recorder per worker. The first complete row defines the names and order.
// Names are borrowed. Use stable, immutable strings through save() or reset().
/// Store complete ordered iterations for offline correlation of any two marks.
template <std::size_t Points, std::size_t Capacity> class Timeline {
    static_assert(Points >= 2 && Capacity > 0, "A timeline needs at least two points and one row");
    std::array<const char*, Points> names_{};
    std::array<std::array<TimePoint, Points>, Capacity> rows_{};
    std::size_t size_ = 0, position_ = 0, dropped_ = 0;
    bool active_ = false;

    bool reject() noexcept {
        active_ = false;
        ++dropped_;
        return false;
    }

public:
    std::size_t size() const noexcept { return size_; }
    std::size_t dropped() const noexcept { return dropped_; }
    void reset() noexcept {
        size_ = position_ = dropped_ = 0;
        active_ = false;
    }

    bool begin_iteration() noexcept {
        if (active_) reject();  // An unfinished row never becomes visible.
        if (size_ == Capacity) return reject();
        active_ = true;
        position_ = 0;
        return true;
    }

    bool mark(const char* name, TimePoint at = now()) noexcept {
        if (!active_) return false;
        if (!name || !*name || position_ == Points) return reject();
        auto& row = rows_[size_];
        if (position_ && at.ticks() < row[position_ - 1].ticks()) return reject();
        if (size_ == 0) {
            for (std::size_t i = 0; i < position_; ++i)
                if (std::strcmp(names_[i], name) == 0) return reject();
            names_[position_] = name;
        } else if (names_[position_] != name && std::strcmp(names_[position_], name) != 0) {
            return reject();
        }
        row[position_++] = at;
        return true;
    }

    bool end_iteration() noexcept {
        if (!active_) return false;
        if (position_ != Points) return reject();
        ++size_;
        active_ = false;
        return true;
    }

    std::optional<TimePoint> point(std::size_t row, std::size_t column) const noexcept {
        if (row >= size_ || column >= Points) return std::nullopt;
        return rows_[row][column];
    }

    Duration duration(std::size_t row, std::size_t from, std::size_t to) const noexcept {
        if (row >= size_ || from >= to || to >= Points) return {};
        return rows_[row][to] - rows_[row][from];
    }

    bool save(const std::string& path, const TickConverter& conv = time_converter()) const {
        if (!size_ || active_ || !conv.ticks_per_ns()) return false;
        std::ofstream out(path);
        if (!out) return false;
        out.imbue(std::locale::classic());
        out << "{\"mode\":\"timeline\",\"version\":1,\"clock\":\""
            << detail::json_escape(Clock::name) << "\",\"ticks_per_ns\":" << std::setprecision(17)
            << conv.ticks_per_ns() << ",\"dropped\":" << dropped_ << ",\"names\":[";
        for (std::size_t j = 0; j < Points; ++j)
            out << (j ? ",\"" : "\"") << detail::json_escape(names_[j]) << '"';
        out << "],\"ticks\":[\n";
        // Decimal strings preserve all 64 bits across JSON.parse in the browser.
        for (std::size_t i = 0; i < size_; ++i) {
            out << (i ? ",\n[" : "[");
            for (std::size_t j = 0; j < Points; ++j)
                out << (j ? ",\"" : "\"") << rows_[i][j].ticks() << '"';
            out << ']';
        }
        out << "\n]}\n";
        out.close();
        return !out.fail();
    }
};

}  // namespace lat
