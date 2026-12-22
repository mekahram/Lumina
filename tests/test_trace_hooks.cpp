#include <lat/instrument.hpp>
#include <fstream>
#include <sstream>

__attribute__((noinline)) int traced_leaf(int n) {
    return n + 1;
}
__attribute__((noinline)) int skipped_leaf(int n) {
    return n + 2;
}
namespace hidden {
__attribute__((noinline)) int wrapper(int n) {
    return traced_leaf(n) + 1;
}
}  // namespace hidden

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
    i = hidden::wrapper(i);
    lat::profiler::stop();
    if (!lat::profiler::save("hook-trace.json")) return 1;
    std::ifstream file("hook-trace.json");
    std::ostringstream s;
    s << file.rdbuf();
    // The visible child of a hidden root must be another root. The fifth
    // column is the exported depth, independent of sparse function slot IDs.
    const auto text = s.str();
    auto pos = text.rfind('[');
    for (int j = 0; j < 4 && pos != std::string::npos; ++j)
        pos = text.find(',', pos + 1);
    if (pos == std::string::npos || text.compare(pos, 3, ",0,") != 0) return 1;
    return i != 8 || text.find("hidden::wrapper") != std::string::npos ||
           text.find("\"incomplete\":0") == std::string::npos ||
           text.find("manual") == std::string::npos ||
           text.find("traced_leaf(int)") == std::string::npos ||
           text.find("skipped_leaf") != std::string::npos;
}
