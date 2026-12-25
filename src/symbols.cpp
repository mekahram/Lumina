// Resolve and filter symbols only during report generation.
#include "symbols.hpp"
#include <lat/detail/platform.hpp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>
#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#define LAT_HAS_CXXABI 1
#endif

#if defined(LAT_PLATFORM_VXWORKS) && defined(_WRS_KERNEL) &&                                       \
    __has_include(<symLib.h>) && __has_include(<sysSymTbl.h>)
#include <vxWorks.h>
#include <symLib.h>
#include <sysSymTbl.h>
#define LAT_SYMBOL_VXWORKS_DKM 1
#elif __has_include(<dlfcn.h>)
#include <dlfcn.h>
#define LAT_SYMBOL_DLADDR 1
#endif

namespace lat::symbols {
namespace {
struct Filters {
    std::vector<std::string> includes, excludes;
};
bool g_exclude_stdlib = false;
Filters& filters() {
    // Static destructors may still request an automatic report.
    static auto* rules = new Filters;
    return *rules;
}

std::string sanitize_frame(std::string s) {
    for (char& c : s) {
        if (c == ';' || c == '\n' || c == '\r') c = '_';
    }
    return s;
}

// Find the qualified function name after a possible template return type.
// Ignore namespaces inside parameter lists and template arguments.
std::string_view qualified_name(std::string_view name) {
    std::size_t start = 0;
    int depth = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (!depth && (c == '(' || name.substr(i, 8) == "operator")) break;
        if (c == '<') ++depth;
        if (c == '>' && depth) --depth;
        if (!depth && (c == ' ' || c == '*' || c == '&')) start = i + 1;
    }
    return name.substr(start);
}

bool matches_namespace(std::string_view name, const std::vector<std::string>& rules) {
    for (const auto& prefix : rules)
        if (name.substr(0, prefix.size()) == prefix) return true;
    return false;
}

// Match the enclosing namespace in the Itanium ABI name so an application
// function taking std::string remains visible. St encodes std:: and the
// other substitutions below cover allocator, strings and stream classes.
bool stdlib_symbol(std::string_view name) {
    if (name.substr(0, 2) != "_Z") return false;
    name.remove_prefix(2);
    if (!name.empty() && name.front() == 'N') {
        name.remove_prefix(1);
        while (!name.empty() &&
               std::string_view("rVKRO").find(name.front()) != std::string_view::npos)
            name.remove_prefix(1);
    }
    return name.size() >= 2 && name[0] == 'S' &&
           std::string_view("tabsiod").find(name[1]) != std::string_view::npos;
}

std::string demangle_name(const char* raw) {
    if (g_exclude_stdlib && stdlib_symbol(raw)) return {};
#if defined(LAT_HAS_CXXABI)
    int status = 0;
    char* dem = abi::__cxa_demangle(raw, nullptr, nullptr, &status);
    std::string name = (status == 0 && dem) ? dem : raw;
    std::free(dem);
    return name;
#else
    return raw;
#endif
}

std::string symbol_name(void* fn) {
#if defined(LAT_SYMBOL_VXWORKS_DKM)
    SYMBOL_DESC desc{};
    desc.mask = SYM_FIND_BY_VALUE;
    desc.value = reinterpret_cast<SYM_VALUE>(fn);
    if (symFind(sysSymTbl, &desc) == OK && desc.name && desc.name[0] != '\0') {
        return demangle_name(desc.name);
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "?? 0x%llx",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(fn)));
    return buf;
#elif defined(LAT_SYMBOL_DLADDR)
    Dl_info info{};
    if (dladdr(fn, &info) && info.dli_sname) {
        return demangle_name(info.dli_sname);
    }
    // Preserve the module offset for offline symbolization with addr2line or atos.
    char buf[64];
    auto off =
        reinterpret_cast<std::uintptr_t>(fn) - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
    std::snprintf(buf, sizeof buf, "?? +0x%llx", static_cast<unsigned long long>(off));
    return buf;
#else
    // Without a symbol table, preserve the raw address for the offline symbolizer.
    char buf[64];
    std::snprintf(buf, sizeof buf, "?? 0x%llx",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(fn)));
    return buf;
#endif
}

}  // namespace

std::string filtered_name(void* fn) {
    auto& g = filters();
    auto name = sanitize_frame(symbol_name(fn));
    if (!g.includes.empty() || !g.excludes.empty()) {
        auto qualified = qualified_name(name);
        if ((!g.includes.empty() && !matches_namespace(qualified, g.includes)) ||
            matches_namespace(qualified, g.excludes))
            return {};
    }
    return name;
}

void configure(bool hide_stdlib, const char* includes, const char* excludes) {
    auto& g = filters();
    g_exclude_stdlib |= hide_stdlib;
    auto append = [](std::vector<std::string>& rules, std::string_view list) {
        while (!list.empty()) {
            auto pos = list.find(',');
            rules.emplace_back(std::string(list.substr(0, pos)) + "::");
            if (pos == std::string_view::npos) break;
            list.remove_prefix(pos + 1);
        }
    };
    append(g.includes, includes);
    append(g.excludes, excludes);
}
}  // namespace lat::symbols
