#include <lat/instrument.hpp>
#include <fstream>
#include <sstream>

__attribute__((noinline)) int traced_leaf(int n) { return n + 1; }
__attribute__((noinline)) int skipped_leaf(int n) { return n + 2; }
int main() {
    if (!lat::profiler::start()) return 1;
    volatile int i = 2;
    {
        LAT_SCOPE_BUDGET("manual", std::chrono::microseconds(1));
        i = traced_leaf(i);
    }
    lat::profiler::pause();
    i = skipped_leaf(i);
    lat::profiler::resume();
    i = traced_leaf(i);
    lat::profiler::stop();
    if (!lat::profiler::save("hook-trace.json")) return 1;
    std::ifstream file("hook-trace.json");
    std::ostringstream s;
    s << file.rdbuf();
    return i != 6 || s.str().find("\"incomplete\":0") == std::string::npos ||
           s.str().find("manual") == std::string::npos || s.str().find("traced_leaf(int)") == std::string::npos ||
           s.str().find("skipped_leaf") != std::string::npos;
}
