// lat/rate.hpp — Adım 6: coordinated omission (CO) ve sabit hızlı yük.
//
// Klasik hata: "bir istek gönder, cevabı bekle, süreyi yaz, sonrakini gönder".
// Sistem 5 ms takılırsa bu döngü de 5 ms bekler; o sürede gelmesi gereken
// yüzlerce istek HİÇ gönderilmez, dolayısıyla hiç ölçülmez. Ölçen taraf,
// sistemle "koordine olup" en kötü anları ıskalar -> p99 harika görünür.
// Gerçek piyasada ise mesajlar senin takılmanı beklemez; kuyrukta birikir.
//
// Çözüm: her isteğin PLANLANAN başlangıç zamanı var:
//     intended_i = t0 + i * interval
// İki süre ölçüyoruz:
//   service  = bitiş - gerçek başlangıç   (işin kendisi; CO'ya kör)
//   response = bitiş - PLANLANAN başlangıç (kuyrukta bekleme dahil; doğru olan)
// Takılma sonrası geç kalan istekler beklemeden art arda çalışır ve her biri
// kuyrukta geçirdiği süreyi response'a ekler.
#pragma once

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include "clock.hpp"
#include "cpu.hpp"
#include "export.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "report.hpp"

namespace lat {

struct RateResult {
    std::string name;
    std::unique_ptr<Histogram<>> service;   // CO'ya kör (naive)
    std::unique_ptr<Histogram<>> response;  // planlanan başlangıçtan (doğru)
    double target_per_sec = 0;
    double achieved_per_sec = 0;  // hedefe ulaşılamadıysa sistem doymuştur
    ticks_t max_lag = 0;          // en büyük gecikme (planlanandan sonra başlama)
    ticks_t overhead_ticks = 0;   // ölçümlerden düşülen saat vergisi
};

// fn'i saniyede `per_sec` kez, toplam `count` kez çalıştırır.
// Bekleme meşgul döngüyle (busy-wait) yapılır: sleep'in uyanma gecikmesi
// (~50 µs+) kendi başına ölçümü bozardı.
template <class F>
RateResult run_at_rate(std::string name, double per_sec, long count, F&& fn,
                       const TickConverter& conv, const Overhead& ov = {}) {
    RateResult r{std::move(name),
                 std::make_unique<Histogram<>>(),
                 std::make_unique<Histogram<>>(),
                 per_sec,
                 0,
                 0,
                 ov.min};
    if (!std::isfinite(per_sec) || per_sec <= 0.0 || count <= 0 || conv.ticks_per_ns() <= 0.0)
        return r;
    const double interval_ticks = conv.ticks_per_ns() * 1e9 / per_sec;

    prepare_measurement_thread();
    const ticks_t t0 = Clock::start();
    // Reject unrepresentable schedules before running even the first callback.
    const double last_offset = static_cast<double>(count - 1) * interval_ticks;
    if (!std::isfinite(last_offset) ||
        last_offset >= static_cast<double>(std::numeric_limits<ticks_t>::max() - t0))
        return r;
    ticks_t end = t0;
    for (long i = 0; i < count; ++i) {
        // double ile biriktiriyoruz ki yuvarlama hatası birikmesin.
        const ticks_t intended = t0 + static_cast<ticks_t>(static_cast<double>(i) * interval_ticks);
        ticks_t now = Clock::start();
        while (now < intended)
            now = Clock::start();  // zamanı gelene kadar bekle
        if (now - intended > r.max_lag) r.max_lag = now - intended;

        fn();
        end = Clock::stop();
        r.service->record(ov.correct(end > now ? end - now : 0));
        r.response->record(ov.correct(end > intended ? end - intended : 0));
    }
    double secs = conv.to_ns(end > t0 ? end - t0 : 0) / 1e9;
    r.achieved_per_sec = secs > 0 ? static_cast<double>(count) / secs : 0;
    return r;
}

inline void report_rate(const RateResult& r, const TickConverter& conv, std::FILE* out = stdout) {
    std::fprintf(out, "\n== %s | hedef %.0f/s, gerceklesen %.0f/s, en buyuk gecikme %.1f us ==\n",
                 r.name.c_str(), r.target_per_sec, r.achieved_per_sec, conv.to_ns(r.max_lag) / 1e3);
    print_header(out);
    print_row("service (naive, CO'lu)", summarize(*r.service, conv), out);
    print_row("response (planlanandan)", summarize(*r.response, conv), out);

    // LAT_OUTPUT verilmişse iki histogramı da dosyaya yaz (zaten vergi düşülmüş).
    std::vector<ProfileEntry> entries;
    entries.push_back({r.name + " / service", std::make_unique<Histogram<>>(*r.service)});
    entries.push_back({r.name + " / response", std::make_unique<Histogram<>>(*r.response)});
    write_profile_from_env(
        entries, conv, 0,
        ProfileMeta{"rate", Clock::name, conv.ghz(), conv.to_ns(r.overhead_ticks)});
}

}  // namespace lat
