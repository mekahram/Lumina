// Manual scopes resolve each static label once. Each worker records into a private
// histogram allocated on first use. Warm up before collecting latency samples.
#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "clock.hpp"
#include "cpu.hpp"
#include "trace.hpp"
#include "storage.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "profile_report.hpp"
#include "export.hpp"

#if defined(_MSC_VER) && !defined(__clang__)
#define LAT_NOINLINE __declspec(noinline)
#else
#define LAT_NOINLINE __attribute__((noinline))
#endif

namespace lat {
namespace detail {

constexpr int kMaxSlots = 256;

struct ScopeThreadData {
    std::array<std::unique_ptr<Histogram<>>, kMaxSlots> hist;
};

class ScopeRegistry {
public:
    static ScopeRegistry& get() {
        // Remain available through TLS teardown and static destruction.
        static ScopeRegistry* r = new ScopeRegistry;
        return *r;
    }

    // Equal labels share a slot across call sites.
    int slot_for(const char* name) {
        std::lock_guard<std::mutex> lk(mu_);
        for (std::size_t i = 0; i < names_.size(); ++i)
            if (names_[i] == name) return static_cast<int>(i);
        if (names_.size() >= static_cast<std::size_t>(kMaxSlots)) {
            std::fprintf(stderr, "lat: slot limiti (%d) doldu, '%s' olculmeyecek\n", kMaxSlots,
                         name);
            return -1;
        }
        names_.emplace_back(name);
        return static_cast<int>(names_.size() - 1);
    }

    void register_thread(ScopeThreadData* thread) {
        std::lock_guard<std::mutex> lk(mu_);
        threads_.push_back(thread);
    }

    void retire(ScopeThreadData* thread) {
        std::lock_guard<std::mutex> lk(mu_);
        for (std::size_t i = 0; i < names_.size(); ++i) {
            auto& source = thread->hist[i];
            if (!source) continue;
            auto& target = retired_.hist[i];
            if (target)
                target->merge(*source);
            else
                target = std::move(source);
        }
        threads_.erase(std::find(threads_.begin(), threads_.end(), thread));
    }

    StorageStats storage() {
        std::lock_guard<std::mutex> lk(mu_);
        StorageStats stats{threads_.size(), threads_.size() + 1};
        auto count = [&](const ScopeThreadData& data) {
            stats.storage_bytes += sizeof(data);
            for (const auto& h : data.hist)
                if (h) stats.storage_bytes += sizeof(*h);
        };
        count(retired_);
        for (auto* t : threads_)
            count(*t);
        return stats;
    }

    std::vector<ProfileEntry> collect() {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<ProfileEntry> out;
        for (std::size_t s = 0; s < names_.size(); ++s) {
            auto merged = std::make_unique<Histogram<>>();
            if (retired_.hist[s]) merged->merge(*retired_.hist[s]);
            for (auto& t : threads_)
                if (t->hist[s]) merged->merge(*t->hist[s]);
            if (merged->count()) out.push_back({names_[s], std::move(merged)});
        }
        return out;
    }

    void reset() {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& h : retired_.hist)
            h.reset();
        for (auto& t : threads_)
            for (auto& h : t->hist)
                if (h) h->reset();
    }

private:
    std::mutex mu_;
    std::vector<std::string> names_;
    std::vector<ScopeThreadData*> threads_;
    ScopeThreadData retired_;
};

// Hooks from late static destructors must not access destroyed TLS.
inline thread_local bool scope_retired = false;

struct ScopeWorker {
    std::unique_ptr<ScopeThreadData> data = std::make_unique<ScopeThreadData>();
    ScopeWorker() { ScopeRegistry::get().register_thread(data.get()); }
    ~ScopeWorker() {
        scope_retired = true;
        ScopeRegistry::get().retire(data.get());
    }
};

inline void record_scope(int slot, ticks_t ticks) {
    if (scope_retired || static_cast<unsigned>(slot) >= kMaxSlots) return;
    thread_local ScopeWorker worker;
    auto& h = worker.data->hist[static_cast<std::size_t>(slot)];
    if (!h) h = std::make_unique<Histogram<>>();
    h->record(ticks);
}

struct ScopeTiming {
    TickConverter conv;
    Overhead ov;
};

// Use the same calibration for console reports and saved profiles.
inline const ScopeTiming& scope_timing() {
    static const ScopeTiming t{calibrate(), measure_overhead()};
    return t;
}

}  // namespace detail

/// Query classic manual scope storage while workers are quiescent.
[[nodiscard]] inline StorageStats profile_storage() {
    return detail::ScopeRegistry::get().storage();
}

/// Record one manual scope on destruction. Use LAT_SCOPE to allocate the slot.
class ScopeTimer {
public:
    explicit ScopeTimer(int slot) noexcept : slot_(slot) {
        prepare_measurement_thread();
        t0_ = Clock::start();
    }
    ~ScopeTimer() {
        const ticks_t t1 = Clock::stop();
        detail::record_scope(slot_, t1 >= t0_ ? t1 - t0_ : 0);
    }
    ScopeTimer(const ScopeTimer&) = delete;
    ScopeTimer& operator=(const ScopeTimer&) = delete;

private:
    int slot_;
    ticks_t t0_;
};

/// Merge manual scopes after joining workers. LAT_OUTPUT enables file export.
inline void profile_report(const TickConverter& conv, const Overhead& ov, std::FILE* out = stdout) {
    auto entries = detail::ScopeRegistry::get().collect();
    std::fprintf(out, "\n== lat profil (LAT_SCOPE) | saat: %s, %.3f GHz ==\n", Clock::name,
                 conv.ghz());
    print_profile(entries, conv, ov.min, out);
    write_profile_from_env(entries, conv, ov.min,
                           ProfileMeta{"scope", Clock::name, conv.ghz(), conv.to_ns(ov.min)});
}

inline void profile_report(std::FILE* out = stdout) {
    const auto& t = detail::scope_timing();
    profile_report(t.conv, t.ov, out);
}

/// Save all manual scopes after joining workers, without printing a table.
inline bool profile_save(const std::string& path, const TickConverter& conv, const Overhead& ov) {
    auto entries = detail::ScopeRegistry::get().collect();
    return write_profile(entries, conv, ov.min,
                         ProfileMeta{"scope", Clock::name, conv.ghz(), conv.to_ns(ov.min)}, path);
}

inline bool profile_save(const std::string& path) {
    const auto& t = detail::scope_timing();
    return profile_save(path, t.conv, t.ov);
}

/// Clear warmup samples while all workers are quiescent.
inline void profile_reset() {
    detail::ScopeRegistry::get().reset();
}

}  // namespace lat

#define LAT_CONCAT_(a, b) a##b
#define LAT_CONCAT(a, b) LAT_CONCAT_(a, b)

#if defined(LAT_DISABLE)
#define LAT_SCOPE(name) ((void)0)
#define LAT_FUNCTION() ((void)0)
#elif defined(LAT_TRACE_SCOPES)
#define LAT_SCOPE(name) LAT_TRACE_SCOPE(name)
#define LAT_FUNCTION() LAT_TRACE_SCOPE(__func__)
#else
// The static slot caches the first label at each call site. Use a literal.
#define LAT_SCOPE(name)                                                                            \
    static const int LAT_CONCAT(lat_slot_, __LINE__) =                                             \
        ::lat::detail::ScopeRegistry::get().slot_for(name);                                        \
    ::lat::ScopeTimer LAT_CONCAT(lat_timer_, __LINE__)(LAT_CONCAT(lat_slot_, __LINE__))
#define LAT_FUNCTION() LAT_SCOPE(__func__)
#endif
