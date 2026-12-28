// Feed dladdr results into the real demangler and namespace filter.
#include "../src/symbols.hpp"
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #x);                         \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

static char module[8];
static const char* symbol = nullptr;
extern "C" int __wrap_dladdr(const void* address, Dl_info* info) {
    if (!address) return 0;
    info->dli_fbase = module;
    info->dli_sname = symbol;
    return 1;
}
static std::string resolve(const char* raw) {
    symbol = raw;
    return lat::symbols::filtered_name(module + 3);
}
int main() {
    using lat::symbols::configure;
    CHECK(lat::symbols::filtered_name(nullptr) == "?? +0x0");
    CHECK(resolve(nullptr) == "?? +0x3");
    CHECK(resolve("custom;sym\r\nname") == "custom_sym__name");
    CHECK(resolve("_ZN6engine3runEv") == "engine::run()");
    configure(true, "", "");
    for (auto raw : {"_ZSt4swapv", "_ZNKSt6vectorIiSaIiEE4sizeEv", "_ZNKRSt6vectorIiSaIiEE4sizeEv",
                     "_ZNSsD1Ev"})
        CHECK(resolve(raw).empty());
    for (auto raw : {"_Z", "_ZN", "_ZNS", "_ZNSx", "_ZNK", "run"})
        CHECK(resolve(raw) == raw);
    configure(false, "engine,trading", "engine::hidden,engine::impl");
    for (auto raw : {"engine::hidden::run()", "engine::impl::call()", "engine_extra::bad()",
                     "other::run(engine::Order)", "std::vector<engine::Order> other::make()"})
        CHECK(resolve(raw).empty());
    for (auto raw : {"engine::operator<<(int)", "int*engine::make<int>()",
                     "const int&trading::get()", "engine::run(std::vector<int>)",
                     "std::pair<int, double> engine::create<int>()", "engine::flag"})
        CHECK(resolve(raw) == raw);
}
