// Exercise classic compiler-hook recovery without relying on compiler-specific
// exception unwinding, inlining, symbol names or timing thresholds.
#include <lat/instrument.hpp>
#include "../src/paged_histogram.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

extern "C" void __cyg_profile_func_enter(void*, void*);
extern "C" void __cyg_profile_func_exit(void*, void*);

static char ids[4];
__attribute__((noinline)) static void nested(unsigned depth) {
    __cyg_profile_func_enter(ids, nullptr);
    if (depth > 1) nested(depth - 1);
    __cyg_profile_func_exit(ids, nullptr);
}

__attribute__((noinline)) static void interrupted() {
    __cyg_profile_func_enter(ids + 1, nullptr);
    __cyg_profile_func_exit(ids + 2, nullptr);  // Unknown exit must leave the stack intact.
    // Missing normal exit. The caller's exit will discard this frame.
}

static bool check_pages() {
    using Dense = lat::Histogram<>;
    lat::detail::PagedHistogram first, second;
    if (first.page_bytes()) return false;
    auto reference = std::make_unique<Dense>();
    auto actual = std::make_unique<Dense>();
    for (std::uint64_t v : {0, 1, 127, 1}) {
        first.record(v);
        reference->record(v);
    }
    if (first.page_bytes() != Dense::kSubCount * sizeof(std::uint64_t)) return false;
    for (std::size_t i = 0; i < Dense::kBucketCount; ++i) {
        const auto v = Dense::highest_of(i);
        second.record(v);
        reference->record(v);
    }
    first.merge_into(*actual);
    second.merge_into(*actual);
    for (std::size_t i = 0; i < Dense::kBucketCount; ++i)
        if (actual->count_at_index(i) != reference->count_at_index(i)) return false;
    return actual->total() == reference->total() && actual->count() == reference->count() &&
           actual->min() == reference->min() && actual->max() == reference->max();
}

int main() {
    if (!check_pages()) return 1;
    __cyg_profile_func_exit(ids, nullptr);
    nested(1026);  // 1024 retained, two overflowed.
    __cyg_profile_func_enter(ids + 3, nullptr);
    interrupted();
    __cyg_profile_func_exit(ids + 3, nullptr);
    nested(1);
    // One sample per symbol needs just one page per histogram.
    const auto before = lat::instrument_storage().storage_bytes;
    static char functions[32];
    for (auto& fn : functions) {
        __cyg_profile_func_enter(&fn, nullptr);
        __cyg_profile_func_exit(&fn, nullptr);
    }
    const auto growth = lat::instrument_storage().storage_bytes - before;
    if (growth < 32 * 2048 || growth > 32 * 4096) return 1;
    if (setenv("LAT_OUTPUT", "recovery.json", 1) ||
        setenv("LAT_FLAMEGRAPH", "recovery.json/file", 1))
        return 1;
    lat::instrument_report();
    std::ifstream in("recovery.json");
    std::ostringstream buffer;
    buffer << in.rdbuf();
    in.close();
    std::remove("recovery.json");
    const auto s = buffer.str();
    if (s.find("\"dropped\": 4,") == std::string::npos ||
        s.find("\"calls\": 1025,") == std::string::npos ||
        s.find("\"child_calls\": 1023,") == std::string::npos ||
        s.find("\"calls\": 1,") == std::string::npos) {
        std::fprintf(stderr, "%s\n", s.substr(0, 400).c_str());
        return 1;
    }
    return 0;
}
