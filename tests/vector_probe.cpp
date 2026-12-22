#include <vector>

__attribute__((noinline)) int read_value(const std::vector<int>& values) {
    return values.at(0);
}
