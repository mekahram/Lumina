// VxWorks SMP kernel API. Included inside lat::detail after the SDK headers.
// The CMake probe compiles this adapter against the target toolchain.
#pragma once

inline bool vx_change(STATUS (*change)(cpuset_t), cpuset_t requested) noexcept {
    return change(requested) == OK;
}

inline bool vx_change(STATUS (*change)(cpuset_t, cpuset_t*), cpuset_t requested) noexcept {
    cpuset_t changed;
    CPUSET_ZERO(changed);
    return change(requested, &changed) == OK && changed == requested;
}

inline CpuInventory cpu_inventory() {
    CpuInventory result;
    const cpuset_t enabled = vxCpuEnabledGet();
    const cpuset_t reserved = vxCpuReservedGet();
    for (unsigned i = 0; i < sizeof(cpuset_t) * CHAR_BIT; ++i) {
        if (CPUSET_ISSET(reserved, i))
            result.reserved.push_back(static_cast<int>(i));
        else if (CPUSET_ISSET(enabled, i))
            result.available.push_back(static_cast<int>(i));
    }
    return result;
}

struct VxReservation {
    static bool supported() noexcept { return true; }
    bool acquire(int cpu) noexcept {
        if (cpu < 0 || static_cast<unsigned>(cpu) >= sizeof(cpuset_t) * CHAR_BIT)
            return result(ErrorCode::InvalidCpu);
        cpuset_t mask;
        CPUSET_ZERO(mask);
        CPUSET_SET(mask, static_cast<unsigned>(cpu));
        if (!(vxCpuEnabledGet() & mask)) return result(ErrorCode::InvalidCpu);
        if (vxCpuReservedGet() & mask) return result(ErrorCode::CpuAlreadyReserved);
        return vx_change(&vxCpuReserve, mask);
    }
    bool release(int cpu) noexcept {
        cpuset_t mask;
        CPUSET_ZERO(mask);
        CPUSET_SET(mask, static_cast<unsigned>(cpu));
        return !(vxCpuReservedGet() & mask) || vx_change(&vxCpuUnreserve, mask);
    }
};
