// lat/clock.hpp — Adım 1: taşınabilir, düşük maliyetli zaman ölçümü.
//
// Fikir: ölçüm yaparken "zaman" yerine CPU'nun sayaç değerini (tick) okuruz.
// Tick okumak ucuzdur (~birkaç ns); tick -> ns dönüşümünü ölçüm BİTTİKTEN
// sonra, sıcak yolun (hot path) dışında yaparız.
//
// Üç arka uç (backend) var, derleme zamanında seçilir:
//   x86-64 : rdtsc / rdtscp + lfence   (frekansı kalibre etmemiz gerekir)
//   ARM64  : cntvct_el0 + isb          (frekans cntfrq_el0'dan okunur, Apple Silicon dahil)
//   diğer  : std::chrono::steady_clock (tick = ns, kalibrasyon gerekmez)
//
// LAT_FORCE_CHRONO tanımlanırsa her platformda chrono kullanılır (test/kıyas için).
#pragma once

#include <chrono>
#include <cmath>
#include <limits>
#include <cstdint>
#include <thread>

#if !defined(LAT_FORCE_CHRONO) && (defined(__x86_64__) || defined(_M_X64))
#define LAT_CLOCK_X86 1
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
// Native MSVC ARM64 does not accept GNU inline assembly. Use steady_clock there.
#elif !defined(LAT_FORCE_CHRONO) && defined(__aarch64__) && !defined(_MSC_VER)
#define LAT_CLOCK_ARM64 1
#else
#define LAT_CLOCK_CHRONO 1
#endif

namespace lat {

using ticks_t = std::uint64_t;

// ---------------------------------------------------------------------------
// Clock: tick okuyan statik fonksiyonlar.
//
// Neden iki fonksiyon (start / stop)? Modern CPU'lar komutları sırasız
// (out-of-order) çalıştırır. Sayaç okumasını ölçtüğümüz kodun "etrafına"
// çivilemek için çit (fence) koyarız:
//
//   start(): lfence; rdtsc; lfence
//            -> önceki komutlar bitmeden okuma yapılmaz,
//               ölçülen kod okuma bitmeden başlamaz.
//   stop() : rdtscp; lfence
//            -> rdtscp önceki tüm komutların bitmesini bekler,
//               sonraki lfence, sonraki kodun öne kaymasını engeller.
// ---------------------------------------------------------------------------
struct Clock {
#if defined(LAT_CLOCK_X86)
    static constexpr const char* name = "x86 rdtsc";

    static inline ticks_t start() noexcept {
        _mm_lfence();
        ticks_t t = __rdtsc();
        _mm_lfence();
        return t;
    }
    static inline ticks_t stop() noexcept {
        unsigned aux;  // IA32_TSC_AUX: Linux'ta çekirdek (core) id'si
        ticks_t t = __rdtscp(&aux);
        _mm_lfence();
        return t;
    }
    // Ders notlarındaki "aux core-id kontrolü": iki okuma aynı çekirdekte mi?
    static inline ticks_t stop(unsigned& aux) noexcept {
        ticks_t t = __rdtscp(&aux);
        _mm_lfence();
        return t;
    }
    // Frekans donanımdan güvenilir okunamaz -> kalibrasyon gerekir.
    static constexpr bool needs_calibration = true;
    static double known_ticks_per_ns() noexcept { return 0.0; }

#elif defined(LAT_CLOCK_ARM64)
    static constexpr const char* name = "arm64 cntvct_el0";

    // isb: "instruction synchronization barrier" — x86'daki lfence'in
    // buradaki karşılığı; önceki komutlar tamamlanmadan sayaç okunmaz.
    // DİKKAT: komutları "\n\t" ile ayırıyoruz, ';' ile değil. Apple'ın arm64
    // assembler'ında ';' yorum başlatır — "isb; mrs ..." yazsaydık mrs sessizce
    // silinirdi! (Bunu derleyip disassembly'ye bakarak yakaladık.)
    static inline ticks_t read() noexcept {
        ticks_t t;
        asm volatile("isb\n\tmrs %0, cntvct_el0\n\tisb" : "=r"(t)::"memory");
        return t;
    }
    static inline ticks_t start() noexcept { return read(); }
    static inline ticks_t stop() noexcept { return read(); }
    static inline ticks_t stop(unsigned& aux) noexcept {
        aux = 0;
        return read();
    }

    // ARM'de sayaç frekansı bir sistem register'ında yazar (Apple M1/M2: 24 MHz,
    // M4: 1 GHz). Kalibrasyona gerek yok. Not: 24 MHz'de 1 tick ≈ 41.7 ns —
    // yani çok kısa kod parçaları için çözünürlük kaba kalır!
    static constexpr bool needs_calibration = false;
    static double known_ticks_per_ns() noexcept {
        ticks_t f;
        asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
        return static_cast<double>(f) / 1e9;
    }

#else
    static constexpr const char* name = "std::chrono::steady_clock";

    static inline ticks_t now() noexcept {
        auto d = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<ticks_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(d).count());
    }
    static inline ticks_t start() noexcept { return now(); }
    static inline ticks_t stop() noexcept { return now(); }
    static inline ticks_t stop(unsigned& aux) noexcept {
        aux = 0;
        return now();
    }

    static constexpr bool needs_calibration = false;
    static double known_ticks_per_ns() noexcept { return 1.0; }  // tick == ns
#endif
};

// ---------------------------------------------------------------------------
// TickConverter: tick <-> ns dönüşümü. Sıcak yolda KULLANMAYIN;
// ham tick'leri kaydedin, raporlarken çevirin.
// ---------------------------------------------------------------------------
class TickConverter {
public:
    explicit TickConverter(double ticks_per_ns) noexcept
        : ticks_per_ns_(ticks_per_ns > 0.0 && std::isfinite(ticks_per_ns) ? ticks_per_ns : 0.0),
          ns_per_tick_(ticks_per_ns_ > 0.0 ? 1.0 / ticks_per_ns_ : 0.0) {}

    double to_ns(ticks_t ticks) const noexcept { return static_cast<double>(ticks) * ns_per_tick_; }
    double to_ns(double ticks) const noexcept { return ticks * ns_per_tick_; }
    ticks_t from_ns(double ns) const noexcept {
        const double ticks = ns * ticks_per_ns_;
        if (!(ticks > 0.0)) return 0;
        constexpr auto limit = std::numeric_limits<ticks_t>::max();
        return ticks >= static_cast<double>(limit) ? limit : static_cast<ticks_t>(ticks);
    }

    double ticks_per_ns() const noexcept { return ticks_per_ns_; }
    double ghz() const noexcept { return ticks_per_ns_; }  // tick/ns == GHz

private:
    double ticks_per_ns_;
    double ns_per_tick_;
};

// ---------------------------------------------------------------------------
// calibrate(): x86 TSC frekansını steady_clock'a karşı ölçer.
//
// Yöntem: aynı anda (yaklaşık) hem tick hem ns oku, bir süre bekle, tekrar oku.
//   ticks_per_ns = Δtick / Δns
// Süre uzadıkça okuma anlarındaki küçük hataların etkisi azalır
// (100 ns hata / 100 ms = %0.0001). Sonuç: birkaç tekrarın medyanı.
//
// ARM64 ve chrono'da donanım/STL frekansı zaten bildiği için direkt döner.
// ---------------------------------------------------------------------------
inline TickConverter calibrate(std::chrono::milliseconds duration = std::chrono::milliseconds(100),
                               int rounds = 3) {
    if (!Clock::needs_calibration) return TickConverter(Clock::known_ticks_per_ns());

    using sc = std::chrono::steady_clock;
    double results[16];
    if (duration < std::chrono::milliseconds(1)) duration = std::chrono::milliseconds(1);
    if (rounds < 1) rounds = 1;
    if (rounds > 16) rounds = 16;

    for (int r = 0; r < rounds; ++r) {
        auto t0 = sc::now();
        ticks_t c0 = Clock::start();
        // Uyumak yerine meşgul bekleme (busy-wait): uyku sırasında thread
        // başka çekirdeğe taşınabilir, burada ise kontrol bizde kalır.
        while (sc::now() - t0 < duration) {
        }
        auto t1 = sc::now();
        ticks_t c1 = Clock::stop();
        double dns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        double dt = c1 >= c0 ? static_cast<double>(c1 - c0) : 0.0;
        results[r] = dns > 0.0 ? dt / dns : 0.0;
    }
    // küçük dizi için basit insertion sort + medyan
    for (int i = 1; i < rounds; ++i)
        for (int j = i; j > 0 && results[j] < results[j - 1]; --j) {
            double tmp = results[j];
            results[j] = results[j - 1];
            results[j - 1] = tmp;
        }
    return TickConverter(results[rounds / 2]);
}

}  // namespace lat
