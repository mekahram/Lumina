// Compiler barriers for benchmark workloads. Clock supplies the CPU ordering fences.
#pragma once

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace lat {

#if defined(_MSC_VER) && !defined(__clang__)
namespace detail {
inline void use_char_pointer(char const volatile*) {}
}  // namespace detail

template <class T> inline void do_not_optimize(T const& value) {
    detail::use_char_pointer(&reinterpret_cast<char const volatile&>(value));
    _ReadWriteBarrier();
}
inline void clobber_memory() {
    _ReadWriteBarrier();
}

#else
// Require the compiler to materialize the input.
template <class T> inline void do_not_optimize(T const& value) {
    asm volatile("" : : "r,m"(value) : "memory");
}

// Model a possible write so the next iteration cannot reuse the old value.
template <class T> inline void do_not_optimize(T& value) {
#if defined(__clang__)
    asm volatile("" : "+r,m"(value) : : "memory");
#else
    asm volatile("" : "+m,r"(value) : : "memory");
#endif
}

inline void clobber_memory() {
    asm volatile("" : : : "memory");
}
#endif

}  // namespace lat
