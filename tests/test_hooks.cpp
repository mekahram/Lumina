// This translation unit is not instrumented. Count actual calls to the
// compiler hooks from vector_probe.cpp before any symbols can be filtered.
#include <cstdio>
#include <cstring>
#include <vector>

int read_value(const std::vector<int>& values);

static int enters = 0;
static int exits = 0;

extern "C" void __cyg_profile_func_enter(void*, void*) {
    ++enters;
}
extern "C" void __cyg_profile_func_exit(void*, void*) {
    ++exits;
}

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const bool filtered = std::strcmp(argv[1], "ON") == 0;
    const std::vector<int> values{42};
    enters = exits = 0;
    const int value = read_value(values);
    std::printf("EXCLUDE_STDLIB=%s, entries=%d, exits=%d\n", argv[1], enters, exits);
    // Only read_value should remain with wrappers. At -O0 the control
    // must also instrument vector::at or its callees.
    if (value != 42 || enters != exits) return 1;
    return (filtered ? enters == 1 : enters > 1) ? 0 : 1;
}
