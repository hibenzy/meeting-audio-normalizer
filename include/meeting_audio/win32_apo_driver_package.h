#pragma once

#include "meeting_audio/apo_pnp_provision_journal.h"

#include <filesystem>
#include <string>

namespace meeting_audio {

bool ReadApoDriverFileSha256(const std::filesystem::path& path,
    std::wstring* digest,
    std::wstring* errorMessage);

bool GetApoDriverStoreInfPath(const std::wstring& publishedInfPath,
    std::filesystem::path* driverStoreInf,
    std::wstring* errorMessage);

// Reads the package identity after SetupAPI has verified its catalog signature.
bool ReadSignedApoDriverPackageIdentity(const std::filesystem::path& infPath,
    ApoPnpDriverPackageIdentity* identity,
    std::filesystem::path* catalogPath,
    std::wstring* errorMessage);

// Verifies the INF hash, SetupAPI catalog signature, catalog name (when given),
// and catalog hash for one exact driver package.
bool VerifySignedApoDriverPackage(const std::filesystem::path& infPath,
    const ApoPnpDriverPackageIdentity& expected,
    std::filesystem::path* catalogPath,
    std::wstring* errorMessage);

}  // namespace meeting_audio
