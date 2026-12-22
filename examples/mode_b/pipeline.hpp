#pragma once
#include <lat/metrics.hpp>
#include <cstdint>

namespace feed {
struct Book {
    lat::ProfiledMutex mutex{"Order book"};
    std::uint64_t total = 0;
};

std::uint64_t process_packet(Book& book, unsigned sequence, bool slow_journal);
}  // namespace feed
