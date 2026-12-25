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

__attribute__((noinline)) void fail_call() {
    throw 1;
}

__attribute__((noinline)) int recover_call(int value) {
    try {
        fail_call();
    } catch (int) {
        return traced_leaf(value);
    }
    return value;
}

// No intermediate returning caller between exceptions. Exceed the default depth.
__attribute__((noinline)) int catch_loop(int n) {
    volatile int value = 0;
    for (int i = 0; i < n; ++i) {
        try {
            fail_call();
        } catch (int) {
        }
        value = traced_leaf(value);
    }
    return value;
}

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
    const bool bad = i != 8 || text.find("hidden::wrapper") != std::string::npos ||
                     text.find("\"incomplete\":0") == std::string::npos ||
                     text.find("manual") == std::string::npos ||
                     text.find("traced_leaf(int)") == std::string::npos ||
                     text.find("skipped_leaf") != std::string::npos;
    if (bad || !lat::profiler::start()) return 1;
    for (int n = 0; n < 100; ++n)
        i = recover_call(i);
    i = traced_leaf(i);
    if (catch_loop(100) != 100) return 1;
    lat::profiler::stop();
    if (!lat::profiler::save("recovered.json")) return 1;
    std::ifstream recovered("recovered.json");
    std::ostringstream output;
    output << recovered.rdbuf();
    const auto json = output.str();
    auto count = [&](const std::string& name, int expected) {
        auto begin = json.find("\"name\":\"" + name + "(int)\"");
        return begin != std::string::npos &&
               json.find("\"calls\":" + std::to_string(expected) + ",", begin) <
                   json.find('}', begin);
    };
    return i != 109 || !count("traced_leaf", 201) || !count("catch_loop", 1) ||
           !count("recover_call", 100) || json.find("\"overflow\":0") == std::string::npos;
}
