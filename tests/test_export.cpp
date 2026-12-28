// Dosyaya aktarma testleri: CSV/JSON üretiliyor mu, isimler doğru kaçırılıyor mu?
#include <lat/lat.hpp>
#include <clocale>
#include <cstdio>
#include <fstream>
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

LAT_NOINLINE void work() {
    LAT_SCOPE("f(int, \"x\")");
}  // virgül ve tırnak içeren zor isim

int main() {
    for (int i = 0; i < 1000; ++i)
        work();

    const std::string csv = "lat_test_out.csv", json = "lat_test_out.json";
    CHECK(lat::profile_save(csv));
    CHECK(lat::profile_save(json));

    std::string c = slurp(csv);
    CHECK(c.rfind("# mode=scope", 0) == 0);
    CHECK(c.find("name,calls,total_ns,mean_ns,min_ns,p50_ns,p90_ns,p99_ns,p999_ns,p9999_ns,max_ns,"
                 "raw_total_ns,") != std::string::npos);
    CHECK(c.find("\"f(int, \"\"x\"\")\",1000,") != std::string::npos);  // CSV kaçışı

    std::string j = slurp(json);
    CHECK(j.find("\"mode\": \"scope\"") != std::string::npos);
    CHECK(j.find("\"name\": \"f(int, \\\"x\\\")\"") != std::string::npos);  // JSON kaçışı
    CHECK(j.find("\"calls\": 1000") != std::string::npos);
    CHECK(j.find("\"buckets\": [[") != std::string::npos);

    // Vergi altında kalan birden çok kova JSON'da tek [0.00, toplam] girişinde birleşmeli.
    std::vector<lat::ProfileEntry> entries;
    auto h = std::make_unique<lat::Histogram<>>();
    h->record(2);
    h->record(5);
    h->record(8);
    h->record(20);
    entries.push_back({"clamped", std::move(h)});
    const std::string json2 = "lat_test_clamp.json";
    CHECK(lat::write_profile_json(entries, lat::TickConverter(1.0), 10,
                                  lat::ProfileMeta{"test", "mock", 1.0, 10.0}, json2.c_str()));
    std::string j2 = slurp(json2);
    CHECK(j2.find("\"buckets\": [[0.00, 3], [10.00, 1]]") != std::string::npos);

    CHECK(j2.find("\"total_ns\": 10.0,") != std::string::npos);
    CHECK(j2.find("\"mean_ns\": 2.50,") != std::string::npos);
    CHECK(lat::write_profile_csv(entries, lat::TickConverter(1.0), 10,
                                 lat::ProfileMeta{"test", "mock", 1.0, 10.0}, csv.c_str()));
    CHECK(slurp(csv).find("clamped,4,10.0,2.50,0.00,") != std::string::npos);

    lat::Histogram<> wide;
    wide.record(1);
    wide.record(1001);
    CHECK(lat::detail::fixed_total_ns(wide, lat::TickConverter(1.0), 1000) == 1.0);
    CHECK(lat::detail::fixed_total_ns(wide, lat::TickConverter(1.0), 1001) == 0.0);

    // A comma decimal separator must not change machine-readable files.
    const std::string previous = std::setlocale(LC_NUMERIC, nullptr);
    for (const char* locale : {"tr_TR.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8"}) {
        if (std::setlocale(LC_NUMERIC, locale)) break;
    }
    const lat::ProfileMeta meta{"test", "mock", 1.5, 10.0};
    const lat::TickConverter conv(1.0);
    CHECK(lat::write_profile_json(entries, conv, 0, meta, json.c_str()));
    CHECK(slurp(json).find("\"99.9\": 20.00") != std::string::npos);
    CHECK(lat::write_profile_csv(entries, conv, 0, meta, csv.c_str()));
    CHECK(slurp(csv).find("clamped,4,35.0,8.75,2.00,") != std::string::npos);
    lat::TimeSeries<> ts("test", conv, 1.25, 1);
    ts.record(100, 5);
    CHECK(lat::write_timeseries_json(ts, json.c_str()));
    CHECK(slurp(json).find("\"slice_ms\": 1.250") != std::string::npos);
    CHECK(std::setlocale(LC_NUMERIC, previous.c_str()) != nullptr);

    // All samples below the clock overhead should form a single zero bucket.
    entries.clear();
    auto short_calls = std::make_unique<lat::Histogram<>>();
    short_calls->record(2);
    short_calls->record(5);
    entries.push_back({"a\\b\nc\t\x01", std::move(short_calls), {2, 5}});
    entries.push_back({"empty", std::make_unique<lat::Histogram<>>()});
    const lat::ProfileMeta loss{"instrument", "mock", 1.0, 10.0, 2.0, 1, 2, 3};
    CHECK(lat::write_profile(entries, conv, 10, loss, json));
    const auto text = slurp(json);
    CHECK(text.find(R"("name": "a\\b\nc\t\u0001")") != std::string::npos);
    CHECK(text.find("\"buckets\": [[0.00, 2]]") != std::string::npos);
    CHECK(text.find("\"samples_ns\": [0.00, 0.00]") != std::string::npos);
    CHECK(text.find("\"buckets\": []") != std::string::npos);
    CHECK(lat::write_profile(entries, conv, 10, loss, csv));
    const auto table = slurp(csv);
    CHECK(table.find("rejected=1 dropped=2 dropped_stacks=3") != std::string::npos);
    CHECK(table.find("empty,0,0.0,0.00,0.00,") != std::string::npos);

    // A regular file cannot serve as a parent directory, even when running as root.
    CHECK(!lat::write_profile(entries, conv, 0, meta, csv + "/bad.csv"));
    CHECK(!lat::write_profile(entries, conv, 0, meta, csv + "/bad.json"));
    CHECK(!lat::write_timeseries_json(ts, csv + "/bad.json"));
    CHECK(slurp(csv) == table);

    // Mixed profiles leave the raw columns empty for legacy entries. A zero
    // interval must still yield a finite overhead ratio in both formats.
    lat::detail::ClassicSamples zero;
    zero.record({}, {0, 0, 0, 0});
    entries.insert(entries.begin(), zero.entry("zero"));
    CHECK(lat::write_profile_csv(entries, conv, 0, meta, csv.c_str()));
    const auto mixed = slurp(csv);
    CHECK(mixed.find(",0.000000\n") != std::string::npos);
    CHECK(mixed.find(",,,,,,,,,,\n") != std::string::npos);
    CHECK(lat::write_profile_json(entries, conv, 0, meta, json.c_str()));
    CHECK(slurp(json).find("\"overhead_ratio\": 0.000000") != std::string::npos);
    // A real device that opens successfully but fails on flush/close.
#if defined(__linux__)
    CHECK(!lat::write_profile_csv(entries, conv, 0, meta, "/dev/full"));
    CHECK(!lat::write_profile_json(entries, conv, 0, meta, "/dev/full"));
    CHECK(!lat::write_timeseries_json(ts, "/dev/full"));
#endif

    // Ranking is based on corrected totals. Truncation affects only display.
    auto long_name = std::string(50, 'x');
    auto slow = std::make_unique<lat::Histogram<>>();
    slow->record(30);
    entries.push_back({long_name, std::move(slow)});
    auto* out = std::tmpfile();
    CHECK(out);
    if (out) {
        lat::print_profile(entries, conv, 10, out, 1);
        std::rewind(out);
        char buf[1024]{};
        const auto n = std::fread(buf, 1, sizeof(buf), out);
        std::fclose(out);
        const std::string report(buf, n);
        CHECK(entries.front().name == long_name);
        CHECK(report.find(std::string(33, 'x') + "...") != std::string::npos);
        CHECK(report.find("3 satir daha") != std::string::npos);
        CHECK(report.find("empty") == std::string::npos);
    }

    std::remove(csv.c_str());
    std::remove(json.c_str());
    std::remove(json2.c_str());
    if (failures == 0) std::printf("OK: export testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
