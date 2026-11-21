#pragma once

#include "meeting_audio/apo_install_preflight.h"

#include <Windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace meeting_audio {

inline constexpr wchar_t kSystemGainApoComponentHardwareId[] =
    L"SWC\\VEN_MAN&CID_SYSTEM_GAIN_APO";
inline constexpr wchar_t kSystemGainApoComponentInfName[] =
    L"MeetingAudioNormalizerSystemGainAPO.inf";
inline constexpr wchar_t kSystemGainApoComponentDriverVersion[] = L"1.0.0.0";

struct ApoComponentDeviceSnapshot {
    std::wstring instanceId;
    std::wstring parentInstanceId;
    std::wstring hardwareId;
    std::wstring deviceClass;
    std::wstring publishedInfPath;
    std::wstring driverVersion;
    bool parentMatchesEndpointPath = false;
    bool present = false;
    bool started = false;
};

struct ApoEndpointComponentSnapshot {
    std::wstring endpointId;
    std::wstring endpointGuid;
    std::wstring endpointInstanceId;
    std::wstring audioParentInstanceId;
    DWORD osBuild = 0;
    bool endpointPresent = false;
    bool supportedAudioParentFound = false;
    std::vector<ApoComponentDeviceSnapshot> components;
};

enum class ApoComponentPreflightStatus {
    Ready,
    InvalidEndpoint,
    EndpointNotFound,
    UnsupportedWindowsVersion,
    UnsupportedAudioFamily,
    NotInstalled,
    Ambiguous,
    ParentMismatch,
    ComponentNotStarted,
    ComponentClassMismatch,
    PackageMismatch,
};

struct ApoComponentPreflightResult {
    ApoComponentPreflightStatus status = ApoComponentPreflightStatus::InvalidEndpoint;
    std::wstring reason;
    std::wstring componentInstanceId;
    std::wstring publishedInfPath;
};

// Captures the selected endpoint's present PnP ancestry and matching APO child
// component. This is read-only and does not inspect or modify driver packages.
bool CaptureApoEndpointComponentSnapshot(std::wstring_view endpointId,
    ApoEndpointComponentSnapshot* snapshot, std::wstring* errorMessage);

// Captures several endpoint component snapshots from one PnP inventory.
bool CaptureApoEndpointComponentSnapshots(
    const std::vector<std::wstring>& endpointIds,
    std::vector<ApoEndpointComponentSnapshot>* snapshots,
    std::wstring* errorMessage);

ApoComponentPreflightResult ClassifyApoEndpointComponentSnapshot(
    const ApoEndpointComponentSnapshot& snapshot);

// Allows a saved gain target only when its endpoint FxProperties state and
// component state form a supported pair.
bool CanSelectApoEndpointForGain(ApoInstallPreflightStatus endpointStatus,
    ApoComponentPreflightStatus componentStatus,
    bool legacyGlobalPathReady) noexcept;

const wchar_t* ToString(ApoComponentPreflightStatus status) noexcept;

}  // namespace meeting_audio
