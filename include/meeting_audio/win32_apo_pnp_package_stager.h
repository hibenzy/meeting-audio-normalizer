#pragma once

#include "meeting_audio/apo_pnp_provision_journal.h"

#include <filesystem>
#include <string>

namespace meeting_audio {

// Verifies an exact signed package from an application-owned directory and
// can stage it in Driver Store. StagePackage requires administrator rights and
// does not install the package on any device.
class Win32ApoPnpPackageStager final {
public:
    explicit Win32ApoPnpPackageStager(std::filesystem::path packageDirectory);

    bool VerifySourcePackage(const ApoPnpDriverPackageIdentity& expected,
        std::wstring* errorMessage) const;

    bool StagePackage(const ApoPnpDriverPackageIdentity& expected,
        std::wstring* publishedInfName,
        std::wstring* errorMessage) const;

private:
    std::filesystem::path packageDirectory_;
};

}  // namespace meeting_audio
