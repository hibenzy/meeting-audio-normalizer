#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

inline constexpr wchar_t kLegacyR6SystemGainApoClsid[] =
    L"{743DBBC0-7F11-4AC0-9D8E-77841AC10A01}";
inline constexpr wchar_t kLegacyEfxEndpointEffectValueName[] =
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7";
inline constexpr wchar_t kCompositeEfxEndpointEffectValueName[] =
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15";

enum class ApoInstallPreflightStatus {
    ReadyForPackage,
    ProductApoReferenceFound,
    LegacyR6ReferenceNeedsRecovery,
    ExistingEffectChainNeedsValidation,
    ExistingEfxChainCanBeExtended,
    FxPropertiesMissing,
    InvalidFxProperties,
};

enum class ApoProductReferenceKind {
    None,
    ClassicGlobal,
    Componentized,
};

inline constexpr bool CanAppendApoToEndpointEfxChain(
    ApoInstallPreflightStatus status) noexcept {
    return status == ApoInstallPreflightStatus::ReadyForPackage ||
        status == ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended;
}

inline constexpr bool IsApoProductReferenceDefinitelyAbsent(
    ApoInstallPreflightStatus status) noexcept {
    return status == ApoInstallPreflightStatus::ReadyForPackage ||
        status == ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended ||
        status == ApoInstallPreflightStatus::FxPropertiesMissing;
}

inline constexpr bool IsApoEndpointSelectionChangeAllowed(
    bool selectable, bool wasSelected, bool willBeSelected) noexcept {
    return !willBeSelected || wasSelected || selectable;
}

struct ApoEndpointSelectionChanges {
    std::vector<std::wstring> installEndpointIds;
    std::vector<std::wstring> restoreEndpointIds;
};

ApoEndpointSelectionChanges PlanApoEndpointSelectionChanges(
    std::span<const std::wstring> installedEndpointIds,
    std::span<const std::wstring> requestedEndpointIds);

enum class ApoGlobalRegistrationStatus {
    NotRegistered,
    RegistrationIncomplete,
    Registered,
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

// FX\0 values attached to the exact KSCATEGORY_AUDIO interface connected to
// the selected render endpoint. The interface identifier is persisted so a
// recovery can never be redirected to a sibling pin on the same device.
struct ApoAudioInterfaceFxSnapshot {
    bool available = false;
    std::wstring interfaceId;
    std::wstring pinCategoryGuid;
    bool keyExists = false;
    std::vector<ApoFxRegistryValue> values;
};

enum class ApoEndpointFxRestorePlanStatus {
    Ready,
    NoChanges,
    Conflict,
    InvalidSnapshot,
    EndpointMismatch,
};

struct ApoEndpointFxValueRestore {
    std::wstring name;
    std::optional<ApoFxRegistryValue> expectedCurrent;
    std::optional<ApoFxRegistryValue> restoreTo;
};

struct ApoEndpointFxRestorePlan {
    ApoEndpointFxRestorePlanStatus status =
        ApoEndpointFxRestorePlanStatus::InvalidSnapshot;
    std::wstring reason;
    std::wstring endpointId;
    std::wstring endpointGuid;
    bool expectedKeyExists = false;
    bool restoreKeyExists = false;
    // Apply only after restored values have been written and the key is verified empty.
    bool removeKeyIfEmpty = false;
    std::vector<ApoEndpointFxValueRestore> values;
    std::vector<std::wstring> conflictingValues;
};

struct ApoInstallPreflightResult {
    ApoInstallPreflightStatus status = ApoInstallPreflightStatus::InvalidFxProperties;
    std::wstring reason;
    ApoProductReferenceKind productReferenceKind =
        ApoProductReferenceKind::None;
    std::vector<std::wstring> referencedClsids;
};

struct ApoGlobalRegistrationSnapshot {
    bool comClassKeyExists = false;
    bool inprocServerKeyExists = false;
    bool inprocServerPathPresent = false;
    bool inprocServerFileExists = false;
    bool inprocServerFileAccessDenied = false;
    bool threadingModelBoth = false;
    bool audioEngineKeyExists = false;
    std::uint32_t audioEngineValueCount = 0;
    std::uint32_t audioEngineSubKeyCount = 0;
    bool audioEngineFriendlyNameMatches = false;
    bool audioEngineInterfacePresent = false;
    bool unsignedApoLoadEnabled = false;
};

// Reads the selected render endpoint's FxProperties values without modifying them.
bool CaptureApoEndpointFxSnapshot(std::wstring_view endpointId,
    ApoEndpointFxSnapshot* snapshot, std::wstring* errorMessage);

// Classifies only the EFX and composite EFX entries used by the installer.
// Third-party SFX/MFX chains and unsupported effect slots require validation.
// Composite EFX is the append target when both legacy and composite values exist.
ApoInstallPreflightResult ClassifyApoEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& snapshot);

// Permits refreshing an already componentized APO only when its unique product
// reference is the device-relative CLSID in Composite EFX. This preserves the
// existing chain and never authorizes appending or migrating an APO.
bool CanPreserveExistingApoComponentizedEfxReference(
    const ApoEndpointFxSnapshot& snapshot);

// Permits a journaled ClassicGlobal-to-componentized migration only when the
// unique ClassicGlobal reference is in Composite EFX.
bool CanPreserveExistingApoClassicGlobalEfxReference(
    const ApoEndpointFxSnapshot& snapshot);

// Removes only this product's known APO CLSIDs from endpoint EFX values.
// Other endpoint APOs, non-endpoint slots, and all unrelated FxProperties are
// preserved byte-for-byte. The caller must journal and apply the returned
// snapshot separately.
bool RemoveApoProductReferencesFromEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& current,
    ApoEndpointFxSnapshot* withoutProductReferences,
    std::wstring* errorMessage = nullptr);

// Extracts the EFX CLSID list used for append in chain order. Composite EFX
// takes precedence when both legacy and composite values are present.
bool ExtractApoEndpointEfxChain(const ApoEndpointFxSnapshot& snapshot,
    std::vector<std::wstring>* clsids);

// Builds the unified EFX chain for the Windows 10 global APO path by merging
// Composite EFX first, then any legacy EFX entry, without duplicates.
bool BuildClassicGlobalApoEndpointEfxChain(
    const ApoEndpointFxSnapshot& snapshot,
    std::vector<std::wstring>* clsids);

// Replaces exactly one componentized product APO reference with the legacy
// global APO CLSID while preserving every other Composite EFX entry in order.
// This migration is used only by the Windows 10 compatibility installer.
bool BuildClassicGlobalApoMigrationChain(
    std::span<const std::wstring> currentChain,
    std::vector<std::wstring>* migratedChain);

// Replaces exactly one ClassicGlobal product CLSID with the componentized
// CLSID at the same position, preserving every other EFX entry and its order.
bool BuildComponentizedApoMigrationChain(
    std::span<const std::wstring> currentChain,
    std::vector<std::wstring>* migratedChain);

// Compares exact FxProperties identity, key presence, registry value names,
// types, and bytes. Registry value enumeration order is ignored.
bool AreApoEndpointFxSnapshotsEqual(const ApoEndpointFxSnapshot& left,
    const ApoEndpointFxSnapshot& right) noexcept;

// Plans value-level recovery only when current values still match this product's
// recorded writes. An apply step must recheck expectedKeyExists and each
// expectedCurrent value immediately before writing. This function does not
// modify the registry.
ApoEndpointFxRestorePlan PlanApoEndpointFxRestore(
    const ApoEndpointFxSnapshot& original,
    const ApoEndpointFxSnapshot& installed,
    const ApoEndpointFxSnapshot& current);

// Reads this product APO's machine-wide COM/audio-engine registration and the
// existing protected-audio policy without changing either one.
bool CaptureApoGlobalRegistrationSnapshot(
    ApoGlobalRegistrationSnapshot* snapshot, std::wstring* errorMessage);

ApoGlobalRegistrationStatus ClassifyApoGlobalRegistrationSnapshot(
    const ApoGlobalRegistrationSnapshot& snapshot) noexcept;

// Allows the GUI to try the ClassicGlobal path when the registration is
// complete and the DLL is either visible or protected from this user's token.
// Fresh APO callback and measurement telemetry still gate positive gain.
bool CanAttemptApoGlobalRuntimeProbe(
    const ApoGlobalRegistrationSnapshot& snapshot) noexcept;
bool CanAdoptApoGlobalAudioEngineOnlyRegistration(
    const ApoGlobalRegistrationSnapshot& snapshot,
    std::uint32_t expectedAudioEngineValueCount) noexcept;
bool AreApoGlobalAudioEngineRegistrationValuesCompatible(
    const ApoFxRegistryValue& existing,
    const ApoFxRegistryValue& desired) noexcept;

const wchar_t* ToString(ApoInstallPreflightStatus status) noexcept;
const wchar_t* ToString(ApoGlobalRegistrationStatus status) noexcept;

}  // namespace meeting_audio
