#include <lat/lat.hpp>
LAT_NOINLINE int work(int x) { LAT_FUNCTION(); lat::do_not_optimize(x); return x + 1; }
int main() { for (int i = 0; i < 100; ++i) work(i); return 0; }
