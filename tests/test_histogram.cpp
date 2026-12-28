// Adım 2 testleri: kova matematiği, yüzdelikler, hata sınırı, merge.
#include <lat/histogram.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <random>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                            \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

using H = lat::Histogram<7>;

// Referans: sıralı dizide aynı "ceil(p*n)" sıra tanımı.
static std::uint64_t ref_percentile(const std::vector<std::uint64_t>& sorted, double p) {
    double exact = p * static_cast<double>(sorted.size()) / 100.0;
    std::size_t rank = static_cast<std::size_t>(std::ceil(exact));
    if (rank == 0) rank = 1;
    return sorted[rank - 1];
}

int main() {
    lat::Histogram<> uncompensated;
    uncompensated.record_corrected(7, 0);
    CHECK(uncompensated.count() == 1 && uncompensated.total() == 7);
    CHECK(uncompensated.percentile(99.99) == 7);
    // 1) Kovalar boşluksuz ve örtüşmesiz: her kova bir öncekinin bittiği yerden başlar.
    bool contiguous = true;
    for (std::size_t i = 1; i < H::kBucketCount; ++i)
        if (H::lowest_of(i) != H::highest_of(i - 1) + 1) {
            contiguous = false;
            break;
        }
    CHECK(contiguous);
    CHECK(H::lowest_of(0) == 0);
    CHECK(H::highest_of(H::kBucketCount - 1) == ~std::uint64_t{0});

    // 2) index_of tutarlı: v, kendi kovasının [low, high] aralığında.
    std::mt19937_64 rng(42);
    bool in_range = true;
    for (int i = 0; i < 1000000; ++i) {
        std::uint64_t v = rng() >> (rng() % 64);
        std::size_t idx = H::index_of(v);
        if (v < H::lowest_of(idx) || v > H::highest_of(idx)) {
            in_range = false;
            break;
        }
    }
    CHECK(in_range);
    CHECK(H::index_of(~std::uint64_t{0}) == H::kBucketCount - 1);

    // 3) Küçük değerler birebir: 1..100 -> p50 = 50, p99 = 99, max = 100.
    H boundary;
    boundary.record_n(10, 999);
    boundary.record(100);
    CHECK(boundary.percentile(99.9) == 10);
    CHECK(boundary.percentile(99.9001) == 100);
    CHECK(boundary.percentile(std::numeric_limits<double>::quiet_NaN()) == 10);

    auto small = std::make_unique<H>();
    for (std::uint64_t v = 1; v <= 100; ++v)
        small->record(v);
    CHECK(small->percentile(50) == 50);
    CHECK(small->percentile(99) == 99);
    CHECK(small->percentile(100) == 100);
    CHECK(small->min() == 1 && small->max() == 100);
    CHECK(std::fabs(small->mean() - 50.5) < 1e-9);

    // 4) Gerçekçi latency dağılımı (log-normal + seyrek büyük sıçramalar):
    //    histogram yüzdelikleri, sıralı dizideki gerçek değere göre en fazla 1/2^S hatalı
    //    ve asla daha İYİMSER değil (>= gerçek).
    auto h = std::make_unique<H>();
    std::vector<std::uint64_t> all;
    std::lognormal_distribution<double> lat_dist(std::log(200.0), 0.5);
    std::uniform_real_distribution<double> u(0, 1);
    for (int i = 0; i < 2000000; ++i) {
        double x = lat_dist(rng);
        if (u(rng) < 0.0005) x *= 100;  // nadir "GC / page fault" sıçraması
        auto v = static_cast<std::uint64_t>(x);
        h->record(v);
        all.push_back(v);
    }
    std::sort(all.begin(), all.end());
    for (double p : {1.0, 50.0, 90.0, 99.0, 99.9, 99.99, 99.999}) {
        std::uint64_t got = h->percentile(p), want = ref_percentile(all, p);
        double rel =
            (static_cast<double>(got) - static_cast<double>(want)) / static_cast<double>(want);
        std::printf("p%-7g gerçek %8llu  histogram %8llu  hata %+.3f%%\n", p,
                    static_cast<unsigned long long>(want), static_cast<unsigned long long>(got),
                    rel * 100);
        CHECK(got >= want);
        CHECK(rel <= H::kMaxRelativeError);
    }
    CHECK(h->max() == all.back());

    // 5) merge: iki yarıyı birleştirmek tek histogramla aynı sonucu vermeli.
    auto a = std::make_unique<H>(), b = std::make_unique<H>();
    for (std::size_t i = 0; i < all.size(); ++i)
        (i % 2 ? *a : *b).record(all[i]);
    a->merge(*b);
    CHECK(a->count() == h->count());
    for (double p : {50.0, 99.0, 99.99})
        CHECK(a->percentile(p) == h->percentile(p));

    // 6) Boş histogram ve record_n(v, 0) çökmemeli / min-max'ı bozmamalı.
    auto large = std::make_unique<lat::Histogram<16>>();
    large->record_n(7, 3);
    large->record(1ULL << 48);
    large->reset();
    CHECK(large->count() == 0 && large->total() == 0);
    CHECK(large->count_at_index(large->index_of(1ULL << 48)) == 0);
    large->record(42);
    CHECK(large->min() == 42 && large->max() == 42);
    CHECK(large->percentile(50) == 42);

    H empty;
    CHECK(empty.count() == 0 && empty.percentile(99) == 0 && empty.min() == 0);
    empty.record_n(42, 0);
    CHECK(empty.count() == 0 && empty.min() == 0 && empty.max() == 0);

    if (failures == 0)
        std::printf("OK: histogram testleri geçti (%zu kova, %.1f KB, max hata %.2f%%)\n",
                    H::kBucketCount, sizeof(H) / 1024.0, H::kMaxRelativeError * 100);
    return failures == 0 ? 0 : 1;
}
