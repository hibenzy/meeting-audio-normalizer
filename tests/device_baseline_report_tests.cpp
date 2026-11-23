#include "meeting_audio/device_baseline_report.h"

#include <iostream>
#include <string>

namespace {

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

bool TestPseudonymizedUtf8Report() {
    meeting_audio::DeviceBaselineReport report;
    report.osBuild = 19044;
    report.architecture = L"x64";
    report.audioPolicySnapshotAvailable = true;
    report.disableProtectedAudioDgPresent = true;
    report.disableProtectedAudioDgValue = 1;
    meeting_audio::DeviceBaselineEndpoint endpoint;
    endpoint.alias = L"P01";
    endpoint.direction = L"playback";
    endpoint.friendlyName = L"Meeting \"Headset\"\nSecond line";
    endpoint.formFactor = std::wstring(1, static_cast<wchar_t>(0x8033));
    endpoint.state = L"active";
    endpoint.defaultConsole = true;
    endpoint.systemEffectsState = L"enabled";
    endpoint.mixFormat.available = true;
    endpoint.mixFormat.sampleRate = 48000;
    endpoint.mixFormat.channels = 2;
    endpoint.mixFormat.bitsPerSample = 32;
    endpoint.mixFormat.validBitsPerSample = 24;
    endpoint.mixFormat.encoding = L"PCM";
    endpoint.fxSnapshotAvailable = true;
    endpoint.fxPreflightStatus = L"READY_FOR_PACKAGE";
    endpoint.fxPreflightReason = L"No unvalidated playback effects were found.";
    endpoint.fxKeyExists = true;
    endpoint.fxValueCount = 4;
    endpoint.audioParentMatchingIds.push_back(
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774");
    endpoint.audioParentDriverProvider = L"Realtek";
    endpoint.audioParentDriverVersion = L"6.0.8816.1";
    endpoint.audioParentPublishedInfPath = L"oem55.inf";
    endpoint.pnpSnapshotAvailable = true;
    endpoint.audioParentFound = true;
    endpoint.audioParentPresent = true;
    endpoint.audioParentStarted = true;
    endpoint.componentPreflightStatus = L"NOT_INSTALLED";
    endpoint.components.push_back({L"SoftwareComponent",
        L"SWC\\VEN_MAN&CID_SYSTEM_GAIN_APO", L"Microsoft", L"1.0.0.0",
        L"oem56.inf", true});
    report.endpoints.push_back(std::move(endpoint));

    const std::string json =
        meeting_audio::SerializeDeviceBaselineReportJson(report);
    return Expect(!json.empty(), "serialize the baseline to UTF-8") &&
        Expect(json.starts_with("{\n  \"schema_version\": 2"),
            "write the versioned JSON envelope") &&
        Expect(json.find("\"audio_policy\": {\"snapshot_available\": true, \"disable_protected_audio_dg\": 1, \"read_error\": 0}") !=
                std::string::npos,
            "include the readable AudioDG policy value") &&
        Expect(json.find("\"friendly_name\": \"Meeting \\\"Headset\\\"\\nSecond line\"") !=
                std::string::npos,
            "escape quotes and line breaks") &&
        Expect(json.find(std::string("\"form_factor\": \"") +
                std::string("\xE8\x80\xB3") + "\"") != std::string::npos,
            "preserve non-ASCII device text as UTF-8") &&
        Expect(json.find("\"sample_rate\": 48000") != std::string::npos &&
            json.find("\"valid_bits_per_sample\": 24") != std::string::npos,
            "include the endpoint mix format") &&
        Expect(json.find("\"effects\": {\"snapshot_available\": true, \"status\": \"READY_FOR_PACKAGE\", \"reason\": \"No unvalidated playback effects were found.\"") !=
                std::string::npos,
            "include the safe classifier reason without exporting APO CLSIDs") &&
        Expect(json.find("HDAUDIO\\\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774") !=
                std::string::npos &&
            json.find("\"driver_provider\": \"Realtek\"") != std::string::npos,
            "include hardware match IDs and audio driver metadata") &&
        Expect(json.find("endpoint_id") == std::string::npos &&
            json.find("instance_id") == std::string::npos &&
            json.find("container_guid") == std::string::npos &&
            json.find("transaction_id") == std::string::npos,
            "keep local endpoint, PnP, container, and transaction identifiers out of the export");
}

bool TestMissingAudioPolicyValueIsDistinct() {
    meeting_audio::DeviceBaselineReport report;
    report.audioPolicySnapshotAvailable = true;
    const std::string json =
        meeting_audio::SerializeDeviceBaselineReportJson(report);
    return Expect(json.find("\"audio_policy\": {\"snapshot_available\": true, \"disable_protected_audio_dg\": null, \"read_error\": 0}") !=
            std::string::npos,
        "distinguish an absent policy value from DWORD zero");
}

}  // namespace

int main() {
    return TestPseudonymizedUtf8Report() &&
        TestMissingAudioPolicyValueIsDistinct() ? 0 : 1;
}
