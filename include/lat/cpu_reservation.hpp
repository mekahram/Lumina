#pragma once
#include "detail/platform.hpp"

#include "cpu.hpp"
#include "error.hpp"
#include <cerrno>
#include <algorithm>
#include <mutex>
#include <vector>

#if defined(LAT_PLATFORM_LINUX)
#include <fcntl.h>
#include <linux/magic.h>
#include <sys/file.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <fstream>
#include <string>
#endif

namespace lat {
namespace detail {

// Called only at startup/shutdown. Affinity remains a separate per-thread operation.
struct CpuInventory {
    std::vector<int> available;
    std::vector<int> reserved;
};

#if defined(LAT_VXWORKS_CPU_RESERVATION) && defined(LAT_VXWORKS_HAS_CPU_INDEX)
#include "detail/vx_reservation.hpp"
using NativeReservation = VxReservation;
#elif defined(LAT_PLATFORM_LINUX)
inline bool cpu_list_contains(const std::string& list, int cpu) {
    const char* p = list.c_str();
    while (*p >= '0' && *p <= '9') {
        char* end = nullptr;
        const long lo = std::strtol(p, &end, 10);
        long hi = lo;
        if (*end == '-') {
            p = end + 1;
            hi = std::strtol(p, &end, 10);
            if (p == end) return false;
        }
        if (lo <= cpu && cpu <= hi) return true;
        if (*end != ',') break;
        p = end + 1;
    }
    return false;
}

inline CpuInventory cpu_inventory() {
    CpuInventory result;
    std::string boot, isolated;
    std::ifstream("/sys/devices/system/cpu/isolated") >> boot;
    std::ifstream("/sys/fs/cgroup/cpuset.cpus.isolated") >> isolated;
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    const bool known = sched_getaffinity(0, sizeof(allowed), &allowed) == 0;
    for (int i = 0; i < CPU_SETSIZE; ++i) {
        if (cpu_list_contains(boot, i) || cpu_list_contains(isolated, i))
            result.reserved.push_back(i);
        else if (known && CPU_ISSET(i, &allowed))
            result.available.push_back(i);
    }
    return result;
}

// Use only a dedicated, preconfigured cgroup v2 leaf. Never move tasks,
// change CPU masks, or modify an existing isolated/root partition.
class NativeReservation {
    int fd_ = -1;
    pid_t owner_ = 0;

    static int directory() noexcept {
        const char* path = std::getenv("LAT_CPUSET_DIR");
        if (!path || *path != '/') {
            errno = EINVAL;
            return -1;
        }
        int dir = open(path, O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
        if (dir < 0) return -1;
        struct statfs fs {};
        if (fstatfs(dir, &fs) != 0 || fs.f_type != CGROUP2_SUPER_MAGIC) {
            close(dir);
            return -1;
        }
        return dir;
    }
    static bool matches(int dir, const char* name, int expected) noexcept {
        int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return false;
        char buf[64], want[32];
        const int len = std::snprintf(want, sizeof(want), "%d\n", expected);
        const auto n = read(fd, buf, sizeof(buf));
        char extra;
        const bool ok =
            len > 0 && n == len && !std::memcmp(buf, want, len) && read(fd, &extra, 1) == 0;
        close(fd);
        return ok;
    }
    static bool leaf(int dir) noexcept {
        int fd = openat(dir, "cgroup.stat", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return false;
        char buf[1024];
        const auto n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n <= 0) return false;
        buf[n] = '\0';
        return std::strstr(buf, "nr_descendants 0\n") != nullptr;
    }
    bool state(const char* value) const noexcept {
        char buf[128];
        if (lseek(fd_, 0, SEEK_SET) < 0) return false;
        const auto n = read(fd_, buf, sizeof(buf));
        return n > 0 && static_cast<std::size_t>(n) == std::strlen(value) &&
               !std::memcmp(buf, value, n);
    }
    bool change(const char* value) const noexcept {
        const auto len = std::strlen(value);
        return lseek(fd_, 0, SEEK_SET) >= 0 && write(fd_, value, len) == static_cast<ssize_t>(len);
    }
    static bool denied() noexcept {
        return result(errno == EACCES || errno == EPERM ? ErrorCode::PermissionDenied
                                                        : ErrorCode::ReservationFailed);
    }
    void clear() noexcept {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
    }

public:
    static bool supported() noexcept {
        const int dir = directory();
        if (dir < 0) return false;
        const bool ok = faccessat(dir, "cpuset.cpus.partition", R_OK | W_OK, 0) == 0;
        close(dir);
        return ok;
    }
    bool acquire(int cpu) noexcept {
        if (cpu < 0 || cpu >= CPU_SETSIZE) return result(ErrorCode::InvalidCpu);
        const int dir = directory();
        if (dir < 0) return denied();
        fd_ = openat(dir, "cpuset.cpus.partition", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (fd_ < 0) {
            denied();
            close(dir);
            return false;
        }
        const bool ready = flock(fd_, LOCK_EX | LOCK_NB) == 0 && state("member\n") &&
                           matches(dir, "cpuset.cpus", cpu) &&
                           matches(dir, "cpuset.cpus.effective", cpu) &&
                           matches(dir, "cgroup.procs", getpid()) && leaf(dir);
        close(dir);
        if (!ready || !change("isolated")) {
            if (ready) denied();
            clear();
            return false;
        }
        owner_ = getpid();
        if (state("isolated\n")) return true;
        // A successful write can still leave an invalid partition.
        if (!change("member")) std::fprintf(stderr, "lat: could not roll back CPU partition\n");
        clear();
        return false;
    }
    bool release(int) noexcept {
        if (getpid() != owner_) {
            clear();  // A forked child must not change its parent's partition.
            return true;
        }
        // Never overwrite a different partition policy set by an administrator.
        if (!state("member\n") && (!state("isolated\n") || !change("member") || !state("member\n")))
            return false;
        clear();
        return true;
    }
    ~NativeReservation() { clear(); }
};
#else
inline CpuInventory cpu_inventory() {
    CpuInventory result;
#if defined(LAT_PLATFORM_WINDOWS) && defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0A00
    ULONG bytes = 0;
    GetSystemCpuSetInformation(nullptr, 0, &bytes, GetCurrentProcess(), 0);
    if (!bytes) return result;
    std::vector<unsigned char> buffer(bytes);
    auto* data = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data());
    if (!GetSystemCpuSetInformation(data, bytes, &bytes, GetCurrentProcess(), 0)) return result;
    for (ULONG offset = 0; offset < bytes;) {
        const auto* entry =
            reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + offset);
        if (!entry->Size || entry->Size > bytes - offset) break;
        if (entry->Type == CpuSetInformation) {
            const auto& s = entry->CpuSet;
            (s.Allocated ? result.reserved : result.available)
                .push_back(64 * s.Group + s.LogicalProcessorIndex);
        }
        offset += entry->Size;
    }
#endif
    return result;
}
struct NativeReservation {
    static bool supported() noexcept { return false; }
    bool acquire(int) noexcept { return result(ErrorCode::UnsupportedPlatform); }
    bool release(int) noexcept { return false; }
};
#endif

// One process-level lease. A scoped lease cannot be released by a free
// function, and failed acquisitions never register a cleanup operation.
template <class Backend> class ReservationOwner {
    Backend backend_;
    std::mutex lock_;
    int cpu_ = -1;
    bool scoped_ = false;

public:
    ~ReservationOwner() {
        if (cpu_ >= 0 && !backend_.release(cpu_))
            std::fprintf(stderr, "lat: could not release CPU %d at shutdown\n", cpu_);
    }
    bool acquire(int cpu, bool scoped, bool (*pin)(int) noexcept = nullptr) {
        std::lock_guard<std::mutex> guard(lock_);
        if (cpu < 0) return result(ErrorCode::InvalidCpu);
        if (cpu_ >= 0) return result(ErrorCode::CpuAlreadyReserved);
        result(ErrorCode::ReservationFailed);
        if (!backend_.acquire(cpu)) return false;
        cpu_ = cpu;
        scoped_ = scoped;
        if (pin && !pin(cpu)) {
            if (!backend_.release(cpu)) return result(ErrorCode::ReleaseFailed);
            cpu_ = -1;
            return result(ErrorCode::PinFailed);
        }
        return result();
    }
    bool release(int cpu, bool scoped, bool destroying = false) {
        std::lock_guard<std::mutex> guard(lock_);
        if (cpu < 0) return result(ErrorCode::InvalidCpu);
        if (cpu != cpu_ || scoped != scoped_) return result(ErrorCode::NotOwner);
        if (!backend_.release(cpu)) {
            // Only an expiring guard can transfer recovery to unreserve_cpu().
            if (destroying) scoped_ = false;
            return result(ErrorCode::ReleaseFailed);
        }
        cpu_ = -1;
        return result();
    }
};

inline ReservationOwner<NativeReservation>& reservation_owner() {
    static ReservationOwner<NativeReservation> owner;
    return owner;
}
}  // namespace detail

inline bool supports_cpu_reservation() noexcept {
    return detail::NativeReservation::supported();
}
inline std::vector<int> reserved_cpus() {
    return detail::cpu_inventory().reserved;
}
inline std::vector<int> available_cpus() {
    return detail::cpu_inventory().available;
}
inline bool is_cpu_reserved(int cpu) {
    const auto reserved = reserved_cpus();
    return std::find(reserved.begin(), reserved.end(), cpu) != reserved.end();
}
/// Hold a process-wide lease until unreserve_cpu() or normal shutdown.
[[nodiscard]] inline bool reserve_cpu(int cpu) {
    return detail::reservation_owner().acquire(cpu, false);
}
/// Hold the CPU until normal process exit and pin only the calling thread.
[[nodiscard]] inline bool reserve_and_pin_cpu(int cpu) {
    return detail::reservation_owner().acquire(cpu, false, pin_to_cpu);
}
/// Also retries failed cleanup after a scoped owner has been destroyed.
[[nodiscard]] inline bool unreserve_cpu(int cpu) {
    return detail::reservation_owner().release(cpu, false);
}

/// A failed explicit release keeps ownership while the guard is alive.
class ScopedCpuReservation {
    int cpu_;

public:
    explicit ScopedCpuReservation(int cpu)
        : cpu_(detail::reservation_owner().acquire(cpu, true) ? cpu : -1) {}
    ScopedCpuReservation(const ScopedCpuReservation&) = delete;
    ScopedCpuReservation& operator=(const ScopedCpuReservation&) = delete;
    ~ScopedCpuReservation() {
        if (valid()) detail::reservation_owner().release(cpu_, true, true);
    }
    bool valid() const noexcept { return cpu_ >= 0; }
    bool release() {
        if (!valid()) return detail::result(ErrorCode::NotOwner);
        if (!detail::reservation_owner().release(cpu_, true)) return false;
        cpu_ = -1;
        return true;
    }
};
}  // namespace lat
