#pragma once

#include "meeting_audio/apo_install_preflight.h"

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

enum class ApoInstallJournalPhase : std::uint32_t {
    Prepared = 0,
    Applying = 1,
    AppliedPendingValidation = 2,
    RestorePending = 3,
    Restoring = 4,
    Restored = 5,
    Conflict = 6,
};

enum class ApoInstallJournalOperationKind : std::uint32_t {
    EnsureFxPropertiesKey = 0,
    SetFxValue = 1,
    DeleteFxValue = 2,
    RemoveFxPropertiesKeyIfEmpty = 3,
};

enum class ApoInstallJournalStoreKind : std::uint32_t {
    EndpointFx = 0,
    AudioInterfaceFx = 1,
};

enum class ApoInstallJournalOperationState : std::uint32_t {
    Planned = 0,
    IntentDurable = 1,
    Applied = 2,
    Conflict = 3,
};

struct ApoInstallJournalOperation {
    ApoInstallJournalOperationKind kind =
        ApoInstallJournalOperationKind::SetFxValue;
    ApoInstallJournalStoreKind storeKind =
        ApoInstallJournalStoreKind::EndpointFx;
    ApoInstallJournalOperationState state =
        ApoInstallJournalOperationState::Planned;
    std::wstring valueName;
    bool expectedKeyExists = true;
    std::optional<ApoFxRegistryValue> expectedCurrent;
    bool desiredKeyExists = true;
    std::optional<ApoFxRegistryValue> desiredValue;
};

// The file contains no secrets. Its parent directory must be created with a
// machine-only ACL by the future elevated installer.
struct ApoInstallJournal {
    std::uint32_t schemaVersion = 2;
    std::uint64_t revision = 1;
    std::wstring transactionId;
    std::wstring relatedTransactionId;
    ApoInstallJournalPhase phase = ApoInstallJournalPhase::Prepared;

    std::wstring endpointId;
    std::wstring endpointGuid;
    std::wstring endpointInstanceId;
    std::wstring parentInstanceId;
    std::uint32_t osBuild = 0;

    std::wstring componentInstanceId;
    std::wstring componentHardwareId;
    std::wstring publishedInfPath;
    std::wstring driverVersion;
    std::wstring packageInfName;
    std::wstring packageSha256;
    std::wstring catalogSha256;

    ApoEndpointFxSnapshot originalFx;
    ApoAudioInterfaceFxSnapshot originalAudioInterfaceFx;
    std::vector<ApoInstallJournalOperation> operations;
    std::wstring lastError;
};

struct ApoInstallJournalDeviceSnapshot {
    ApoEndpointFxSnapshot endpointFx;
    ApoAudioInterfaceFxSnapshot audioInterfaceFx;
    std::wstring endpointInstanceId;
    std::wstring parentInstanceId;
    std::wstring componentInstanceId;
    std::wstring componentHardwareId;
    std::wstring publishedInfPath;
    std::wstring driverVersion;
    std::uint32_t osBuild = 0;
};

enum class ApoInstallJournalRecoveryAction {
    Execute,
    RetryAfterCrash,
    RecordAppliedAfterCrash,
    AlreadyApplied,
    Conflict,
    InvalidJournal,
    InvalidSnapshot,
    EndpointMismatch,
    OutOfOrder,
};

struct ApoInstallJournalRecoveryPlan {
    ApoInstallJournalRecoveryAction action =
        ApoInstallJournalRecoveryAction::InvalidJournal;
    std::wstring reason;
};

// Validates identity, bounds, operation ordering, and that each recorded
// expected value follows from the prior operation sequence.
bool ValidateApoInstallJournal(const ApoInstallJournal& journal,
    std::wstring* errorMessage = nullptr);

// Creates a prepared per-endpoint Composite EFX write-ahead journal from a
// read-only snapshot. The component package must already be present and match
// this build; the caller must durably save the result before executing it.
bool BuildApoInstallJournalForEndpoint(
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring transactionId,
    std::wstring packageSha256,
    std::wstring catalogSha256,
    ApoInstallJournal* journal,
    std::wstring* errorMessage = nullptr);

// Creates a write-ahead journal that replaces one unique ClassicGlobal EFX
// reference with the componentized CLSID in place. Save the journal in the
// protected endpoint workflow before executing any operation.
bool BuildApoComponentizedMigrationJournalForEndpoint(
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring transactionId,
    std::wstring packageSha256,
    std::wstring catalogSha256,
    ApoInstallJournal* journal,
    std::wstring* errorMessage = nullptr);

// Classifies one write-ahead operation against a fresh read-only endpoint
// snapshot. It never modifies the journal or registry.
ApoInstallJournalRecoveryPlan PlanApoInstallJournalRecovery(
    const ApoInstallJournal& journal,
    std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current);

// Creates a separate write-ahead restore journal from a fully applied install
// journal and a fresh endpoint snapshot. No system state is changed.
bool BuildApoInstallRestoreJournal(const ApoInstallJournal& installation,
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring restoreTransactionId,
    ApoInstallJournal* restoreJournal,
    std::wstring* errorMessage = nullptr);

// Creates a write-ahead endpoint restore journal that removes only known
// product APO CLSIDs from EFX, preserving the current values for every other
// APO and effect slot. The related transaction identifies the product install
// history that motivated this explicit cleanup.
bool BuildApoProductReferenceRemovalJournalForEndpoint(
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring relatedTransactionId,
    std::wstring removalTransactionId,
    ApoInstallJournal* removalJournal,
    std::wstring* errorMessage = nullptr);

// Records write-ahead progress in memory. The caller must durably save after
// Begin and before touching the registry, then save again after Complete.
bool BeginApoInstallJournalOperation(ApoInstallJournal* journal,
    std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage = nullptr);

bool CompleteApoInstallJournalOperation(ApoInstallJournal* journal,
    std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage = nullptr);

// Resolves an IntentDurable step after restart when a fresh endpoint snapshot
// already equals the requested post-write state.
bool RecordApoInstallJournalOperationRecovered(ApoInstallJournal* journal,
    std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage = nullptr);

// Reconciles a durable conflict without touching the device only when a fresh,
// identity-matched snapshot already satisfies every journaled final target.
bool ResolveApoInstallJournalConflictIfAlreadyApplied(
    ApoInstallJournal* journal,
    const ApoInstallJournalDeviceSnapshot& current,
    bool restoreSide,
    std::wstring* errorMessage = nullptr);

// Makes an unresolved device/package/value mismatch durable in the next
// journal revision. The optional index identifies the first blocked step.
bool MarkApoInstallJournalConflict(ApoInstallJournal* journal,
    std::optional<std::size_t> operationIndex,
    std::wstring reason,
    std::wstring* errorMessage = nullptr);

// Writes a checksummed, versioned journal via a flushed sibling temporary
// file and an atomic same-volume replacement. The caller must increment the
// revision for each durable state transition and must not mutate system state
// unless this function has returned true for the corresponding intent.
bool SaveApoInstallJournal(const std::wstring& path,
    const ApoInstallJournal& journal,
    std::wstring* errorMessage = nullptr);

bool LoadApoInstallJournal(const std::wstring& path,
    ApoInstallJournal* journal,
    std::wstring* errorMessage = nullptr);

}  // namespace meeting_audio
