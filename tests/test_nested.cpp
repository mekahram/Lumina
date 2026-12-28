// Regression tests use synthetic ticks so scheduling and timer resolution do not affect the math.
#include <lat/scope.hpp>
#include <cstdio>
#include <limits>
#include <thread>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #expr);                      \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

static void work() {
    LAT_SCOPE("outer");
    for (int i = 0; i < 10; ++i) {
        LAT_SCOPE("middle");
        { LAT_SCOPE("leaf"); }
    }
}

int main() {
    using lat::detail::NestedTiming;
    const auto leaf = NestedTiming{}.finish(110, 10);
    CHECK(leaf.raw == 110 && leaf.corrected == 100 && leaf.self == 100);
    NestedTiming ten;
    for (int i = 0; i < 10; ++i)
        ten.add_child(leaf, 140, 0);
    const auto batch = ten.finish(1910, 10);
    CHECK(batch.raw_self == 810 && batch.self == 500 && batch.corrected == 1500);
    CHECK(ten.children == 10 && ten.descendants == 10);

    NestedTiming middle;
    middle.add_child(leaf, 140, 0);
    const auto inner = middle.finish(190, 10);
    CHECK(inner.self == 40 && inner.corrected == 140);
    NestedTiming outer;
    outer.add_child(inner, 220, middle.descendants);
    outer.add_child(leaf, 140, 0);
    const auto result = outer.finish(420, 10);
    CHECK(outer.children == 2 && outer.descendants == 3);
    CHECK(result.raw_self == 120 && result.self == 50 && result.corrected == 290);
    CHECK(outer.finish(20, 10).corrected == 20);
    CHECK(NestedTiming::difference(1, 2) == 0);
    CHECK(NestedTiming{}.finish(2, 10).corrected == 0);
    NestedTiming invalid;
    invalid.add_child(leaf, std::numeric_limits<lat::ticks_t>::max(), 0);
    invalid.add_child(leaf, 140, 0);
    CHECK(invalid.finish(1000, 10).self == 0);

    // All raw durations are identical. Subtracting one average tax from
    // percentiles would collapse four distinct corrected ranks into one.
    auto hist = std::make_unique<lat::detail::ClassicSamples>();
    for (int i = 0; i < 1000; ++i) {
        NestedTiming frame;
        const int calls = i < 500 ? 6 : i < 990 ? 4 : i < 999 ? 2 : 0;
        for (int j = 0; j < calls; ++j)
            frame.add_child(NestedTiming{}.finish(20, 10), 30, 0);
        hist->record(frame, frame.finish(230, 10));
    }
    const auto entry = hist->entry("variable");
    CHECK(entry.raw->min() == 230 && entry.raw->max() == 230);
    CHECK(entry.hist->percentile(50) == 100);
    CHECK(entry.hist->percentile(99) == 140);
    CHECK(entry.hist->percentile(99.9) == 180);
    CHECK(entry.hist->max() == 220);
    hist->reset();
    CHECK(hist->raw.count() == 0 && hist->corrected.count() == 0 && hist->totals.children == 0);

    work();
    std::thread(work).join();
    const auto entries = lat::detail::ScopeRegistry::get().collect();
    CHECK(entries.size() == 3);
    for (const auto& e : entries) {
        CHECK(e.raw && e.raw->count() == e.hist->count());
        CHECK(e.hist->total() <= e.raw->total());
        CHECK(e.timing.self <= e.hist->total());
        CHECK(e.timing.children == (e.name == "leaf" ? 0u : 20u));
        CHECK(e.timing.descendants == (e.name == "outer" ? 40u : e.timing.children));
    }
    lat::profile_reset();
    CHECK(lat::detail::ScopeRegistry::get().collect().empty());
    const auto slot = lat::detail::ScopeRegistry::get().slot_for("overlap");
    auto first = std::make_unique<lat::ScopeTimer>(slot);
    auto second = std::make_unique<lat::ScopeTimer>(slot);
    auto third = std::make_unique<lat::ScopeTimer>(slot);
    first.reset();
    third.reset();
    second.reset();
    const auto overlap = lat::detail::ScopeRegistry::get().collect();
    CHECK(overlap.size() == 1 && overlap[0].hist->count() == 3);
    CHECK(overlap[0].timing.children == 1);
    return 0;
}
