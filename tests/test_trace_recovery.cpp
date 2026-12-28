// Drive compiler hooks explicitly so the same unwind cases run with every compiler.
#include <lat/trace.hpp>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <sstream>
#include <thread>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #x);                         \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

namespace rec = lat::profiler;
namespace hooks = lat::profiler::detail;

// Only inject failures during single-threaded initialization. A lane has
// extended alignment, the other three arrays have ordinary alignment.
static int fail_at = 0;
static bool fail_next() {
    return fail_at && --fail_at == 0;
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    if (fail_next()) return nullptr;
    try {
        return ::operator new[](n);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept {
    if (fail_next()) return nullptr;
    try {
        return ::operator new[](n, a);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

static char parent[] = "parent", child[] = "child", unrelated[] = "unrelated";
static std::string resolve(void* fn) {
    // Symbol resolution is allowed to invoke instrumented code during save.
    CHECK(hooks::hook(unrelated, true, resolve));
    CHECK(hooks::hook(unrelated, false, resolve));
    return static_cast<char*>(fn);
}
static void enter(void* fn, std::uintptr_t mark) {
    CHECK(hooks::hook(fn, true, resolve, mark));
}
static void leave(void* fn) {
    CHECK(hooks::hook(fn, false, resolve));
}

static std::string capture() {
    CHECK(rec::save("trace-recovery.json"));
    std::ifstream file("trace-recovery.json");
    std::ostringstream data;
    data << file.rdbuf();
    return data.str();
}

int main() {
    fail_at = 1;
    CHECK(!rec::start() && lat::last_error() == lat::ErrorCode::AllocationFailed);
    CHECK(!rec::running() && !rec::storage_bytes());
    const lat::Config small{1, 6, 2, 32};
    CHECK(lat::initialize(small) && lat::set_thread_name("owner"));
    CHECK(rec::start());
    { LAT_TRACE_SCOPE("preserved"); }
    rec::stop();
    const auto before = capture();
    const auto bytes = rec::storage_bytes();
    for (int i = 1; i <= 4; ++i) {
        fail_at = i;
        CHECK(!lat::initialize({2, 8, 4, 64}));
        CHECK(!fail_at && lat::last_error() == lat::ErrorCode::AllocationFailed);
        CHECK(rec::storage_bytes() == bytes && capture() == before);
    }

    // A new frame at the same stack address replaces an unwound sibling.
    CHECK(rec::start());
    leave(unrelated);
    enter(parent, 300);
    enter(child, 200);
    enter(child, 200);
    leave(unrelated);
    leave(child);
    leave(parent);
    rec::stop();
    const auto recovered = capture();
    CHECK(recovered.find("\"incomplete\":1,") != std::string::npos);
    CHECK(recovered.find("\"child_calls\":1,\"descendant_calls\":1,") != std::string::npos);
    CHECK(recovered.find("\"overflow\":0,") != std::string::npos);
    CHECK(recovered.find("unrelated") == std::string::npos);

    CHECK(rec::start());
    {
        LAT_TRACE_SCOPE("boundary");
        enter(parent, 300);
        leave(unrelated);   // Cannot close a manual frame by scanning for a caller.
        enter(child, 200);  // Depth limit reached.
        leave(child);
        leave(parent);
    }
    // Unwinding to a known caller leaves the skipped event incomplete.
    enter(parent, 300);
    enter(child, 200);
    leave(parent);
    const auto token = hooks::enter("once", 0, hooks::Kind::scope);
    std::thread worker([token] {
        hooks::leave(token);  // Thread-local state must not cross workers.
        enter(child, 100);
        leave(child);
    });
    worker.join();
    hooks::leave(token);
    hooks::leave(token);
    rec::stop();
    const auto bounded = capture();
    CHECK(bounded.find("\"overflow\":1,") != std::string::npos);
    CHECK(bounded.find("\"incomplete\":1,") != std::string::npos);
    CHECK(bounded.find("\"rejected\":1,") != std::string::npos);
    CHECK(bounded.find("\"name\":\"boundary\"") != std::string::npos);
    CHECK(bounded.find("\"name\":\"once\"") != std::string::npos);
    CHECK(bounded.find("\"name\":\"child\"") == std::string::npos);
#if defined(__linux__)
    CHECK(!rec::save("/dev/full") && lat::last_error() == lat::ErrorCode::IoError);
    CHECK(capture() == bounded);
#endif
    std::remove("trace-recovery.json");
}
