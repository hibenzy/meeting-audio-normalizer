#pragma once

#include "meeting_audio/apo_pnp_provision_executor.h"
#include "meeting_audio/win32_apo_pnp_package_stager.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

namespace detail {

// The caller builds this list with DI_FLAGSEX_INSTALLEDDRIVER. Require exactly
// one entry and require it to identify the installed INF or its original INF.
bool HasExactCurrentBaseDriverCandidate(
    std::span<const std::wstring> candidateInfPaths,
    std::wstring_view currentPublishedInfPath,
    std::wstring_view expectedInfName);

}  // namespace detail

// Windows adapter for one immutable PnP transaction identity. Construction is
// inert; callers must route mutations through the write-ahead provisioning
// executor, which persists IntentDurable before invoking this adapter.
class Win32ApoPnpProvisionDeviceStore final : public ApoPnpProvisionDeviceStore {
public:
    Win32ApoPnpProvisionDeviceStore(const ApoPnpProvisionJournal& journal,
        std::filesystem::path extensionPackageDirectory,
        std::filesystem::path componentPackageDirectory);

    bool Capture(ApoPnpProvisionSnapshot* snapshot,
        std::wstring* errorMessage) override;

    bool VerifyPackagesForOperation(const ApoPnpProvisionJournal& journal,
        std::size_t operationIndex,
        const ApoPnpProvisionSnapshot& current,
        std::wstring* errorMessage) override;

    bool ApplyIfExpected(const ApoPnpProvisionJournal& journal,
        const ApoPnpProvisionSnapshot& expected,
        const ApoPnpProvisionOperation& operation,
        std::wstring* errorMessage) override;

private:
    ApoPnpProvisionJournal boundJournal_;
    Win32ApoPnpPackageStager extensionPackageStager_;
    Win32ApoPnpPackageStager componentPackageStager_;
};

}  // namespace meeting_audio
