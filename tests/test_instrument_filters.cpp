// Exercise the CMake-generated namespace filters with the consumer workload.
#include <lat/instrument.hpp>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

int run_workload();

namespace engine {
template <class T> __attribute__((noinline)) std::array<T, 2> quote(const std::array<T, 2>& input) {
    return input;
}
}  // namespace engine

static std::string read_report(const char* path) {
    std::ifstream file(path);
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
}

int main() {
    for (auto path : {"filtered.json", "filtered.csv", "filtered.folded"})
        std::remove(path);
    if (setenv("LAT_OUTPUT", ",filtered.json,,filtered.csv,", 1) ||
        setenv("LAT_FLAMEGRAPH", "filtered.folded", 1))
        return 1;
    if (run_workload() != 0) return 1;
    const std::array<int, 2> input{11, 12};
    if (engine::quote(input) != input) return 1;
    lat::instrument_report();

    const auto json = read_report("filtered.json");
    const auto csv = read_report("filtered.csv");
    const auto folded = read_report("filtered.folded");
    for (const auto* report : {&json, &csv, &folded}) {
        if (report->empty()) return 1;
        for (const auto* hidden : {"engine::detail::", "engine_extra::", "fmt::", "vendor_call",
                                   "process_values", "run_workload"})
            if (report->find(hidden) != std::string::npos) {
                std::fprintf(stderr, "Excluded symbol in report: %s\n", hidden);
                return 1;
            }
    }
    // A namespace in a parameter or return type must not hide an application function.
    for (const auto* report : {&json, &csv}) {
        for (const auto* visible :
             {"engine::run(int)", "trading::price<int>", "engine::quote<int>"})
            if (report->find(visible) == std::string::npos) {
                std::fprintf(stderr, "Missing symbol in report: %s\n", visible);
                return 1;
            }
    }
    if (csv.find("engine::run(int),100,") == std::string::npos) return 1;
    // The excluded intermediate frame must not split the visible path.
    const auto parent = folded.find("engine::run(int);");
    if (parent == std::string::npos ||
        folded.find("trading::price<int>", parent) >= folded.find('\n', parent))
        return 1;
    return 0;
}
