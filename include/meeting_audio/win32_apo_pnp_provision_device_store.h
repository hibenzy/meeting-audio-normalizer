#pragma once

#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/apo_pnp_provision_executor.h"
#include "meeting_audio/win32_apo_pnp_package_stager.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

struct ApoPnpProvisionPreflightResult {
    ApoPnpDriverPackageIdentity extensionPackage;
    ApoPnpDriverPackageIdentity componentPackage;
    ApoPnpProvisionSnapshot snapshot;
    std::vector<ApoEndpointFxSnapshot> endpointFxSnapshots;
};

namespace detail {

bool SelectMostSpecificApoExtensionHardwareId(
    std::span<const std::wstring> deviceHardwareIds,
    std::span<const std::wstring> extensionModelHardwareIds,
    std::wstring* selectedHardwareId);

bool IsUniqueApoPnpHardwareIdTarget(
    std::span<const std::wstring> matchingDeviceInstanceIds,
    std::wstring_view targetParentInstanceId);

bool AreApoPnpProvisionTargetsBound(
    std::wstring_view parentInstanceId,
    std::span<const ApoPnpProvisionTarget> targets);

bool MatchesApoComponentInfProfile(
    const std::filesystem::path& componentInfPath,
    std::uint32_t osBuild);

// Compares trusted component INF contents after DriverVer is removed. The only
// accepted profile difference is the empty Windows 11 exclusion section used
// by the Windows 10 SoftwareComponent package.
bool AreApoComponentInfContentsCompatibleForUpgrade(
    std::string_view installedInfWithoutDriverVer,
    std::string_view targetInfWithoutDriverVer);

bool AreApoPnpProvisionEndpointFxSnapshotsReady(
    std::span<const ApoEndpointFxSnapshot> endpointSnapshots,
    bool existingComponentReady,
    bool allowClassicGlobalMigration = false);

}  // namespace detail

// Performs the initial read-only preflight needed before a durable transaction
// can be built. The package directories must contain trusted signed packages
// with the product INF/CAT names. This function does not stage packages or
// change device or registry state.
bool CaptureApoPnpProvisionPreflight(
    const std::wstring& parentInstanceId,
    std::uint32_t osBuild,
    std::span<const ApoPnpProvisionTarget> targets,
    const std::filesystem::path& packageDirectory,
    ApoPnpProvisionPreflightResult* result,
    std::wstring* errorMessage,
    bool allowClassicGlobalMigration = false);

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
        bool* rebootRequired,
        std::wstring* errorMessage) override;

private:
    ApoPnpProvisionJournal boundJournal_;
    std::filesystem::path extensionPackageDirectory_;
    std::filesystem::path componentPackageDirectory_;
    Win32ApoPnpPackageStager extensionPackageStager_;
    Win32ApoPnpPackageStager componentPackageStager_;
};

}  // namespace meeting_audio
