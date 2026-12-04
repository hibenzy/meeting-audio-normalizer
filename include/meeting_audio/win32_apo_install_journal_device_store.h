#pragma once

#include "meeting_audio/apo_install_journal_executor.h"

#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

struct ApoAudioInterfaceFxNodeSnapshot {
    std::wstring nodeName;
    std::vector<ApoFxRegistryValue> values;
};

struct ApoAudioInterfaceFxCandidateSnapshot {
    std::wstring interfaceId;
    bool fxKeyExists = false;
    std::vector<ApoAudioInterfaceFxNodeSnapshot> nodes;
    std::wstring errorMessage;
};

// Matches the endpoint topology's connected-device ID to a SetupAPI interface
// path. Some HDAUDIO topology IDs include a numeric connector prefix such as
// "{2}." before the otherwise exact device-interface path.
bool ApoAudioTopologyDeviceIdMatchesInterfacePath(
    std::wstring_view interfacePath,
    std::wstring_view topologyConnectedDeviceId) noexcept;

// Read every existing FX\<n> node on the uniquely resolved audio interface.
// This diagnostic view is read-only and is intentionally separate from the
// install journal's transactional FX\0 store.
bool CaptureApoAudioInterfaceFxNodes(
    std::wstring_view endpointId,
    std::wstring_view parentInstanceId,
    std::wstring* interfaceId,
    std::wstring* pinCategoryGuid,
    bool* fxKeyExists,
    std::vector<ApoAudioInterfaceFxNodeSnapshot>* nodes,
    std::wstring* errorMessage,
    std::vector<std::wstring>* topologyConnectedDeviceIds = nullptr);

// Enumerates every present KSCATEGORY_AUDIO interface owned by a PnP parent.
// This is read-only diagnostic context; it does not claim an endpoint-to-pin
// association and must never be used as an install target.
bool CaptureApoAudioInterfaceFxCandidates(
    std::wstring_view parentInstanceId,
    std::vector<ApoAudioInterfaceFxCandidateSnapshot>* candidates,
    std::wstring* errorMessage);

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
