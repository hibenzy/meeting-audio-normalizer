#pragma once

#include "meeting_audio/apo_pnp_provision_journal.h"

#include <cstddef>
#include <string>

namespace meeting_audio {

// A device-store adapter must verify signed package identity before staging,
// and must apply PnP operations only to the journal's selected parent.
// Implementations are not called until a durable IntentDurable record exists.
class ApoPnpProvisionDeviceStore {
public:
    virtual ~ApoPnpProvisionDeviceStore() = default;

    virtual bool Capture(ApoPnpProvisionSnapshot* snapshot,
        std::wstring* errorMessage) = 0;

    virtual bool VerifyPackagesForOperation(
        const ApoPnpProvisionJournal& journal,
        std::size_t operationIndex,
        const ApoPnpProvisionSnapshot& current,
        std::wstring* errorMessage) = 0;

    virtual bool ApplyIfExpected(const ApoPnpProvisionJournal& journal,
        const ApoPnpProvisionSnapshot& expected,
        const ApoPnpProvisionOperation& operation,
        // Set only when the PnP API explicitly requires a system restart.
        bool* rebootRequired,
        std::wstring* errorMessage) = 0;
};

enum class ApoPnpProvisionExecutionStatus {
    Applied,
    RecoveredApplied,
    AlreadyComplete,
    PendingRetry,
    AwaitingDevice,
    AwaitingSnapshot,
    Conflict,
    PackageRejected,
    JournalInvalid,
    PersistenceFailure,
    OutOfOrder,
};

struct ApoPnpProvisionExecutionResult {
    ApoPnpProvisionExecutionStatus status =
        ApoPnpProvisionExecutionStatus::JournalInvalid;
    std::wstring reason;
};

// Executes at most one provisioning operation. It saves the intent before the
// adapter can stage a package or request a selected-parent PnP installation.
ApoPnpProvisionExecutionResult ExecuteNextApoPnpProvisionOperation(
    const std::wstring& journalPath,
    ApoPnpProvisionJournal* journal,
    ApoPnpProvisionDeviceStore& deviceStore);

}  // namespace meeting_audio
