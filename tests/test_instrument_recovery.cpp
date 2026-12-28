// Exercise classic compiler-hook recovery without relying on compiler-specific
// exception unwinding, inlining, symbol names or timing thresholds.
#include <lat/instrument.hpp>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

extern "C" void __cyg_profile_func_enter(void*, void*);
extern "C" void __cyg_profile_func_exit(void*, void*);

static char ids[4];
__attribute__((noinline)) static void nested(unsigned depth) {
    __cyg_profile_func_enter(ids, nullptr);
    if (depth > 1) nested(depth - 1);
    __cyg_profile_func_exit(ids, nullptr);
}

__attribute__((noinline)) static void interrupted() {
    __cyg_profile_func_enter(ids + 1, nullptr);
    __cyg_profile_func_exit(ids + 2, nullptr);  // Unknown exit must leave the stack intact.
    // Missing normal exit. The caller's exit will discard this frame.
}

int main() {
    __cyg_profile_func_exit(ids, nullptr);
    nested(1026);  // 1024 retained, two overflowed.
    __cyg_profile_func_enter(ids + 3, nullptr);
    interrupted();
    __cyg_profile_func_exit(ids + 3, nullptr);
    nested(1);
    if (setenv("LAT_OUTPUT", "recovery.json", 1) ||
        setenv("LAT_FLAMEGRAPH", "recovery.json/file", 1))
        return 1;
    lat::instrument_report();
    std::ifstream in("recovery.json");
    std::ostringstream buffer;
    buffer << in.rdbuf();
    in.close();
    std::remove("recovery.json");
    const auto s = buffer.str();
    if (s.find("\"dropped\": 4,") == std::string::npos ||
        s.find("\"calls\": 1025,") == std::string::npos ||
        s.find("\"child_calls\": 1023,") == std::string::npos ||
        s.find("\"calls\": 1,") == std::string::npos) {
        std::fprintf(stderr, "%s\n", s.substr(0, 400).c_str());
        return 1;
    }
    return 0;
}
