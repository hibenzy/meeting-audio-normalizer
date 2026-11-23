#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace meeting_audio {

struct DeviceBaselineAudioFormat {
    bool available = false;
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    std::uint32_t bitsPerSample = 0;
    std::uint32_t validBitsPerSample = 0;
    std::wstring encoding;
};

struct DeviceBaselineComponent {
    std::wstring deviceClass;
    std::wstring hardwareId;
    std::wstring driverProvider;
    std::wstring driverVersion;
    std::wstring publishedInfPath;
    bool started = false;
};

struct DeviceBaselinePnpAncestor {
    std::wstring deviceClass;
    std::wstring friendlyName;
    std::wstring driverProvider;
    std::wstring driverVersion;
    std::wstring publishedInfPath;
    std::vector<std::wstring> matchingIds;
    bool started = false;
};

// Shareable fields intentionally omit endpoint IDs, PnP instance IDs,
// container GUIDs, transaction IDs, and raw registry value bytes.
struct DeviceBaselineEndpoint {
    std::wstring alias;
    std::wstring direction;
    std::wstring friendlyName;
    std::wstring formFactor;
    std::wstring state;
    bool defaultConsole = false;
    bool defaultCommunications = false;
    DeviceBaselineAudioFormat mixFormat;
    std::wstring systemEffectsState = L"unknown";

    bool fxSnapshotAvailable = false;
    std::wstring fxPreflightStatus;
    std::wstring fxPreflightReason;
    bool fxKeyExists = false;
    std::uint32_t fxValueCount = 0;
    std::uint32_t referencedEffectCount = 0;
    std::uint32_t otherEffectCount = 0;
    bool productEffectReferenced = false;
    bool legacyR6Referenced = false;

    bool pnpSnapshotAvailable = false;
    std::vector<DeviceBaselinePnpAncestor> pnpAncestors;
    bool audioParentFound = false;
    std::wstring audioParentFriendlyName;
    std::wstring audioParentDriverProvider;
    std::wstring audioParentDriverVersion;
    std::wstring audioParentPublishedInfPath;
    std::vector<std::wstring> audioParentMatchingIds;
    bool audioParentPresent = false;
    bool audioParentStarted = false;
    std::wstring componentPreflightStatus;
    std::vector<DeviceBaselineComponent> components;
};

struct DeviceBaselineReport {
    std::uint32_t schemaVersion = 2;
    std::uint32_t osBuild = 0;
    std::wstring architecture;
    bool audioPolicySnapshotAvailable = false;
    bool disableProtectedAudioDgPresent = false;
    std::uint32_t disableProtectedAudioDgValue = 0;
    std::uint32_t audioPolicyError = 0;
    std::vector<DeviceBaselineEndpoint> endpoints;
    std::vector<std::wstring> warnings;
};

// Serializes a pseudonymized hardware baseline report as UTF-8 JSON.
std::string SerializeDeviceBaselineReportJson(
    const DeviceBaselineReport& report);

}  // namespace meeting_audio
