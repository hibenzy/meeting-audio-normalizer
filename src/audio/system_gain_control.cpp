#include "meeting_audio/system_gain_control.h"

#include "meeting_audio/system_gain_stage.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>
#include <sddl.h>
#include <vector>

namespace meeting_audio {
namespace {

constexpr LONG kInitializing = 1;
constexpr LONG kReady = 2;
constexpr LONG kAbiVersion = 9;
constexpr unsigned kInitializationWaitCount = 100;
constexpr ULONGLONG kControlTimeoutMs = 1500;
constexpr LONG kMeasurementHasSample = 0x1;
constexpr LONG kMeasurementSilent = 0x2;
constexpr LONG kMeasurementMomentaryValid = 0x4;
constexpr LONG kMeasurementRmsWindowValid = 0x8;

LONG EncodeFloat(float value) noexcept {
    return std::bit_cast<LONG>(value);
}

float DecodeFloat(LONG value) noexcept {
    return std::bit_cast<float>(value);
}

std::uint64_t HashEndpointId(const std::wstring& endpointId) noexcept {
    try {
        if (endpointId.empty() || endpointId.size() >= INT_MAX) {
            return 0;
        }
        const int required = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
            endpointId.c_str(), -1, nullptr, 0, nullptr, nullptr, 0);
        if (required <= 1) {
            return 0;
        }
        std::wstring normalized(static_cast<std::size_t>(required), L'\0');
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                endpointId.c_str(), -1, normalized.data(), required,
                nullptr, nullptr, 0) != required) {
            return 0;
        }

        std::uint64_t hash = 14695981039346656037ull;
        for (int index = 0; index < required - 1; ++index) {
            const auto character = static_cast<std::uint16_t>(normalized[index]);
            hash ^= character & 0xffu;
            hash *= 1099511628211ull;
            hash ^= character >> 8;
            hash *= 1099511628211ull;
        }
        return hash == 0 ? 1 : hash;
    } catch (...) {
        return 0;
    }
}

void SetError(std::wstring* errorMessage, const wchar_t* operation) {
    if (errorMessage != nullptr) {
        const DWORD error = GetLastError();
        *errorMessage = operation;
        *errorMessage += L" failed with Win32 error ";
        *errorMessage += std::to_wstring(error);
    }
}

bool CreateMappingSecurityAttributes(
    SECURITY_ATTRIBUTES* attributes,
    PSECURITY_DESCRIPTOR* securityDescriptor,
    std::wstring* errorMessage) {
    if (attributes == nullptr || securityDescriptor == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Shared mapping security output is required";
        }
        return false;
    }
    *securityDescriptor = nullptr;

    HANDLE processToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &processToken)) {
        SetError(errorMessage, L"OpenProcessToken");
        return false;
    }

    DWORD tokenInfoSize = 0;
    GetTokenInformation(processToken, TokenUser, nullptr, 0, &tokenInfoSize);
    std::vector<std::byte> tokenInfo(tokenInfoSize);
    if (tokenInfoSize == 0 || !GetTokenInformation(processToken, TokenUser,
            tokenInfo.data(), tokenInfoSize, &tokenInfoSize)) {
        SetError(errorMessage, L"GetTokenInformation(TokenUser)");
        CloseHandle(processToken);
        return false;
    }
    CloseHandle(processToken);

    const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(tokenInfo.data());
    LPWSTR userSid = nullptr;
    if (!ConvertSidToStringSidW(tokenUser->User.Sid, &userSid)) {
        SetError(errorMessage, L"ConvertSidToStringSidW");
        return false;
    }

    // Limit control to this user and the isolated Windows audio host. The low
    // integrity label allows a low-integrity host to map the shared section.
    constexpr wchar_t kMappingAccess[] = L"0x00020006";
    std::wstring sddl = L"D:P(A;;";
    sddl += kMappingAccess;
    sddl += L";;;";
    sddl += userSid;
    sddl += L")(A;;";
    sddl += kMappingAccess;
    sddl += L";;;LS)(A;;";
    sddl += kMappingAccess;
    sddl += L";;;SY)(A;;";
    sddl += kMappingAccess;
    sddl += L";;;IU)S:(ML;;NW;;;LW)";
    LocalFree(userSid);

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, securityDescriptor, nullptr)) {
        SetError(errorMessage,
            L"ConvertStringSecurityDescriptorToSecurityDescriptorW");
        return false;
    }

    attributes->nLength = sizeof(*attributes);
    attributes->lpSecurityDescriptor = *securityDescriptor;
    attributes->bInheritHandle = FALSE;
    return true;
}

}  // namespace

struct SystemGainControl::SharedState {
    struct EndpointProcessSlot {
        alignas(8) volatile LONG64 endpointHash = 0;
        alignas(8) volatile LONG64 processCount = 0;
        alignas(8) volatile LONG64 measurementSequence = 0;
        alignas(8) volatile LONG64 controllerToken = 0;
        alignas(8) volatile LONG64 controllerGeneration = 0;
        alignas(8) volatile LONG64 controlHeartbeatTickCount = 0;
        alignas(8) volatile LONG64 heartbeatOwnerToken = 0;
        alignas(8) volatile LONG64 heartbeatGeneration = 0;
        alignas(8) volatile LONG64 enabledOwnerToken = 0;
        alignas(8) volatile LONG64 enabledGeneration = 0;
        alignas(8) volatile LONG64 targetOwnerToken = 0;
        alignas(8) volatile LONG64 targetGeneration = 0;
        volatile LONG controlEnabled = 0;
        volatile LONG targetGainDb = 0;
        volatile LONG appliedGainDb = 0;
        volatile LONG inputPeak = 0;
        volatile LONG outputPeak = 0;
        volatile LONG peakLimited = 0;
        volatile LONG rmsDbfs = 0;
        volatile LONG momentaryLufs = 0;
        volatile LONG frames = 0;
        volatile LONG measurementFlags = 0;
    };

    volatile LONG initializationState = 0;
    volatile LONG abiVersion = 0;
    volatile LONG enabled = 0;
    volatile LONG targetGainDb = 0;
    volatile LONG appliedGainDb = 0;
    volatile LONG inputPeak = 0;
    volatile LONG outputPeak = 0;
    volatile LONG peakLimited = 0;
    alignas(8) volatile LONG64 heartbeatTickCount = 0;
    alignas(8) volatile LONG64 apoProcessCount = 0;
    EndpointProcessSlot endpointSlots[kEndpointSlotCount]{};
};

SystemGainControl::~SystemGainControl() {
    Close();
}

bool SystemGainControl::Open(const std::wstring& mappingName,
                             bool createIfMissing,
                             std::wstring* errorMessage,
                             DWORD* win32Error) {
    Close();
    if (win32Error != nullptr) {
        *win32Error = ERROR_SUCCESS;
    }
    if (mappingName.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A shared-memory mapping name is required";
        }
        if (win32Error != nullptr) {
            *win32Error = ERROR_INVALID_PARAMETER;
        }
        return false;
    }

    mappingHandle_ = OpenFileMappingW(
        FILE_MAP_READ | FILE_MAP_WRITE, FALSE, mappingName.c_str());
    DWORD mappingError = mappingHandle_ == nullptr ? GetLastError() : ERROR_SUCCESS;
    const wchar_t* mappingOperation = L"OpenFileMappingW";
    if (mappingHandle_ == nullptr && createIfMissing &&
        mappingError == ERROR_FILE_NOT_FOUND) {
        SECURITY_ATTRIBUTES securityAttributes{};
        PSECURITY_DESCRIPTOR securityDescriptor = nullptr;
        if (!CreateMappingSecurityAttributes(
                &securityAttributes, &securityDescriptor, errorMessage)) {
            if (win32Error != nullptr) {
                *win32Error = GetLastError();
            }
            return false;
        }
        mappingOperation = L"CreateFileMappingW";
        mappingHandle_ = CreateFileMappingW(
            INVALID_HANDLE_VALUE, &securityAttributes, PAGE_READWRITE, 0,
            static_cast<DWORD>(sizeof(SharedState)), mappingName.c_str());
        mappingError = mappingHandle_ == nullptr ? GetLastError() : ERROR_SUCCESS;
        if (securityDescriptor != nullptr) {
            LocalFree(securityDescriptor);
        }
    }
    if (mappingHandle_ == nullptr) {
        if (win32Error != nullptr) {
            *win32Error = mappingError;
        }
        SetLastError(mappingError);
        SetError(errorMessage, mappingOperation);
        return false;
    }

    sharedState_ = static_cast<SharedState*>(MapViewOfFile(
        mappingHandle_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
        sizeof(SharedState)));
    if (sharedState_ == nullptr) {
        const DWORD error = GetLastError();
        if (win32Error != nullptr) {
            *win32Error = error;
        }
        SetLastError(error);
        SetError(errorMessage, L"MapViewOfFile");
        Close();
        return false;
    }

    if (createIfMissing &&
        InterlockedCompareExchange(&sharedState_->initializationState,
            kInitializing, 0) == 0) {
        InterlockedExchange(&sharedState_->abiVersion, kAbiVersion);
        InterlockedExchange(&sharedState_->enabled, 0);
        InterlockedExchange(&sharedState_->targetGainDb, EncodeFloat(0.0f));
        InterlockedExchange(&sharedState_->appliedGainDb, EncodeFloat(0.0f));
        InterlockedExchange(&sharedState_->inputPeak, EncodeFloat(0.0f));
        InterlockedExchange(&sharedState_->outputPeak, EncodeFloat(0.0f));
        InterlockedExchange(&sharedState_->peakLimited, 0);
        InterlockedExchange64(&sharedState_->heartbeatTickCount, 0);
        InterlockedExchange64(&sharedState_->apoProcessCount, 0);
        for (auto& slot : sharedState_->endpointSlots) {
            InterlockedExchange64(&slot.endpointHash, 0);
            InterlockedExchange64(&slot.processCount, 0);
            InterlockedExchange64(&slot.measurementSequence, 0);
            InterlockedExchange64(&slot.controllerToken, 0);
            InterlockedExchange64(&slot.controllerGeneration, 0);
            InterlockedExchange64(&slot.controlHeartbeatTickCount, 0);
            InterlockedExchange64(&slot.heartbeatOwnerToken, 0);
            InterlockedExchange64(&slot.heartbeatGeneration, 0);
            InterlockedExchange64(&slot.enabledOwnerToken, 0);
            InterlockedExchange64(&slot.enabledGeneration, 0);
            InterlockedExchange64(&slot.targetOwnerToken, 0);
            InterlockedExchange64(&slot.targetGeneration, 0);
            InterlockedExchange(&slot.controlEnabled, 0);
            InterlockedExchange(&slot.targetGainDb, EncodeFloat(0.0f));
            InterlockedExchange(&slot.appliedGainDb, EncodeFloat(0.0f));
            InterlockedExchange(&slot.inputPeak, EncodeFloat(0.0f));
            InterlockedExchange(&slot.outputPeak, EncodeFloat(0.0f));
            InterlockedExchange(&slot.peakLimited, 0);
            InterlockedExchange(&slot.rmsDbfs, EncodeFloat(-96.0f));
            InterlockedExchange(&slot.momentaryLufs, EncodeFloat(-96.0f));
            InterlockedExchange(&slot.frames, 0);
            InterlockedExchange(&slot.measurementFlags, 0);
        }
        MemoryBarrier();
        InterlockedExchange(&sharedState_->initializationState, kReady);
    }

    for (unsigned attempt = 0; attempt < kInitializationWaitCount; ++attempt) {
        const LONG state = InterlockedCompareExchange(
            &sharedState_->initializationState, 0, 0);
        if (state == kReady) {
            break;
        }
        if (state != kInitializing) {
            if (errorMessage != nullptr) {
                *errorMessage = L"The shared APO control block is not initialized";
            }
            if (win32Error != nullptr) {
                *win32Error = state == 0 ? ERROR_IO_PENDING : ERROR_INVALID_DATA;
            }
            Close();
            return false;
        }
        Sleep(1);
    }

    const LONG initializationState = InterlockedCompareExchange(
        &sharedState_->initializationState, 0, 0);
    if (initializationState != kReady) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The shared APO control block is not ready";
        }
        if (win32Error != nullptr) {
            *win32Error = initializationState == kInitializing
                ? ERROR_IO_PENDING : ERROR_INVALID_DATA;
        }
        Close();
        return false;
    }
    if (InterlockedCompareExchange(&sharedState_->abiVersion, 0, 0) != kAbiVersion) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The shared APO control block version is unsupported";
        }
        if (win32Error != nullptr) {
            *win32Error = ERROR_REVISION_MISMATCH;
        }
        Close();
        return false;
    }
    return true;
}

void SystemGainControl::Close() noexcept {
    ReleaseEndpointControl();
    if (sharedState_ != nullptr) {
        UnmapViewOfFile(sharedState_);
        sharedState_ = nullptr;
    }
    if (mappingHandle_ != nullptr) {
        CloseHandle(mappingHandle_);
        mappingHandle_ = nullptr;
    }
}

bool SystemGainControl::AcquireEndpointControl(
    const std::wstring& endpointId, std::wstring* errorMessage,
    DWORD* win32Error) noexcept {
    if (win32Error != nullptr) {
        *win32Error = ERROR_SUCCESS;
    }
    if (sharedState_ == nullptr || endpointId.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An open control mapping and endpoint ID are required";
        }
        if (win32Error != nullptr) {
            *win32Error = ERROR_INVALID_PARAMETER;
        }
        return false;
    }
    std::uint32_t slotIndex = kInvalidEndpointSlot;
    if (!RegisterApoEndpoint(endpointId, &slotIndex)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"No shared APO endpoint control slot is available";
        }
        if (win32Error != nullptr) {
            *win32Error = ERROR_NOT_ENOUGH_MEMORY;
        }
        return false;
    }
    if (endpointControlSlot_ == slotIndex && endpointControlToken_ != 0) {
        const bool refreshed = RefreshEndpointControlLease();
        if (!refreshed) {
            if (errorMessage != nullptr) {
                *errorMessage = L"The APO endpoint control lease could not be refreshed";
            }
            if (win32Error != nullptr) {
                *win32Error = ERROR_BUSY;
            }
        }
        return refreshed;
    }
    if (endpointControlSlot_ != kInvalidEndpointSlot) {
        ReleaseEndpointControl();
    }
    auto& slot = sharedState_->endpointSlots[slotIndex];
    if (endpointControlToken_ == 0) {
        endpointControlToken_ =
            (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) ^
            GetTickCount64() ^ reinterpret_cast<std::uintptr_t>(this);
        if (endpointControlToken_ == 0) endpointControlToken_ = 1;
    }

    const LONG64 token = static_cast<LONG64>(endpointControlToken_);
    LONG64 current = InterlockedCompareExchange64(&slot.controllerToken, 0, 0);
    for (;;) {
        const LONG64 generation = InterlockedCompareExchange64(
            &slot.controllerGeneration, 0, 0);
        const LONG64 heartbeatOwner = InterlockedCompareExchange64(
            &slot.heartbeatOwnerToken, 0, 0);
        const LONG64 heartbeatGeneration = InterlockedCompareExchange64(
            &slot.heartbeatGeneration, 0, 0);
        const ULONGLONG heartbeat = static_cast<ULONGLONG>(
            InterlockedCompareExchange64(&slot.controlHeartbeatTickCount, 0, 0));
        const ULONGLONG now = GetTickCount64();
        const bool leaseFresh = current != 0 && heartbeatOwner == current &&
            heartbeatGeneration == generation && heartbeat != 0 && now >= heartbeat &&
            now - heartbeat <= kControlTimeoutMs;
        if (current != 0 && current != token && leaseFresh) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Another process currently owns APO control for this endpoint";
            }
            if (win32Error != nullptr) {
                *win32Error = ERROR_BUSY;
            }
            return false;
        }
        if (current == token) {
            endpointControlGeneration_ = static_cast<std::uint64_t>(generation);
            endpointControlSlot_ = slotIndex;
            InterlockedExchange64(&slot.controlHeartbeatTickCount,
                static_cast<LONG64>(now));
            InterlockedExchange64(&slot.heartbeatOwnerToken, token);
            InterlockedExchange64(&slot.heartbeatGeneration, generation);
            return true;
        }
        const LONG64 observed = InterlockedCompareExchange64(
            &slot.controllerToken, token, current);
        if (observed == current) {
            const LONG64 nextGeneration = InterlockedIncrement64(
                &slot.controllerGeneration);
            endpointControlSlot_ = slotIndex;
            endpointControlGeneration_ = static_cast<std::uint64_t>(nextGeneration);
            InterlockedExchange(&slot.targetGainDb, EncodeFloat(0.0f));
            InterlockedExchange64(&slot.targetOwnerToken, token);
            InterlockedExchange64(&slot.targetGeneration, nextGeneration);
            InterlockedExchange(&slot.controlEnabled, 0);
            InterlockedExchange64(&slot.enabledOwnerToken, token);
            InterlockedExchange64(&slot.enabledGeneration, nextGeneration);
            InterlockedExchange64(&slot.controlHeartbeatTickCount,
                static_cast<LONG64>(now));
            InterlockedExchange64(&slot.heartbeatOwnerToken, token);
            InterlockedExchange64(&slot.heartbeatGeneration, nextGeneration);
            return true;
        }
        current = observed;
    }
}

void SystemGainControl::ReleaseEndpointControl() noexcept {
    if (sharedState_ == nullptr || endpointControlSlot_ == kInvalidEndpointSlot ||
        endpointControlSlot_ >= kEndpointSlotCount || endpointControlToken_ == 0) {
        endpointControlSlot_ = kInvalidEndpointSlot;
        endpointControlGeneration_ = 0;
        return;
    }
    auto& slot = sharedState_->endpointSlots[endpointControlSlot_];
    const LONG64 token = static_cast<LONG64>(endpointControlToken_);
    const LONG64 generation = static_cast<LONG64>(endpointControlGeneration_);
    if (InterlockedCompareExchange64(&slot.controllerToken, 0, 0) == token &&
        InterlockedCompareExchange64(&slot.controllerGeneration, 0, 0) == generation) {
        InterlockedExchange(&slot.targetGainDb, EncodeFloat(0.0f));
        InterlockedExchange64(&slot.targetOwnerToken, token);
        InterlockedExchange64(&slot.targetGeneration, generation);
        InterlockedExchange(&slot.controlEnabled, 0);
        InterlockedExchange64(&slot.enabledOwnerToken, token);
        InterlockedExchange64(&slot.enabledGeneration, generation);
        InterlockedExchange64(&slot.controlHeartbeatTickCount, 0);
        InterlockedExchange64(&slot.heartbeatOwnerToken, 0);
        InterlockedExchange64(&slot.heartbeatGeneration, 0);
        InterlockedCompareExchange64(&slot.controllerToken, 0, token);
    }
    endpointControlSlot_ = kInvalidEndpointSlot;
    endpointControlGeneration_ = 0;
}

bool SystemGainControl::RefreshEndpointControlLease() noexcept {
    if (sharedState_ == nullptr || endpointControlSlot_ >= kEndpointSlotCount ||
        endpointControlToken_ == 0 || endpointControlGeneration_ == 0) {
        return false;
    }
    auto& slot = sharedState_->endpointSlots[endpointControlSlot_];
    const LONG64 token = static_cast<LONG64>(endpointControlToken_);
    const LONG64 generation = static_cast<LONG64>(endpointControlGeneration_);
    if (InterlockedCompareExchange64(&slot.controllerToken, 0, 0) != token ||
        InterlockedCompareExchange64(&slot.controllerGeneration, 0, 0) != generation ||
        InterlockedCompareExchange(&slot.controlEnabled, 0, 0) == 0 ||
        InterlockedCompareExchange64(&slot.enabledOwnerToken, 0, 0) != token ||
        InterlockedCompareExchange64(&slot.enabledGeneration, 0, 0) != generation) {
        return false;
    }
    InterlockedExchange64(&slot.controlHeartbeatTickCount,
        static_cast<LONG64>(GetTickCount64()));
    InterlockedExchange64(&slot.heartbeatOwnerToken, token);
    InterlockedExchange64(&slot.heartbeatGeneration, generation);
    return true;
}

bool SystemGainControl::SetEndpointEnabled(bool enabled) noexcept {
    if (sharedState_ == nullptr || endpointControlSlot_ >= kEndpointSlotCount ||
        endpointControlToken_ == 0 || endpointControlGeneration_ == 0) {
        return false;
    }
    auto& slot = sharedState_->endpointSlots[endpointControlSlot_];
    const LONG64 token = static_cast<LONG64>(endpointControlToken_);
    const LONG64 generation = static_cast<LONG64>(endpointControlGeneration_);
    if (InterlockedCompareExchange64(&slot.controllerToken, 0, 0) != token ||
        InterlockedCompareExchange64(&slot.controllerGeneration, 0, 0) != generation) {
        return false;
    }
    if (enabled) {
        InterlockedExchange64(&slot.controlHeartbeatTickCount,
            static_cast<LONG64>(GetTickCount64()));
        InterlockedExchange64(&slot.heartbeatOwnerToken, token);
        InterlockedExchange64(&slot.heartbeatGeneration, generation);
    }
    InterlockedExchange(&slot.controlEnabled, enabled ? 1 : 0);
    InterlockedExchange64(&slot.enabledOwnerToken, token);
    InterlockedExchange64(&slot.enabledGeneration, generation);
    return true;
}

bool SystemGainControl::SetEndpointTargetGainDb(float gainDb) noexcept {
    if (sharedState_ == nullptr || !std::isfinite(gainDb) ||
        endpointControlSlot_ >= kEndpointSlotCount || endpointControlToken_ == 0 ||
        endpointControlGeneration_ == 0) {
        return false;
    }
    auto& slot = sharedState_->endpointSlots[endpointControlSlot_];
    const LONG64 token = static_cast<LONG64>(endpointControlToken_);
    const LONG64 generation = static_cast<LONG64>(endpointControlGeneration_);
    if (InterlockedCompareExchange64(&slot.controllerToken, 0, 0) != token ||
        InterlockedCompareExchange64(&slot.controllerGeneration, 0, 0) != generation) {
        return false;
    }
    gainDb = std::clamp(gainDb, SystemGainStage::kMinimumGainDb,
        SystemGainStage::kMaximumGainDb);
    InterlockedExchange(&slot.targetGainDb, EncodeFloat(gainDb));
    InterlockedExchange64(&slot.targetOwnerToken, token);
    InterlockedExchange64(&slot.targetGeneration, generation);
    return true;
}

bool SystemGainControl::ReadEndpointControl(
    std::uint32_t endpointSlot, SystemGainSnapshot* snapshot) const noexcept {
    if (sharedState_ == nullptr || snapshot == nullptr ||
        endpointSlot >= kEndpointSlotCount || InterlockedCompareExchange(
            &sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    auto& slot = sharedState_->endpointSlots[endpointSlot];
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        const LONG64 ownerBefore = InterlockedCompareExchange64(
            &slot.controllerToken, 0, 0);
        const LONG64 generationBefore = InterlockedCompareExchange64(
            &slot.controllerGeneration, 0, 0);
        SystemGainSnapshot next;
        const LONG64 heartbeatOwner = InterlockedCompareExchange64(
            &slot.heartbeatOwnerToken, 0, 0);
        const LONG64 heartbeatGeneration = InterlockedCompareExchange64(
            &slot.heartbeatGeneration, 0, 0);
        const ULONGLONG heartbeat = static_cast<ULONGLONG>(
            InterlockedCompareExchange64(&slot.controlHeartbeatTickCount, 0, 0));
        const LONG64 enabledOwner = InterlockedCompareExchange64(
            &slot.enabledOwnerToken, 0, 0);
        const LONG64 enabledGeneration = InterlockedCompareExchange64(
            &slot.enabledGeneration, 0, 0);
        const LONG64 targetOwner = InterlockedCompareExchange64(
            &slot.targetOwnerToken, 0, 0);
        const LONG64 targetGeneration = InterlockedCompareExchange64(
            &slot.targetGeneration, 0, 0);
        next.enabled = InterlockedCompareExchange(&slot.controlEnabled, 0, 0) != 0 &&
            ownerBefore != 0 && enabledOwner == ownerBefore &&
            enabledGeneration == generationBefore && heartbeatOwner == ownerBefore &&
            heartbeatGeneration == generationBefore;
        next.targetGainDb = targetOwner == ownerBefore &&
            targetGeneration == generationBefore
            ? DecodeFloat(InterlockedCompareExchange(&slot.targetGainDb, 0, 0))
            : 0.0f;
        next.appliedGainDb = DecodeFloat(InterlockedCompareExchange(
            &slot.appliedGainDb, 0, 0));
        next.inputPeak = DecodeFloat(InterlockedCompareExchange(&slot.inputPeak, 0, 0));
        next.outputPeak = DecodeFloat(InterlockedCompareExchange(&slot.outputPeak, 0, 0));
        next.peakLimited = InterlockedCompareExchange(&slot.peakLimited, 0, 0) != 0;
        next.apoProcessCount = static_cast<std::uint64_t>(InterlockedCompareExchange64(
            &slot.processCount, 0, 0));
        const LONG64 ownerAfter = InterlockedCompareExchange64(
            &slot.controllerToken, 0, 0);
        const LONG64 generationAfter = InterlockedCompareExchange64(
            &slot.controllerGeneration, 0, 0);
        if (ownerBefore != ownerAfter || generationBefore != generationAfter) {
            continue;
        }
        const ULONGLONG now = GetTickCount64();
        if (next.enabled && (heartbeat == 0 || now < heartbeat ||
                now - heartbeat > kControlTimeoutMs)) {
            next.enabled = false;
            next.controlTimedOut = true;
        }
        *snapshot = next;
        return true;
    }
    return false;
}

void SystemGainControl::PublishEndpoint(
    std::uint32_t endpointSlot, float appliedGainDb, float inputPeak,
    float outputPeak, bool peakLimited) noexcept {
    if (sharedState_ == nullptr || endpointSlot >= kEndpointSlotCount ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return;
    }
    auto& slot = sharedState_->endpointSlots[endpointSlot];
    InterlockedExchange(&slot.appliedGainDb, EncodeFloat(appliedGainDb));
    InterlockedExchange(&slot.inputPeak, EncodeFloat(inputPeak));
    InterlockedExchange(&slot.outputPeak, EncodeFloat(outputPeak));
    InterlockedExchange(&slot.peakLimited, peakLimited ? 1 : 0);
}

bool SystemGainControl::SetEnabled(bool enabled) noexcept {
    if (endpointControlSlot_ != kInvalidEndpointSlot) {
        return SetEndpointEnabled(enabled);
    }
    if (sharedState_ == nullptr || InterlockedCompareExchange(
            &sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    if (enabled) {
        InterlockedExchange64(&sharedState_->heartbeatTickCount,
            static_cast<LONG64>(GetTickCount64()));
    }
    InterlockedExchange(&sharedState_->enabled, enabled ? 1 : 0);
    return true;
}

bool SystemGainControl::Heartbeat() noexcept {
    if (endpointControlSlot_ != kInvalidEndpointSlot) {
        return RefreshEndpointControlLease();
    }
    if (sharedState_ == nullptr || InterlockedCompareExchange(
            &sharedState_->initializationState, 0, 0) != kReady ||
        InterlockedCompareExchange(&sharedState_->enabled, 0, 0) == 0) {
        return false;
    }
    InterlockedExchange64(&sharedState_->heartbeatTickCount,
        static_cast<LONG64>(GetTickCount64()));
    return true;
}

bool SystemGainControl::RefreshEnabledLease() noexcept {
    if (Heartbeat()) {
        return true;
    }
    return SetEnabled(true);
}

bool SystemGainControl::SetTargetGainDb(float gainDb) noexcept {
    if (endpointControlSlot_ != kInvalidEndpointSlot) {
        return SetEndpointTargetGainDb(gainDb);
    }
    if (sharedState_ == nullptr || !std::isfinite(gainDb) ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    gainDb = std::clamp(gainDb, SystemGainStage::kMinimumGainDb,
        SystemGainStage::kMaximumGainDb);
    InterlockedExchange(&sharedState_->targetGainDb, EncodeFloat(gainDb));
    return true;
}

bool SystemGainControl::Read(SystemGainSnapshot* snapshot) const noexcept {
    if (endpointControlSlot_ != kInvalidEndpointSlot) {
        return ReadEndpointControl(endpointControlSlot_, snapshot);
    }
    if (sharedState_ == nullptr || snapshot == nullptr ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    SystemGainSnapshot next;
    next.enabled = InterlockedCompareExchange(&sharedState_->enabled, 0, 0) != 0;
    next.targetGainDb = DecodeFloat(InterlockedCompareExchange(
        &sharedState_->targetGainDb, 0, 0));
    next.appliedGainDb = DecodeFloat(InterlockedCompareExchange(
        &sharedState_->appliedGainDb, 0, 0));
    next.inputPeak = DecodeFloat(InterlockedCompareExchange(
        &sharedState_->inputPeak, 0, 0));
    next.outputPeak = DecodeFloat(InterlockedCompareExchange(
        &sharedState_->outputPeak, 0, 0));
    next.peakLimited = InterlockedCompareExchange(
        &sharedState_->peakLimited, 0, 0) != 0;
    next.apoProcessCount = static_cast<std::uint64_t>(InterlockedCompareExchange64(
        &sharedState_->apoProcessCount, 0, 0));
    next.controlTimedOut = false;
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG heartbeat = static_cast<ULONGLONG>(InterlockedCompareExchange64(
        &sharedState_->heartbeatTickCount, 0, 0));
    if (next.enabled && (heartbeat == 0 || now < heartbeat ||
            now - heartbeat > kControlTimeoutMs)) {
        InterlockedCompareExchange(&sharedState_->enabled, 0, 1);
        next.enabled = false;
        next.controlTimedOut = true;
    }
    *snapshot = next;
    return true;
}

bool SystemGainControl::RegisterApoEndpoint(
    const std::wstring& endpointId, std::uint32_t* slot) noexcept {
    if (sharedState_ == nullptr || slot == nullptr ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    const std::uint64_t endpointHash = HashEndpointId(endpointId);
    if (endpointHash == 0) {
        return false;
    }
    for (std::uint32_t index = 0; index < kEndpointSlotCount; ++index) {
        auto& endpointSlot = sharedState_->endpointSlots[index];
        LONG64 current = InterlockedCompareExchange64(
            &endpointSlot.endpointHash, 0, 0);
        if (static_cast<std::uint64_t>(current) == endpointHash) {
            *slot = index;
            return true;
        }
        if (current == 0) {
            current = InterlockedCompareExchange64(
                &endpointSlot.endpointHash,
                static_cast<LONG64>(endpointHash), 0);
            if (current == 0 || static_cast<std::uint64_t>(current) == endpointHash) {
                *slot = index;
                return true;
            }
        }
    }
    return false;
}

bool SystemGainControl::ReadEndpointProcessCount(
    const std::wstring& endpointId, std::uint64_t* count) const noexcept {
    if (sharedState_ == nullptr || count == nullptr ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    const std::uint64_t endpointHash = HashEndpointId(endpointId);
    if (endpointHash == 0) {
        return false;
    }
    for (std::uint32_t index = 0; index < kEndpointSlotCount; ++index) {
        auto& endpointSlot = sharedState_->endpointSlots[index];
        const LONG64 current = InterlockedCompareExchange64(
            &endpointSlot.endpointHash, 0, 0);
        if (static_cast<std::uint64_t>(current) == endpointHash) {
            *count = static_cast<std::uint64_t>(InterlockedCompareExchange64(
                &endpointSlot.processCount, 0, 0));
            return true;
        }
    }
    return false;
}

bool SystemGainControl::ReadEndpointMeasurement(
    const std::wstring& endpointId,
    SystemGainEndpointMeasurement* measurement) const noexcept {
    if (sharedState_ == nullptr || measurement == nullptr ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return false;
    }
    const std::uint64_t endpointHash = HashEndpointId(endpointId);
    if (endpointHash == 0) {
        return false;
    }

    for (auto& endpointSlot : sharedState_->endpointSlots) {
        if (static_cast<std::uint64_t>(InterlockedCompareExchange64(
                &endpointSlot.endpointHash, 0, 0)) != endpointHash) {
            continue;
        }

        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            const LONG64 before = InterlockedCompareExchange64(
                &endpointSlot.measurementSequence, 0, 0);
            if ((before & 1) != 0) {
                continue;
            }
            SystemGainEndpointMeasurement next;
            next.rmsDbfs = DecodeFloat(InterlockedCompareExchange(
                &endpointSlot.rmsDbfs, 0, 0));
            next.momentaryLufs = DecodeFloat(InterlockedCompareExchange(
                &endpointSlot.momentaryLufs, 0, 0));
            next.frames = static_cast<std::uint32_t>(InterlockedCompareExchange(
                &endpointSlot.frames, 0, 0));
            const LONG flags = InterlockedCompareExchange(
                &endpointSlot.measurementFlags, 0, 0);
            MemoryBarrier();
            const LONG64 after = InterlockedCompareExchange64(
                &endpointSlot.measurementSequence, 0, 0);
            if (before == after) {
                next.sequence = static_cast<std::uint64_t>(after / 2);
                next.hasSample = (flags & kMeasurementHasSample) != 0;
                next.silent = (flags & kMeasurementSilent) != 0;
                next.rmsWindowValid = (flags & kMeasurementRmsWindowValid) != 0;
                next.momentaryLufsValid =
                    (flags & kMeasurementMomentaryValid) != 0;
                *measurement = next;
                return true;
            }
        }
        return false;
    }
    return false;
}

void SystemGainControl::ReportProcess(std::uint32_t endpointSlot) noexcept {
    if (sharedState_ != nullptr && InterlockedCompareExchange(
            &sharedState_->initializationState, 0, 0) == kReady &&
        endpointSlot < kEndpointSlotCount &&
        InterlockedCompareExchange64(
            &sharedState_->endpointSlots[endpointSlot].endpointHash, 0, 0) != 0) {
        InterlockedIncrement64(&sharedState_->apoProcessCount);
        InterlockedIncrement64(
            &sharedState_->endpointSlots[endpointSlot].processCount);
    }
}

void SystemGainControl::PublishEndpointMeasurement(
    std::uint32_t endpointSlot,
    const SystemGainEndpointMeasurement& measurement) noexcept {
    if (sharedState_ == nullptr || endpointSlot >= kEndpointSlotCount ||
        InterlockedCompareExchange(&sharedState_->initializationState, 0, 0) != kReady) {
        return;
    }
    auto& slot = sharedState_->endpointSlots[endpointSlot];
    if (InterlockedCompareExchange64(&slot.endpointHash, 0, 0) == 0) {
        return;
    }

    const LONG64 sequence = InterlockedCompareExchange64(
        &slot.measurementSequence, 0, 0);
    if ((sequence & 1) != 0 || InterlockedCompareExchange64(
            &slot.measurementSequence, sequence + 1, sequence) != sequence) {
        return;
    }

    LONG flags = 0;
    if (measurement.frames > 0) {
        flags |= kMeasurementHasSample;
    }
    if (measurement.silent) {
        flags |= kMeasurementSilent;
    }
    if (measurement.rmsWindowValid) {
        flags |= kMeasurementRmsWindowValid;
    }
    if (measurement.momentaryLufsValid) {
        flags |= kMeasurementMomentaryValid;
    }
    InterlockedExchange(&slot.rmsDbfs, EncodeFloat(measurement.rmsDbfs));
    InterlockedExchange(&slot.momentaryLufs,
        EncodeFloat(measurement.momentaryLufs));
    InterlockedExchange(&slot.frames,
        static_cast<LONG>((std::min)(measurement.frames,
            static_cast<std::uint32_t>(LONG_MAX))));
    InterlockedExchange(&slot.measurementFlags, flags);
    MemoryBarrier();
    InterlockedExchange64(&slot.measurementSequence, sequence + 2);
}

void SystemGainControl::Publish(float appliedGainDb, float inputPeak,
                               float outputPeak, bool peakLimited) noexcept {
    if (endpointControlSlot_ != kInvalidEndpointSlot) {
        PublishEndpoint(endpointControlSlot_, appliedGainDb, inputPeak,
            outputPeak, peakLimited);
        return;
    }
    if (sharedState_ == nullptr || InterlockedCompareExchange(
            &sharedState_->initializationState, 0, 0) != kReady) {
        return;
    }
    InterlockedExchange(&sharedState_->appliedGainDb, EncodeFloat(appliedGainDb));
    InterlockedExchange(&sharedState_->inputPeak, EncodeFloat(inputPeak));
    InterlockedExchange(&sharedState_->outputPeak, EncodeFloat(outputPeak));
    InterlockedExchange(&sharedState_->peakLimited, peakLimited ? 1 : 0);
}

}  // namespace meeting_audio
