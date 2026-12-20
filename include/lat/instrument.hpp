// lat/instrument.hpp — Mod B'nin (lat_instrument kütüphanesi) arayüzü.
// Rapor program sonunda otomatik basılır; erken almak için instrument_report().
// Not: profile_report() gibi, çalışan thread'ler join edildikten sonra çağrılmalı.
#pragma once
#include <cstdio>
namespace lat {
void instrument_report(std::FILE* out = stderr);
}
