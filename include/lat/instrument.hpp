// lat/instrument.hpp — Mod B'nin (lat_instrument kütüphanesi) arayüzü.
// Rapor program sonunda otomatik basılır; erken almak için instrument_report().
#pragma once
#include <cstdio>
namespace lat {
void instrument_report(std::FILE* out = stderr);
}
