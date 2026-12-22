// lat/scope.hpp — Adım 4, Mod A: işaretlediğin yerleri hassas ölçmek.
//
//   void on_message(...) {
//       LAT_FUNCTION();             // bu fonksiyonun tamamı
//       ...
//       { LAT_SCOPE("risk"); ... }  // sadece bu blok
//   }
//   ...
//   lat::profile_report();          // program sonunda tablo
//
// Nasıl çalışıyor?
//  1) Her LAT_SCOPE satırı, fonksiyon içi bir `static const int` ile isminden
//     bir "slot" numarası alır. Bu sadece İLK geçişte olur (C++11 "magic
//     static": thread-safe ve sonrasında maliyeti tek bir bayrak kontrolü).
//  2) ScopeTimer bir RAII nesnesi: kurucuda start(), yıkıcıda stop() + record().
//     Erken return ve exception'da bile ölçüm kapanır.
//  3) Her thread KENDİ histogramlarına yazar (thread_local). Paylaşılan bir
//     histograma yazsaydık atomic/kilit + cache-line ping-pong (false sharing)
//     gerekirdi -> ölçüm, ölçtüğü şeyi bozardı. Rapor anında birleştiririz.
//  4) LAT_DISABLE tanımlıysa makrolar tamamen boşalır: maliyet SIFIR.
//
// Not: bir thread'de bir slot ilk kez kullanıldığında 58 KB'lık histogram
// ayrılır (bir kerelik). Gerçek ölçümden önce warm-up turu bunu da halleder.
// Not: profile_report() thread'ler hâlâ yazarken çağrılmamalı (önce join).
#pragma once

#include <array>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "clock.hpp"
#include "cpu.hpp"
#include "trace.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "profile_report.hpp"
#include "export.hpp"

#if defined(_MSC_VER) && !defined(__clang__)
#define LAT_NOINLINE __declspec(noinline)
#else
#define LAT_NOINLINE __attribute__((noinline))
#endif

namespace lat {
namespace detail {

constexpr int kMaxSlots = 256;

struct ScopeThreadData {
    std::array<std::unique_ptr<Histogram<>>, kMaxSlots> hist;
};

class ScopeRegistry {
public:
    static ScopeRegistry& get() {
        // Kasıtlı olarak sızdırıyoruz (leak): statik yıkım sırasında hâlâ
        // çalışan thread'ler varsa yok edilmiş bir nesneye yazmasınlar.
        static ScopeRegistry* r = new ScopeRegistry;
        return *r;
    }

    // Soğuk yol: isim -> slot. Aynı isim farklı yerlerde kullanılırsa aynı slot.
    int slot_for(const char* name) {
        std::lock_guard<std::mutex> lk(mu_);
        for (std::size_t i = 0; i < names_.size(); ++i)
            if (names_[i] == name) return static_cast<int>(i);
        if (names_.size() >= static_cast<std::size_t>(kMaxSlots)) {
            std::fprintf(stderr, "lat: slot limiti (%d) doldu, '%s' olculmeyecek\n", kMaxSlots,
                         name);
            return -1;
        }
        names_.emplace_back(name);
        return static_cast<int>(names_.size() - 1);
    }

    // Her thread ilk kullanımda bir kez kayıt olur. Veri registry'ye ait:
    // thread bitse bile ölçümleri kaybolmaz.
    ScopeThreadData* register_thread() {
        std::lock_guard<std::mutex> lk(mu_);
        threads_.push_back(std::make_unique<ScopeThreadData>());
        return threads_.back().get();
    }

    std::vector<ProfileEntry> collect() {
        std::lock_guard<std::mutex> lk(mu_);
        std::vector<ProfileEntry> out;
        for (std::size_t s = 0; s < names_.size(); ++s) {
            auto merged = std::make_unique<Histogram<>>();
            for (auto& t : threads_)
                if (t->hist[s]) merged->merge(*t->hist[s]);
            if (merged->count()) out.push_back({names_[s], std::move(merged)});
        }
        return out;
    }

    void reset() {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& t : threads_)
            for (auto& h : t->hist)
                if (h) h->reset();
    }

private:
    std::mutex mu_;
    std::vector<std::string> names_;
    std::vector<std::unique_ptr<ScopeThreadData>> threads_;
};

inline Histogram<>& scope_hist(int slot) {
    thread_local ScopeThreadData* td = ScopeRegistry::get().register_thread();
    auto& h = td->hist[static_cast<std::size_t>(slot)];
    if (!h) h = std::make_unique<Histogram<>>();
    return *h;
}

struct ScopeTiming {
    TickConverter conv;
    Overhead ov;
};

// Kalibrasyon ve saat vergisi ilk rapor/kayıt çağrısında bir kez ölçülür;
// böylece profile_report() ve profile_save() aynı baz değerleri kullanır.
inline const ScopeTiming& scope_timing() {
    static const ScopeTiming t{calibrate(), measure_overhead()};
    return t;
}

}  // namespace detail

class ScopeTimer {
public:
    explicit ScopeTimer(int slot) noexcept : slot_(slot) {
        prepare_measurement_thread();
        t0_ = Clock::start();
    }
    ~ScopeTimer() {
        ticks_t t1 = Clock::stop();                                  // önce saati durdur...
        if (slot_ >= 0) detail::scope_hist(slot_).record(t1 - t0_);  // ...sonra kaydet
    }
    ScopeTimer(const ScopeTimer&) = delete;
    ScopeTimer& operator=(const ScopeTimer&) = delete;

private:
    int slot_;
    ticks_t t0_;
};

// Tüm thread'lerin ölçümlerini birleştirip tablo basar. LAT_OUTPUT ortam
// değişkeni verilmişse sonuçları ayrıca dosyaya yazar.
inline void profile_report(const TickConverter& conv, const Overhead& ov, std::FILE* out = stdout) {
    auto entries = detail::ScopeRegistry::get().collect();
    std::fprintf(out, "\n== lat profil (LAT_SCOPE) | saat: %s, %.3f GHz ==\n", Clock::name,
                 conv.ghz());
    print_profile(entries, conv, ov.min, out);
    write_profile_from_env(entries, conv, ov.min,
                           ProfileMeta{"scope", Clock::name, conv.ghz(), conv.to_ns(ov.min)});
}

inline void profile_report(std::FILE* out = stdout) {
    const auto& t = detail::scope_timing();
    profile_report(t.conv, t.ov, out);
}

// Sonuçları doğrudan dosyaya yaz (.json ya da .csv). Tablo basmaz.
inline bool profile_save(const std::string& path, const TickConverter& conv, const Overhead& ov) {
    auto entries = detail::ScopeRegistry::get().collect();
    return write_profile(entries, conv, ov.min,
                         ProfileMeta{"scope", Clock::name, conv.ghz(), conv.to_ns(ov.min)}, path);
}

inline bool profile_save(const std::string& path) {
    const auto& t = detail::scope_timing();
    return profile_save(path, t.conv, t.ov);
}

// Warm-up sonrası ölçümleri sıfırlamak için.
inline void profile_reset() {
    detail::ScopeRegistry::get().reset();
}

}  // namespace lat

#define LAT_CONCAT_(a, b) a##b
#define LAT_CONCAT(a, b) LAT_CONCAT_(a, b)

#if defined(LAT_DISABLE)
#define LAT_SCOPE(name) ((void)0)
#define LAT_FUNCTION() ((void)0)
#elif defined(LAT_TRACE_SCOPES)
#define LAT_SCOPE(name) LAT_TRACE_SCOPE(name)
#define LAT_FUNCTION() LAT_TRACE_SCOPE(__func__)
#else
// Not: `name` derleme zamanında sabit bir string literali olmalı; slot
// satır başına `static const int` ile ilk geçişte bir kez çözümlenir.
#define LAT_SCOPE(name)                                                                            \
    static const int LAT_CONCAT(lat_slot_, __LINE__) =                                             \
        ::lat::detail::ScopeRegistry::get().slot_for(name);                                        \
    ::lat::ScopeTimer LAT_CONCAT(lat_timer_, __LINE__)(LAT_CONCAT(lat_slot_, __LINE__))
#define LAT_FUNCTION() LAT_SCOPE(__func__)
#endif
