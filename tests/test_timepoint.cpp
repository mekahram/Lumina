#include <lat/measurements.hpp>
#include <lat/timeline.hpp>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <limits>
#include <type_traits>

#define CHECK(test)                                                                                \
    do {                                                                                           \
        if (!(test)) {                                                                             \
            std::fprintf(stderr, "Failure on line %d: %s\n", __LINE__, #test);                     \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

int main() {
    using lat::TimePoint;
    static_assert(sizeof(TimePoint) == sizeof(std::uint64_t));
    static_assert(std::is_trivially_copyable_v<TimePoint>);
    static_assert(noexcept(lat::now()));
    constexpr TimePoint a(100), b(120), c(170);
    static_assert((b - a).ticks() == 20);
    static_assert((a - a).valid() && (a - a).ticks() == 0);
    static_assert(!(a - b).valid());
    constexpr auto top = std::numeric_limits<lat::ticks_t>::max();
    static_assert((TimePoint(top) - TimePoint(top - 1)).ticks() == 1);

    const lat::TickConverter conv(2.0);
    const lat::Duration d(2000000);
    CHECK(d.ns(conv) == 1000000 && d.us(conv) == 1000 && d.ms(conv) == 1);
    CHECK(&lat::time_converter() == &lat::time_converter());
    const auto first = lat::now();
    const auto elapsed = lat::now() - first;
    CHECK(elapsed.valid() && elapsed.ns() == lat::time_converter().to_ns(elapsed.ticks()));

    static lat::Measurements m("Work", 2);
    CHECK(!m.record(b, a) && !m.record(lat::Duration{}));
    CHECK(m.record(a, a) && m.record(a, b) && m.record(c - b));
    CHECK(m.count() == 3 && m.retained() == 2);
    CHECK(m.sample(0).valid() && m.sample(0).ticks() == 0);
    CHECK(m.sample(1).ticks() == 20 && !m.sample(2).valid());
    CHECK(m.summary(conv).p50_ns == 10 && m.summary(conv).max_ns == 25);
    CHECK(m.histogram().total() == 70);
    m.reset();
    CHECK(!m.count() && !m.sample(0).valid());
    CHECK(m.record(a, c) && m.sample(0).ticks() == 70);
    CHECK(!m.save("", conv));
    CHECK(!lat::save_measurements("invalid.json", {nullptr}, conv));
    CHECK(!lat::save_measurements("invalid.json", {}, conv));
    CHECK(!lat::save_measurements("invalid.json", {&m}, lat::TickConverter(0)));

    static lat::Stopwatch timer;
    CHECK(!timer.elapsed().valid() && !timer.lap().valid() && !timer.stop().valid());
    timer.start(a);
    CHECK(timer.running() && timer.lap(b).ticks() == 20);
    CHECK(!timer.lap(a).valid() && !timer.stop(a).valid() && timer.running());
    CHECK(timer.lap(c).ticks() == 50);
    CHECK(timer.elapsed(c).ticks() == 70 && timer.stop(c).ticks() == 70);
    CHECK(!timer.running() && timer.elapsed().ticks() == 70 && !timer.lap().valid());
    CHECK(timer.laps().count() == 2 && timer.laps().retained() == 0);
    CHECK(timer.laps().histogram().total() == 70);
    timer.start();
    CHECK(timer.laps().count() == 0 && timer.lap().valid());
    timer.reset();
    CHECK(!timer.running() && !timer.elapsed().valid() && !timer.laps().count());

    lat::Checkpoints<3> marks;
    CHECK(!marks.mark(nullptr) && !marks.previous(0).valid());
    CHECK(marks.mark("A", a) && marks.mark("B", b));
    CHECK(!marks.mark("reversed", a) && marks.mark("C", c));
    CHECK(!marks.mark("full", c) && marks.size() == 3);
    CHECK(marks.total(0).valid() && marks.previous(0).ticks() == 0);
    CHECK(marks.previous(2).ticks() == 50 && marks.total(2).ticks() == 70);
    CHECK(!marks.total(3).valid());
    marks.reset();
    CHECK(marks.size() == 0 && marks.mark("Start") && marks.mark("End"));
    CHECK(marks.previous(1).valid());

    // Both native and chrono variants can run concurrently under CTest.
#ifdef LAT_FORCE_CHRONO
    const char* path = "timeline-chrono.json";
#else
    const char* path = "timeline-native.json";
#endif
    lat::Timeline<3, 2> timeline;
    CHECK(!timeline.save(path, conv));
    CHECK(timeline.begin_iteration() && !timeline.mark("", a));
    CHECK(timeline.dropped() == 1);
    timeline.reset();
    CHECK(!timeline.end_iteration() && !timeline.mark("idle", a));
    CHECK(!timeline.point(0, 0) && !timeline.duration(0, 0, 2).valid());
    CHECK(timeline.begin_iteration() && timeline.mark("A", a));
    CHECK(!timeline.mark("A", b) && !timeline.end_iteration());
    CHECK(timeline.begin_iteration() && timeline.mark("A", b));
    CHECK(!timeline.mark("B", a));
    CHECK(timeline.begin_iteration() && !timeline.mark(nullptr));
    CHECK(timeline.begin_iteration() && !timeline.end_iteration());
    CHECK(timeline.size() == 0 && timeline.dropped() == 4);
    CHECK(timeline.begin_iteration() && timeline.mark("A", a) && timeline.mark("B", b));
    CHECK(timeline.mark("C", c) && timeline.end_iteration());
    CHECK(timeline.point(0, 1)->ticks() == 120 && !timeline.point(0, 3));
    CHECK(timeline.duration(0, 0, 2).ticks() == 70 && !timeline.duration(0, 2, 1).valid());
    CHECK(!timeline.duration(0, 0, 3).valid() && !timeline.duration(0, 1, 1).valid());
    CHECK(timeline.begin_iteration() && !timeline.mark("B", a));
    CHECK(timeline.begin_iteration() && timeline.mark("A", a) && !timeline.end_iteration());
    CHECK(timeline.begin_iteration() && timeline.mark("A", a) && timeline.mark("B", b));
    CHECK(timeline.mark("C", c) && !timeline.mark("D", c));
    CHECK(timeline.size() == 1 && timeline.dropped() == 7);
    CHECK(timeline.begin_iteration() && timeline.begin_iteration());
    CHECK(!timeline.save(path, conv));
    const std::string label = "A";  // Equal content, different storage.
    CHECK(timeline.mark(label.c_str(), TimePoint(top - 1)) && timeline.mark("B", TimePoint(top)));
    CHECK(timeline.mark("C", TimePoint(top)) && timeline.end_iteration());
    CHECK(!timeline.begin_iteration() && timeline.size() == 2 && timeline.dropped() == 9);
    CHECK(timeline.duration(1, 0, 2).ticks() == 1 && timeline.duration(1, 1, 2).valid());
    CHECK(!timeline.save("", conv));
    CHECK(!timeline.save(path, lat::TickConverter(0)));
    CHECK(timeline.save(path, conv));
    {
        std::ifstream in(path);
        std::ostringstream out;
        out << in.rdbuf();
        const auto json = out.str();
        CHECK(json.find(R"("ticks_per_ns":2,"dropped":9,"names":["A","B","C"])") !=
              std::string::npos);
        CHECK(json.find("[\"100\",\"120\",\"170\"],\n[\"18446744073709551614\","
                        "\"18446744073709551615\",\"18446744073709551615\"]") != std::string::npos);
    }
    CHECK(std::remove(path) == 0);
#if defined(__linux__)
    CHECK(!timeline.save("/dev/full", conv));
#endif
    timeline.reset();
    CHECK(timeline.size() == 0 && timeline.dropped() == 0 && !timeline.point(0, 0));
    CHECK(timeline.begin_iteration() && timeline.mark("X") && timeline.mark("Y"));
    CHECK(timeline.mark("Z") && timeline.end_iteration());
    return 0;
}
