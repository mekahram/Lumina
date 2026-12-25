#pragma once
#include <string>

namespace lat::symbols {
void configure(bool hide_stdlib, const char* includes, const char* excludes);
std::string filtered_name(void* fn);
}  // namespace lat::symbols
