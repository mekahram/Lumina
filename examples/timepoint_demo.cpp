// Replay an order feed and analyze the same timestamps in several ways.
#include <lat/lat.hpp>
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iomanip>

namespace {
constexpr std::size_t iterations = 4096;

struct Packet {
    lat::TimePoint received, decoded, checked, published;
};

// Stand-in for variable-cost decoding and order checks.
LAT_NOINLINE std::uint64_t mix(std::uint64_t value, unsigned rounds) {
    for (unsigned i = 0; i < rounds; ++i)
        value = (value ^ (value >> 13)) * 2654435761ULL;
    return value;
}

bool save_points(const std::array<Packet, iterations>& packets, const lat::TickConverter& conv) {
    std::ofstream out("points.csv");
    out.imbue(std::locale::classic());
    out << "# clock=" << lat::Clock::name << " ticks_per_ns=" << std::setprecision(17)
        << conv.ticks_per_ns() << '\n';
    out << "iteration,received_ticks,decoded_ticks,checked_ticks,published_ticks\n";
    for (std::size_t i = 0; i < packets.size(); ++i) {
        const auto& p = packets[i];
        out << i + 1 << ',' << p.received.ticks() << ',' << p.decoded.ticks() << ','
            << p.checked.ticks() << ',' << p.published.ticks() << '\n';
    }
    out.close();
    return !out.fail();
}
}  // namespace

int main() {
    const auto& conv = lat::time_converter();
    if (!(conv.ticks_per_ns() > 0)) return 1;

    // Prepare storage outside the loop. Keep large histograms off the task stack.
    static std::array<Packet, iterations> packets;
    static lat::Stopwatch timer("Start to start", iterations - 1);
    static lat::Measurements decode("Decode", iterations), risk("Risk check", iterations),
        publish("Publish", iterations), work("Packet", iterations);
    std::uint64_t book = 1;
    for (std::size_t i = 0; i < iterations; ++i) {
        auto& p = packets[i];
        p.received = lat::now();
        const auto order = mix(book + i, 128);
        lat::do_not_optimize(order);
        p.decoded = lat::now();
        // A full risk review every 128 packets creates a visible tail.
        const auto limit = mix(order, (i + 1) % 128 == 0 ? 4096 : 64);
        lat::do_not_optimize(limit);
        p.checked = lat::now();
        book += mix(limit, 96);
        lat::do_not_optimize(book);
        p.published = lat::now();
    }

    // Reuse the points after capture. The 4096 starts define 4095 complete periods.
    timer.start(packets.front().received);
    lat::Checkpoints<4> stages;
    for (std::size_t i = 0; i < iterations; ++i) {
        const auto& p = packets[i];
        if (i && !timer.lap(p.received).valid()) return 1;
        stages.reset();
        if (!stages.mark("Received", p.received) || !stages.mark("Decoded", p.decoded) ||
            !stages.mark("Checked", p.checked) || !stages.mark("Published", p.published))
            return 1;
        decode.record(stages.previous(1));
        risk.record(stages.previous(2));
        publish.record(stages.previous(3));
        work.record(p.received, p.published);
    }
    const lat::Duration elapsed = timer.stop(packets.back().published);
    if (!elapsed.valid()) return 1;
    std::printf("Clock: %s | %zu packets in %.3f ms | Last packet: %.3f us\n", lat::Clock::name,
                iterations, elapsed.ms(), stages.total(3).us());
    stages.report();
    lat::print_header();
    for (const auto* s : {&decode, &risk, &publish, &work})
        s->report();
    timer.report();
    const std::initializer_list<const lat::Measurements*> series = {&decode, &risk, &publish, &work,
                                                                    &timer.laps()};
    if (!lat::save_measurements("timings.json", series) ||
        !lat::save_measurements("timings.csv", series) || !save_points(packets, conv)) {
        std::fprintf(stderr, "Could not write the measurement files.\n");
        return 1;
    }
    return 0;
}
