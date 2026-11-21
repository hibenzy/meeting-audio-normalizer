#include "meeting_audio/session_manager.h"

#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <propsys.h>

#include <algorithm>
#include <format>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace meeting_audio {
namespace {

const GUID kVolumeEventContext = {
    0x4f1e9b31,
    0xb0bf,
    0x4d36,
    {0xa6, 0xf2, 0x2e, 0x0b, 0x66, 0x3c, 0x7c, 0x25}
};

constexpr PROPERTYKEY kAudioEndpointFormFactorKey = {
    {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}},
    0};

std::wstring HResultMessage(HRESULT hr) {
    const auto code = static_cast<unsigned long>(hr);
    wchar_t* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
        FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(
        flags,
        nullptr,
        static_cast<DWORD>(hr),
        0,
        reinterpret_cast<LPWSTR>(&buffer),
        0,
        nullptr);

    if (length == 0 || buffer == nullptr) {
        return std::format(L"HRESULT 0x{:08X}", code);
    }

    std::wstring message(buffer, length);
    LocalFree(buffer);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n')) {
        message.pop_back();
    }
    if (message.empty()) {
        return std::format(L"HRESULT 0x{:08X}", code);
    }
    return std::format(L"{} (HRESULT 0x{:08X})", message, code);
}

void SetError(std::wstring* errorMessage, const wchar_t* operation, HRESULT hr) {
    if (errorMessage != nullptr) {
        *errorMessage = std::format(
            L"{} failed: HRESULT 0x{:08X} ({})",
            operation,
            static_cast<unsigned long>(hr),
            HResultMessage(hr));
    }
}

std::wstring EndpointFormFactorName(UINT value) {
    switch (static_cast<EndpointFormFactor>(value)) {
    case RemoteNetworkDevice:
        return L"网络设备";
    case Speakers:
        return L"扬声器";
    case LineLevel:
        return L"线路";
    case Headphones:
        return L"耳机";
    case Microphone:
        return L"麦克风";
    case Headset:
        return L"耳麦";
    case Handset:
        return L"听筒";
    case UnknownDigitalPassthrough:
        return L"数字音频";
    case SPDIF:
        return L"S/PDIF";
    case DigitalAudioDisplayDevice:
        return L"HDMI/DisplayPort";
    case UnknownFormFactor:
    default:
        return L"未知类型";
    }
}

bool EnumerateEndpointsForFlow(
    EDataFlow flow,
    std::vector<AudioEndpointInfo>* endpoints,
    std::wstring* errorMessage) {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        SetError(errorMessage, L"CoCreateInstance(MMDeviceEnumerator)", hr);
        return false;
    }

    auto ReadDefaultId = [&](ERole role) {
        std::wstring id;
        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, role, &device)) &&
            device != nullptr) {
            LPWSTR value = nullptr;
            if (SUCCEEDED(device->GetId(&value)) && value != nullptr) {
                id = value;
                CoTaskMemFree(value);
            }
        }
        return id;
    };
    const std::wstring defaultConsoleId = ReadDefaultId(eConsole);
    const std::wstring defaultCommunicationsId = ReadDefaultId(eCommunications);

    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATEMASK_ALL, &collection);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IMMDeviceEnumerator::EnumAudioEndpoints", hr);
        return false;
    }

    UINT count = 0;
    hr = collection->GetCount(&count);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IMMDeviceCollection::GetCount", hr);
        return false;
    }

    endpoints->clear();
    endpoints->reserve(count);
    for (UINT index = 0; index < count; ++index) {
        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (FAILED(collection->Item(index, &device)) || device == nullptr) {
            continue;
        }

        AudioEndpointInfo endpoint;
        endpoint.direction = flow == eRender
            ? AudioEndpointDirection::Playback
            : AudioEndpointDirection::Capture;
        LPWSTR endpointId = nullptr;
        if (FAILED(device->GetId(&endpointId)) || endpointId == nullptr) {
            CoTaskMemFree(endpointId);
            continue;
        }
        endpoint.id = endpointId;
        CoTaskMemFree(endpointId);
        if (FAILED(device->GetState(&endpoint.state))) {
            continue;
        }

        Microsoft::WRL::ComPtr<IPropertyStore> properties;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) &&
            properties != nullptr) {
            PROPVARIANT property;
            PropVariantInit(&property);
            if (SUCCEEDED(properties->GetValue(
                    PKEY_Device_FriendlyName, &property)) &&
                property.vt == VT_LPWSTR && property.pwszVal != nullptr) {
                endpoint.friendlyName = property.pwszVal;
            }
            PropVariantClear(&property);

            PropVariantInit(&property);
            if (SUCCEEDED(properties->GetValue(
                    kAudioEndpointFormFactorKey, &property)) &&
                property.vt == VT_UI4) {
                endpoint.formFactor = EndpointFormFactorName(property.ulVal);
            }
            PropVariantClear(&property);

            PropVariantInit(&property);
            if (SUCCEEDED(properties->GetValue(
                    PKEY_Device_ContainerId, &property)) &&
                property.vt == VT_CLSID && property.puuid != nullptr) {
                wchar_t containerId[40]{};
                if (StringFromGUID2(*property.puuid, containerId,
                        static_cast<int>(std::size(containerId))) > 0) {
                    endpoint.containerId = containerId;
                }
            }
            PropVariantClear(&property);
        }
        if (endpoint.friendlyName.empty()) {
            endpoint.friendlyName = L"未知音频设备";
        }
        if (endpoint.formFactor.empty()) {
            endpoint.formFactor = flow == eRender ? L"未知输出" : L"未知输入";
        }
        endpoint.defaultConsole = endpoint.id == defaultConsoleId;
        endpoint.defaultCommunications = endpoint.id == defaultCommunicationsId;
        endpoints->push_back(std::move(endpoint));
    }
    return true;
}

}  // namespace

bool EnumerateAudioEndpoints(
    std::vector<AudioEndpointInfo>* endpoints,
    std::wstring* errorMessage) {
    if (endpoints == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An endpoint output list is required";
        }
        return false;
    }
    endpoints->clear();
    std::vector<AudioEndpointInfo> playbackEndpoints;
    std::vector<AudioEndpointInfo> captureEndpoints;
    if (!EnumerateEndpointsForFlow(eRender, &playbackEndpoints, errorMessage) ||
        !EnumerateEndpointsForFlow(eCapture, &captureEndpoints, errorMessage)) {
        return false;
    }
    endpoints->reserve(playbackEndpoints.size() + captureEndpoints.size());
    endpoints->insert(endpoints->end(),
        std::make_move_iterator(playbackEndpoints.begin()),
        std::make_move_iterator(playbackEndpoints.end()));
    endpoints->insert(endpoints->end(),
        std::make_move_iterator(captureEndpoints.begin()),
        std::make_move_iterator(captureEndpoints.end()));
    return true;
}

bool EnumerateRenderEndpoints(
    std::vector<AudioEndpointInfo>* endpoints,
    std::wstring* errorMessage) {
    if (endpoints == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An endpoint output list is required";
        }
        return false;
    }
    return EnumerateEndpointsForFlow(eRender, endpoints, errorMessage);
}

std::wstring ToString(AudioSessionState state) {
    switch (state) {
    case AudioSessionStateActive:
        return L"active";
    case AudioSessionStateInactive:
        return L"inactive";
    case AudioSessionStateExpired:
        return L"expired";
    default:
        return L"unknown";
    }
}

std::wstring SessionManager::ProcessPath(DWORD processId) {
    if (processId == 0) {
        return L"system sounds";
    }

    HANDLE process = OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION,
        FALSE,
        processId);
    if (process == nullptr) {
        return L"<unavailable>";
    }

    std::wstring buffer(32768, L'\0');
    DWORD size = static_cast<DWORD>(buffer.size());
    const BOOL success = QueryFullProcessImageNameW(process, 0, buffer.data(), &size);
    CloseHandle(process);

    if (!success) {
        return L"<unavailable>";
    }

    return buffer.substr(0, size);
}

bool SessionManager::Refresh(std::wstring* errorMessage) {
    return RefreshForEndpoint(L"", errorMessage);
}

bool SessionManager::RefreshForEndpoint(
    const std::wstring& endpointId,
    std::wstring* errorMessage) {
    sessions_.clear();
    sessionManager_.Reset();
    device_.Reset();
    endpointId_.clear();

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        SetError(errorMessage, L"CoCreateInstance(MMDeviceEnumerator)", hr);
        return false;
    }

    hr = endpointId.empty()
        ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device_)
        : enumerator->GetDevice(endpointId.c_str(), &device_);
    if (FAILED(hr)) {
        SetError(errorMessage, endpointId.empty()
            ? L"GetDefaultAudioEndpoint" : L"IMMDeviceEnumerator::GetDevice", hr);
        return false;
    }

    DWORD deviceState = 0;
    hr = device_->GetState(&deviceState);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IMMDevice::GetState", hr);
        return false;
    }
    if ((deviceState & DEVICE_STATE_ACTIVE) == 0) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The selected playback endpoint is not active";
        }
        return false;
    }
    LPWSTR resolvedEndpointId = nullptr;
    hr = device_->GetId(&resolvedEndpointId);
    if (FAILED(hr) || resolvedEndpointId == nullptr) {
        SetError(errorMessage, L"IMMDevice::GetId", FAILED(hr) ? hr : E_FAIL);
        CoTaskMemFree(resolvedEndpointId);
        return false;
    }
    endpointId_ = resolvedEndpointId;
    CoTaskMemFree(resolvedEndpointId);

    hr = device_->Activate(
        __uuidof(IAudioSessionManager2),
        CLSCTX_ALL,
        nullptr,
        reinterpret_cast<void**>(sessionManager_.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(errorMessage, L"IMMDevice::Activate(IAudioSessionManager2)", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sessionEnumerator;
    hr = sessionManager_->GetSessionEnumerator(&sessionEnumerator);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionManager2::GetSessionEnumerator", hr);
        return false;
    }

    int count = 0;
    hr = sessionEnumerator->GetCount(&count);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionEnumerator::GetCount", hr);
        return false;
    }

    for (int i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IAudioSessionControl> control;
        hr = sessionEnumerator->GetSession(i, &control);
        if (FAILED(hr)) {
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioSessionControl2> control2;
        if (FAILED(control.As(&control2))) {
            continue;
        }

        AudioSessionInfo info;
        info.index = sessions_.size();
        control2->GetProcessId(&info.processId);
        control2->GetState(&info.state);

        LPWSTR sessionInstanceId = nullptr;
        if (SUCCEEDED(control2->GetSessionInstanceIdentifier(&sessionInstanceId)) &&
            sessionInstanceId != nullptr) {
            info.sessionInstanceId = sessionInstanceId;
            CoTaskMemFree(sessionInstanceId);
        }
        info.processPath = ProcessPath(info.processId);

        LPWSTR displayName = nullptr;
        if (SUCCEEDED(control->GetDisplayName(&displayName)) && displayName != nullptr) {
            info.displayName = displayName;
            CoTaskMemFree(displayName);
        }
        if (info.displayName.empty()) {
            info.displayName = info.processPath;
        }

        Microsoft::WRL::ComPtr<ISimpleAudioVolume> volume;
        if (SUCCEEDED(control.As(&volume))) {
            volume->GetMasterVolume(&info.volumeScalar);
            BOOL muted = FALSE;
            volume->GetMute(&muted);
            info.muted = muted != FALSE;
        }

        sessions_.push_back(std::move(info));
    }

    return true;
}

bool SessionManager::SetSessionVolume(
    std::size_t index,
    float scalar,
    std::wstring* errorMessage) {
    if (index >= sessions_.size()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Session index is out of range; refresh the session list first";
        }
        return false;
    }

    scalar = std::clamp(scalar, 0.0f, 1.0f);

    Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sessionEnumerator;
    HRESULT hr = sessionManager_->GetSessionEnumerator(&sessionEnumerator);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionManager2::GetSessionEnumerator", hr);
        return false;
    }

    int count = 0;
    hr = sessionEnumerator->GetCount(&count);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionEnumerator::GetCount", hr);
        return false;
    }

    std::size_t currentIndex = 0;
    for (int i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IAudioSessionControl> control;
        if (FAILED(sessionEnumerator->GetSession(i, &control))) {
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioSessionControl2> control2;
        if (FAILED(control.As(&control2))) {
            continue;
        }

        if (currentIndex != index) {
            ++currentIndex;
            continue;
        }

        Microsoft::WRL::ComPtr<ISimpleAudioVolume> volume;
        hr = control.As(&volume);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioSessionControl::QueryInterface(ISimpleAudioVolume)", hr);
            return false;
        }

        hr = volume->SetMasterVolume(scalar, &kVolumeEventContext);
        if (FAILED(hr)) {
            SetError(errorMessage, L"ISimpleAudioVolume::SetMasterVolume", hr);
            return false;
        }

        return true;
    }

    if (errorMessage != nullptr) {
        *errorMessage = L"The selected session disappeared; refresh the session list";
    }
    return false;
}

bool SessionManager::SetSessionVolumeByProcessId(
    DWORD processId,
    float scalar,
    std::wstring* errorMessage) {
    std::vector<AudioSessionInfo> matchingSessions;
    if (!GetSessionVolumesByProcessId(
            processId,
            &matchingSessions,
            errorMessage)) {
        return false;
    }

    for (const auto& session : matchingSessions) {
        if (!SetSessionVolumeByInstanceId(
                session.sessionInstanceId,
                scalar,
                errorMessage)) {
            return false;
        }
    }
    return true;
}

bool SessionManager::SetSessionVolumeByProcessIds(
    const std::vector<DWORD>& processIds,
    float scalar,
    std::wstring* errorMessage) {
    std::vector<AudioSessionInfo> matchingSessions;
    if (!GetSessionVolumesByProcessIds(processIds, &matchingSessions, errorMessage)) {
        return false;
    }
    for (const auto& session : matchingSessions) {
        if (!SetSessionVolumeByInstanceId(session.sessionInstanceId, scalar, errorMessage)) {
            return false;
        }
    }
    return true;
}

bool SessionManager::GetEndpointVolume(float* scalar, std::wstring* errorMessage) {
    if (scalar == nullptr || device_ == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"请先刷新音频设备";
        return false;
    }
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> endpoint;
    const HRESULT hr = device_->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(endpoint.GetAddressOf()));
    if (FAILED(hr)) { SetError(errorMessage, L"IMMDevice::Activate(IAudioEndpointVolume)", hr); return false; }
    const HRESULT getResult = endpoint->GetMasterVolumeLevelScalar(scalar);
    if (FAILED(getResult)) {
        SetError(errorMessage, L"IAudioEndpointVolume::GetMasterVolumeLevelScalar", getResult);
        return false;
    }
    *scalar = std::clamp(*scalar, 0.0f, 1.0f);
    return true;
}

bool SessionManager::SetEndpointVolume(float scalar, std::wstring* errorMessage) {
    if (device_ == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"请先刷新音频设备";
        return false;
    }
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> endpoint;
    const HRESULT hr = device_->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(endpoint.GetAddressOf()));
    if (FAILED(hr)) { SetError(errorMessage, L"IMMDevice::Activate(IAudioEndpointVolume)", hr); return false; }
    const HRESULT setResult = endpoint->SetMasterVolumeLevelScalar(std::clamp(scalar, 0.0f, 1.0f), &kVolumeEventContext);
    if (FAILED(setResult)) { SetError(errorMessage, L"IAudioEndpointVolume::SetMasterVolumeLevelScalar", setResult); return false; }
    return true;
}

bool SessionManager::SetSessionVolumeByInstanceId(
    const std::wstring& sessionInstanceId,
    float scalar,
    std::wstring* errorMessage) {
    if (sessionInstanceId.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A session instance ID is required to set session volume";
        }
        return false;
    }
    if (sessionManager_ == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Refresh the session list before setting session volume";
        }
        return false;
    }

    scalar = std::clamp(scalar, 0.0f, 1.0f);

    Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sessionEnumerator;
    HRESULT hr = sessionManager_->GetSessionEnumerator(&sessionEnumerator);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionManager2::GetSessionEnumerator", hr);
        return false;
    }

    int count = 0;
    hr = sessionEnumerator->GetCount(&count);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionEnumerator::GetCount", hr);
        return false;
    }

    for (int i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IAudioSessionControl> control;
        if (FAILED(sessionEnumerator->GetSession(i, &control))) {
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioSessionControl2> control2;
        if (FAILED(control.As(&control2))) {
            continue;
        }

        LPWSTR currentSessionInstanceId = nullptr;
        const HRESULT idResult =
            control2->GetSessionInstanceIdentifier(&currentSessionInstanceId);
        const bool isMatch = SUCCEEDED(idResult) &&
            currentSessionInstanceId != nullptr &&
            sessionInstanceId == currentSessionInstanceId;
        if (currentSessionInstanceId != nullptr) {
            CoTaskMemFree(currentSessionInstanceId);
        }
        if (!isMatch) {
            continue;
        }

        Microsoft::WRL::ComPtr<ISimpleAudioVolume> volume;
        hr = control.As(&volume);
        if (FAILED(hr)) {
            SetError(
                errorMessage,
                L"IAudioSessionControl::QueryInterface(ISimpleAudioVolume)",
                hr);
            return false;
        }

        hr = volume->SetMasterVolume(scalar, &kVolumeEventContext);
        if (FAILED(hr)) {
            SetError(errorMessage, L"ISimpleAudioVolume::SetMasterVolume", hr);
            return false;
        }
        return true;
    }

    if (errorMessage != nullptr) {
        *errorMessage = L"The selected audio session disappeared";
    }
    return false;
}

bool SessionManager::GetSessionVolumesByProcessId(
    DWORD processId,
    std::vector<AudioSessionInfo>* matchingSessions,
    std::wstring* errorMessage) {
    if (processId == 0) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A process ID is required";
        }
        return false;
    }
    return GetSessionVolumesByProcessIds({processId}, matchingSessions, errorMessage);
}

bool SessionManager::GetSessionVolumesByProcessIds(
    const std::vector<DWORD>& processIds,
    std::vector<AudioSessionInfo>* matchingSessions,
    std::wstring* errorMessage) {
    if (processIds.empty() || matchingSessions == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"At least one process ID and an output session list are required";
        }
        return false;
    }
    if (sessionManager_ == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Refresh the session list before reading session volume";
        }
        return false;
    }

    matchingSessions->clear();
    Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sessionEnumerator;
    HRESULT hr = sessionManager_->GetSessionEnumerator(&sessionEnumerator);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionManager2::GetSessionEnumerator", hr);
        return false;
    }

    int count = 0;
    hr = sessionEnumerator->GetCount(&count);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioSessionEnumerator::GetCount", hr);
        return false;
    }

    const std::unordered_set<DWORD> processIdSet(processIds.begin(), processIds.end());
    for (int i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IAudioSessionControl> control;
        if (FAILED(sessionEnumerator->GetSession(i, &control))) {
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioSessionControl2> control2;
        if (FAILED(control.As(&control2))) {
            continue;
        }

        AudioSessionInfo info;
        if (FAILED(control2->GetProcessId(&info.processId)) ||
            processIdSet.find(info.processId) == processIdSet.end()) {
            continue;
        }
        control2->GetState(&info.state);

        LPWSTR sessionInstanceId = nullptr;
        if (FAILED(control2->GetSessionInstanceIdentifier(&sessionInstanceId)) ||
            sessionInstanceId == nullptr) {
            continue;
        }
        info.sessionInstanceId = sessionInstanceId;
        CoTaskMemFree(sessionInstanceId);

        Microsoft::WRL::ComPtr<ISimpleAudioVolume> volume;
        if (FAILED(control.As(&volume)) ||
            FAILED(volume->GetMasterVolume(&info.volumeScalar))) {
            continue;
        }

        LPWSTR displayName = nullptr;
        if (SUCCEEDED(control->GetDisplayName(&displayName)) &&
            displayName != nullptr) {
            info.displayName = displayName;
            CoTaskMemFree(displayName);
        }
        info.processPath = ProcessPath(info.processId);
        if (info.displayName.empty()) {
            info.displayName = info.processPath;
        }

        BOOL muted = FALSE;
        if (SUCCEEDED(volume->GetMute(&muted))) {
            info.muted = muted != FALSE;
        }
        matchingSessions->push_back(std::move(info));
    }

    if (matchingSessions->empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"No readable audio session found for the process ID";
        }
        return false;
    }
    return true;
}

bool SessionManager::GetSessionVolumeByProcessId(
    DWORD processId,
    float* scalar,
    std::wstring* errorMessage) {
    if (scalar == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An output scalar is required";
        }
        return false;
    }

    std::vector<AudioSessionInfo> matchingSessions;
    if (!GetSessionVolumesByProcessId(
            processId,
            &matchingSessions,
            errorMessage)) {
        return false;
    }

    const auto activeSession = std::find_if(
        matchingSessions.begin(),
        matchingSessions.end(),
        [](const AudioSessionInfo& session) {
            return session.state == AudioSessionStateActive;
        });
    const auto& selectedSession = activeSession == matchingSessions.end()
        ? matchingSessions.front()
        : *activeSession;
    *scalar = std::clamp(selectedSession.volumeScalar, 0.0f, 1.0f);
    return true;
}

}  // namespace meeting_audio
