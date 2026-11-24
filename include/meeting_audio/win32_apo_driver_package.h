#pragma once

#include "meeting_audio/apo_pnp_provision_journal.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace meeting_audio {

enum class ApoInfSignatureStatus : std::uint8_t {
    Rejected,
    AcceptedBySetupApi,
    TrustedPublisherAuthenticode,
};

inline constexpr std::uint32_t kApoErrorAuthenticodeTrustedPublisher =
    0xE0000241U;
inline constexpr std::uint32_t kApoErrorAuthenticodeTrustNotEstablished =
    0xE0000242U;

constexpr ApoInfSignatureStatus ClassifyApoInfSignatureResult(
    bool setupApiAccepted,
    std::uint32_t setupApiError) noexcept {
    if (setupApiAccepted) return ApoInfSignatureStatus::AcceptedBySetupApi;
    if (setupApiError == kApoErrorAuthenticodeTrustedPublisher) {
        return ApoInfSignatureStatus::TrustedPublisherAuthenticode;
    }
    return ApoInfSignatureStatus::Rejected;
}

bool ReadApoDriverFileSha256(const std::filesystem::path& path,
    std::wstring* digest,
    std::wstring* errorMessage);

bool GetApoDriverStoreInfPath(const std::wstring& publishedInfPath,
    std::filesystem::path* driverStoreInf,
    std::wstring* errorMessage);

// Driver Store directory names begin with the complete original INF filename,
// including its extension, followed by an underscore and an architecture/hash.
bool IsApoDriverStoreDirectoryNameForInf(std::wstring_view directoryName,
    std::wstring_view infFileName) noexcept;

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
