#pragma once

#include "meeting_audio/apo_install_preflight.h"

#include <Windows.h>

#include <string>
#include <string_view>
#include <span>
#include <vector>

namespace meeting_audio {

inline constexpr wchar_t kSystemGainApoComponentHardwareId[] =
    L"SWC\\VEN_MAN&CID_SYSTEM_GAIN_APO";
inline constexpr wchar_t kSystemGainApoComponentInfName[] =
    L"MeetingAudioNormalizerSystemGainAPO.inf";
inline constexpr wchar_t kSystemGainApoComponentDriverVersion[] = L"1.0.2.0";
inline constexpr std::wstring_view
    kSystemGainApoPreviousComponentDriverVersions[]{L"1.0.1.0", L"1.0.0.0"};
inline constexpr bool IsKnownSystemGainApoPreviousComponentDriverVersion(
    std::wstring_view version) noexcept {
    for (const std::wstring_view previousVersion :
            kSystemGainApoPreviousComponentDriverVersions) {
        if (version == previousVersion) return true;
    }
    return false;
}
inline constexpr wchar_t kSystemGainApoComponentProvider[] =
    L"Meeting Audio Normalizer";
inline constexpr wchar_t kApoWin10MicrosoftInboxComponentInf[] =
    L"c_swcomponent.inf";
inline constexpr wchar_t kApoWin10MicrosoftInboxComponentProvider[] =
    L"Microsoft";
inline constexpr wchar_t kApoWin10MicrosoftInboxComponentVersion[] =
    L"10.0.19041.1";
inline constexpr wchar_t kApoRealtek0298ParentHardwareId[] =
    L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774";
inline constexpr wchar_t kApoIntelDisplayAudioParentHardwareId[] =
    L"HDAUDIO\\FUNC_01&VEN_8086&DEV_280B&SUBSYS_80860101";
inline constexpr wchar_t kApoNvidiaDisplayAudioParentHardwareId[] =
    L"HDAUDIO\\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_102807C0";
inline constexpr wchar_t kApoHdaudioAudioFunctionCompatibleId[] =
    L"HDAUDIO\\FUNC_01";
inline constexpr wchar_t kApoIntelAudioFunctionCompatibleId[] =
    L"INTELAUDIO\\FUNC_01";
inline constexpr wchar_t kApoBluetoothA2dpSinkCompatibleId[] =
    L"BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}";
inline constexpr wchar_t kApoXinYiBluetoothA2dpParentHardwareId[] =
    L"BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}_VID&000105D6_PID&000A";

struct ApoComponentDeviceSnapshot {
    std::wstring instanceId;
    std::wstring parentInstanceId;
    std::wstring hardwareId;
    std::wstring deviceClass;
    std::wstring publishedInfPath;
    std::wstring driverProvider;
    std::wstring driverVersion;
    bool parentMatchesEndpointPath = false;
    bool present = false;
    bool started = false;
};

struct ApoEndpointPnpAncestorSnapshot {
    std::wstring deviceClass;
    std::wstring friendlyName;
    std::wstring driverProvider;
    std::wstring driverVersion;
    std::wstring publishedInfPath;
    std::vector<std::wstring> matchingIds;
    bool started = false;
};

struct ApoEndpointComponentSnapshot {
    std::wstring endpointId;
    std::wstring endpointGuid;
    std::wstring endpointInstanceId;
    std::wstring audioParentInstanceId;
    std::wstring audioParentFriendlyName;
    std::wstring audioParentDriverProvider;
    std::wstring audioParentDriverVersion;
    std::wstring audioParentPublishedInfPath;
    std::vector<std::wstring> audioParentMatchingIds;
    std::vector<ApoEndpointPnpAncestorSnapshot> pnpAncestors;
    DWORD osBuild = 0;
    bool endpointPresent = false;
    bool supportedAudioParentFound = false;
    bool audioParentPresent = false;
    bool audioParentStarted = false;
    std::vector<ApoComponentDeviceSnapshot> components;
};

// Parses a bounded SetupAPI DEVPROP_TYPE_STRING_LIST buffer. A single final
// NUL is accepted for devices that omit the optional second list terminator;
// malformed interior empty entries are rejected.
bool ParsePnpDevicePropertyStringList(std::span<const wchar_t> buffer,
    std::vector<std::wstring>* values);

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
    PriorPackageUpdateCandidate,
    MicrosoftInboxFallbackReady,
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

// Captures the component ancestry for every currently active render endpoint.
// The result can be filtered by stable audio-parent instance ID during resume
// when Windows has assigned a new MMDevice endpoint ID.
bool CaptureApoActiveRenderEndpointComponentSnapshots(
    std::vector<ApoEndpointComponentSnapshot>* snapshots,
    std::wstring* errorMessage);

ApoComponentPreflightResult ClassifyApoEndpointComponentSnapshot(
    const ApoEndpointComponentSnapshot& snapshot);

// Allows a saved gain target only when the referenced product CLSID matches
// the ready ClassicGlobal or componentized processing path.
bool CanSelectApoEndpointForGain(ApoInstallPreflightStatus endpointStatus,
    ApoProductReferenceKind productReferenceKind,
    ApoComponentPreflightStatus componentStatus,
    bool legacyGlobalRuntimeProbeReady) noexcept;

// Allows installation onto an appendable endpoint when the exact component
// is either absent (provision it) or already ready (attach EFX only). An
// existing product reference may be refreshed only for the same componentized
// CLSID; a ClassicGlobal reference requires a separate migration.
bool CanInstallApoEndpoint(ApoInstallPreflightStatus endpointStatus,
    ApoProductReferenceKind productReferenceKind,
    ApoComponentPreflightStatus componentStatus,
    bool supportedAudioParent) noexcept;

// Explicit migration is separate from ordinary installation. It requires a
// unique ClassicGlobal reference, a supported audio parent, and a component
// state that the PnP workflow can safely provision.
bool CanMigrateClassicGlobalApoEndpoint(
    ApoInstallPreflightStatus endpointStatus,
    ApoProductReferenceKind productReferenceKind,
    ApoComponentPreflightStatus componentStatus,
    bool supportedAudioParent) noexcept;

// Install candidates are limited to reviewed exact profiles and explicit
// HDAUDIO/INTELAUDIO family candidates. A match is not runtime support.
bool IsApoInstallParentHardwareIdSupported(
    std::span<const std::wstring> hardwareAndCompatibleIds) noexcept;

const wchar_t* ToString(ApoComponentPreflightStatus status) noexcept;

}  // namespace meeting_audio
