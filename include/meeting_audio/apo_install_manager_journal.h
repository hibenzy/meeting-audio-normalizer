#pragma once

#include "meeting_audio/apo_install_journal.h"

#include <filesystem>
#include <string>

namespace meeting_audio {

// Read-only selection helpers used by the elevated manager before a restore.
// They inspect only the protected transaction directory supplied by the caller.
bool FindCompletedApoInstallForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid,
    ApoInstallJournal* installation,
    bool* alreadyRestored,
    std::wstring* errorMessage = nullptr);

bool FindExistingApoInstallRestoreJournal(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    ApoInstallJournal* restoreJournal,
    bool* found,
    std::wstring* errorMessage = nullptr);

}  // namespace meeting_audio
