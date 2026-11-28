#pragma once

#include "meeting_audio/apo_install_journal.h"

#include <filesystem>
#include <string>

namespace meeting_audio {

// Read-only selection helpers used by the elevated manager before reapply or
// restore. They inspect only the protected transaction directory supplied by
// the caller. When alreadyRestored is true, installation contains the most
// recently completed installation journal for a safely restored endpoint.
// noInstallationFound distinguishes a clean miss from an invalid or ambiguous
// journal set, which must continue to fail closed.
bool FindCompletedApoInstallForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid,
    ApoInstallJournal* installation,
    bool* alreadyRestored,
    std::wstring* errorMessage = nullptr,
    bool* noInstallationFound = nullptr);

bool FindExistingApoInstallRestoreJournal(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    ApoInstallJournal* restoreJournal,
    bool* found,
    std::wstring* errorMessage = nullptr);

}  // namespace meeting_audio
