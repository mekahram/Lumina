// Adım 4 testleri (Mod A): slot paylaşımı, thread birleştirme, RAII.
#include <lat/lat.hpp>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                            \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

LAT_NOINLINE void tiny() {
    LAT_SCOPE("tiny");
}
LAT_NOINLINE void tiny_elsewhere() {
    LAT_SCOPE("tiny");
}  // aynı isim -> aynı slot

LAT_NOINLINE int early_return(int x) {
    LAT_FUNCTION();
    if (x > 0) return 1;  // erken return'de de ölçüm kapanmalı
    return 0;
}

static std::uint64_t count_of(const char* name) {
    auto entries = lat::detail::ScopeRegistry::get().collect();
    for (auto& e : entries)
        if (e.name == name) return e.hist->count();
    return 0;
}

int main() {
    for (int i = 0; i < 1000; ++i)
        tiny();
    for (int i = 0; i < 500; ++i)
        tiny_elsewhere();
    CHECK(count_of("tiny") == 1500);

    for (int i = 0; i < 10; ++i)
        early_return(i);
    CHECK(count_of("early_return") == 10);

    // 4 thread x 10000: hepsi birleşmeli, thread'ler bittikten sonra da kaybolmamalı.
    std::vector<std::thread> ts;
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([] {
            for (int i = 0; i < 10000; ++i)
                tiny();
        });
    for (auto& t : ts)
        t.join();
    CHECK(count_of("tiny") == 1500 + 40000);

    const auto before = lat::profile_storage();
    CHECK(before.active_threads == 1 && before.retained_slots == 2);
    for (int i = 0; i < 64; ++i)
        std::thread(tiny).join();
    CHECK(lat::profile_storage().storage_bytes == before.storage_bytes);
    CHECK(count_of("tiny") == 41564);
    lat::profile_reset();
    CHECK(count_of("tiny") == 0);

    // Reset clears counts but preserves the slots cached at existing call sites.
    auto& registry = lat::detail::ScopeRegistry::get();
    for (int i = 2; i < lat::detail::kMaxSlots; ++i) {
        const auto label = "slot-" + std::to_string(i);
        CHECK(registry.slot_for(label.c_str()) == i);
    }
    CHECK(registry.slot_for("extra") == -1);
    { LAT_SCOPE("extra"); }
    tiny_elsewhere();
    const auto entries = registry.collect();
    CHECK(entries.size() == 1 && entries[0].name == "tiny" && entries[0].hist->count() == 1);

    if (failures == 0) std::printf("OK: scope testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
