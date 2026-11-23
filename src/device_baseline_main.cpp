#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/device_baseline_report.h"
#include "meeting_audio/session_manager.h"
#include "meeting_audio/system_gain_apo.h"

#include <Windows.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <roapi.h>
#include <winternl.h>
#include <wrl/client.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using meeting_audio::ApoEndpointComponentSnapshot;
using meeting_audio::AudioEndpointDirection;
using meeting_audio::AudioEndpointInfo;
using meeting_audio::DeviceBaselineComponent;
using meeting_audio::DeviceBaselineEndpoint;
using meeting_audio::DeviceBaselinePnpAncestor;
using meeting_audio::DeviceBaselineReport;

constexpr PROPERTYKEY kAudioEndpointDisableSysFx = {
    {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}},
    5};

class ScopedRuntime final {
public:
    HRESULT Initialize() {
        const HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
        initialized_ = SUCCEEDED(result);
        return result;
    }

    ~ScopedRuntime() {
        if (initialized_) RoUninitialize();
    }

private:
    bool initialized_ = false;
};

std::wstring EndpointState(DWORD state) {
    if ((state & DEVICE_STATE_ACTIVE) != 0) return L"active";
    if ((state & DEVICE_STATE_DISABLED) != 0) return L"disabled";
    if ((state & DEVICE_STATE_NOTPRESENT) != 0) return L"not_present";
    if ((state & DEVICE_STATE_UNPLUGGED) != 0) return L"unplugged";
    return L"unknown";
}

std::wstring ArchitectureName(WORD architecture) {
    switch (architecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: return L"x64";
    case PROCESSOR_ARCHITECTURE_ARM64: return L"arm64";
    case PROCESSOR_ARCHITECTURE_INTEL: return L"x86";
    default: return L"unknown";
    }
}

bool ReadWindowsBuild(std::uint32_t* build) {
    if (build == nullptr) return false;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) return false;
    using RtlGetVersionFunction = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFunction>(
        GetProcAddress(ntdll, "RtlGetVersion"));
    if (rtlGetVersion == nullptr) return false;
    RTL_OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (rtlGetVersion(&version) != 0) return false;
    *build = version.dwBuildNumber;
    return true;
}

bool ReadAudioPolicy(DeviceBaselineReport* report) {
    if (report == nullptr) return false;

    HKEY audioPolicyKey = nullptr;
    constexpr wchar_t kAudioPolicyKey[] =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
    const LSTATUS openStatus = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        kAudioPolicyKey, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY,
        &audioPolicyKey);
    if (openStatus == ERROR_FILE_NOT_FOUND) {
        report->audioPolicySnapshotAvailable = true;
        return true;
    }
    if (openStatus != ERROR_SUCCESS) {
        report->audioPolicyError = static_cast<std::uint32_t>(openStatus);
        return false;
    }

    DWORD value = 0;
    DWORD valueSize = sizeof(value);
    DWORD valueType = 0;
    const LSTATUS queryStatus = RegQueryValueExW(audioPolicyKey,
        L"DisableProtectedAudioDG", nullptr, &valueType,
        reinterpret_cast<BYTE*>(&value), &valueSize);
    RegCloseKey(audioPolicyKey);

    if (queryStatus == ERROR_FILE_NOT_FOUND) {
        report->audioPolicySnapshotAvailable = true;
        return true;
    }
    if (queryStatus != ERROR_SUCCESS) {
        report->audioPolicyError = static_cast<std::uint32_t>(queryStatus);
        return false;
    }
    if (valueType != REG_DWORD || valueSize != sizeof(value)) {
        report->audioPolicyError = ERROR_DATATYPE_MISMATCH;
        return false;
    }

    report->audioPolicySnapshotAvailable = true;
    report->disableProtectedAudioDgPresent = true;
    report->disableProtectedAudioDgValue = value;
    return true;
}

void ReadMixFormat(IAudioClient* audioClient,
    meeting_audio::DeviceBaselineAudioFormat* format) {
    if (audioClient == nullptr || format == nullptr) return;
    WAVEFORMATEX* waveFormat = nullptr;
    if (FAILED(audioClient->GetMixFormat(&waveFormat)) || waveFormat == nullptr) {
        CoTaskMemFree(waveFormat);
        return;
    }
    format->available = true;
    format->sampleRate = waveFormat->nSamplesPerSec;
    format->channels = waveFormat->nChannels;
    format->bitsPerSample = waveFormat->wBitsPerSample;
    format->validBitsPerSample = waveFormat->wBitsPerSample;
    if (waveFormat->wFormatTag == WAVE_FORMAT_PCM) {
        format->encoding = L"PCM";
    } else if (waveFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        format->encoding = L"IEEE_FLOAT";
    } else if (waveFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        waveFormat->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto* extensible =
            reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(waveFormat);
        format->validBitsPerSample = extensible->Samples.wValidBitsPerSample;
        if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            format->encoding = L"PCM";
        } else if (IsEqualGUID(extensible->SubFormat,
                KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            format->encoding = L"IEEE_FLOAT";
        } else {
            format->encoding = L"OTHER_EXTENSIBLE";
        }
    } else {
        format->encoding = L"OTHER";
    }
    CoTaskMemFree(waveFormat);
}

void ReadEndpointAudioProperties(IMMDeviceEnumerator* enumerator,
    const AudioEndpointInfo& endpoint, DeviceBaselineEndpoint* report) {
    if (enumerator == nullptr || report == nullptr ||
        (endpoint.state & DEVICE_STATE_ACTIVE) == 0) return;
    Microsoft::WRL::ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(endpoint.id.c_str(), &device)) ||
        device == nullptr) return;

    Microsoft::WRL::ComPtr<IPropertyStore> properties;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) &&
        properties != nullptr) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(properties->GetValue(kAudioEndpointDisableSysFx,
                &value))) {
            if (value.vt == VT_UI4) {
                report->systemEffectsState = value.ulVal == 0
                    ? L"enabled" : L"disabled";
            } else if (value.vt == VT_BOOL) {
                report->systemEffectsState = value.boolVal == VARIANT_FALSE
                    ? L"enabled" : L"disabled";
            }
        }
        PropVariantClear(&value);
    }

    Microsoft::WRL::ComPtr<IAudioClient> audioClient;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(audioClient.GetAddressOf()))) &&
        audioClient != nullptr) {
        ReadMixFormat(audioClient.Get(), &report->mixFormat);
    }
}

void AddFxSummary(const AudioEndpointInfo& endpoint,
    DeviceBaselineEndpoint* report, std::vector<std::wstring>* warnings) {
    if (report == nullptr || warnings == nullptr ||
        endpoint.direction != AudioEndpointDirection::Playback ||
        (endpoint.state & DEVICE_STATE_ACTIVE) == 0) return;
    meeting_audio::ApoEndpointFxSnapshot snapshot;
    std::wstring ignoredError;
    if (!meeting_audio::CaptureApoEndpointFxSnapshot(endpoint.id,
            &snapshot, &ignoredError)) {
        warnings->push_back(L"Effects snapshot unavailable for endpoint " +
            report->alias + L".");
        return;
    }
    const auto preflight =
        meeting_audio::ClassifyApoEndpointFxSnapshot(snapshot);
    report->fxSnapshotAvailable = true;
    report->fxPreflightStatus = meeting_audio::ToString(preflight.status);
    report->fxPreflightReason = preflight.reason;
    report->fxKeyExists = snapshot.keyExists;
    report->fxValueCount = static_cast<std::uint32_t>(snapshot.values.size());
    report->referencedEffectCount = static_cast<std::uint32_t>(
        preflight.referencedClsids.size());

    GUID legacyR6{};
    CLSIDFromString(meeting_audio::kLegacyR6SystemGainApoClsid, &legacyR6);
    for (const auto& value : preflight.referencedClsids) {
        GUID clsid{};
        if (FAILED(CLSIDFromString(value.c_str(), &clsid))) continue;
        const bool product = IsEqualGUID(clsid, meeting_audio::CLSID_SystemGainApo) ||
            IsEqualGUID(clsid, meeting_audio::CLSID_SystemGainApoComponentized);
        if (product) {
            report->productEffectReferenced = true;
        } else if (IsEqualGUID(clsid, legacyR6)) {
            report->legacyR6Referenced = true;
        } else {
            ++report->otherEffectCount;
        }
    }
}

bool AddPnpSummary(const std::wstring& endpointId,
    const std::unordered_map<std::wstring, ApoEndpointComponentSnapshot>& snapshots,
    DeviceBaselineEndpoint* report) {
    if (report == nullptr) return false;
    report->pnpSnapshotAvailable = false;
    const auto found = snapshots.find(endpointId);
    if (found == snapshots.end()) return false;
    report->pnpSnapshotAvailable = true;
    const auto& snapshot = found->second;
    for (const auto& ancestor : snapshot.pnpAncestors) {
        if (ancestor.matchingIds.empty() && ancestor.friendlyName.empty() &&
            ancestor.driverProvider.empty() && ancestor.driverVersion.empty()) {
            continue;
        }
        DeviceBaselinePnpAncestor item;
        item.deviceClass = ancestor.deviceClass;
        item.friendlyName = ancestor.friendlyName;
        item.driverProvider = ancestor.driverProvider;
        item.driverVersion = ancestor.driverVersion;
        item.publishedInfPath = ancestor.publishedInfPath;
        item.matchingIds = ancestor.matchingIds;
        item.started = ancestor.started;
        report->pnpAncestors.push_back(std::move(item));
    }
    report->audioParentFound = snapshot.supportedAudioParentFound;
    report->audioParentFriendlyName = snapshot.audioParentFriendlyName;
    report->audioParentDriverProvider = snapshot.audioParentDriverProvider;
    report->audioParentDriverVersion = snapshot.audioParentDriverVersion;
    report->audioParentPublishedInfPath = snapshot.audioParentPublishedInfPath;
    report->audioParentMatchingIds = snapshot.audioParentMatchingIds;
    report->audioParentPresent = snapshot.audioParentPresent;
    report->audioParentStarted = snapshot.audioParentStarted;
    const auto componentPreflight =
        meeting_audio::ClassifyApoEndpointComponentSnapshot(snapshot);
    report->componentPreflightStatus =
        meeting_audio::ToString(componentPreflight.status);
    for (const auto& component : snapshot.components) {
        DeviceBaselineComponent item;
        item.deviceClass = component.deviceClass;
        item.hardwareId = component.hardwareId;
        item.driverProvider = component.driverProvider;
        item.driverVersion = component.driverVersion;
        item.publishedInfPath = component.publishedInfPath;
        item.started = component.started;
        report->components.push_back(std::move(item));
    }
    return true;
}

int ExportBaseline(const std::filesystem::path& outputPath) {
    DeviceBaselineReport report;
    SYSTEM_INFO systemInfo{};
    GetNativeSystemInfo(&systemInfo);
    report.architecture = ArchitectureName(systemInfo.wProcessorArchitecture);
    if (!ReadWindowsBuild(&report.osBuild)) {
        report.warnings.push_back(L"Windows build could not be read.");
    }
    if (!ReadAudioPolicy(&report)) {
        report.warnings.push_back(
            L"Audio policy could not be read; see audio_policy.read_error.");
    }

    std::vector<AudioEndpointInfo> endpoints;
    std::wstring error;
    if (!meeting_audio::EnumerateAudioEndpoints(&endpoints, &error)) {
        std::wcerr << L"Audio endpoint inventory failed: " << error << L'\n';
        return 1;
    }

    std::vector<std::wstring> activeEndpointIds;
    for (const auto& endpoint : endpoints) {
        if ((endpoint.state & DEVICE_STATE_ACTIVE) != 0) {
            activeEndpointIds.push_back(endpoint.id);
        }
    }
    std::vector<ApoEndpointComponentSnapshot> componentSnapshots;
    std::wstring pnpError;
    const bool pnpSnapshotSetAvailable =
        meeting_audio::CaptureApoEndpointComponentSnapshots(activeEndpointIds,
            &componentSnapshots, &pnpError) &&
        componentSnapshots.size() == activeEndpointIds.size();
    std::unordered_map<std::wstring, ApoEndpointComponentSnapshot> snapshotsByEndpoint;
    std::unordered_map<std::wstring, std::wstring> pnpCaptureErrors;
    if (pnpSnapshotSetAvailable) {
        snapshotsByEndpoint.reserve(componentSnapshots.size());
        for (auto& snapshot : componentSnapshots) {
            snapshotsByEndpoint.emplace(snapshot.endpointId, std::move(snapshot));
        }
    } else {
        report.warnings.push_back(
            L"Bulk PnP inventory failed; active audio endpoints are being retried individually.");
        if (!pnpError.empty()) {
            report.warnings.push_back(L"Bulk PnP capture detail: " + pnpError);
        }
        snapshotsByEndpoint.reserve(activeEndpointIds.size());
        pnpCaptureErrors.reserve(activeEndpointIds.size());
        for (const auto& endpointId : activeEndpointIds) {
            ApoEndpointComponentSnapshot snapshot;
            std::wstring endpointError;
            if (!meeting_audio::CaptureApoEndpointComponentSnapshot(
                    endpointId, &snapshot, &endpointError)) {
                pnpCaptureErrors.emplace(endpointId, std::move(endpointError));
                continue;
            }
            snapshotsByEndpoint.emplace(snapshot.endpointId, std::move(snapshot));
        }
        if (snapshotsByEndpoint.size() != activeEndpointIds.size()) {
            report.warnings.push_back(
                L"PnP parent and component inventory is incomplete; per-device flags identify endpoints that could not be captured.");
        }
    }

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
            CLSCTX_ALL, IID_PPV_ARGS(enumerator.GetAddressOf())))) {
        report.warnings.push_back(
            L"MMDevice property and format inspection is unavailable.");
    }

    unsigned int playbackIndex = 0;
    unsigned int captureIndex = 0;
    report.endpoints.reserve(endpoints.size());
    for (const auto& endpoint : endpoints) {
        DeviceBaselineEndpoint item;
        if (endpoint.direction == AudioEndpointDirection::Playback) {
            const unsigned int aliasNumber = ++playbackIndex;
            item.direction = L"playback";
            item.alias = L"P";
            if (aliasNumber < 10) item.alias.push_back(L'0');
            item.alias.append(std::to_wstring(aliasNumber));
        } else {
            const unsigned int aliasNumber = ++captureIndex;
            item.direction = L"capture";
            item.alias = L"C";
            if (aliasNumber < 10) item.alias.push_back(L'0');
            item.alias.append(std::to_wstring(aliasNumber));
        }
        item.friendlyName = endpoint.friendlyName;
        item.formFactor = endpoint.formFactor;
        item.state = EndpointState(endpoint.state);
        item.defaultConsole = endpoint.defaultConsole;
        item.defaultCommunications = endpoint.defaultCommunications;
        ReadEndpointAudioProperties(enumerator.Get(), endpoint, &item);
        AddFxSummary(endpoint, &item, &report.warnings);
        if ((endpoint.state & DEVICE_STATE_ACTIVE) != 0 &&
            !AddPnpSummary(endpoint.id, snapshotsByEndpoint, &item)) {
            std::wstring warning =
                L"PnP parent and component inventory is unavailable for endpoint " +
                item.alias + L".";
            const auto captureError = pnpCaptureErrors.find(endpoint.id);
            if (captureError != pnpCaptureErrors.end() &&
                !captureError->second.empty()) {
                warning += L" " + captureError->second;
            }
            report.warnings.push_back(std::move(warning));
        }
        report.endpoints.push_back(std::move(item));
    }

    const std::string json =
        meeting_audio::SerializeDeviceBaselineReportJson(report);
    if (json.empty()) {
        std::wcerr << L"Unable to encode the device baseline as UTF-8 JSON.\n";
        return 1;
    }
    std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
    if (!output || !output.write(json.data(),
            static_cast<std::streamsize>(json.size()))) {
        std::wcerr << L"Unable to write the device baseline report.\n";
        return 1;
    }
    std::wcout << L"Wrote anonymized device baseline to: "
        << outputPath.wstring() << L'\n';
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc != 2 || _wcsicmp(argv[1], L"--help") == 0 ||
        _wcsicmp(argv[1], L"-h") == 0) {
        std::wcout << L"Usage: meeting_audio_device_baseline.exe <output.json>\n"
            << L"Collects a read-only, pseudonymized Windows audio-device baseline.\n";
        return argc == 2 ? 0 : 2;
    }
    ScopedRuntime runtime;
    const HRESULT initialized = runtime.Initialize();
    if (FAILED(initialized)) {
        std::wcerr << L"COM initialization failed.\n";
        return 1;
    }
    return ExportBaseline(std::filesystem::path(argv[1]));
}
