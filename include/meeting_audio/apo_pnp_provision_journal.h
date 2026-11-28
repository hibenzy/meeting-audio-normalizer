#pragma once

#include "meeting_audio/apo_install_preflight.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace meeting_audio {

enum class ApoPnpProvisionPhase : std::uint32_t {
    Prepared,
    Applying,
    ComponentReady,
    Conflict,
};

enum class ApoPnpProvisionOperationKind : std::uint32_t {
    StageExtensionPackage,
    StageComponentPackage,
    // Reapplies the exact current base driver through DiInstallDevice on the
    // selected parent devnode so Windows can process its matching Extension
    // INF. The adapter must not use a package-wide install across all matching
    // devices and must preserve an explicit reboot-required result.
    InstallParentExtension,
};

enum class ApoPnpProvisionOperationState : std::uint32_t {
    Planned,
    IntentDurable,
    Applied,
    Conflict,
    AwaitingReboot,
};

enum class ApoPnpPackageObservation : std::uint32_t {
    Unknown,
    Missing,
    ExactTrusted,
    Compatible,
    Different,
    Untrusted,
};

enum class ApoPnpComponentObservation : std::uint32_t {
    Unknown,
    Missing,
    ExactNotStarted,
    ExactReady,
    TrustedOlderReady,
    Different,
    Ambiguous,
    MicrosoftInboxFallbackReady,
};

enum class ApoPnpProvisionRecoveryAction {
    Execute,
    RetryAfterCrash,
    RecordAppliedAfterCrash,
    AwaitingDevice,
    AwaitingSnapshot,
    AlreadyComplete,
    Conflict,
    InvalidJournal,
    ParentMismatch,
    OutOfOrder,
};

struct ApoPnpDriverPackageIdentity {
    std::wstring infName;
    std::wstring catalogName;
    std::wstring infSha256;
    std::wstring catalogSha256;
};

struct ApoPnpProvisionTarget {
    std::wstring endpointId;
    std::wstring endpointGuid;
    std::wstring endpointInstanceId;
    std::wstring parentInstanceId;
    bool renderEndpoint = false;
};

struct ApoPnpProvisionTargetGroup {
    std::wstring parentInstanceId;
    std::vector<ApoPnpProvisionTarget> targets;
};

struct ApoPnpProvisionOperation {
    ApoPnpProvisionOperationKind kind =
        ApoPnpProvisionOperationKind::StageExtensionPackage;
    ApoPnpProvisionOperationState state = ApoPnpProvisionOperationState::Planned;
};

// One journal covers the selected Render endpoints that share one audio PnP
// parent. It records package identities before any package staging or parent
// install operation is allowed to run.
struct ApoPnpProvisionJournal {
    std::uint32_t schemaVersion = 5;
    std::uint64_t revision = 1;
    std::wstring transactionId;
    std::wstring profile;
    std::wstring parentInstanceId;
    std::uint32_t osBuild = 0;
    ApoPnpDriverPackageIdentity parentBaseDriverPackage;
    ApoPnpDriverPackageIdentity extensionPackage;
    ApoPnpDriverPackageIdentity componentPackage;
    std::vector<ApoPnpProvisionTarget> targets;
    // Current endpoint identity and FxProperties baseline. PnP may replace a
    // MMDevice endpoint during parent extension installation, so this pair is
    // rebound only after ComponentReady and before endpoint journals exist.
    std::vector<ApoEndpointFxSnapshot> endpointFxBaselines;
    // Immutable evidence captured before any PnP/package change. Rebinding the
    // current endpoint must never overwrite the original recovery baseline.
    std::vector<ApoPnpProvisionTarget> originalTargets;
    std::vector<ApoEndpointFxSnapshot> originalEndpointFxBaselines;
    std::vector<ApoPnpProvisionOperation> operations;
    ApoPnpProvisionPhase phase = ApoPnpProvisionPhase::Prepared;
    std::wstring lastError;
};

struct ApoPnpProvisionSnapshot {
    std::wstring parentInstanceId;
    bool parentPresent = false;
    ApoPnpPackageObservation parentBaseDriverPackage =
        ApoPnpPackageObservation::Unknown;
    ApoPnpDriverPackageIdentity observedParentBaseDriverPackage;
    ApoPnpPackageObservation extensionPackage = ApoPnpPackageObservation::Unknown;
    ApoPnpDriverPackageIdentity observedExtensionPackage;
    ApoPnpPackageObservation componentPackage = ApoPnpPackageObservation::Unknown;
    ApoPnpDriverPackageIdentity observedComponentPackage;
    ApoPnpComponentObservation component = ApoPnpComponentObservation::Unknown;
    std::wstring componentInstanceId;
    std::wstring componentPublishedInfPath;
};

struct ApoPnpProvisionRecoveryPlan {
    ApoPnpProvisionRecoveryAction action =
        ApoPnpProvisionRecoveryAction::InvalidJournal;
    std::wstring reason;
};

bool ValidateApoPnpProvisionJournal(const ApoPnpProvisionJournal& journal,
    std::wstring* errorMessage = nullptr);

// Splits selected Render endpoints into one provisioning transaction per
// audio parent. Invalid or duplicate endpoint identities reject the whole set.
bool GroupApoPnpProvisionTargets(
    std::span<const ApoPnpProvisionTarget> targets,
    std::vector<ApoPnpProvisionTargetGroup>* groups,
    std::wstring* errorMessage = nullptr);

// Creates a journal from a fresh, read-only device/package preflight.
// ExactTrusted must mean the signed catalog and INF hashes were verified and
// the observed package identity equals the journal's expected identity.
// This function performs no package staging or device operation.
bool BuildApoPnpProvisionJournal(
    std::wstring transactionId,
    std::wstring profile,
    std::wstring parentInstanceId,
    std::uint32_t osBuild,
    ApoPnpDriverPackageIdentity extensionPackage,
    ApoPnpDriverPackageIdentity componentPackage,
    std::vector<ApoPnpProvisionTarget> targets,
    std::vector<ApoEndpointFxSnapshot> endpointFxBaselines,
    const ApoPnpProvisionSnapshot& current,
    ApoPnpProvisionJournal* journal,
    std::wstring* errorMessage = nullptr);

// Verifies that a complete fresh endpoint snapshot set still equals the
// durable pre-provision baseline. Call after the PnP component reaches
// ComponentReady and before preparing endpoint write journals.
bool AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
    const ApoPnpProvisionJournal& journal,
    std::span<const ApoEndpointFxSnapshot> currentSnapshots,
    std::wstring* errorMessage = nullptr);

// Rebinds a completed PnP transaction to newly enumerated endpoints only
// when their stable parent is unchanged and each new FxProperties baseline is
// safe to extend. An unchanged endpoint must retain its exact old baseline.
bool RebindApoPnpProvisionJournalTargets(
    ApoPnpProvisionJournal* journal,
    std::span<const ApoPnpProvisionTarget> targets,
    std::span<const ApoEndpointFxSnapshot> endpointFxBaselines,
    std::wstring* errorMessage = nullptr);

ApoPnpProvisionRecoveryPlan PlanApoPnpProvisionRecovery(
    const ApoPnpProvisionJournal& journal,
    std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current);

bool BeginApoPnpProvisionOperation(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage = nullptr);

// The caller must durably save the IntentDurable revision before invoking any
// package-staging or PnP installation API. It must capture a fresh snapshot
// before calling Complete and durably save the completed revision afterward.
bool CompleteApoPnpProvisionOperation(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage = nullptr);

// Records the selected-parent installer's explicit NeedReboot result. Once
// persisted, a missing component can only wait for device re-enumeration; it
// is never an automatic invitation to repeat DiInstallDevice.
bool MarkApoPnpProvisionOperationAwaitingReboot(
    ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    std::wstring* errorMessage = nullptr);

bool RecordApoPnpProvisionOperationRecovered(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage = nullptr);

bool MarkApoPnpProvisionConflict(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    std::wstring reason,
    std::wstring* errorMessage = nullptr);

bool SaveApoPnpProvisionJournal(const std::wstring& path,
    const ApoPnpProvisionJournal& journal,
    std::wstring* errorMessage = nullptr);

bool LoadApoPnpProvisionJournal(const std::wstring& path,
    ApoPnpProvisionJournal* journal,
    std::wstring* errorMessage = nullptr);

const wchar_t* ToString(ApoPnpProvisionPhase phase) noexcept;
const wchar_t* ToString(ApoPnpProvisionOperationKind kind) noexcept;
const wchar_t* ToString(ApoPnpProvisionOperationState state) noexcept;
const wchar_t* ToString(ApoPnpProvisionRecoveryAction action) noexcept;

}  // namespace meeting_audio
