#pragma once

#include "meeting_audio/apo_install_preflight.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

enum class ApoGlobalInstallJournalPhase : std::uint32_t {
    Prepared = 0,
    Applying = 1,
    AppliedPendingValidation = 2,
    RestorePending = 3,
    Restoring = 4,
    Restored = 5,
    Conflict = 6,
};

enum class ApoGlobalInstallOperationKind : std::uint32_t {
    RegistryValue = 0,
    ApoDllFile = 1,
    ApoDllFileAccess = 2,
};

enum class ApoGlobalInstallOperationState : std::uint32_t {
    Planned = 0,
    IntentDurable = 1,
    Applied = 2,
    Conflict = 3,
};

struct ApoGlobalInstallJournalOperation {
    ApoGlobalInstallOperationKind kind =
        ApoGlobalInstallOperationKind::RegistryValue;
    ApoGlobalInstallOperationState state =
        ApoGlobalInstallOperationState::Planned;
    std::wstring objectPath;
    std::wstring valueName;
    bool expectedKeyExists = false;
    std::optional<ApoFxRegistryValue> expectedValue;
    bool desiredKeyExists = true;
    std::optional<ApoFxRegistryValue> desiredValue;
    bool expectedFileExists = false;
    std::wstring expectedFileSha256;
    bool desiredFileExists = false;
    std::wstring desiredFileSha256;
    std::wstring expectedFileDaclSddl;
    std::wstring desiredFileDaclSddl;
};

struct ApoGlobalInstallJournal {
    std::uint32_t schemaVersion = 3;
    std::uint64_t revision = 1;
    std::wstring transactionId;
    std::wstring relatedTransactionId;
    bool isRestore = false;
    ApoGlobalInstallJournalPhase phase = ApoGlobalInstallJournalPhase::Prepared;
    std::wstring endpointId;
    std::wstring endpointGuid;
    std::uint32_t osBuild = 0;
    std::wstring sourceDllPath;
    std::wstring targetDllPath;
    std::wstring dllSha256;
    std::wstring managerSha256;
    std::wstring dllSignerName;
    std::wstring dllSignerThumbprint;
    std::uint64_t startedAtFileTime = 0;
    bool allowUnprotectedAudio = false;
    ApoEndpointFxSnapshot originalFx;
    std::vector<ApoGlobalInstallJournalOperation> operations;
    std::wstring lastError;
};

struct ApoGlobalInstallOperationSnapshot {
    bool keyExists = false;
    std::optional<ApoFxRegistryValue> registryValue;
    bool fileExists = false;
    std::wstring fileSha256;
    std::wstring fileDaclSddl;
};

enum class ApoGlobalInstallRecoveryAction {
    Execute,
    RetryAfterCrash,
    RecordAppliedAfterCrash,
    AlreadyApplied,
    Conflict,
    InvalidJournal,
    OutOfOrder,
};

struct ApoGlobalInstallRecoveryPlan {
    ApoGlobalInstallRecoveryAction action =
        ApoGlobalInstallRecoveryAction::InvalidJournal;
    std::wstring reason;
};

bool SameApoGlobalInstallFileDacl(
    std::wstring_view left,
    std::wstring_view right);

bool ValidateApoGlobalInstallJournal(
    const ApoGlobalInstallJournal& journal,
    std::wstring* errorMessage = nullptr);

bool IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
    const ApoGlobalInstallJournal& journal, std::size_t operationIndex) noexcept;

ApoGlobalInstallRecoveryPlan PlanApoGlobalInstallJournalRecovery(
    const ApoGlobalInstallJournal& journal,
    std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current);

bool BeginApoGlobalInstallJournalOperation(
    ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    std::wstring* errorMessage = nullptr);

bool CompleteApoGlobalInstallJournalOperation(
    ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current,
    std::wstring* errorMessage = nullptr);

bool RecordApoGlobalInstallJournalOperationRecovered(
    ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current,
    std::wstring* errorMessage = nullptr);

bool MarkApoGlobalInstallJournalConflict(
    ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    std::wstring reason,
    std::wstring* errorMessage = nullptr);

bool ResolveApoGlobalInstallJournalConflict(
    ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current,
    std::wstring* errorMessage = nullptr);

// The caller must verify current system snapshots for every applied operation.
bool ResolveApoGlobalInstallJournalConflictAfterAppliedRemoval(
    ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    std::wstring* errorMessage = nullptr);

bool SaveApoGlobalInstallJournal(
    const std::wstring& path,
    const ApoGlobalInstallJournal& journal,
    std::wstring* errorMessage = nullptr);

bool LoadApoGlobalInstallJournal(
    const std::wstring& path,
    ApoGlobalInstallJournal* journal,
    std::wstring* errorMessage = nullptr);

}  // namespace meeting_audio
