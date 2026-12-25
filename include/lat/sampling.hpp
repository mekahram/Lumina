#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace lat {
// Compile the callback without function instrumentation, including in Mode B.
/// Bounded stack samples for a single non-reentrant producer. Stop it before draining.
template <std::size_t Capacity, std::size_t Depth = 1> class SampleBuffer {
    static_assert(Capacity && Depth, "Sample buffer dimensions must be positive");
    struct Sample {
        std::uintptr_t frames[Depth];
        std::size_t size;
        int cpu;
    };
    Sample samples_[Capacity]{};
    std::size_t used_ = 0, lost_ = 0, truncated_ = 0;

public:
    bool record_pc(std::uintptr_t pc, int cpu = -1) noexcept { return record(&pc, 1, cpu); }
    bool record(const std::uintptr_t* root_to_leaf, std::size_t n, int cpu = -1) noexcept {
        if (!root_to_leaf || !n || used_ == Capacity) {
            ++lost_;
            return false;
        }
        auto& sample = samples_[used_++];
        if (n > Depth) {
            root_to_leaf += n - Depth;
            ++truncated_;
            n = Depth;
        }
        sample.cpu = cpu;
        sample.size = n;
        for (std::size_t j = 0; j < n; ++j)
            sample.frames[j] = root_to_leaf[j];
        return true;
    }
    std::size_t size() const noexcept { return used_; }
    std::size_t dropped() const noexcept { return lost_; }
    std::size_t truncated() const noexcept { return truncated_; }
    void reset() noexcept { used_ = lost_ = truncated_ = 0; }
    bool save_csv(const char* path) const {
        auto out = std::fopen(path, "w");
        if (!out) return false;
        std::fprintf(out, "CPU,Stack,Count\n");
        for (std::size_t i = 0; i < used_; ++i) {
            const auto& s = samples_[i];
            std::fprintf(out, "%d,", s.cpu);
            for (std::size_t j = 0; j < s.size; ++j)
                std::fprintf(out, "%s0x%llx", j ? ";" : "",
                             static_cast<unsigned long long>(s.frames[j]));
            std::fprintf(out, ",1\n");
        }
        bool ok = !std::ferror(out);
        return std::fclose(out) == 0 && ok;
    }
};
}  // namespace lat
