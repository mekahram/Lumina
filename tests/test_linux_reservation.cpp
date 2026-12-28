// Run the Linux lease protocol against regular files, never a real cgroup.
// Keep openat, flock, reads, seeks and descriptor ownership in the kernel.
#include <lat/cpu_reservation.hpp>
#include <filesystem>
#include <sys/stat.h>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #x);                         \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

namespace fs = std::filesystem;
static struct stat root {
}, partition{};
static bool invalid_isolation = false, deny_isolation = false, deny_restore = false;

static bool same_file(int fd, const struct stat& expected) {
    if (!expected.st_ino) return false;
    struct stat st {};
    return fstat(fd, &st) == 0 && st.st_dev == expected.st_dev && st.st_ino == expected.st_ino;
}

extern "C" int __wrap_fstatfs(int fd, struct statfs* info) {
    if (!same_file(fd, root)) {
        errno = EACCES;
        return -1;
    }
    info->f_type = CGROUP2_SUPER_MAGIC;
    return 0;
}

extern "C" ssize_t __real_write(int, const void*, size_t);
extern "C" ssize_t __wrap_write(int fd, const void* data, size_t n) {
    if (!same_file(fd, partition)) return __real_write(fd, data, n);
    const std::string command(static_cast<const char*>(data), n);
    CHECK(command == "member" || command == "isolated");
    if ((command == "member" && deny_restore) || (command == "isolated" && deny_isolation)) {
        errno = EPERM;
        return -1;
    }
    const auto state =
        command == "isolated" && invalid_isolation ? "isolated invalid\n" : command + "\n";
    CHECK(ftruncate(fd, 0) == 0);
    CHECK(__real_write(fd, state.data(), state.size()) == static_cast<ssize_t>(state.size()));
    return static_cast<ssize_t>(n);
}

int main() {
    using lat::ErrorCode;
    using lat::detail::cpu_list_contains;
    using lat::detail::NativeReservation;
    CHECK(!cpu_list_contains("1-,4", 2));
    CHECK(!cpu_list_contains("1-2:4", 4));
    CHECK(cpu_list_contains("2,5-7", 2) && cpu_list_contains("2,5-7", 7));
    NativeReservation lease;
    CHECK(!lease.acquire(CPU_SETSIZE) && lat::last_error() == ErrorCode::InvalidCpu);
    CHECK(!lease.acquire(-1) && lat::last_error() == ErrorCode::InvalidCpu);
    CHECK(setenv("LAT_CPUSET_DIR", "relative", 1) == 0 && !NativeReservation::supported());

    char tmp[] = "/tmp/lat-partition-XXXXXX";
    CHECK(mkdtemp(tmp));
    const fs::path dir(tmp);
    const auto policy = dir / "cpuset.cpus.partition";
    auto put = [&](const char* name, const std::string& text) {
        std::ofstream out(dir / name);
        out << text;
        out.close();
        CHECK(out);
    };
    auto state = [&] {
        std::string line;
        std::ifstream in(policy);
        CHECK(std::getline(in, line));
        return line;
    };
    auto set_state = [&](const std::string& text) { put("cpuset.cpus.partition", text + "\n"); };
    CHECK(setenv("LAT_CPUSET_DIR", tmp, 1) == 0);
    CHECK(!lease.acquire(3) && lat::last_error() == ErrorCode::PermissionDenied);
    CHECK(stat(tmp, &root) == 0);
    CHECK(!NativeReservation::supported() && !lease.acquire(3));
    set_state("root");
    CHECK(stat(policy.c_str(), &partition) == 0);
    CHECK(NativeReservation::supported());
    CHECK(!lease.acquire(3) && state() == "root");
    set_state("member");
    CHECK(!lease.acquire(3));
    for (const auto* mask : {"4\n", "3-5\n", "3\n4\n", "3"}) {
        put("cpuset.cpus", mask);
        CHECK(!lease.acquire(3));
    }
    put("cpuset.cpus", "3\n");
    put("cpuset.cpus.effective", "2\n");
    CHECK(!lease.acquire(3));
    put("cpuset.cpus.effective", "3\n");
    const auto owner = std::to_string(getpid()) + "\n";
    put("cgroup.procs", owner + "42\n");
    CHECK(!lease.acquire(3));
    put("cgroup.procs", owner);
    CHECK(!lease.acquire(3));
    for (auto* stat_text : {"", "nr_descendants 1\n"}) {
        put("cgroup.stat", stat_text);
        CHECK(!lease.acquire(3) && state() == "member");
    }
    put("cgroup.stat", "nr_descendants 0\n");
    deny_isolation = true;
    CHECK(!lease.acquire(3) && lat::last_error() == ErrorCode::PermissionDenied);
    deny_isolation = false;
    invalid_isolation = true;
    CHECK(!lease.acquire(3) && state() == "member");
    deny_restore = true;
    CHECK(!lease.acquire(3) && state() == "isolated invalid");
    set_state("member");
    invalid_isolation = false;
    CHECK(lease.acquire(3) && state() == "isolated");
    NativeReservation other;
    CHECK(!other.acquire(3));
    CHECK(!lease.release(3) && state() == "isolated");
    deny_restore = false;
    CHECK(lease.release(3) && state() == "member");

    // An administrator's replacement policy must never be overwritten.
    CHECK(other.acquire(3));
    set_state("root");
    CHECK(!other.release(3) && state() == "root");
    set_state("member");
    CHECK(other.release(3));
    CHECK(lat::reserve_cpu(3) && lat::unreserve_cpu(3));
    CHECK(state() == "member");
    CHECK(unsetenv("LAT_CPUSET_DIR") == 0);
    fs::remove_all(dir);
}
