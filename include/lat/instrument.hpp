// Classic Mode B writes an automatic report unless LAT_INSTRUMENT_QUIET=1.
// Set LAT_OUTPUT for CSV or JSON, LAT_FLAMEGRAPH for folded stacks, LAT_PIN_CPU for affinity.
#pragma once
#include <cstdio>
#include "trace.hpp"
#include "storage.hpp"
namespace lat {
/// Query classic Mode B storage while all other workers are quiescent.
[[nodiscard]] StorageStats instrument_storage();
/// Produce the classic report once, after all measuring workers have joined.
void instrument_report(std::FILE* out = stderr);
}  // namespace lat
