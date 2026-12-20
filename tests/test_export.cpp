// Dosyaya aktarma testleri: CSV/JSON üretiliyor mu, isimler doğru kaçırılıyor mu?
#include <lat/lat.hpp>
#include <cstdio>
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

LAT_NOINLINE void work() { LAT_SCOPE("f(int, \"x\")"); }   // virgül ve tırnak içeren zor isim

int main() {
    for (int i = 0; i < 1000; ++i) work();

    const std::string csv = "lat_test_out.csv", json = "lat_test_out.json";
    CHECK(lat::profile_save(csv));
    CHECK(lat::profile_save(json));

    std::string c = slurp(csv);
    CHECK(c.rfind("# mode=scope", 0) == 0);
    CHECK(c.find("name,calls,total_ns,mean_ns,min_ns,p50_ns,p90_ns,p99_ns,p999_ns,p9999_ns,max_ns\n") != std::string::npos);
    CHECK(c.find("\"f(int, \"\"x\"\")\",1000,") != std::string::npos);   // CSV kaçışı

    std::string j = slurp(json);
    CHECK(j.find("\"mode\": \"scope\"") != std::string::npos);
    CHECK(j.find("\"name\": \"f(int, \\\"x\\\")\"") != std::string::npos);  // JSON kaçışı
    CHECK(j.find("\"calls\": 1000") != std::string::npos);
    CHECK(j.find("\"buckets\": [[") != std::string::npos);

    std::remove(csv.c_str());
    std::remove(json.c_str());
    if (failures == 0) std::printf("OK: export testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
