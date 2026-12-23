// lat/instrument.hpp — Mod B'nin (lat_instrument kütüphanesi) arayüzü.
// Rapor program sonunda otomatik basılır; erken almak için instrument_report().
// Ortam değişkenleri:
//   LAT_PIN_CPU=2 veya current       : ilk ölçümden önce her thread'i sabitle
//   LAT_OUTPUT=profil.json,profil.csv : özet + histogram çıktısı
//   LAT_FLAMEGRAPH=stacks.folded      : Brendan Gregg folded-stack çıktısı (Flame Graph)
//   LAT_INSTRUMENT_QUIET=1            : program sonunda otomatik raporu kapat
// Not: profile_report() gibi, çalışan thread'ler join edildikten sonra çağrılmalı.
#pragma once
#include <cstdio>
#include "trace.hpp"
namespace lat {
void instrument_report(std::FILE* out = stderr);
}
