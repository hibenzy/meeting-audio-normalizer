#pragma once

#include <Windows.h>

namespace meeting_audio::apo_manager {

inline constexpr int kExitUsage = 2;
inline constexpr int kExitBlocked = 3;
inline constexpr int kExitCancelled = 4;
inline constexpr int kExitPending = 5;
inline constexpr int kExitRuntimeValidation = 6;

constexpr UINT ResultDialogIcon(int exitCode) noexcept {
    switch (exitCode) {
    case 0:
    case kExitCancelled:
    case kExitRuntimeValidation:
        return MB_ICONINFORMATION;
    case kExitPending:
        return MB_ICONWARNING;
    default:
        return MB_ICONERROR;
    }
}

}  // namespace meeting_audio::apo_manager
