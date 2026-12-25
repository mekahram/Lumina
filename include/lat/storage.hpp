#pragma once
#include <cstddef>

namespace lat {
/// Snapshot of classic profiler storage after workers have been joined.
/// Bytes include thread tables, histograms and stack paths, excluding allocator metadata.
struct StorageStats {
    std::size_t active_threads = 0;
    std::size_t retained_slots = 0;
    std::size_t storage_bytes = 0;
    std::size_t rejected_threads = 0;
};
}  // namespace lat
