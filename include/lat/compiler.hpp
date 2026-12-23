// lat/compiler.hpp — Adım 5: derleyiciyi "kandırma" araçları.
//
// Problem: optimizer çok akıllı. Şunu ölçtüğünü düşün:
//     auto t0 = start(); auto r = m.find(k); auto t1 = stop();
// r hiç kullanılmıyorsa derleyici find'ı tamamen SİLER, ölçüm ~0 ns çıkar.
// Ya da döngüden bağımsız bir hesabı döngü dışına taşır (hoisting).
//
// do_not_optimize(x): derleyiciye "x'in değeri burada GERÇEKTEN okunuyor"
//   der. Boş bir inline asm bloğu x'i girdi olarak alır; derleyici asm'nin
//   içini bilmediği için x'i hesaplamak zorunda kalır. Üretilen ek komut: 0.
// clobber_memory(): "bu noktada tüm bellek okunmuş/yazılmış olabilir" der;
//   bekleyen yazmaları belleğe yazdırır, bellekten okumaları önbelleğe
//   (register) almayı engeller.
//
// Bunlar CPU'ya değil sadece DERLEYİCİYE yönelik engeller. CPU tarafındaki
// sıralama için Clock'taki lfence/isb var.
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
// const referans: değer okunuyor (register ya da bellek, derleyici seçsin).
template <class T> inline void do_not_optimize(T const& value) {
    asm volatile("" : : "r,m"(value) : "memory");
}

// const olmayan referans: değer okunuyor VE değişmiş olabilir. Böylece
// derleyici bir sonraki turda eski değeri kullanıp hesabı atlayamaz.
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
