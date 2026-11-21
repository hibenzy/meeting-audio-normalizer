#pragma once

#include <Windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

inline constexpr wchar_t kLegacyR6SystemGainApoClsid[] =
    L"{743DBBC0-7F11-4AC0-9D8E-77841AC10A01}";

enum class ApoInstallPreflightStatus {
    ReadyForPackage,
    ProductApoReferenceFound,
    LegacyR6ReferenceNeedsRecovery,
    ExistingEffectChainNeedsValidation,
    FxPropertiesMissing,
    InvalidFxProperties,
};

struct ApoFxRegistryValue {
    std::wstring name;
    DWORD type = REG_NONE;
    std::vector<std::uint8_t> data;
};

struct ApoEndpointFxSnapshot {
    std::wstring endpointId;
    std::wstring endpointGuid;
    bool keyExists = false;
    std::vector<ApoFxRegistryValue> values;
};

struct ApoInstallPreflightResult {
    ApoInstallPreflightStatus status = ApoInstallPreflightStatus::InvalidFxProperties;
    std::wstring reason;
    std::vector<std::wstring> referencedClsids;
};

// Reads the selected render endpoint's FxProperties values without modifying them.
bool CaptureApoEndpointFxSnapshot(std::wstring_view endpointId,
    ApoEndpointFxSnapshot* snapshot, std::wstring* errorMessage);

// Classifies only the EFX and composite EFX entries used by the installer.
// Existing third-party/device chains are held for an explicitly validated profile.
ApoInstallPreflightResult ClassifyApoEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& snapshot);

const wchar_t* ToString(ApoInstallPreflightStatus status) noexcept;

}  // namespace meeting_audio
