#pragma once

#include "meeting_audio/apo_install_journal_executor.h"
#include "meeting_audio/apo_pnp_provision_executor.h"

#include <span>
#include <string>

namespace meeting_audio {

struct ApoInstallWorkflowEndpointTransaction {
    std::wstring journalPath;
    ApoInstallJournal* journal = nullptr;
    ApoInstallJournalDeviceStore* deviceStore = nullptr;
};

enum class ApoInstallWorkflowStatus {
    PnpOperationApplied,
    EndpointOperationApplied,
    Pending,
    AwaitingEndpointJournals,
    ReadyForRuntimeValidation,
    Blocked,
};

struct ApoInstallWorkflowResult {
    ApoInstallWorkflowStatus status = ApoInstallWorkflowStatus::Blocked;
    std::wstring reason;
};

// Advances one durable step at a time. Parent PnP provisioning must reach
// ComponentReady before any endpoint FxProperties transaction can run.
// Endpoint journals must be tied to the parent transaction and its exact
// selected targets/package identities. Runtime activation remains a separate
// validation gate after this function reports ReadyForRuntimeValidation.
ApoInstallWorkflowResult ExecuteNextApoInstallWorkflowStep(
    const std::wstring& pnpJournalPath,
    ApoPnpProvisionJournal* pnpJournal,
    ApoPnpProvisionDeviceStore& pnpDeviceStore,
    std::span<const ApoInstallWorkflowEndpointTransaction> endpointTransactions);

}  // namespace meeting_audio
