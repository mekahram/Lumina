#include "trace_internal.hpp"
#include <lat/export.hpp>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

namespace lat::recording {
namespace {
void number(std::ostream& out, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i)
        out.put(static_cast<char>((value >> (8 * i)) & 255));
}
std::string quote(const std::string& name) {
    return "\"" + lat::detail::json_escape(name) + "\"";
}
std::uint64_t ns(const Recorder& recorder, ticks_t ticks) {
    return static_cast<std::uint64_t>(recorder.clock.to_ns(ticks));
}

// Export only. Never substitute the retained prefix for a longer distribution.
struct Samples {
    std::vector<std::uint64_t> corrected, raw;
};

void write_percentiles(std::ostream& out, const TraceHistogram& hist,
                       std::vector<std::uint64_t>& values) {
    const auto n = values.size();
    if (n == hist.count() && n) {
        std::sort(values.begin(), values.end());
        // Nearest ranks: ceil(n * (1 - 1/k)) == n - floor(n/k).
        out << ",\"p50_ns\":" << values[n - n / 2 - 1] << ",\"p99_ns\":" << values[n - n / 100 - 1]
            << ",\"p999_ns\":" << values[n - n / 1000 - 1];
    } else {
        out << ",\"p50_ns\":" << hist.percentile(50) << ",\"p99_ns\":" << hist.percentile(99)
            << ",\"p999_ns\":" << hist.percentile(99.9);
    }
}

void write_counters(std::ostream& out, const Slot& slot) {
    if (slot.kind == Kind::counter) {
        if (slot.enabled_ns)
            out << ",\"enabled_ns\":" << slot.enabled_ns << ",\"running_ns\":" << slot.running_ns;
        return;
    }
    if (!slot.hardware) return;
    const auto& summary = *slot.hardware;
    const char* names[] = {"cycles", "instructions", "cache_misses", "branch_misses"};
    out << ",\"counters\":{";
    const char* separator = "";
    for (unsigned i = 0; i < 4; ++i) {
        const auto& t = summary.counters[i];
        if (!t.windows && !t.unavailable) continue;
        out << separator << quote(names[i]) << ":{\"windows\":" << t.windows
            << ",\"unavailable\":" << t.unavailable;
        if (t.windows) out << ",\"count\":" << t.count;
        if (t.enabled_ns)
            out << ",\"enabled_ns\":" << t.enabled_ns << ",\"running_ns\":" << t.running_ns;
        out << '}';
        separator = ",";
    }
    out << "},\"ipc_windows\":" << summary.paired_windows;
    if (summary.paired_cycles) {
        const auto ipc = static_cast<double>(summary.paired_instructions) / summary.paired_cycles;
        out << ",\"ipc\":" << ipc;
    }
}
}  // namespace

bool write_capture(const Recorder& recorder, const std::string& path) {
    const bool binary = path.size() >= 4 && path.compare(path.size() - 4, 4, ".lat") == 0;
    const auto& r = recorder;
    const auto threads = std::min(r.claimed.load(), r.config.max_threads);
    const auto& c = r.config;
    auto suggested = c;
    if (r.failed_registrations.load() && c.max_threads < UINT32_MAX) ++suggested.max_threads;
    for (std::size_t i = 0; i < threads; ++i) {
        const auto& lane = r.lanes[i];
        suggested.max_counter_scopes = std::max(suggested.max_counter_scopes, lane.counter_series);
        if (lane.function_overflows && c.max_functions < UINT32_MAX)
            suggested.max_functions = c.max_functions + 1;
        if (lane.overflow && c.max_stack_depth < UINT32_MAX)
            suggested.max_stack_depth = c.max_stack_depth + 1;
        const auto extra = std::min<std::uint64_t>(lane.event_overflows, SIZE_MAX - lane.used);
        suggested.events_per_thread =
            std::max(suggested.events_per_thread, lane.used + static_cast<std::size_t>(extra));
    }
    const auto estimate = estimate_storage(suggested);
    std::ostringstream meta;
    meta.imbue(std::locale::classic());
    meta << "{\"mode\":\"trace\",\"version\":1,\"clock\":" << quote(Clock::name)
         << ",\"resolution_ns\":" << r.clock.to_ns(1.0)
         << ",\"overhead_ns\":" << r.clock.to_ns(r.clock_cost) << ",\"storage_bytes\":" << r.bytes
         << ",\"histogram_max_relative_error\":" << TraceHistogram::kMaxRelativeError
         << ",\"capacity\":{\"max_threads\":" << c.max_threads
         << ",\"max_functions\":" << c.max_functions << ",\"max_stack_depth\":" << c.max_stack_depth
         << ",\"events_per_thread\":" << c.events_per_thread
         << ",\"max_counter_scopes\":" << c.max_counter_scopes
         << ",\"memory_limit\":" << c.memory_limit
         << "},\"suggested\":{\"max_threads\":" << suggested.max_threads
         << ",\"max_functions\":" << suggested.max_functions
         << ",\"max_stack_depth\":" << suggested.max_stack_depth
         << ",\"max_counter_scopes\":" << suggested.max_counter_scopes
         << ",\"events_per_thread\":" << suggested.events_per_thread
         << ",\"storage_bytes\":" << estimate.total_bytes << "}"
         << ",\"rejected_threads\":" << r.failed_registrations.load()
         << ",\"rejected\":" << r.rejected.load() << ",\"threads\":[";
    const char* kinds[] = {"scope", "function", "period",  "allocation",   "release",
                           "lock",  "sample",   "counter", "counter_scope"};
    std::vector<bool> visible(threads * r.config.max_functions);
    // Reuse one dense accumulator without modifying a paused capture.
    auto scratch = std::make_unique<Slot>();
    for (std::size_t i = 0; i < threads; ++i) {
        auto& lane = r.lanes[i];
        if (i) meta << ',';
        std::size_t unfinished = 0;
        std::vector<std::vector<const Event*>> groups(lane.functions);
        for (std::size_t j = 0; j < lane.used; ++j) {
            const auto& e = lane.events[j];
            if (e.end)
                groups[e.slot].push_back(&e);
            else
                ++unfinished;
        }
        const auto reserved = std::min(lane.counter_series, c.max_counter_scopes);
        meta << "{\"id\":" << i << ",\"name\":" << quote(lane.name)
             << ",\"events_used\":" << lane.used << ",\"functions_used\":" << lane.functions
             << ",\"peak_depth\":" << lane.peak_depth
             << ",\"counter_scopes_used\":" << reserved
             << ",\"counter_scope_overflows\":" << lane.counter_series - reserved
             << ",\"event_buffer_overflows\":" << lane.event_overflows
             << ",\"function_table_overflows\":" << lane.function_overflows
             << ",\"stack_overflows\":" << lane.overflow << ",\"incomplete_scopes\":" << unfinished
             << ",\"dropped\":" << lane.event_overflows + lane.function_overflows
             << ",\"overflow\":" << lane.overflow
             << ",\"incomplete\":" << unfinished << ",\"migrations\":" << lane.migrations
             << ",\"entries\":[";
        bool first = true;
        for (std::size_t j = 0; j < lane.functions; ++j) {
            auto& s = *scratch;
            s = lane.slots[j];
            Samples values;
            for (const auto* event : groups[j]) {
                const auto d = s.account(*event, r.clock);
                if (s.kind != Kind::counter) values.corrected.push_back(d.corrected);
                if (s.kind != Kind::period && s.kind != Kind::counter) values.raw.push_back(d.raw);
            }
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
                 << ",\"max_ns\":" << h.max();
            if (s.kind != Kind::counter) {
                meta << ",\"percentiles_exact\":"
                     << (values.corrected.size() == h.count() ? "true" : "false");
            }
            write_percentiles(meta, h, values.corrected);
            write_counters(meta, s);
            if (s.raw.count()) {
                const auto& raw = s.raw;
                const auto cost = raw.total() - h.total();
                meta << ",\"child_calls\":" << s.timing.children
                     << ",\"descendant_calls\":" << s.timing.descendants
                     << ",\"instrumentation_overhead_ns\":" << cost
                     << ",\"overhead_ratio\":" << (raw.total() ? double(cost) / raw.total() : 0.)
                     << ",\"self_ns\":" << s.timing.self << ",\"raw\":{\"total_ns\":" << raw.total()
                     << ",\"self_ns\":" << s.timing.raw_self << ",\"min_ns\":" << raw.min()
                     << ",\"max_ns\":" << raw.max();
                write_percentiles(meta, raw, values.raw);
                meta << '}';
            }
            if (s.kind == Kind::period)
                meta << ",\"interval_min_ns\":" << s.interval_min
                     << ",\"interval_max_ns\":" << s.interval_max;
            meta << '}';
        }
        meta << "]}";
    }
    // Keep LAT1 records and timeline coordinates unchanged. The side array
    // uses the exact same order and visibility rules as the raw events.
    const auto retained = [&](std::size_t i, const Event& e) {
        return e.end && visible[i * r.config.max_functions + e.slot];
    };
    meta << "],\"corrected_durations_ns\":[";
    const char* separator = "";
    for (std::size_t i = 0; i < threads; ++i) {
        const auto& lane = r.lanes[i];
        for (std::size_t j = 0; j < lane.used; ++j) {
            const auto& event = lane.events[j];
            if (!retained(i, event)) continue;
            meta << separator << ns(r, event.corrected);
            separator = ",";
        }
    }
    meta << ']';
    std::ofstream out(path, std::ios::binary);
    out.imbue(std::locale::classic());
    if (!out) return lat::detail::result(ErrorCode::IoError);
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
            if (!retained(i, e)) continue;
            const auto depth = ancestors.size();
            ancestors.push_back(e.depth);
            auto start = ns(recorder, e.start > r.origin ? e.start - r.origin : 0);
            auto duration = ns(recorder, e.end > e.start ? e.end - e.start : 0);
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
    return lat::detail::result(out.fail() ? ErrorCode::IoError : ErrorCode::Success);
}
}  // namespace lat::recording
