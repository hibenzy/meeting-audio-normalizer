#pragma once

#include "meeting_audio/apo_install_journal.h"

#include <string>

namespace meeting_audio {

// The future Win32 adapter must re-enumerate and recheck the complete device
// identity, then compare the exact key/value immediately before one mutation.
// Tests provide an in-memory store; this interface itself performs no I/O.
class ApoInstallJournalDeviceStore {
public:
    virtual ~ApoInstallJournalDeviceStore() = default;

    virtual bool Capture(ApoInstallJournalDeviceSnapshot* snapshot,
        std::wstring* errorMessage) = 0;

    // Verifies the installed package path, exact INF/CAT hashes, and trusted
    // signatures for install-side operations. Restore-side operations do not
    // depend on the package remaining installed.
    virtual bool VerifyPackage(const ApoInstallJournal& journal,
        const ApoInstallJournalDeviceSnapshot& current,
        std::wstring* errorMessage) = 0;

    // Applies one operation only if the live device and value still match the
    // supplied expected snapshot. A failure must not intentionally mutate state.
    virtual bool ApplyIfExpected(const ApoInstallJournal& journal,
        const ApoInstallJournalDeviceSnapshot& expected,
        const ApoInstallJournalOperation& operation,
        std::wstring* errorMessage) = 0;
};

enum class ApoInstallJournalExecutionStatus {
    Applied,
    RecoveredApplied,
    AlreadyComplete,
    PendingRetry,
    Conflict,
    DeviceUnavailable,
    PackageRejected,
    JournalInvalid,
    PersistenceFailure,
    OutOfOrder,
};

struct ApoInstallJournalExecutionResult {
    ApoInstallJournalExecutionStatus status =
        ApoInstallJournalExecutionStatus::JournalInvalid;
    std::wstring reason;
};

// Executes at most one journal operation. A planned operation is persisted as
// IntentDurable before ApplyIfExpected can run; completion is persisted only
// after a fresh device snapshot matches the desired value.
ApoInstallJournalExecutionResult ExecuteNextApoInstallJournalOperation(
    const std::wstring& journalPath,
    ApoInstallJournal* journal,
    ApoInstallJournalDeviceStore& deviceStore,
    bool restoreSide = false);

}  // namespace meeting_audio
