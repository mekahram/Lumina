// Zaman serisi (TimeSeries) birim testleri: dilimleme, taşma koruması, JSON çıktısı.
#include <lat/lat.hpp>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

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

int main() {
    // Deterministik sentetik saat: 1 tick = 1 ns (1 GHz).
    lat::TickConverter conv(1.0);
    lat::Overhead ov{10, 12, 20};

    // Dilim = 1 ms = 1_000_000 tick, max 4 dilim.
    lat::TimeSeries<> ts("sentetik", conv, 1.0, 4, ov);
    ts.start(1000);

    // Dilim 0: 100 ns (vergi sonrası 90 ns) x 3
    ts.record(1000 + 100000, 100);
    ts.record(1000 + 200000, 100);
    ts.record(1000 + 500000, 100);

    // Dilim 2 (dilim 1 boş kalmalı): 5000 ns (vergi sonrası 4990 ns)
    ts.record(1000 + 2500000, 5000);

    // Dilim 5 (max_slices=4 dışında -> dropped sayılmalı)
    ts.record(1000 + 5500000, 200);

    CHECK(ts.slice_count() == 3);
    CHECK(ts.total_calls() == 4);
    CHECK(ts.dropped() == 1);
    CHECK(ts.slice(0).count() == 3);
    CHECK(ts.slice(1).count() == 0);
    CHECK(ts.slice(2).count() == 1);
    CHECK(ts.slice(0).min() == 90);
    CHECK(ts.slice(2).min() == 4990);

    const std::string json = "lat_test_ts.json";
    CHECK(lat::write_timeseries_json(ts, json));
    std::string j = slurp(json);
    CHECK(j.find("\"mode\": \"timeseries\"") != std::string::npos);
    CHECK(j.find("\"name\": \"sentetik\"") != std::string::npos);
    CHECK(j.find("\"slice_ms\": 1.000") != std::string::npos);
    CHECK(j.find("\"dropped\": 1") != std::string::npos);
    CHECK(j.find("\"t_ms\": 2.000") != std::string::npos);
    lat::TimeSeries<> fine("fine", conv, 0.0001, 3);
    for (auto i : {0, 100, 200})
        fine.record(i, 1);
    CHECK(lat::write_timeseries_json(fine, json));
    j = slurp(json);
    CHECK(j.find("\"slice_ms\": 0.000100") != std::string::npos);
    CHECK(j.find("\"t_ms\": 0.000200") != std::string::npos);
    lat::TimeSeries<> coarse("coarse", lat::TickConverter(0.01), 0.00001, 3);
    CHECK(coarse.slice_ms() == 0.0001);
    std::remove(json.c_str());

    lat::TimeSeries<> invalid("invalid", conv, std::numeric_limits<double>::infinity(), 1);
    CHECK(invalid.slice_ms() == 50.0);
    invalid.start(0);
    invalid.record(std::numeric_limits<lat::ticks_t>::max(), 10);
    CHECK(invalid.dropped() == 1 && invalid.total_calls() == 0);
    lat::TimeSeries<> minimal("minimal", lat::TickConverter(0), -1, 0);
    CHECK(minimal.slice_ms() == 50.0 && minimal.max_slices() == 1);
    minimal.start(10);
    minimal.record(9, 3);
    minimal.record(11, 4);
    CHECK(minimal.slice(0).min() == 3 && minimal.total_calls() == 1 && minimal.dropped() == 1);

    ts.reset();
    CHECK(ts.slice_count() == 0 && ts.total_calls() == 0 && ts.dropped() == 0);

    if (failures == 0) std::printf("OK: timeseries testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
