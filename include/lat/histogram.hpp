// lat/histogram.hpp — Adım 2: sabit bellekli, log-lineer histogram.
//
// Problem: 10 milyon ölçümü std::vector'e koyup sonra sort etmek
//   (1) sıcak yolda bellek ayırır (vector büyürken realloc = latency sıçraması),
//   (2) bellek tüketimi ölçüm sayısıyla büyür.
// Çözüm (HdrHistogram fikri): değerleri KOVALARA (bucket) say.
//   Bellek sabit, record() birkaç komut, ama hassasiyet sınırlı.
//
// Kova düzeni ("log-lineer"), S = SubBucketBits:
//   - 0 .. 2^S-1 arası her değerin kendi kovası var (birebir, hatasız).
//   - Sonra her 2'nin kuvveti aralığı [2^m, 2^(m+1)) eşit 2^S parçaya bölünür.
//     Yani kova genişliği değerle orantılı büyür -> GÖRELİ hata sabit kalır:
//       hata <= 1 / 2^S      (S=7 -> %0.78, S=10 -> %0.1)
//   Latency için mantıklı: 20 ns'de 1 ns fark önemli, 2 ms'de 1 ns önemsiz.
//
// Bellek: (65 - S) * 2^S sayaç * 8 bayt.  S=7 -> 7424 kova ≈ 58 KB.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#if defined(_MSC_VER) && !defined(__clang__)
  #include <intrin.h>
#endif

namespace lat {

namespace detail {
// En anlamlı 1 bitin konumu (v > 0 olmalı). C++20'de std::bit_width(v)-1.
inline unsigned msb_index(std::uint64_t v) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long idx;
    _BitScanReverse64(&idx, v);
    return static_cast<unsigned>(idx);
#else
    return 63u - static_cast<unsigned>(__builtin_clzll(v));
#endif
}
}  // namespace detail

template <unsigned SubBucketBits = 7>
class Histogram {
    static_assert(SubBucketBits >= 1 && SubBucketBits <= 16, "SubBucketBits 1..16 olmalı");

public:
    static constexpr unsigned kS = SubBucketBits;
    static constexpr std::uint64_t kSubCount = std::uint64_t{1} << kS;   // kova/oktav
    static constexpr std::size_t kBucketCount = (65 - kS) * kSubCount;
    static constexpr double kMaxRelativeError = 1.0 / static_cast<double>(kSubCount);

    // --- Sıcak yol --------------------------------------------------------
    // Dallanma az, bölme yok, bellek ayırma yok: sadece bit işlemleri + 1 artırma.
    void record(std::uint64_t v) noexcept { record_n(v, 1); }

    void record_n(std::uint64_t v, std::uint64_t n) noexcept {
        if (n == 0) return;
        counts_[index_of(v)] += n;
        count_ += n;
        sum_ += v * n;            // ortalama için (taşma: ~584 yıl ns; dert değil)
        if (v < min_) min_ = v;
        if (v > max_) max_ = v;
    }

    // Coordinated omission için SONRADAN düzeltme (HdrHistogram'daki
    // recordValueWithExpectedInterval). Ölçüm normalde her `interval` tick'te
    // bir yapılacaktı; v bundan büyükse, o süre boyunca "ölçülemeyen"
    // isteklerin göreceği gecikmeleri de ekler: v-interval, v-2*interval, ...
    // Not: planlanan başlangıçtan ölçmek (lat::run_at_rate) her zaman daha
    // doğrudur; bu yöntem eski/hazır veriyi kurtarmak içindir.
    void record_corrected(std::uint64_t v, std::uint64_t interval) noexcept {
        record(v);
        if (interval == 0 || v <= interval) return;
        for (std::uint64_t missing = v - interval; missing >= interval; missing -= interval)
            record(missing);
    }

    // --- Kova matematiği ----------------------------------------------------
    // v < 2^S           -> idx = v
    // v >= 2^S, msb = m -> shift = m - S, sub = v >> shift  (2^S <= sub < 2^(S+1))
    //                      idx = shift * 2^S + sub
    static std::size_t index_of(std::uint64_t v) noexcept {
        if (v < kSubCount) return static_cast<std::size_t>(v);
        unsigned shift = detail::msb_index(v) - kS;
        return static_cast<std::size_t>((std::uint64_t{shift} << kS) + (v >> shift));
    }
    // Bir kovanın kapsadığı en küçük ve en büyük değer.
    static std::uint64_t lowest_of(std::size_t idx) noexcept {
        if (idx < kSubCount) return idx;
        std::uint64_t shift = idx / kSubCount - 1;
        std::uint64_t sub = idx - shift * kSubCount;
        return sub << shift;
    }
    static std::uint64_t highest_of(std::size_t idx) noexcept {
        if (idx < kSubCount) return idx;
        std::uint64_t shift = idx / kSubCount - 1;
        std::uint64_t sub = idx - shift * kSubCount;
        return ((sub + 1) << shift) - 1;  // 64-bit sonunda taşma yok: (2^64)-1'e sarar
    }

    // --- Okuma (soğuk yol) -------------------------------------------------
    // p: 0..100. "Ölçümlerin p%'i bu değerden küçük veya eşit."
    // Kovanın ÜST sınırını döneriz: latency'yi asla olduğundan iyi gösterme
    // (karamsar/conservative tahmin). Sonuç gerçek max'ı aşamaz.
    std::uint64_t percentile(double p) const noexcept {
        if (count_ == 0) return 0;
        if (!(p > 0.0)) return min_;  // NaN dahil
        if (p >= 100.0) return max_;
        // Önce çarp: (99.9 / 100) * 1000, 999'un hemen üstüne yuvarlanır.
        const double exact = p * static_cast<double>(count_) / 100.0;
        if (exact >= static_cast<double>(count_)) return max_;
        std::uint64_t rank = static_cast<std::uint64_t>(exact);
        if (static_cast<double>(rank) < exact) ++rank;
        if (rank == 0) rank = 1;

        std::uint64_t seen = 0;
        for (std::size_t i = 0; i < kBucketCount; ++i) {
            seen += counts_[i];
            if (seen >= rank) {
                std::uint64_t v = highest_of(i);
                return v > max_ ? max_ : (v < min_ ? min_ : v);
            }
        }
        return max_;
    }

    std::uint64_t count() const noexcept { return count_; }
    std::uint64_t total() const noexcept { return sum_; }   // tüm değerlerin toplamı
    std::uint64_t min() const noexcept { return count_ ? min_ : 0; }
    std::uint64_t max() const noexcept { return max_; }
    double mean() const noexcept {
        return count_ ? static_cast<double>(sum_) / static_cast<double>(count_) : 0.0;
    }
    std::uint64_t count_at_index(std::size_t i) const noexcept { return counts_[i]; }

    // Birden çok thread kendi histogramını doldurur, sonunda birleştiririz
    // (paylaşılan histograma atomic yazmak hem yavaş hem false-sharing demek).
    void merge(const Histogram& o) noexcept {
        for (std::size_t i = 0; i < kBucketCount; ++i) counts_[i] += o.counts_[i];
        count_ += o.count_;
        sum_ += o.sum_;
        if (o.count_) {
            if (o.min_ < min_) min_ = o.min_;
            if (o.max_ > max_) max_ = o.max_;
        }
    }

    void reset() noexcept {
        // Histogram<16> can exceed the thread stack even when allocated on the heap.
        counts_.fill(0);
        count_ = sum_ = max_ = 0;
        min_ = std::numeric_limits<std::uint64_t>::max();
    }

private:
    std::array<std::uint64_t, kBucketCount> counts_{};
    std::uint64_t count_ = 0;
    std::uint64_t sum_ = 0;
    std::uint64_t min_ = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t max_ = 0;
};

}  // namespace lat
