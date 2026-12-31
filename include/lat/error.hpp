#pragma once

namespace lat {
/// Outcome of the most recent CPU reservation or trace control request on this thread.
enum class ErrorCode {
    Success,
    UnsupportedPlatform,
    InvalidCpu,
    CpuAlreadyReserved,
    ReservationFailed,
    PermissionDenied,
    PinFailed,
    ReleaseFailed,
    NotOwner,
    InvalidConfig,
    InvalidState,
    MemoryLimitExceeded,
    AllocationFailed,
    ThreadLimitExceeded,
    IoError,
    LabelCapacityExceeded
};

namespace detail {
inline thread_local ErrorCode operation_error = ErrorCode::Success;
inline bool result(ErrorCode code = ErrorCode::Success) noexcept {
    operation_error = code;
    return code == ErrorCode::Success;
}
}  // namespace detail

/// Read immediately after a checked operation. Recording hooks never write this value.
[[nodiscard]] inline ErrorCode last_error() noexcept {
    return detail::operation_error;
}
}  // namespace lat
