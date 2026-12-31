// Optional bounded recorder. Link lat::trace for manual scopes or use Mode B.
#pragma once
#include "error.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <memory>

namespace lat {

/// Capacity limits for a bounded session. memory_limit counts recorder arrays in bytes.
struct Config {
    std::size_t max_threads = 8;
    std::size_t max_functions = 128;  // per thread, including budget variants
    std::size_t max_stack_depth = 64;
    std::size_t events_per_thread = 8192;
    std::size_t memory_limit = 16 * 1024 * 1024;
    std::size_t label_bytes = 0;         // One shared pool per recorder, including NUL terminators.
    std::size_t max_counter_scopes = 8;  // Distinct timed counter series per thread.
};

struct StorageEstimate {
    std::size_t per_thread_bytes = 0;
    std::size_t total_bytes = 0;  // Zero for invalid capacities or arithmetic overflow.
    ErrorCode error = ErrorCode::Success;
    [[nodiscard]] bool fits() const noexcept { return error == ErrorCode::Success; }
};

/// Calculate recorder array sizes without allocating or changing last_error().
[[nodiscard]] StorageEstimate estimate_storage(Config config = {}) noexcept;

namespace recording {
struct Recorder;
struct Lane;
}  // namespace recording

/// A handle belongs to one initialized recorder and survives capture resets.
class Label {
    friend struct recording::Recorder;
    std::uint64_t owner_ = 0;
    std::size_t offset_ = 0;
    Label(std::uint64_t owner, std::size_t offset) : owner_(owner), offset_(offset) {}

public:
    Label() = default;
    explicit operator bool() const noexcept { return owner_ != 0; }
};

// Control operations run on one coordinator. Initialize, start, reset and save
// require quiescent workers. Prepare each worker before real-time processing.
/// Allocate bounded recording buffers. Inspect last_error() on failure.
bool initialize(Config config = {});
/// Copy a nonempty C string while stopped. Repeated names share one entry.
[[nodiscard]] Label register_label(const char* name) noexcept;
/// Register the caller and copy a UTF-8 prefix of at most 63 bytes.
bool set_thread_name(const char* name) noexcept;

namespace profiler {
/// Begin a fresh capture on the coordinator. Workers must be quiescent.
bool start();
/// Pause recording and invalidate open spans.
void pause() noexcept;
/// Resume a paused session in a new epoch.
void resume() noexcept;
/// Clear samples with workers quiescent and preserve the current recording state.
void reset();
/// End this capture. Join workers before exporting it.
void stop() noexcept;
bool running() noexcept;
/// Export a paused or stopped capture to JSON or LAT1.
bool save(const std::string& path);
std::size_t storage_bytes() noexcept;

namespace detail {
enum class Kind : unsigned char {
    scope,
    function,
    period,
    allocation,
    release,
    lock,
    sample,
    counter,
    counter_scope
};
struct Token {
    std::uint64_t epoch;
    std::size_t depth;
    const void* frame;
    std::uint64_t sequence;
};
std::uint64_t capture_epoch() noexcept;
Token enter(const char* name, std::uint64_t budget_ns, Kind kind, const void* fn = nullptr,
            std::uint64_t outer_start = 0) noexcept;
void leave(Token token, std::uint64_t value = 0) noexcept;
void point(const char* name, Kind kind, std::uint64_t value, std::uint64_t budget_ns = 0) noexcept;

// Close a span on every exit without requiring exception support.
struct MetricSpan {
    Token token;
    std::uint64_t value = 0;
    MetricSpan(const char* name, Kind kind) noexcept;
    ~MetricSpan();
    MetricSpan(const MetricSpan&) = delete;
    MetricSpan& operator=(const MetricSpan&) = delete;
};

// Mode B supplies its own symbol resolver. Only the export path invokes it.
using Resolver = std::string (*)(void*);
bool hook(void* fn, bool entering, Resolver resolver, std::uintptr_t mark = 0,
          std::uint64_t outer_start = 0) noexcept;
bool managed() noexcept;
}  // namespace detail

/// Record a bounded span with a borrowed name. Keep the name alive until export.
class Scope {
    detail::Token token_;

public:
    explicit Scope(const char* name, std::chrono::nanoseconds budget = {}) noexcept;
    explicit Scope(Label label, std::chrono::nanoseconds budget = {}) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
}  // namespace profiler

/// Independent manual trace. One coordinator controls the session. Keep it
/// alive until all scopes have closed and all workers have joined. Automatic
/// instrumentation and LAT_SCOPE still target the default profiler.
class Session {
    friend class CounterScope;
    std::unique_ptr<recording::Recorder> recorder_;

public:
    class Scope {
        friend class Session;
        recording::Recorder* recorder_;
        recording::Lane* lane_ = nullptr;
        profiler::detail::Token token_{};
        Scope(recording::Recorder* r, const char* name, std::chrono::nanoseconds budget) noexcept;

    public:
        ~Scope();
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };

    /// Allocate bounded storage. Check valid() and last_error() before use.
    explicit Session(Config config = {});
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    [[nodiscard]] bool valid() const noexcept { return bool(recorder_); }
    std::size_t storage_bytes() const noexcept;
    [[nodiscard]] Label register_label(const char* name) noexcept;
    bool set_thread_name(const char* name) noexcept;
    bool start();
    bool running() const noexcept;
    void pause() noexcept;
    void resume() noexcept;
    void stop() noexcept;
    void reset();
    bool save(const std::string& path) const;

    /// Borrow an immutable name through export. Close on the calling thread.
    [[nodiscard]] Scope scope(const char* name, std::chrono::nanoseconds budget = {}) & noexcept;
    [[nodiscard]] Scope scope(Label label, std::chrono::nanoseconds budget = {}) & noexcept;
};
}  // namespace lat

#define LAT_TRACE_JOIN_IMPL(a, b) a##b
#define LAT_TRACE_JOIN(a, b) LAT_TRACE_JOIN_IMPL(a, b)
#if defined(LAT_DISABLE)
#define LAT_TRACE_SCOPE(name) ((void)0)
#define LAT_SCOPE_BUDGET(name, budget) ((void)0)
#else
#define LAT_TRACE_SCOPE(name) ::lat::profiler::Scope LAT_TRACE_JOIN(lat_trace_, __LINE__)(name)
#define LAT_SCOPE_BUDGET(name, budget)                                                             \
    ::lat::profiler::Scope LAT_TRACE_JOIN(lat_trace_, __LINE__)(name, budget)
#endif
