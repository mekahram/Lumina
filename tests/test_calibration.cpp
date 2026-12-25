// Exercise the production hooks directly for an exact, optimizer-independent path count.
#include <lat/instrument.hpp>
#include <cstdlib>
#include <fstream>
#include <sstream>

extern "C" void __cyg_profile_func_enter(void*, void*);
extern "C" void __cyg_profile_func_exit(void*, void*);

static char nodes[2];
__attribute__((noinline)) static void tree(int depth, int index) {
    auto* fn = &nodes[index];
    __cyg_profile_func_enter(fn, nullptr);
    if (depth) {
        tree(depth - 1, 0);
        tree(depth - 1, 1);
    }
    __cyg_profile_func_exit(fn, nullptr);
}

int main() {
    // 8191 distinct paths, of which 4096 fit. The synthetic calibration must add none.
    tree(12, 0);
    setenv("LAT_OUTPUT", "calibration.json", 1);
    lat::instrument_report();
    std::ifstream file("calibration.json");
    std::ostringstream data;
    data << file.rdbuf();
    return data.str().find("\"dropped_stacks\": 4095,") == std::string::npos ||
           data.str().find("\"dropped\": 0,") == std::string::npos;
}
