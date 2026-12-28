// Adım 4 testleri (Mod B): -finstrument-functions çağrı sayımı, sembol çözümü, JSON çıktısı.
#include <lat/instrument.hpp>
#include <lat/lat.hpp>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

static int failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                            \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

static std::string slurp(const std::string& path) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Dış bağlantılı + noinline: dladdr sembol adını bulabilsin ve derleyici inline etmesin.
// Kısa bir bağımlı zincir: kaba saatlerde bile (24 MHz) self_ticks > 0 olsun.
LAT_NOINLINE int lat_test_leaf(int x) {
    std::uint64_t v = static_cast<std::uint64_t>(x) + 1ULL;
    lat::do_not_optimize(v);
    for (int i = 0; i < 40; ++i)
        v = (v ^ (v >> 29)) * 6364136223846793005ULL;
    lat::do_not_optimize(v);
    return static_cast<int>(v & 0xFFFFULL);
}

LAT_NOINLINE int lat_test_parent(int x) {
    int a = lat_test_leaf(x);
    int b = lat_test_leaf(a);
    lat::do_not_optimize(b);
    return b;
}

LAT_NOINLINE void lat_test_throw() {
    throw 1;
}
LAT_NOINLINE int lat_test_catch(int n) {
    try {
        lat_test_throw();
    } catch (int) {
        return n + 1;
    }
    return n;
}

LAT_NOINLINE int lat_after_throw(int n) {
    return n + 1;
}
LAT_NOINLINE int lat_nested_ten(int n) {
    volatile int v = n;
    for (int i = 0; i < 10; ++i)
        v = lat_after_throw(v);
    return v;
}
LAT_NOINLINE int lat_catch_loop(int count) {
    volatile int n = 0;
    for (int i = 0; i < count; ++i) {
        try {
            lat_test_throw();
        } catch (int) {
        }
        n = lat_after_throw(n);
    }
    return n;
}

int main() {
#if defined(__linux__)
    // The Mode B entry hook for main runs before the first statement here.
    if (const char* pin = std::getenv("LAT_PIN_CPU"); pin && std::string(pin) == "current") {
        cpu_set_t allowed;
        CPU_ZERO(&allowed);
        CHECK(pthread_getaffinity_np(pthread_self(), sizeof(allowed), &allowed) == 0);
        CHECK(CPU_COUNT(&allowed) == 1);
    }
#endif
    CHECK(lat_nested_ten(0) == 10);
    CHECK(lat_catch_loop(1100) == 1100);
    int acc = 0;
    for (int i = 0; i < 1100; ++i)
        acc = lat_test_catch(acc);
    CHECK(acc == 1100);
    for (int i = 0; i < 500; ++i)
        acc += lat_test_parent(i);
    lat::do_not_optimize(acc);

    for (int i = 0; i < 64; ++i)
        std::thread([i] { lat_test_parent(i); }).join();
    const auto stats = lat::instrument_storage();
    CHECK(stats.active_threads == 1 && stats.storage_bytes > 0);
#ifdef LAT_TEST_SINGLE_SLOT
    CHECK(stats.retained_slots == 1 && stats.rejected_threads == 64);
    constexpr int parents = 500;
#else
    CHECK(stats.retained_slots == 2 && stats.rejected_threads == 0);
    constexpr int parents = 564;
#endif
    const std::string json = "lat_test_instr.json";
    const std::string folded = "lat_test_instr.folded";
    setenv("LAT_OUTPUT", json.c_str(), 1);
    setenv("LAT_FLAMEGRAPH", folded.c_str(), 1);
    setenv("LAT_INSTRUMENT_QUIET", "1", 1);

    // A fresh sink makes a second, unintended report observable.
    std::FILE* sink = std::tmpfile();
    CHECK(sink != nullptr);
    lat::instrument_report(sink ? sink : stderr);
    const auto bytes = sink ? std::ftell(sink) : 0;
    CHECK(bytes > 0);
    lat::instrument_report(sink ? sink : stderr);
    if (sink) {
        CHECK(std::ftell(sink) == bytes);
        std::fclose(sink);
    }

    std::string j = slurp(json);
    CHECK(j.find("\"mode\": \"instrument\"") != std::string::npos);
    CHECK(j.find("\"hook_tax_ns\":") != std::string::npos);
    // Match the complete count in this entry, not a prefix or a later function.
    auto has_count = [&](const std::string& name, int expected) {
        const auto pos = j.find("\"name\": \"" + name + "(int)\"");
        if (pos == std::string::npos) return false;
        const auto calls = j.find("\"calls\": ", pos);
        return calls < j.find('}', pos) && j.compare(calls, j.find(',', calls) - calls,
                                                     "\"calls\": " + std::to_string(expected)) == 0;
    };
    CHECK(has_count("lat_after_throw", 1110));
    const auto pos = j.find("\"name\": \"lat_nested_ten(int)\"");
    CHECK(pos != std::string::npos);
    if (pos != std::string::npos) {
        const auto entry = j.substr(pos, j.find("\"name\":", pos + 1) - pos);
        CHECK(entry.find("\"child_calls\": 10,") != std::string::npos);
        CHECK(entry.find("\"descendant_calls\": 10,") != std::string::npos);
        CHECK(entry.find("\"instrumentation_overhead_ns\":") != std::string::npos);
        CHECK(entry.find("\"raw\": {") != std::string::npos);
    }
    CHECK(has_count("lat_catch_loop", 1));
    CHECK(j.find("\"rejected\": " + std::to_string(stats.rejected_threads) + ",") !=
          std::string::npos);
    CHECK(has_count("lat_test_catch", 1100));
    CHECK(has_count("lat_test_parent", parents));
    CHECK(has_count("lat_test_leaf", 2 * parents));
    CHECK(!has_count("lat_test_parent", 50));
    CHECK(!has_count("lat_test_parent", 1000));

    // Both names must appear as adjacent frames on the same stack.
    const std::string f = slurp(folded);
    CHECK(f.find("lat_test_parent(int);lat_test_leaf(int)") != std::string::npos);

    std::remove(json.c_str());
    std::remove(folded.c_str());
    if (failures == 0) std::printf("OK: instrument testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
