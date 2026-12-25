// Replay an order feed and analyze the same timestamps in several ways.
#include <lat/lat.hpp>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>

namespace {
constexpr std::size_t iterations = 4096;

using Replay = lat::Timeline<4, iterations>;

// Stand-in for variable-cost decoding and order checks.
LAT_NOINLINE std::uint64_t mix(std::uint64_t value, unsigned rounds) {
    for (unsigned i = 0; i < rounds; ++i)
        value = (value ^ (value >> 13)) * 2654435761ULL;
    return value;
}

bool save_points(const Replay& packets, const lat::TickConverter& conv) {
    std::ofstream out("points.csv");
    out.imbue(std::locale::classic());
    out << "# clock=" << lat::Clock::name << " ticks_per_ns=" << std::setprecision(17)
        << conv.ticks_per_ns() << '\n';
    out << "iteration,received_ticks,decoded_ticks,checked_ticks,published_ticks\n";
    for (std::size_t i = 0; i < packets.size(); ++i) {
        out << i + 1;
        for (std::size_t j = 0; j < 4; ++j)
            out << ',' << packets.point(i, j)->ticks();
        out << '\n';
    }
    out.close();
    return !out.fail();
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 1) {
        if (argc != 3 || std::strcmp(argv[1], "--reserve-cpu") != 0 || !*argv[2]) {
            std::fprintf(stderr, "Usage: timepoint_demo [--reserve-cpu ID]\n");
            return 1;
        }
        int cpu = 0;
        for (const char* p = argv[2]; *p; ++p) {
            const int digit = *p - '0';
            if (digit < 0 || digit > 9 || cpu > (INT_MAX - digit) / 10) {
                std::fprintf(stderr, "Invalid logical CPU ID\n");
                return 1;
            }
            cpu = cpu * 10 + digit;
        }
        if (!lat::reserve_and_pin_cpu(cpu)) {
            std::fprintf(stderr,
                         "Could not reserve and pin CPU %d. Check platform support, CPU "
                         "availability and permissions.\n",
                         cpu);
            return 1;
        }
    }
    const auto& conv = lat::time_converter();
    if (!(conv.ticks_per_ns() > 0)) return 1;

    // Prepare storage outside the loop. Keep large histograms off the task stack.
    static Replay packets;
    static lat::Stopwatch timer("Start to start", iterations - 1);
    static lat::Measurements decode("Decode", iterations), risk("Risk check", iterations),
        publish("Publish", iterations), work("Packet", iterations);
    std::uint64_t book = 1;
    for (std::size_t i = 0; i < iterations; ++i) {
        if (!packets.begin_iteration() || !packets.mark("Received")) return 1;
        const auto order = mix(book + i, 128);
        lat::do_not_optimize(order);
        if (!packets.mark("Decoded")) return 1;
        // A full risk review every 128 packets creates a visible tail.
        const auto limit = mix(order, (i + 1) % 128 == 0 ? 4096 : 64);
        lat::do_not_optimize(limit);
        if (!packets.mark("Checked")) return 1;
        book += mix(limit, 96);
        lat::do_not_optimize(book);
        if (!packets.mark("Published") || !packets.end_iteration()) return 1;
    }

    // Reuse the points after capture. The 4096 starts define 4095 complete periods.
    timer.start(*packets.point(0, 0));
    lat::Checkpoints<4> stages;
    for (std::size_t i = 0; i < iterations; ++i) {
        if (i && !timer.lap(*packets.point(i, 0)).valid()) return 1;
        stages.reset();
        if (!stages.mark("Received", *packets.point(i, 0)) ||
            !stages.mark("Decoded", *packets.point(i, 1)) ||
            !stages.mark("Checked", *packets.point(i, 2)) ||
            !stages.mark("Published", *packets.point(i, 3)))
            return 1;
        decode.record(stages.previous(1));
        risk.record(stages.previous(2));
        publish.record(stages.previous(3));
        work.record(packets.duration(i, 0, 3));
    }
    const lat::Duration elapsed = timer.stop(*packets.point(iterations - 1, 3));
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
    if (!packets.save("timeline.json", conv) || !lat::save_measurements("timings.json", series) ||
        !lat::save_measurements("timings.csv", series) || !save_points(packets, conv)) {
        std::fprintf(stderr, "Could not write the measurement files.\n");
        return 1;
    }
    return 0;
}
