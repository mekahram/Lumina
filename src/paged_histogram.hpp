// Classic Mode B only. Keep the public histogram's exact bin layout, but allocate
// counters one octave at a time. Bounded trace recording never uses this type.
#pragma once
#include <lat/histogram.hpp>
#include <memory>

namespace lat::detail {
class PagedHistogram {
    using Dense = Histogram<>;
    using Page = std::array<std::uint64_t, Dense::kSubCount>;
    std::array<std::unique_ptr<Page>, Dense::kBucketCount / Dense::kSubCount> pages_{};
    std::uint64_t count_ = 0, sum_ = 0, min_ = UINT64_MAX, max_ = 0;

public:
    void record(std::uint64_t value) {
        const auto index = Dense::index_of(value);
        auto& page = pages_[index / Dense::kSubCount];
        if (!page) page = std::make_unique<Page>();
        ++(*page)[index % Dense::kSubCount];
        ++count_;
        sum_ += value;
        if (value < min_) min_ = value;
        if (value > max_) max_ = value;
    }

    std::size_t page_bytes() const noexcept {
        std::size_t bytes = 0;
        for (const auto& page : pages_)
            if (page) bytes += sizeof(Page);
        return bytes;
    }

    // Never reconstruct totals or extrema from bucket endpoints.
    void merge_into(Dense& out) const noexcept {
        for (std::size_t i = 0; i < pages_.size(); ++i) {
            if (!pages_[i]) continue;
            for (std::size_t j = 0; j < Dense::kSubCount; ++j)
                out.counts_[i * Dense::kSubCount + j] += (*pages_[i])[j];
        }
        out.count_ += count_;
        out.sum_ += sum_;
        if (min_ < out.min_) out.min_ = min_;
        if (max_ > out.max_) out.max_ = max_;
    }
};
}  // namespace lat::detail
