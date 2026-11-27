#pragma once

#include "meeting_audio/apo_global_install_journal.h"

#include <filesystem>
#include <string>
#include <vector>

namespace meeting_audio {

struct ApoGlobalRegistrationValue {
    std::wstring keyPath;
    ApoFxRegistryValue value;
};

// Reads the registration data from the signed APO DLL's own COM class factory.
bool ReadSystemGainApoGlobalRegistrationValues(
    const std::filesystem::path& sourceDllPath,
    const std::filesystem::path& targetDllPath,
    std::vector<ApoGlobalRegistrationValue>* values,
    std::wstring* errorMessage);

bool VerifyAuthenticodeFileIdentity(
    const std::filesystem::path& path,
    std::wstring* signerName,
    std::wstring* signerThumbprint,
    std::wstring* sha256,
    std::wstring* errorMessage);

bool CaptureApoGlobalInstallOperationSnapshot(
    const ApoGlobalInstallJournalOperation& operation,
    ApoGlobalInstallOperationSnapshot* snapshot,
    std::wstring* errorMessage);

bool PrepareApoDllFileAccessOperation(
    ApoGlobalInstallJournalOperation* operation,
    std::wstring* errorMessage);

bool ApplyApoGlobalInstallOperationIfExpected(
    const ApoGlobalInstallJournalOperation& operation,
    const std::filesystem::path& sourceDllPath,
    std::wstring* errorMessage);

}  // namespace meeting_audio
