#include "trace_internal.hpp"
#include <lat/cpu.hpp>
#include <lat/counters.hpp>
#include <algorithm>
#include <lat/overhead.hpp>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>

namespace lat {
namespace {
using namespace recording;
Recorder recorder;
std::uint64_t generation = 0;
#ifdef LAT_REALTIME_SAFE
static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
                  std::atomic<std::size_t>::is_always_lock_free,
              "Bounded recording requires lock-free epoch and registration counters");
#endif
thread_local Lane* local = nullptr;
thread_local std::uint64_t local_generation = 0;
thread_local bool control = false;

struct Control {
    bool previous = control;
    Control() { control = true; }
    ~Control() { control = previous; }
};

Lane* claim(Recorder& r) noexcept {
    const auto i = r.claimed.fetch_add(1, std::memory_order_relaxed);
    if (i >= r.config.max_threads) {
        r.failed_registrations.fetch_add(1, std::memory_order_relaxed);
        r.rejected.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    prepare_measurement_thread();
    return &r.lanes[i];
}

Lane* acquire(bool explicitly_registered) noexcept {
    if (!generation) return nullptr;
    if (local_generation == generation) {
        if (!local) recorder.rejected.fetch_add(1, std::memory_order_relaxed);
        return local;
    }
#ifdef LAT_REALTIME_SAFE
    if (!explicitly_registered) {
        recorder.rejected.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
#else
    (void)explicitly_registered;
#endif
    local_generation = generation;
    local = claim(recorder);
    return local;
}

std::uint32_t find_slot(const Recorder& r, Lane& lane, const char* label, const void* fn, Kind kind,
                        std::uint64_t budget) noexcept {
    // Mix aligned pointers and budget variants. Scale the high word to any
    // configured capacity without dividing on each probe.
    const auto size = static_cast<std::uint32_t>(r.config.max_functions);
    const auto key = reinterpret_cast<std::uintptr_t>(fn ? fn : label);
    const auto hash = (key ^ budget ^ static_cast<unsigned>(kind)) * 0x9E3779B97F4A7C15ULL;
    auto& head = lane.index[((hash >> 32) * size) >> 32].head;
    for (auto link = head; link; link = lane.index[link - 1].next) {
        const auto index = link - 1;
        if (lane.index[index].hash != hash) continue;
        const auto& slot = lane.slots[index];
        if (slot.fn == fn && slot.name == label && slot.kind == kind && slot.budget == budget)
            return index;
    }
    if (lane.functions == size) return size;
    const auto index = static_cast<std::uint32_t>(lane.functions++);
    lane.index[index].next = head;
    lane.index[index].hash = hash;
    head = index + 1;
    auto& slot = lane.slots[index];
    slot.name = label;
    slot.fn = fn;
    slot.kind = kind;
    slot.budget = budget;
    if (kind == Kind::counter_scope) {
        const auto n = lane.counter_series++;
        if (n < r.config.max_counter_scopes) {
            slot.hardware = &lane.summaries[n];
            *slot.hardware = {};
        }
    }
    return index;
}

void clear_capture(Recorder& r) {
    for (std::size_t i = 0; i < r.config.max_threads; ++i) {
        auto& lane = r.lanes[i];
        std::fill_n(lane.index, r.config.max_functions, IndexEntry{});
        for (std::size_t j = 0; j < lane.functions; ++j)
            lane.slots[j] = Slot{};
        lane.epoch = lane.used = lane.depth = lane.functions = 0;
        lane.counter_series = 0;
        lane.event_overflows = lane.function_overflows = 0;
        lane.peak_depth = lane.overflow = lane.migrations = 0;
    }
    r.rejected.store(0);
    r.failed_registrations.store(0);
    r.origin = Clock::start();
}

bool begin_capture(Recorder& r) {
    clear_capture(r);
    r.stopped = false;
    r.resume();
    return detail::result();
}

void reset_capture(Recorder& r) {
    const bool active = r.running();
    r.pause();
    clear_capture(r);
    if (active) r.resume();
}

bool allocate(Recorder& r, Config c) {
    const auto storage = estimate_storage(c);
    if (!storage.fits()) return detail::result(storage.error);
    std::unique_ptr<char[]> labels;
    if (c.label_bytes) {
        labels.reset(new (std::nothrow) char[c.label_bytes]);
        if (!labels) return detail::result(ErrorCode::AllocationFailed);
    }
    std::unique_ptr<Lane[]> lanes(new (std::nothrow) Lane[c.max_threads]{});
    const auto count = c.max_threads * c.max_functions;
    std::unique_ptr<IndexEntry[]> index(new (std::nothrow) IndexEntry[count]{});
    std::unique_ptr<Slot[]> slots(new (std::nothrow) Slot[count]{});
    std::unique_ptr<Event[]> events(new (std::nothrow)
                                        Event[c.max_threads * c.events_per_thread]{});
    std::unique_ptr<Frame[]> frames(new (std::nothrow) Frame[c.max_threads * c.max_stack_depth]{});
    if (!lanes || !index || !slots || !events || !frames)
        return detail::result(ErrorCode::AllocationFailed);
    const auto capacity = std::min(c.max_counter_scopes, c.max_functions);
    std::unique_ptr<CounterSummary[]> summaries;
    if (capacity) {
        summaries.reset(new (std::nothrow) CounterSummary[c.max_threads * capacity]{});
        if (!summaries) return detail::result(ErrorCode::AllocationFailed);
    }
    for (std::size_t i = 0; i < c.max_threads; ++i) {
        if (capacity) lanes[i].summaries = summaries.get() + i * capacity;
        lanes[i].index = index.get() + i * c.max_functions;
        lanes[i].slots = slots.get() + i * c.max_functions;
        lanes[i].events = events.get() + i * c.events_per_thread;
        lanes[i].stack = frames.get() + i * c.max_stack_depth;
    }
    prepare_measurement_thread();
    r.config = c;
    r.bytes = storage.total_bytes;
    // A fresh ID prevents handles from matching a recycled address.
    static std::atomic<std::uint64_t> next_registry{1};
    r.registry = c.label_bytes ? next_registry.fetch_add(1, std::memory_order_relaxed) : 0;
    r.labels = std::move(labels);
    r.label_used = 0;
    r.clock = calibrate();
    r.clock_cost = measure_overhead().min;
    r.lanes = std::move(lanes);
    r.index = std::move(index);
    r.slots = std::move(slots);
    r.summaries = std::move(summaries);
    r.events = std::move(events);
    r.frames = std::move(frames);
    r.claimed.store(0);
    return detail::result();
}

bool name_lane(Lane* lane, const char* name) noexcept {
    if (!lane) return detail::result(ErrorCode::ThreadLimitExceeded);
    // If the first omitted byte is a UTF-8 continuation, omit the whole character.
    std::size_t n = 0;
    while (n < sizeof(lane->name) - 1 && name[n])
        ++n;
    while (n && (static_cast<unsigned char>(name[n]) & 0xc0) == 0x80)
        --n;
    std::memcpy(lane->name, name, n);
    lane->name[n] = 0;
    return detail::result();
}

Token enter_frame(Recorder& r, Lane* lane, std::uint64_t current, ticks_t outer, const char* name,
                  std::uint64_t budget, Kind kind, const void* fn) noexcept {
    if (lane->epoch != current) {
        lane->epoch = current;
        lane->depth = 0;
    }
    const auto depth = static_cast<std::uint32_t>(lane->depth);
    if (lane->depth >= r.config.max_stack_depth) {
        ++lane->overflow;
        // Only compiler hooks need to balance exits without a stored frame.
        if (fn) ++lane->depth;
        return {};
    }
    ++lane->depth;
    lane->peak_depth = std::max(lane->peak_depth, lane->depth);
    auto& f = lane->stack[depth];
    ++f.sequence;
    auto slot = find_slot(r, *lane, name, fn, kind, budget);
    f.timing = {outer};
    f.fn = fn;
    f.output = nullptr;
    // A missing slot loses the aggregate too. Count only one cause per attempt.
    if (slot >= r.config.max_functions) {
        ++lane->function_overflows;
    } else if (lane->used >= r.config.events_per_thread) {
        ++lane->event_overflows;
    } else {
        f.output = &lane->events[lane->used++];
        f.output->end = 0;
        f.output->depth = depth;
    }
    const auto cpu = current_cpu();
    f.event = {Clock::start(), 0, 0, 0, slot, depth, cpu, -1};
    return {current, depth, &f, f.sequence};
}

Slot* leave_frame(Recorder& r, Lane* lane, const Token& token, std::uint64_t value) noexcept {
    if (!token.epoch || token.epoch != r.epoch.load(std::memory_order_acquire)) return nullptr;
    if (!lane || lane->epoch != token.epoch || lane->depth <= token.depth) return nullptr;
    if (token.depth >= r.config.max_stack_depth) return nullptr;
    auto& frame = lane->stack[token.depth];
    // A skipped scope can outlive its slot. Check ownership before popping anything.
    if (token.frame != &frame || token.sequence != frame.sequence) return nullptr;
    // A manual RAII span can also close across missing compiler exits.
    // Skipped events retain end == 0 and are reported as incomplete.
    lane->depth = token.depth;
    auto& event = frame.event;
    using lat::detail::NestedTiming;
#if defined(LAT_CLOCK_X86) && defined(LAT_PLATFORM_LINUX)
    // RDTSCP already returns the exit CPU alongside the timestamp.
    unsigned aux;
    event.end = Clock::stop(aux);
    event.end_cpu = static_cast<int>(aux & 0xFFF);
#else
    event.end = Clock::stop();
    event.end_cpu = current_cpu();
#endif
    const auto raw = NestedTiming::difference(event.end, event.start);
    auto sample = frame.timing.finish(raw, r.clock_cost);
    if (event.slot < r.config.max_functions) {
        event.value = value;
        auto& slot = lane->slots[event.slot];
        const bool point_metric = slot.kind == Kind::period || slot.kind == Kind::counter;
        if (point_metric) sample.corrected = sample.self = 0;
        event.corrected = sample.corrected;
        if (event.cpu != event.end_cpu) ++lane->migrations;
        event.raw_self = sample.raw_self;
        event.self = sample.self;
        if (!point_metric) {
            slot.timing.children += frame.timing.children;
            slot.timing.descendants += frame.timing.descendants;
        }
        if (frame.output)
            *frame.output = event;
        else
            slot.account(event, r.clock);
    }
    if (token.depth) {
        auto& parent = lane->stack[token.depth - 1].timing;
        const auto outer = NestedTiming::difference(Clock::stop(), frame.timing.outer_start);
        parent.add_child(sample, outer, frame.timing.descendants);
    }
    return event.slot < r.config.max_functions ? &lane->slots[event.slot] : nullptr;
}
}  // namespace

StorageEstimate estimate_storage(Config c) noexcept {
    if (!c.max_threads || !c.max_functions || !c.max_stack_depth || !c.events_per_thread ||
        c.max_threads > UINT32_MAX || c.max_functions > UINT32_MAX ||
        c.max_stack_depth > UINT32_MAX)
        return {0, 0, ErrorCode::InvalidConfig};
    std::size_t per_thread = sizeof(Lane);
    const auto add = [&](std::size_t count, std::size_t bytes) {
        if (count > (SIZE_MAX - per_thread) / bytes) return false;
        per_thread += count * bytes;
        return true;
    };
    if (!add(c.max_functions, sizeof(Slot) + sizeof(IndexEntry)) ||
        !add(std::min(c.max_counter_scopes, c.max_functions), sizeof(CounterSummary)) ||
        !add(c.max_stack_depth, sizeof(Frame)) || !add(c.events_per_thread, sizeof(Event)) ||
        per_thread > (SIZE_MAX - c.label_bytes) / c.max_threads)
        return {0, 0, ErrorCode::MemoryLimitExceeded};
    const auto total = per_thread * c.max_threads + c.label_bytes;
    const auto error = total > c.memory_limit ? ErrorCode::MemoryLimitExceeded : ErrorCode::Success;
    return {per_thread, total, error};
}

Label recording::Recorder::intern(const char* name) noexcept {
    if (!lanes || !stopped) {
        detail::result(ErrorCode::InvalidState);
        return {};
    }
    if (!name || !*name) {
        detail::result(ErrorCode::InvalidConfig);
        return {};
    }
    // Only the coordinator scans strings. Scopes resolve handles by offset.
    for (std::size_t pos = 0; pos < label_used;) {
        const char* entry = labels.get() + pos;
        if (std::strcmp(entry, name) == 0) {
            detail::result();
            return Label(registry, pos);
        }
        pos += std::strlen(entry) + 1;
    }
    const auto length = std::strlen(name);
    if (length >= config.label_bytes - label_used) {
        detail::result(ErrorCode::LabelCapacityExceeded);
        return {};
    }
    const Label label(registry, label_used);
    std::memcpy(labels.get() + label_used, name, length + 1);
    label_used += length + 1;
    detail::result();
    return label;
}

Label register_label(const char* name) noexcept {
    Control guard;
    return recorder.intern(name);
}

bool initialize(Config c) {
    Control guard;
    if (!recorder.stopped) return detail::result(ErrorCode::InvalidState);
    if (!allocate(recorder, c)) return false;
    ++generation;
    return true;
}

bool set_thread_name(const char* name) noexcept {
    Control guard;
    if (!generation) return detail::result(ErrorCode::InvalidState);
    if (!name) return detail::result(ErrorCode::InvalidConfig);
    return name_lane(acquire(true), name);
}

namespace {
// Thread IDs are never recycled when a worker exits. Keep registration local
// to each recorder so two sessions can interleave scopes on the same thread.
std::atomic<std::uint64_t> next_worker{1};
thread_local std::uint64_t worker = 0;

Lane* session_lane(Recorder& r, bool registering) noexcept {
    if (worker) {
        const auto claimed = r.claimed.load(std::memory_order_relaxed);
        const auto count = std::min(claimed, r.config.max_threads);
        for (std::size_t i = 0; i < count; ++i)
            if (r.lanes[i].owner.load(std::memory_order_relaxed) == worker) return &r.lanes[i];
    }
#ifdef LAT_REALTIME_SAFE
    if (!registering) {
        r.rejected.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
#else
    (void)registering;
#endif
    auto* lane = claim(r);
    if (!lane) return nullptr;
    if (!worker) worker = next_worker.fetch_add(1, std::memory_order_relaxed);
    lane->owner.store(worker, std::memory_order_relaxed);
    return lane;
}
}  // namespace

Session::Session(Config config) {
    Control guard;
    recorder_.reset(new (std::nothrow) Recorder);
    if (!recorder_)
        detail::result(ErrorCode::AllocationFailed);
    else if (!allocate(*recorder_, config))
        recorder_.reset();
}

Session::~Session() = default;

std::size_t Session::storage_bytes() const noexcept {
    return recorder_ ? recorder_->bytes : 0;
}

Label Session::register_label(const char* name) noexcept {
    Control guard;
    if (recorder_) return recorder_->intern(name);
    detail::result(ErrorCode::InvalidState);
    return {};
}

bool Session::set_thread_name(const char* name) noexcept {
    Control guard;
    if (!recorder_) return detail::result(ErrorCode::InvalidState);
    if (!name) return detail::result(ErrorCode::InvalidConfig);
    return name_lane(session_lane(*recorder_, true), name);
}

bool Session::start() {
    Control guard;
    if (!recorder_ || !recorder_->stopped) return detail::result(ErrorCode::InvalidState);
    if (!session_lane(*recorder_, true)) return detail::result(ErrorCode::ThreadLimitExceeded);
    return begin_capture(*recorder_);
}

bool Session::running() const noexcept {
    return recorder_ && recorder_->running();
}
void Session::pause() noexcept {
    if (recorder_) recorder_->pause();
}
void Session::resume() noexcept {
    if (recorder_) recorder_->resume();
}
void Session::stop() noexcept {
    if (recorder_) recorder_->stop();
}
void Session::reset() {
    Control guard;
    if (recorder_) reset_capture(*recorder_);
}
bool Session::save(const std::string& path) const {
    Control guard;
    if (!recorder_ || running()) return detail::result(ErrorCode::InvalidState);
    return recording::write_capture(*recorder_, path);
}

Session::Scope Session::scope(const char* name, std::chrono::nanoseconds budget) & noexcept {
    return Scope(recorder_.get(), name, budget);
}

Session::Scope Session::scope(Label label, std::chrono::nanoseconds budget) & noexcept {
    return scope(recorder_ ? recorder_->resolve(label) : nullptr, budget);
}

Session::Scope::Scope(Recorder* r, const char* name, std::chrono::nanoseconds budget) noexcept
    : recorder_(r) {
    if (!r || !name || control) return;
    const auto current = r->epoch.load(std::memory_order_acquire);
    if (!(current & 1)) return;
    const auto outer = Clock::start();
    lane_ = session_lane(*r, false);
    if (!lane_) return;
    const auto ns = budget.count() > 0 ? budget.count() : 0;
    token_ = enter_frame(*r, lane_, current, outer, name, ns, Kind::scope, nullptr);
}

Session::Scope::~Scope() {
    if (!token_.epoch || lane_->owner.load(std::memory_order_relaxed) != worker) return;
    leave_frame(*recorder_, lane_, token_, 0);
}

void CounterValue::record(const char* name) const noexcept {
    if (!valid) return;
    const auto token = profiler::detail::enter(name, 0, Kind::counter);
    if (auto* slot = leave_frame(recorder, local, token, count)) {
        slot->enabled_ns += enabled_ns;
        slot->running_ns += running_ns;
    }
}

CounterScope::CounterScope(const char* name, std::initializer_list<Counter> events,
                           HardwareCounter::Reader reader) noexcept
    : recorder_(&recorder) {
    begin(name, events, reader);
}

CounterScope::CounterScope(Session& session, const char* name,
                           std::initializer_list<Counter> events,
                           HardwareCounter::Reader reader) noexcept
    : recorder_(session.recorder_.get()) {
    begin(name, events, reader);
}

void CounterScope::begin(const char* name, std::initializer_list<Counter> events,
                         HardwareCounter::Reader reader) noexcept {
    if (!recorder_ || !name || control) return;
    const auto epoch = recorder_->epoch.load(std::memory_order_acquire);
    if (!(epoch & 1)) return;
    lane_ = recorder_ == &recorder ? acquire(false) : session_lane(*recorder_, false);
    if (!lane_) return;
    const auto outer = Clock::start();
    group_.start(events, reader);
    token_ = enter_frame(*recorder_, lane_, epoch, outer, name, 0, Kind::counter_scope, nullptr);
}

CounterScope::~CounterScope() {
    // Close the timed span before disabling, reading or closing descriptors.
    auto* slot = token_.epoch ? leave_frame(*recorder_, lane_, token_, 0) : nullptr;
    group_.stop();
    if (!slot || !slot->hardware) return;
    auto& summary = *slot->hardware;
    for (unsigned i = 0; i < group_.requested.size(); ++i) {
        if (!group_.requested[i]) continue;
        const auto& v = group_.readings[i];
        auto& total = summary.counters[i];
        if (!v.valid) {
            ++total.unavailable;
            continue;
        }
        ++total.windows;
        total.count += v.count;
        total.enabled_ns += v.enabled_ns;
        total.running_ns += v.running_ns;
    }
    const auto& cycles = group_.readings[static_cast<unsigned>(Counter::cycles)];
    const auto& instructions = group_.readings[static_cast<unsigned>(Counter::instructions)];
    if (cycles.valid && instructions.valid && cycles.count) {
        ++summary.paired_windows;
        summary.paired_cycles += cycles.count;
        summary.paired_instructions += instructions.count;
    }
}

namespace profiler {
// Keep both lifetime boundaries in this uninstrumented translation unit.
// A hook in a constructor would push a frame underneath the span it starts.
Scope::Scope(const char* name, std::chrono::nanoseconds budget) noexcept
    : token_(detail::enter(name, budget.count() > 0 ? budget.count() : 0, detail::Kind::scope)) {}
Scope::Scope(Label label, std::chrono::nanoseconds budget) noexcept
    : Scope(recorder.resolve(label), budget) {}
Scope::~Scope() {
    if (token_.epoch) detail::leave(token_);
}
detail::MetricSpan::MetricSpan(const char* name, Kind kind) noexcept
    : token(enter(name, 0, kind)) {}
detail::MetricSpan::~MetricSpan() {
    leave(token, value);
}

bool start() {
    Control guard;
    if (!recorder.stopped) return lat::detail::result(ErrorCode::InvalidState);
    if (!generation && !initialize()) return false;
    if (!acquire(true)) return lat::detail::result(ErrorCode::ThreadLimitExceeded);
    return begin_capture(recorder);
}
bool running() noexcept {
    return recorder.running();
}
void pause() noexcept {
    recorder.pause();
}
void resume() noexcept {
    recorder.resume();
}
void stop() noexcept {
    recorder.stop();
}
void reset() {
    Control guard;
    if (generation) reset_capture(recorder);
}
std::size_t storage_bytes() noexcept {
    return recorder.bytes;
}

namespace detail {
std::uint64_t capture_epoch() noexcept {
    const auto current = recorder.epoch.load(std::memory_order_acquire);
    return current & 1 ? current : 0;
}
Token enter(const char* name, std::uint64_t budget, Kind kind, const void* fn,
            std::uint64_t outer_start) noexcept {
    const auto current = recorder.epoch.load(std::memory_order_acquire);
    if (!(current & 1) || control || (!name && !fn)) return {};
    const auto outer = outer_start ? outer_start : Clock::start();
    Lane* lane = acquire(false);
    if (!lane) return {};
    return enter_frame(recorder, lane, current, outer, name, budget, kind, fn);
}

void leave(Token token, std::uint64_t value) noexcept {
    leave_frame(recorder, local, token, value);
}
void point(const char* name, Kind kind, std::uint64_t value, std::uint64_t budget) noexcept {
    leave(enter(name, budget, kind), value);
}
bool managed() noexcept {
#ifdef LAT_REALTIME_SAFE
    return true;
#else
    return generation != 0;
#endif
}
bool hook(void* fn, bool entering, Resolver resolver, std::uintptr_t mark,
          std::uint64_t outer_start) noexcept {
    if (control) return true;
    if (!managed()) return false;
    if (!running()) return true;
    if (entering) {
        // Only compiler frames have physical stack markers. A live manual
        // scope is a boundary. Unwound events remain incomplete on export.
        if (mark && local && local_generation == generation &&
            local->epoch == recorder.epoch.load()) {
            while (local->depth && local->depth <= recorder.config.max_stack_depth) {
                const auto& top = local->stack[local->depth - 1];
                if (!top.fn || top.stack_mark > mark) break;
                --local->depth;
            }
        }
        auto t = enter(nullptr, 0, Kind::function, fn, outer_start);
        if (t.epoch) {
            local->resolver = resolver;
            local->stack[t.depth].stack_mark = mark;
        }
    } else if (local && local_generation == generation && local->epoch == recorder.epoch.load() &&
               local->depth) {
        auto d = local->depth - 1;
        if (d >= recorder.config.max_stack_depth) {
            --local->depth;
            return true;
        }
        // Clang may omit exit hooks on exception paths. Recover at the
        // nearest matching caller without crossing a live manual scope.
        while (local->stack[d].fn != fn) {
            if (!local->stack[d].fn || !d) return true;
            --d;
        }
        auto& frame = local->stack[d];
        leave({local->epoch, d, &frame, frame.sequence});
    }
    return true;
}
}  // namespace detail
}  // namespace profiler
}  // namespace lat

namespace lat::profiler {
bool save(const std::string& path) {
    Control guard;
    if (!generation || running()) return lat::detail::result(ErrorCode::InvalidState);
    return recording::write_capture(recorder, path);
}
}  // namespace lat::profiler
