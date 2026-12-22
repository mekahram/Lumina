#include "pipeline.hpp"
#include <lat/scope.hpp>
#include <thread>

using namespace std::chrono_literals;

namespace feed {
// Keep the interesting calls visible even in optimized Clang builds.
namespace detail {
LAT_NOINLINE std::uint64_t mix(std::uint64_t value) {
    return (value ^ (value >> 17)) * 0x9e3779b97f4a7c15ULL;
}
}  // namespace detail

LAT_NOINLINE std::uint64_t decode(unsigned sequence) {
    auto value = detail::mix(sequence + 1);
    for (int i = 0; i < 4096; ++i)
        value = (value ^ (value >> 13)) * 2654435761U;
    return value % 100000 + 1;
}

LAT_NOINLINE void flush_journal(bool slow) {
    // Simulate a blocking write without depending on local disk performance.
    if (slow) std::this_thread::sleep_for(2ms);
}

LAT_NOINLINE void publish(Book& book, std::uint64_t price, bool slow) {
    std::lock_guard<lat::ProfiledMutex> guard(book.mutex);
    book.total += price;
    flush_journal(slow);
}

LAT_NOINLINE std::uint64_t process_packet(Book& book, unsigned sequence, bool slow_journal) {
    // The hooks time every function above. Only the business deadline needs a label.
    LAT_SCOPE_BUDGET("Update deadline", 500us);
    const auto price = decode(sequence);
    publish(book, price, slow_journal && sequence % 16 == 0);
    return price;
}
}  // namespace feed
