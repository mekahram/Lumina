// Adım 5 demo: Bench + do_not_optimize + pinning.
#include <lat/lat.hpp>
#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>

int main() {
    lat::BenchOptions opt;
    // opt.pin_cpu = 2;  // Choose a logical CPU allowed by your system.
    lat::Bench b(opt);

    // --- 1) do_not_optimize neden gerekli? -------------------------------
    // Sonucu hiçbir yerde kullanılmayan bir hesap: derleyici SİLER.
    b.run("zincir (DNO yok)", [] {
        std::uint64_t x = 1;
        for (int i = 0; i < 100; ++i)
            x = (x ^ (x >> 29)) * 6364136223846793005ULL;
    });
    // Sadece SONUCU do_not_optimize'a vermek yetmez: x = 1 sabitiyle başladığı
    // için Clang tüm zinciri DERLEME ZAMANINDA hesaplar, geriye tek bir sabit
    // kalır (GCC'de bu demo "çalışıyor" gibi görünür, Clang'da 0 ns çıkar).
    b.run("zincir (sadece cikis DNO)", [] {
        std::uint64_t x = 1;
        for (int i = 0; i < 100; ++i)
            x = (x ^ (x >> 29)) * 6364136223846793005ULL;
        lat::do_not_optimize(x);
    });
    // Doğrusu: GİRDİYİ de opak yap. Derleyici artık x'in değerini bilemez.
    // (Bir tuzak daha: zincir "x = x*a + c" gibi saf doğrusal olsaydı Clang onu
    // cebirsel olarak kısaltabilirdi. Arada xor-shift olduğu için kısaltamıyor.)
    b.run("zincir (giris+cikis DNO)", [] {
        std::uint64_t x = 1;
        lat::do_not_optimize(x);
        for (int i = 0; i < 100; ++i)
            x = (x ^ (x >> 29)) * 6364136223846793005ULL;
        lat::do_not_optimize(x);
    });

    // --- 2) Üç veri yapısı, aynı sorgu -----------------------------------
    constexpr int kKeys = 1000;
    std::mt19937_64 rng(7);
    std::vector<std::uint64_t> keys(kKeys);
    for (auto& k : keys)
        k = rng();

    std::map<std::uint64_t, int> m;
    std::unordered_map<std::uint64_t, int> um;
    std::vector<std::pair<std::uint64_t, int>> sv;
    for (int i = 0; i < kKeys; ++i) {
        m[keys[i]] = i;
        um[keys[i]] = i;
        sv.emplace_back(keys[i], i);
    }
    std::sort(sv.begin(), sv.end());

    // Sorgu sırası önceden hesaplanıyor (rng'yi ölçmek istemiyoruz).
    std::vector<std::uint64_t> queries(4096);
    for (auto& q : queries)
        q = keys[rng() % kKeys];
    std::size_t qi = 0;
    auto next = [&] { return queries[qi++ & 4095]; };

    b.run("std::map::find", [&] { lat::do_not_optimize(m.find(next())->second); });
    b.run("unordered_map::find", [&] { lat::do_not_optimize(um.find(next())->second); });
    b.run("sorted vector (binary)", [&] {
        auto k = next();
        auto it = std::lower_bound(sv.begin(), sv.end(), k,
                                   [](const auto& p, std::uint64_t v) { return p.first < v; });
        lat::do_not_optimize(it->second);
    });

    b.report();
}
