// Adım 4 demo: AYNI kodu iki modda ölçüyoruz.
//   profile_demo_scope : LAT_FUNCTION() makrolarıyla (Mod A)
//   profile_demo_instr : -finstrument-functions ile (Mod B), makrolar LAT_DISABLE ile kapalı
//
// Senaryo: basit bir "piyasa verisi" işleyici. on_message -> parse + risk_check + update_book.
#include <lat/lat.hpp>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

struct Msg {
    char text[32];
};

struct Book {
    std::int64_t levels[64] = {};
};

// Ölçülebilsinler diye inline edilmelerini engelliyoruz (iki modda da adil olsun).
LAT_NOINLINE std::int64_t parse(const Msg& m) {
    LAT_FUNCTION();
    std::int64_t px = 0;
    for (const char* p = m.text; *p; ++p)
        if (*p >= '0' && *p <= '9') px = px * 10 + (*p - '0');
    return px;
}

// Çok küçük bir fonksiyon: Mod B'de kanca vergisinin onu nasıl ezdiğini göreceğiz.
LAT_NOINLINE bool risk_check(std::int64_t px) {
    LAT_FUNCTION();
    return px > 0 && px < 1000000000;  // fiyat limiti
}

LAT_NOINLINE void update_book(Book& b, std::int64_t px, std::uint64_t seq) {
    LAT_FUNCTION();
    b.levels[px & 63] += px;
    if (seq % 1000 == 0) {  // binde bir "pahalı yol": kuyruk (tail) yaratır
        for (int r = 0; r < 50; ++r)
            for (auto& l : b.levels)
                l = (l * 7 + r) & 0xFFFFF;
    }
}

LAT_NOINLINE void on_message(Book& b, const Msg& m, std::uint64_t seq) {
    LAT_FUNCTION();
    auto px = parse(m);
    if (risk_check(px)) update_book(b, px, seq);
}

static void worker(int id, int n) {
    Book book;
    Msg m;
    std::snprintf(m.text, sizeof m.text, "BUY 100 @ %d.%02d", 1000 + id, 25);
    for (int i = 0; i < n; ++i)
        on_message(book, m, static_cast<std::uint64_t>(i));
    volatile auto sink = book.levels[0];  // sonucu kullan
    (void)sink;
}

int main() {
    // Warm-up: cache'ler ısınsın, ilk histogram ayırmaları olsun, sonra sıfırla.
    worker(0, 100000);
#ifndef LAT_DISABLE
    lat::profile_reset();
#endif

    std::vector<std::thread> ts;
    for (int id = 0; id < 2; ++id)
        ts.emplace_back(worker, id, 1000000);
    for (auto& t : ts)
        t.join();

#ifndef LAT_DISABLE
    lat::profile_report();
#else
    std::printf("Mod B: rapor program sonunda stderr'e basilacak.\n");
#endif
}
