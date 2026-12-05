#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

enum class ApoInstallManagerAction {
    InstallSelectedEndpoints,
    InstallGlobalEndpoint,
    MigrateClassicGlobalEndpoint,
    ReapplySelectedEndpoint,
    ResumeTransaction,
    RemoveProductReference,
    RestoreSelectedEndpoints,
    ResumeRestoreTransaction,
};

struct ApoInstallManagerRequest {
    ApoInstallManagerAction action =
        ApoInstallManagerAction::InstallSelectedEndpoints;
    std::vector<std::wstring> endpointGuids;
    std::wstring transactionId;
    std::wstring resultId;
    std::wstring resultUserSid;
    bool allowUnprotectedAudio = false;
    bool confirmReapply = false;
    bool confirmResume = false;
};

// Accepts only endpoint GUIDs or one transaction GUID. The protocol never
// accepts file paths, package paths, registry paths, or arbitrary commands.
// --confirm-reapply replaces only the reapply message box; the manager still
// requires elevation, matching package identity, endpoint preflight, and journals.
// --confirm-resume replaces only the resume message box; transaction and device
// state checks remain mandatory.
bool ParseApoInstallManagerRequest(
    std::span<const std::wstring_view> arguments,
    ApoInstallManagerRequest* request,
    std::wstring* errorMessage = nullptr);

bool IsSupportedApoComponentizedInstallBuild(std::uint32_t osBuild) noexcept;

}  // namespace meeting_audio
