#include "meeting_audio/device_baseline_report.h"

#include <Windows.h>

#include <limits>
#include <string_view>

namespace meeting_audio {
namespace {

std::wstring QuoteJson(std::wstring_view value) {
    std::wstring quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back(L'"');
    for (const wchar_t character : value) {
        switch (character) {
        case L'"': quoted.append(L"\\\""); break;
        case L'\\': quoted.append(L"\\\\"); break;
        case L'\b': quoted.append(L"\\b"); break;
        case L'\f': quoted.append(L"\\f"); break;
        case L'\n': quoted.append(L"\\n"); break;
        case L'\r': quoted.append(L"\\r"); break;
        case L'\t': quoted.append(L"\\t"); break;
        default:
            if (character < 0x20) {
                constexpr wchar_t kHex[] = L"0123456789abcdef";
                quoted.append(L"\\u00");
                quoted.push_back(kHex[(character >> 4) & 0x0f]);
                quoted.push_back(kHex[character & 0x0f]);
            } else {
                quoted.push_back(character);
            }
            break;
        }
    }
    quoted.push_back(L'"');
    return quoted;
}

std::string ToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    if (value.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return {};
    }
    const int required = WideCharToMultiByte(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, value.data(),
            static_cast<int>(value.size()), result.data(), required,
            nullptr, nullptr) != required) {
        return {};
    }
    return result;
}

void AppendString(std::wstring* output, std::wstring_view value) {
    output->append(QuoteJson(value));
}

void AppendNumber(std::wstring* output, std::uint32_t value) {
    output->append(std::to_wstring(value));
}

}  // namespace

std::string SerializeDeviceBaselineReportJson(
    const DeviceBaselineReport& report) {
    std::wstring json;
    json.reserve(4096);
    json.append(L"{\n  \"schema_version\": ");
    AppendNumber(&json, report.schemaVersion);
    json.append(L",\n  \"operating_system\": {\n    \"build\": ");
    AppendNumber(&json, report.osBuild);
    json.append(L",\n    \"architecture\": ");
    AppendString(&json, report.architecture);
    json.append(L"\n  },\n  \"audio_policy\": {\"snapshot_available\": ");
    json.append(report.audioPolicySnapshotAvailable ? L"true" : L"false");
    json.append(L", \"disable_protected_audio_dg\": ");
    if (report.disableProtectedAudioDgPresent) {
        AppendNumber(&json, report.disableProtectedAudioDgValue);
    } else {
        json.append(L"null");
    }
    json.append(L", \"read_error\": ");
    AppendNumber(&json, report.audioPolicyError);
    json.append(L"},\n  \"endpoints\": [");

    for (std::size_t index = 0; index < report.endpoints.size(); ++index) {
        const auto& endpoint = report.endpoints[index];
        json.append(index == 0 ? L"\n" : L",\n");
        json.append(L"    {\n      \"alias\": ");
        AppendString(&json, endpoint.alias);
        json.append(L",\n      \"direction\": ");
        AppendString(&json, endpoint.direction);
        json.append(L",\n      \"friendly_name\": ");
        AppendString(&json, endpoint.friendlyName);
        json.append(L",\n      \"form_factor\": ");
        AppendString(&json, endpoint.formFactor);
        json.append(L",\n      \"state\": ");
        AppendString(&json, endpoint.state);
        json.append(L",\n      \"default_console\": ");
        json.append(endpoint.defaultConsole ? L"true" : L"false");
        json.append(L",\n      \"default_communications\": ");
        json.append(endpoint.defaultCommunications ? L"true" : L"false");
        json.append(L",\n      \"system_effects\": ");
        AppendString(&json, endpoint.systemEffectsState);
        json.append(L",\n      \"mix_format\": ");
        if (!endpoint.mixFormat.available) {
            json.append(L"null");
        } else {
            json.append(L"{\"sample_rate\": ");
            AppendNumber(&json, endpoint.mixFormat.sampleRate);
            json.append(L", \"channels\": ");
            AppendNumber(&json, endpoint.mixFormat.channels);
            json.append(L", \"bits_per_sample\": ");
            AppendNumber(&json, endpoint.mixFormat.bitsPerSample);
            json.append(L", \"valid_bits_per_sample\": ");
            AppendNumber(&json, endpoint.mixFormat.validBitsPerSample);
            json.append(L", \"encoding\": ");
            AppendString(&json, endpoint.mixFormat.encoding);
            json.push_back(L'}');
        }

        json.append(L",\n      \"effects\": {\"snapshot_available\": ");
        json.append(endpoint.fxSnapshotAvailable ? L"true" : L"false");
        json.append(L", \"status\": ");
        AppendString(&json, endpoint.fxPreflightStatus);
        json.append(L", \"reason\": ");
        AppendString(&json, endpoint.fxPreflightReason);
        json.append(L", \"key_exists\": ");
        json.append(endpoint.fxKeyExists ? L"true" : L"false");
        json.append(L", \"value_count\": ");
        AppendNumber(&json, endpoint.fxValueCount);
        json.append(L", \"referenced_effect_count\": ");
        AppendNumber(&json, endpoint.referencedEffectCount);
        json.append(L", \"other_effect_count\": ");
        AppendNumber(&json, endpoint.otherEffectCount);
        json.append(L", \"product_effect_referenced\": ");
        json.append(endpoint.productEffectReferenced ? L"true" : L"false");
        json.append(L", \"legacy_r6_referenced\": ");
        json.append(endpoint.legacyR6Referenced ? L"true" : L"false");
        json.append(L"},\n      \"audio_parent_chain\": [");
        for (std::size_t ancestorIndex = 0;
            ancestorIndex < endpoint.pnpAncestors.size(); ++ancestorIndex) {
            if (ancestorIndex != 0) json.append(L", ");
            const auto& ancestor = endpoint.pnpAncestors[ancestorIndex];
            json.append(L"{\"class\": ");
            AppendString(&json, ancestor.deviceClass);
            json.append(L", \"friendly_name\": ");
            AppendString(&json, ancestor.friendlyName);
            json.append(L", \"driver_provider\": ");
            AppendString(&json, ancestor.driverProvider);
            json.append(L", \"driver_version\": ");
            AppendString(&json, ancestor.driverVersion);
            json.append(L", \"published_inf\": ");
            AppendString(&json, ancestor.publishedInfPath);
            json.append(L", \"started\": ");
            json.append(ancestor.started ? L"true" : L"false");
            json.append(L", \"matching_ids\": [");
            for (std::size_t idIndex = 0;
                idIndex < ancestor.matchingIds.size(); ++idIndex) {
                if (idIndex != 0) json.append(L", ");
                AppendString(&json, ancestor.matchingIds[idIndex]);
            }
            json.append(L"]}");
        }
        json.append(L"],\n      \"audio_parent\": {\"snapshot_available\": ");
        json.append(endpoint.pnpSnapshotAvailable ? L"true" : L"false");
        json.append(L", \"found\": ");
        json.append(endpoint.audioParentFound ? L"true" : L"false");
        json.append(L", \"friendly_name\": ");
        AppendString(&json, endpoint.audioParentFriendlyName);
        json.append(L", \"driver_provider\": ");
        AppendString(&json, endpoint.audioParentDriverProvider);
        json.append(L", \"driver_version\": ");
        AppendString(&json, endpoint.audioParentDriverVersion);
        json.append(L", \"published_inf\": ");
        AppendString(&json, endpoint.audioParentPublishedInfPath);
        json.append(L", \"present\": ");
        json.append(endpoint.audioParentPresent ? L"true" : L"false");
        json.append(L", \"started\": ");
        json.append(endpoint.audioParentStarted ? L"true" : L"false");
        json.append(L", \"matching_ids\": [");
        for (std::size_t idIndex = 0;
            idIndex < endpoint.audioParentMatchingIds.size(); ++idIndex) {
            if (idIndex != 0) json.append(L", ");
            AppendString(&json, endpoint.audioParentMatchingIds[idIndex]);
        }
        json.append(L"], \"component_status\": ");
        AppendString(&json, endpoint.componentPreflightStatus);
        json.append(L", \"components\": [");
        for (std::size_t componentIndex = 0;
            componentIndex < endpoint.components.size(); ++componentIndex) {
            if (componentIndex != 0) json.append(L", ");
            const auto& component = endpoint.components[componentIndex];
            json.append(L"{\"class\": ");
            AppendString(&json, component.deviceClass);
            json.append(L", \"hardware_id\": ");
            AppendString(&json, component.hardwareId);
            json.append(L", \"driver_provider\": ");
            AppendString(&json, component.driverProvider);
            json.append(L", \"driver_version\": ");
            AppendString(&json, component.driverVersion);
            json.append(L", \"published_inf\": ");
            AppendString(&json, component.publishedInfPath);
            json.append(L", \"started\": ");
            json.append(component.started ? L"true" : L"false");
            json.push_back(L'}');
        }
        json.append(L"]}\n    }");
    }
    if (!report.endpoints.empty()) json.push_back(L'\n');
    json.append(L"  ],\n  \"warnings\": [");
    for (std::size_t index = 0; index < report.warnings.size(); ++index) {
        if (index != 0) json.append(L", ");
        AppendString(&json, report.warnings[index]);
    }
    json.append(L"]\n}\n");
    return ToUtf8(json);
}

}  // namespace meeting_audio
