#pragma once

#include "meeting_audio/apo_install_journal_executor.h"

#include <string>

namespace meeting_audio {

// Windows registry/SetupAPI adapter for the write-ahead APO endpoint journal.
// It is permanently bound to one full playback endpoint ID. Constructing the
// adapter performs no I/O; Capture and VerifyPackage are read-only, and system
// registry writes are possible only through ApplyIfExpected.
class Win32ApoInstallJournalDeviceStore final :
    public ApoInstallJournalDeviceStore {
public:
    explicit Win32ApoInstallJournalDeviceStore(std::wstring endpointId);

    bool Capture(ApoInstallJournalDeviceSnapshot* snapshot,
        std::wstring* errorMessage) override;

    bool VerifyPackage(const ApoInstallJournal& journal,
        const ApoInstallJournalDeviceSnapshot& current,
        std::wstring* errorMessage) override;

    bool ApplyIfExpected(const ApoInstallJournal& journal,
        const ApoInstallJournalDeviceSnapshot& expected,
        const ApoInstallJournalOperation& operation,
        std::wstring* errorMessage) override;

private:
    std::wstring endpointId_;
};

}  // namespace meeting_audio
