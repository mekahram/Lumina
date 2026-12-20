// Adım 4 testleri (Mod B): -finstrument-functions çağrı sayımı, sembol çözümü, JSON çıktısı.
#include <lat/instrument.hpp>
#include <lat/lat.hpp>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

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
    for (int i = 0; i < 40; ++i) v = (v ^ (v >> 29)) * 6364136223846793005ULL;
    lat::do_not_optimize(v);
    return static_cast<int>(v & 0xFFFFULL);
}

LAT_NOINLINE int lat_test_parent(int x) {
    int a = lat_test_leaf(x);
    int b = lat_test_leaf(a);
    lat::do_not_optimize(b);
    return b;
}

int main() {
    int acc = 0;
    for (int i = 0; i < 500; ++i) acc += lat_test_parent(i);
    lat::do_not_optimize(acc);

    const std::string json = "lat_test_instr.json";
    const std::string folded = "lat_test_instr.folded";
    setenv("LAT_OUTPUT", json.c_str(), 1);
    setenv("LAT_FLAMEGRAPH", folded.c_str(), 1);
    setenv("LAT_INSTRUMENT_QUIET", "1", 1);

    std::FILE* sink = std::fopen("/dev/null", "w");
    lat::instrument_report(sink ? sink : stderr);
    // İkinci çağrı no-op olmalı (g_reported koruması).
    lat::instrument_report(sink ? sink : stderr);
    if (sink) std::fclose(sink);

    std::string j = slurp(json);
    CHECK(j.find("\"mode\": \"instrument\"") != std::string::npos);
    CHECK(j.find("\"hook_tax_ns\":") != std::string::npos);
    CHECK(j.find("lat_test_parent") != std::string::npos);
    CHECK(j.find("lat_test_leaf") != std::string::npos);

    // Çağrı sayıları JSON'da ilgili fonksiyonun hemen ardından gelmeli.
    auto pos_parent = j.find("lat_test_parent");
    CHECK(pos_parent != std::string::npos &&
          j.find("\"calls\": 500", pos_parent) != std::string::npos);
    auto pos_leaf = j.find("lat_test_leaf");
    CHECK(pos_leaf != std::string::npos &&
          j.find("\"calls\": 1000", pos_leaf) != std::string::npos);

    // Flame Graph (.folded): parent;leaf yığın hiyerarşisi üretilmiş olmalı.
    std::string f = slurp(folded);
    auto pos_fg = f.find("lat_test_parent");
    CHECK(pos_fg != std::string::npos);
    CHECK(f.find("lat_test_leaf", pos_fg) != std::string::npos);
    CHECK(f.find(';') != std::string::npos);

    std::remove(json.c_str());
    std::remove(folded.c_str());
    if (failures == 0) std::printf("OK: instrument testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
