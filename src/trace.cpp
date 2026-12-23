#include <lat/trace.hpp>
#include <lat/cpu.hpp>
#include <lat/export.hpp>
#include <lat/overhead.hpp>
#include <atomic>
#include <fstream>
#include <sstream>
#include <memory>
#include <new>

namespace lat {
namespace {
using profiler::detail::Kind;
using profiler::detail::Resolver;
using profiler::detail::Token;

struct Slot {
    const char* name = nullptr;
    const void* fn = nullptr;
    Kind kind{};
    std::uint64_t budget = 0, violations = 0, sum = 0;
    std::uint64_t interval_min = UINT64_MAX, interval_max = 0;
    Histogram<3> hist;
};
struct Event {
    ticks_t start = 0, end = 0;
    std::uint64_t value = 0;
    std::size_t slot = 0, depth = 0;
    int cpu = -1, end_cpu = -1;
};
struct Frame {
    Event event;
    Event* output = nullptr;
};
struct alignas(64) Lane {
    char name[64]{};
    Slot* slots = nullptr;
    Event* events = nullptr;
    Frame* stack = nullptr;
    std::size_t depth = 0, used = 0, functions = 0;
    std::uint64_t epoch = 0, dropped = 0, overflow = 0, migrations = 0;
    Resolver resolver = nullptr;
};
struct Recorder {
    Config config;
    TickConverter clock{1.0};
    ticks_t origin = 0;
    std::size_t bytes = 0;
    double overhead = 0;
    std::unique_ptr<Lane[]> lanes;
    std::unique_ptr<Frame[]> frames;
    std::unique_ptr<Slot[]> slots;
    std::unique_ptr<Event[]> events;
    std::atomic<std::size_t> claimed{0}, rejected{0};
};
Recorder recorder;
std::uint64_t generation = 0;
// Odd epochs record, even epochs ignore hooks. A transition invalidates every
// active frame without writing to any other thread's stack.
std::atomic<std::uint64_t> epoch{0};
#ifdef LAT_REALTIME_SAFE
static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
                  std::atomic<std::size_t>::is_always_lock_free,
              "Bounded recording requires lock-free epoch and registration counters");
#endif
bool stopped = true;
thread_local Lane* local = nullptr;
thread_local std::uint64_t local_generation = 0;
thread_local bool control = false;

struct Control {
    bool previous = control;
    Control() { control = true; }
    ~Control() { control = previous; }
};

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
    const auto i = recorder.claimed.fetch_add(1, std::memory_order_relaxed);
    if (i >= recorder.config.max_threads) {
        recorder.rejected.fetch_add(1, std::memory_order_relaxed);
        return local = nullptr;
    }
    prepare_measurement_thread();
    return local = &recorder.lanes[i];
}

std::size_t find_slot(Lane& lane, const char* label, const void* fn, Kind kind,
                      std::uint64_t budget) noexcept {
    // Pointer identity is stable for static labels and for function addresses.
    const auto size = recorder.config.max_functions;
    auto index = (reinterpret_cast<std::uintptr_t>(fn ? fn : label) >> 2) % size;
    for (std::size_t i = 0; i < size; ++i) {
        auto& slot = lane.slots[index];
        if (!slot.name && !slot.fn) {
            slot.name = label;
            slot.fn = fn;
            slot.kind = kind;
            slot.budget = budget;
            ++lane.functions;
            return index;
        }
        if (slot.fn == fn && slot.name == label && slot.kind == kind && slot.budget == budget)
            return index;
        index = (index + 1) % size;
    }
    return size;
}

void clear_capture() {
    auto& r = recorder;
    for (std::size_t i = 0; i < r.config.max_threads; ++i) {
        auto& lane = r.lanes[i];
        lane.epoch = lane.used = lane.depth = lane.functions = 0;
        lane.dropped = lane.overflow = lane.migrations = 0;
        for (std::size_t j = 0; j < r.config.max_functions; ++j)
            lane.slots[j] = Slot{};
    }
    r.rejected.store(0);
    r.origin = Clock::start();
}
}  // namespace

bool initialize(Config c) {
    Control guard;
    if (!stopped || !c.max_threads || !c.max_functions || !c.max_stack_depth ||
        !c.events_per_thread || c.max_threads > UINT32_MAX || c.max_functions > UINT32_MAX ||
        c.max_stack_depth > UINT32_MAX)
        return false;
    std::size_t remaining = c.memory_limit;
    auto reserve = [&](std::size_t n, std::size_t bytes) {
        if (n > remaining / bytes / c.max_threads) return false;
        remaining -= n * bytes * c.max_threads;
        return true;
    };
    if (!reserve(1, sizeof(Lane)) || !reserve(c.max_functions, sizeof(Slot)) ||
        !reserve(c.max_stack_depth, sizeof(Frame)) || !reserve(c.events_per_thread, sizeof(Event)))
        return false;
    std::unique_ptr<Lane[]> lanes(new (std::nothrow) Lane[c.max_threads]{});
    std::unique_ptr<Slot[]> slots(new (std::nothrow) Slot[c.max_threads * c.max_functions]{});
    std::unique_ptr<Event[]> events(new (std::nothrow)
                                        Event[c.max_threads * c.events_per_thread]{});
    std::unique_ptr<Frame[]> frames(new (std::nothrow) Frame[c.max_threads * c.max_stack_depth]{});
    if (!lanes || !slots || !events || !frames) return false;
    for (std::size_t i = 0; i < c.max_threads; ++i) {
        lanes[i].slots = slots.get() + i * c.max_functions;
        lanes[i].events = events.get() + i * c.events_per_thread;
        lanes[i].stack = frames.get() + i * c.max_stack_depth;
    }
    prepare_measurement_thread();
    auto& r = recorder;
    r.config = c;
    r.bytes = c.memory_limit - remaining;
    r.clock = calibrate();
    r.overhead = r.clock.to_ns(measure_overhead().min);
    r.lanes = std::move(lanes);
    r.slots = std::move(slots);
    r.events = std::move(events);
    r.frames = std::move(frames);
    r.claimed.store(0);
    ++generation;
    return true;
}

bool set_thread_name(const char* name) noexcept {
    Control guard;
    Lane* lane = acquire(true);
    if (!lane || !name) return false;
    std::snprintf(lane->name, sizeof(lane->name), "%s", name);
    return true;
}

namespace profiler {
// Keep both lifetime boundaries in this uninstrumented translation unit.
// A hook in a constructor would push a frame underneath the span it starts.
Scope::Scope(const char* name, std::chrono::nanoseconds budget) noexcept
    : token_(detail::enter(name, budget.count() > 0 ? budget.count() : 0, detail::Kind::scope)) {}
Scope::~Scope() {
    detail::leave(token_);
}
detail::MetricSpan::MetricSpan(const char* name, Kind kind) noexcept
    : token(enter(name, 0, kind)) {}
detail::MetricSpan::~MetricSpan() {
    leave(token, value);
}

bool start() {
    Control guard;
    if (!stopped || (!generation && !initialize())) return false;
    if (!acquire(true)) return false;
    clear_capture();
    stopped = false;
    epoch.fetch_add(1);
    return true;
}
bool running() noexcept {
    return (epoch.load(std::memory_order_acquire) & 1) != 0;
}
void pause() noexcept {
    if (running()) epoch.fetch_add(1);
}
void resume() noexcept {
    if (!stopped && !running()) epoch.fetch_add(1);
}
void stop() noexcept {
    pause();
    stopped = true;
}
void reset() {
    Control guard;
    if (!generation) return;
    const bool active = running();
    pause();
    clear_capture();
    if (active) resume();
}
std::size_t storage_bytes() noexcept {
    return recorder.bytes;
}

namespace detail {
std::uint64_t capture_epoch() noexcept {
    const auto current = epoch.load(std::memory_order_acquire);
    return current & 1 ? current : 0;
}
Token enter(const char* name, std::uint64_t budget, Kind kind, const void* fn) noexcept {
    const auto current = epoch.load(std::memory_order_acquire);
    if (!(current & 1) || control || (!name && !fn)) return {};
    Lane* lane = acquire(false);
    if (!lane) return {};
    if (lane->epoch != current) {
        lane->epoch = current;
        lane->depth = 0;
    }
    const auto depth = lane->depth++;
    if (depth >= recorder.config.max_stack_depth) {
        ++lane->overflow;
        return {current, depth};
    }
    auto& f = lane->stack[depth];
    auto slot = find_slot(*lane, name, fn, kind, budget);
    f.output = nullptr;
    if (slot < recorder.config.max_functions && lane->used < recorder.config.events_per_thread) {
        f.output = &lane->events[lane->used++];
        f.output->end = 0;
        f.output->depth = depth;
    } else {
        ++lane->dropped;
    }
    f.event = {Clock::start(), 0, 0, slot, depth, current_cpu(), -1};
    return {current, depth};
}

void leave(Token token, std::uint64_t value) noexcept {
    if (!token.epoch || token.epoch != epoch.load(std::memory_order_acquire)) return;
    auto* lane = local;
    if (!lane || lane->epoch != token.epoch || lane->depth != token.depth + 1) return;
    --lane->depth;
    if (token.depth >= recorder.config.max_stack_depth) return;
    auto& frame = lane->stack[token.depth];
    auto& event = frame.event;
    if (event.slot >= recorder.config.max_functions) return;
    event.end = Clock::stop();
    event.end_cpu = current_cpu();
    event.value = value;
    if (event.cpu != event.end_cpu) ++lane->migrations;
    if (frame.output) *frame.output = event;
    auto& slot = lane->slots[event.slot];
    auto ns = static_cast<std::uint64_t>(
        recorder.clock.to_ns(event.end > event.start ? event.end - event.start : 0));
    if (slot.kind == Kind::period) {
        ns = value > slot.budget ? value - slot.budget : slot.budget - value;
        slot.violations += value > slot.budget;
        slot.interval_min = std::min(slot.interval_min, value);
        slot.interval_max = std::max(slot.interval_max, value);
    } else if (slot.budget && ns > slot.budget) {
        ++slot.violations;
    }
    slot.hist.record(ns);
    slot.sum += value;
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
bool hook(void* fn, bool entering, Resolver resolver) noexcept {
    if (control) return true;
    if (!managed()) return false;
    if (!running()) return true;
    if (entering) {
        auto t = enter(nullptr, 0, Kind::function, fn);
        if (t.epoch) local->resolver = resolver;
    } else if (local && local_generation == generation && local->epoch == epoch.load() &&
               local->depth) {
        auto d = local->depth - 1;
        if (d < recorder.config.max_stack_depth) {
            auto index = local->stack[d].event.slot;
            if (index < recorder.config.max_functions && local->slots[index].fn != fn) return true;
        }
        leave({local->epoch, d});
    }
    return true;
}
}  // namespace detail
}  // namespace profiler
}  // namespace lat

namespace lat::profiler {
namespace {
void number(std::ostream& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i)
        out.put(static_cast<char>((value >> (8 * i)) & 255));
}
std::string quote(const std::string& name) {
    return "\"" + lat::detail::json_escape(name) + "\"";
}
std::uint64_t ns(ticks_t ticks) {
    return static_cast<std::uint64_t>(recorder.clock.to_ns(ticks));
}
}  // namespace

bool save(const std::string& path) {
    Control guard;
    if (!generation || running()) return false;
    const bool binary = path.size() >= 4 && path.compare(path.size() - 4, 4, ".lat") == 0;
    auto& r = recorder;
    const auto threads = std::min(r.claimed.load(), r.config.max_threads);
    std::ostringstream meta;
    meta.imbue(std::locale::classic());
    meta << "{\"mode\":\"trace\",\"version\":1,\"clock\":" << quote(Clock::name)
         << ",\"resolution_ns\":" << r.clock.to_ns(1.0) << ",\"overhead_ns\":" << r.overhead
         << ",\"storage_bytes\":" << r.bytes << ",\"rejected\":" << r.rejected.load()
         << ",\"threads\":[";
    const char* kinds[] = {"scope",   "function", "period", "allocation",
                           "release", "lock",     "sample", "counter"};
    std::vector<bool> visible(threads * r.config.max_functions);
    for (std::size_t i = 0; i < threads; ++i) {
        auto& lane = r.lanes[i];
        if (i) meta << ',';
        std::size_t unfinished = 0;
        for (std::size_t j = 0; j < lane.used; ++j)
            unfinished += lane.events[j].end == 0;
        meta << "{\"id\":" << i << ",\"name\":" << quote(lane.name)
             << ",\"dropped\":" << lane.dropped << ",\"overflow\":" << lane.overflow
             << ",\"incomplete\":" << unfinished << ",\"migrations\":" << lane.migrations
             << ",\"entries\":[";
        bool first = true;
        for (std::size_t j = 0; j < r.config.max_functions; ++j) {
            auto& s = lane.slots[j];
            auto& h = s.hist;
            if (!h.count()) continue;
            std::string name = s.name ? s.name : lane.resolver(const_cast<void*>(s.fn));
            if (name.empty()) continue;
            visible[i * r.config.max_functions + j] = true;
            if (!first) meta << ',';
            first = false;
            meta << "{\"id\":" << j << ",\"name\":" << quote(name)
                 << ",\"kind\":" << quote(kinds[static_cast<unsigned>(s.kind)])
                 << ",\"budget_ns\":" << s.budget << ",\"violations\":" << s.violations
                 << ",\"value\":" << s.sum << ",\"calls\":" << h.count()
                 << ",\"total_ns\":" << h.total() << ",\"min_ns\":" << h.min()
                 << ",\"p50_ns\":" << h.percentile(50) << ",\"p99_ns\":" << h.percentile(99)
                 << ",\"max_ns\":" << h.max();
            if (s.kind == Kind::period)
                meta << ",\"interval_min_ns\":" << s.interval_min
                     << ",\"interval_max_ns\":" << s.interval_max;
            meta << '}';
        }
        meta << "]}";
    }
    meta << ']';
    std::ofstream out(path, std::ios::binary);
    out.imbue(std::locale::classic());
    if (!out) return false;
    if (binary) {
        meta << '}';
        const auto header = meta.str();
        out.write("LAT1", 4);
        number(out, header.size(), 8);
        out << header;
    } else {
        out << meta.str() << ",\"events\":[";
    }
    bool first = true;
    for (std::size_t i = 0; i < threads; ++i) {
        auto& lane = r.lanes[i];
        // Process hidden and interrupted frames too. A hidden sibling closes
        // the preceding branch before its own visible children are emitted.
        std::vector<std::size_t> ancestors;
        for (std::size_t j = 0; j < lane.used; ++j) {
            const auto& e = lane.events[j];
            while (!ancestors.empty() && ancestors.back() >= e.depth)
                ancestors.pop_back();
            if (!e.end || !visible[i * r.config.max_functions + e.slot]) continue;
            const auto depth = ancestors.size();
            ancestors.push_back(e.depth);
            auto start = ns(e.start > r.origin ? e.start - r.origin : 0);
            auto duration = ns(e.end > e.start ? e.end - e.start : 0);
            if (binary) {
                number(out, i, 4);
                number(out, e.slot, 4);
                number(out, start, 8);
                number(out, duration, 8);
                number(out, depth, 4);
                number(out, e.cpu, 4);
                number(out, e.end_cpu, 4);
                number(out, e.value, 8);
            } else {
                if (!first) out << ',';
                first = false;
                out << '[' << i << ',' << e.slot << ',' << start << ',' << duration << ',' << depth
                    << ',' << e.cpu << ',' << e.end_cpu << ',' << e.value << ']';
            }
        }
    }
    if (!binary) out << "]}";
    out.close();
    return !out.fail();
}
}  // namespace lat::profiler
