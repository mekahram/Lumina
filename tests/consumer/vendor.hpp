#pragma once
#include <lat/scope.hpp>

LAT_NOINLINE int vendor_call(int value) {
    return value + 1;
}
