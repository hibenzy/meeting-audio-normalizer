#include "meeting_audio/win32_apo_install_journal_device_store.h"

#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/win32_apo_driver_package.h"

#include <Windows.h>
#include <devicetopology.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <setupapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <format>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace meeting_audio {
namespace {

constexpr wchar_t kRenderEndpointRegistryPath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\";
constexpr std::size_t kMaximumRegistryValues = 4096;
constexpr std::size_t kMaximumRegistryValueSize = 1024 * 1024;

class RegistryKey final {
public:
    explicit RegistryKey(HKEY key = nullptr) noexcept : key_(key) {}
    ~RegistryKey() { if (key_ != nullptr) RegCloseKey(key_); }
    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;
    RegistryKey(RegistryKey&& other) noexcept : key_(other.key_) {
        other.key_ = nullptr;
    }
    RegistryKey& operator=(RegistryKey&& other) noexcept {
        if (this != &other) {
            if (key_ != nullptr) RegCloseKey(key_);
            key_ = other.key_;
            other.key_ = nullptr;
        }
        return *this;
    }
    HKEY* put() noexcept { return &key_; }
    HKEY get() const noexcept { return key_; }

private:
    HKEY key_ = nullptr;
};

void SetError(std::wstring* errorMessage, std::wstring message) {
    if (errorMessage != nullptr) *errorMessage = std::move(message);
}

std::wstring Win32ErrorText(DWORD error) {
    wchar_t* rawMessage = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
            FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, 0, reinterpret_cast<LPWSTR>(&rawMessage), 0, nullptr);
    std::wstring message = length != 0 && rawMessage != nullptr
        ? std::wstring(rawMessage, length)
        : std::format(L"Win32 error {}", static_cast<unsigned long>(error));
    if (rawMessage != nullptr) LocalFree(rawMessage);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n')) {
        message.pop_back();
    }
    return message;
}

std::wstring RegistryErrorText(LSTATUS status) {
    return Win32ErrorText(static_cast<DWORD>(status));
}

bool SameName(std::wstring_view left, std::wstring_view right) {
    if (left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
        right.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool ParseEndpointGuid(std::wstring_view endpointId, std::wstring* endpointGuid) {
    if (endpointGuid == nullptr) return false;
    const std::size_t brace = endpointId.rfind(L'{');
    if (brace == std::wstring_view::npos || endpointId.size() - brace != 38) {
        return false;
    }
    const std::wstring candidate(endpointId.substr(brace));
    GUID parsed{};
    if (FAILED(CLSIDFromString(candidate.c_str(), &parsed))) return false;
    std::array<wchar_t, 40> canonical{};
    if (StringFromGUID2(parsed, canonical.data(),
            static_cast<int>(canonical.size())) == 0) {
        return false;
    }
    *endpointGuid = canonical.data();
    return true;
}

const ApoFxRegistryValue* FindValue(const ApoEndpointFxSnapshot& snapshot,
    std::wstring_view name) {
    const auto found = std::find_if(snapshot.values.begin(), snapshot.values.end(),
        [name](const ApoFxRegistryValue& value) {
            return SameName(value.name, name);
        });
    return found == snapshot.values.end() ? nullptr : &*found;
}

bool SameOptionalValue(const ApoFxRegistryValue* current,
    const std::optional<ApoFxRegistryValue>& expected) {
    if ((current == nullptr) != !expected.has_value()) return false;
    if (current == nullptr) return true;
    return SameName(current->name, expected->name) &&
        current->type == expected->type && current->data == expected->data;
}

bool SameSnapshot(const ApoEndpointFxSnapshot& left,
    const ApoEndpointFxSnapshot& right) {
    if (!SameName(left.endpointId, right.endpointId) ||
        !SameName(left.endpointGuid, right.endpointGuid) ||
        left.keyExists != right.keyExists ||
        left.values.size() != right.values.size()) {
        return false;
    }
    for (const auto& value : left.values) {
        const auto* other = FindValue(right, value.name);
        if (other == nullptr || value.type != other->type || value.data != other->data) {
            return false;
        }
    }
    return true;
}

bool SameDeviceSnapshot(const ApoInstallJournalDeviceSnapshot& left,
    const ApoInstallJournalDeviceSnapshot& right) {
    const auto sameInterfaceFx = [&]() {
        const auto& a = left.audioInterfaceFx;
        const auto& b = right.audioInterfaceFx;
        if (a.available != b.available) return false;
        if (!a.available) return true;
        return SameName(a.interfaceId, b.interfaceId) &&
            SameName(a.pinCategoryGuid, b.pinCategoryGuid) &&
            a.keyExists == b.keyExists &&
            [&]() {
                ApoEndpointFxSnapshot leftFx;
                leftFx.keyExists = a.keyExists;
                leftFx.values = a.values;
                ApoEndpointFxSnapshot rightFx;
                rightFx.keyExists = b.keyExists;
                rightFx.values = b.values;
                return SameSnapshot(leftFx, rightFx);
            }();
    };
    return SameSnapshot(left.endpointFx, right.endpointFx) && sameInterfaceFx() &&
        SameName(left.endpointInstanceId, right.endpointInstanceId) &&
        SameName(left.parentInstanceId, right.parentInstanceId) &&
        SameName(left.componentInstanceId, right.componentInstanceId) &&
        SameName(left.componentHardwareId, right.componentHardwareId) &&
        SameName(left.publishedInfPath, right.publishedInfPath) &&
        SameName(left.driverVersion, right.driverVersion) &&
        left.osBuild == right.osBuild;
}

bool MatchesJournalIdentity(const ApoInstallJournal& journal,
    const ApoInstallJournalDeviceSnapshot& current) {
    return SameName(journal.endpointId, current.endpointFx.endpointId) &&
        SameName(journal.endpointGuid, current.endpointFx.endpointGuid) &&
        SameName(journal.endpointInstanceId, current.endpointInstanceId) &&
        SameName(journal.parentInstanceId, current.parentInstanceId) &&
        SameName(journal.componentInstanceId, current.componentInstanceId) &&
        SameName(journal.componentHardwareId, current.componentHardwareId) &&
        SameName(journal.publishedInfPath, current.publishedInfPath) &&
        SameName(journal.driverVersion, current.driverVersion) &&
        journal.osBuild == current.osBuild &&
        (!journal.originalAudioInterfaceFx.available ||
            (current.audioInterfaceFx.available &&
                SameName(journal.originalAudioInterfaceFx.interfaceId,
                    current.audioInterfaceFx.interfaceId) &&
                SameName(journal.originalAudioInterfaceFx.pinCategoryGuid,
                    current.audioInterfaceFx.pinCategoryGuid)));
}

std::wstring FxPropertiesPath(std::wstring_view endpointGuid) {
    return std::wstring(kRenderEndpointRegistryPath) +
        std::wstring(endpointGuid) + L"\\FxProperties";
}

class ComApartment final {
public:
    ~ComApartment() { if (uninitialize_) CoUninitialize(); }

    bool Initialize(std::wstring* errorMessage) {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (result == S_OK || result == S_FALSE) {
            uninitialize_ = true;
            return true;
        }
        if (result == RPC_E_CHANGED_MODE) return true;
        SetError(errorMessage, std::format(
            L"初始化端点目录查询所需 COM 失败: 0x{:08X}",
            static_cast<unsigned long>(result)));
        return false;
    }

private:
    bool uninitialize_ = false;
};

bool IsRenderEndpoint(std::wstring_view endpointId,
    std::wstring* errorMessage) {
    ComApartment apartment;
    if (!apartment.Initialize(errorMessage)) return false;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
    if (FAILED(result)) {
        SetError(errorMessage, std::format(
            L"创建 MMDevice 枚举器失败: 0x{:08X}",
            static_cast<unsigned long>(result)));
        return false;
    }
    const std::wstring terminatedId(endpointId);
    Microsoft::WRL::ComPtr<IMMDevice> device;
    result = enumerator->GetDevice(terminatedId.c_str(), &device);
    if (FAILED(result)) {
        SetError(errorMessage, std::format(
            L"MMDevice 未找到绑定的 endpoint ID: 0x{:08X}",
            static_cast<unsigned long>(result)));
        return false;
    }
    Microsoft::WRL::ComPtr<IMMEndpoint> endpoint;
    result = device.As(&endpoint);
    if (FAILED(result)) {
        SetError(errorMessage, std::format(
            L"读取端点数据流方向接口失败: 0x{:08X}",
            static_cast<unsigned long>(result)));
        return false;
    }
    EDataFlow dataFlow = eAll;
    result = endpoint->GetDataFlow(&dataFlow);
    if (FAILED(result)) {
        SetError(errorMessage, std::format(
            L"读取端点数据流方向失败: 0x{:08X}",
            static_cast<unsigned long>(result)));
        return false;
    }
    if (dataFlow != eRender) {
        SetError(errorMessage, L"APO 安装事务只能绑定播放端点。");
        return false;
    }
    return true;
}

struct CoTaskMemString final {
    LPWSTR value = nullptr;
    ~CoTaskMemString() { if (value != nullptr) CoTaskMemFree(value); }
};

bool GetDeviceInterfaceDetail(HDEVINFO deviceInfoSet,
    SP_DEVICE_INTERFACE_DATA* interfaceData, std::wstring* path,
    std::wstring* instanceId) {
    if (deviceInfoSet == INVALID_HANDLE_VALUE || interfaceData == nullptr ||
        path == nullptr || instanceId == nullptr) return false;
    DWORD requiredBytes = 0;
    SP_DEVINFO_DATA deviceInfo{};
    deviceInfo.cbSize = sizeof(deviceInfo);
    SetupDiGetDeviceInterfaceDetailW(deviceInfoSet, interfaceData, nullptr, 0,
        &requiredBytes, &deviceInfo);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || requiredBytes == 0) {
        return false;
    }
    std::vector<std::uint8_t> detailBytes(requiredBytes);
    auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(
        detailBytes.data());
    detail->cbSize = sizeof(*detail);
    deviceInfo = {};
    deviceInfo.cbSize = sizeof(deviceInfo);
    if (!SetupDiGetDeviceInterfaceDetailW(deviceInfoSet, interfaceData, detail,
            requiredBytes, nullptr, &deviceInfo)) {
        return false;
    }
    DWORD instanceLength = 0;
    SetupDiGetDeviceInstanceIdW(deviceInfoSet, &deviceInfo, nullptr, 0,
        &instanceLength);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || instanceLength == 0) {
        return false;
    }
    std::vector<wchar_t> instanceBuffer(instanceLength);
    if (!SetupDiGetDeviceInstanceIdW(deviceInfoSet, &deviceInfo,
            instanceBuffer.data(), instanceLength, nullptr)) {
        return false;
    }
    *path = detail->DevicePath;
    *instanceId = instanceBuffer.data();
    return true;
}

bool ResolveConnectedAudioInterface(std::wstring_view endpointId,
    std::wstring_view parentInstanceId, std::wstring* interfaceId,
    std::wstring* pinCategoryGuid, std::wstring* errorMessage,
    std::vector<std::wstring>* topologyConnectedDeviceIds = nullptr) {
    if (interfaceId == nullptr || pinCategoryGuid == nullptr) return false;
    if (topologyConnectedDeviceIds != nullptr) topologyConnectedDeviceIds->clear();
    ComApartment apartment;
    if (!apartment.Initialize(errorMessage)) return false;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
    if (FAILED(result)) return false;
    const std::wstring terminatedEndpointId(endpointId);
    Microsoft::WRL::ComPtr<IMMDevice> endpoint;
    result = enumerator->GetDevice(terminatedEndpointId.c_str(), &endpoint);
    if (FAILED(result)) return false;
    Microsoft::WRL::ComPtr<IDeviceTopology> topology;
    result = endpoint->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(topology.GetAddressOf()));
    if (FAILED(result)) return false;
    UINT connectorCount = 0;
    result = topology->GetConnectorCount(&connectorCount);
    if (FAILED(result) || connectorCount == 0 || connectorCount > 64) return false;

    HDEVINFO deviceInfoSet = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr,
        nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfoSet == INVALID_HANDLE_VALUE) return false;
    struct DeviceInfoSetGuard final {
        HDEVINFO value;
        ~DeviceInfoSetGuard() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
    } deviceInfoGuard{deviceInfoSet};

    std::vector<std::pair<std::wstring, std::wstring>> interfaces;
    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA data{};
        data.cbSize = sizeof(data);
        if (!SetupDiEnumDeviceInterfaces(deviceInfoSet, nullptr,
                &KSCATEGORY_AUDIO, index, &data)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            return false;
        }
        std::wstring path;
        std::wstring instance;
        if (GetDeviceInterfaceDetail(deviceInfoSet, &data, &path, &instance)) {
            interfaces.emplace_back(std::move(path), std::move(instance));
        }
    }

    std::vector<std::pair<std::wstring, std::wstring>> matches;
    for (UINT index = 0; index < connectorCount; ++index) {
        Microsoft::WRL::ComPtr<IConnector> connector;
        if (FAILED(topology->GetConnector(index, &connector))) continue;
        CoTaskMemString connectedDeviceId;
        if (FAILED(connector->GetDeviceIdConnectedTo(&connectedDeviceId.value)) ||
            connectedDeviceId.value == nullptr) continue;
        const std::wstring_view connectedId(connectedDeviceId.value);
        if (topologyConnectedDeviceIds != nullptr &&
            std::none_of(topologyConnectedDeviceIds->begin(),
                topologyConnectedDeviceIds->end(),
                [connectedId](const std::wstring& candidate) {
                    return SameName(candidate, connectedId);
                })) {
            topologyConnectedDeviceIds->emplace_back(connectedId);
        }
        Microsoft::WRL::ComPtr<IConnector> connectedConnector;
        Microsoft::WRL::ComPtr<IPart> connectedPart;
        GUID pinCategory{};
        if (FAILED(connector->GetConnectedTo(&connectedConnector)) ||
            FAILED(connectedConnector.As(&connectedPart)) ||
            FAILED(connectedPart->GetSubType(&pinCategory))) continue;
        std::array<wchar_t, 40> pinText{};
        if (StringFromGUID2(pinCategory, pinText.data(),
                static_cast<int>(pinText.size())) == 0) continue;
        for (const auto& [path, instance] : interfaces) {
            if (ApoAudioTopologyDeviceIdMatchesInterfacePath(path, connectedId) &&
                SameName(instance, parentInstanceId)) {
                matches.emplace_back(path, pinText.data());
            }
        }
    }
    if (matches.size() != 1) {
        SetError(errorMessage, matches.empty()
            ? L"无法将所选播放端点唯一映射到其 KSCATEGORY_AUDIO 接口"
            : L"所选播放端点映射到多个音频接口，拒绝猜测写入目标");
        return false;
    }
    *interfaceId = std::move(matches.front().first);
    *pinCategoryGuid = std::move(matches.front().second);
    return true;
}

bool OpenAudioInterfaceFxKey(std::wstring_view interfaceId,
    std::wstring_view parentInstanceId, REGSAM access, RegistryKey* fxKey,
    std::wstring* errorMessage) {
    if (fxKey == nullptr || interfaceId.empty() || parentInstanceId.empty()) {
        SetError(errorMessage, L"音频接口 FX\0 打开参数无效");
        return false;
    }
    HDEVINFO deviceInfoSet = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr,
        nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfoSet == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举音频接口失败: " + Win32ErrorText(GetLastError()));
        return false;
    }
    struct DeviceInfoSetGuard final {
        HDEVINFO value;
        ~DeviceInfoSetGuard() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
    } deviceInfoGuard{deviceInfoSet};

    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA data{};
        data.cbSize = sizeof(data);
        if (!SetupDiEnumDeviceInterfaces(deviceInfoSet, nullptr,
                &KSCATEGORY_AUDIO, index, &data)) {
            const DWORD error = GetLastError();
            if (error == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"枚举音频接口失败: " + Win32ErrorText(error));
            return false;
        }
        std::wstring path;
        std::wstring instance;
        if (!GetDeviceInterfaceDetail(deviceInfoSet, &data, &path, &instance) ||
            !SameName(path, interfaceId) || !SameName(instance, parentInstanceId)) {
            continue;
        }
        RegistryKey interfaceKey(SetupDiOpenDeviceInterfaceRegKey(
            deviceInfoSet, &data, 0, access | KEY_WOW64_64KEY));
        if (interfaceKey.get() == INVALID_HANDLE_VALUE ||
            interfaceKey.get() == nullptr) {
            SetError(errorMessage, L"打开选中音频接口的设备参数失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        const LSTATUS status = RegOpenKeyExW(interfaceKey.get(), L"FX\\0", 0,
            access | KEY_WOW64_64KEY, fxKey->put());
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"打开选中音频接口 FX\\0 失败: " +
                RegistryErrorText(status));
            return false;
        }
        return true;
    }
    SetError(errorMessage, L"已映射音频接口不再存在或其 PnP 父设备已变化");
    return false;
}

bool OpenAudioInterfaceParametersKey(std::wstring_view interfaceId,
    std::wstring_view parentInstanceId, REGSAM access,
    RegistryKey* interfaceKey, std::wstring* errorMessage) {
    if (interfaceKey == nullptr || interfaceId.empty() ||
        parentInstanceId.empty()) {
        SetError(errorMessage, L"音频接口设备参数打开参数无效");
        return false;
    }
    HDEVINFO deviceInfoSet = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr,
        nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfoSet == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举音频接口失败: " + Win32ErrorText(GetLastError()));
        return false;
    }
    struct DeviceInfoSetGuard final {
        HDEVINFO value;
        ~DeviceInfoSetGuard() {
            if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value);
        }
    } deviceInfoGuard{deviceInfoSet};

    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA data{};
        data.cbSize = sizeof(data);
        if (!SetupDiEnumDeviceInterfaces(deviceInfoSet, nullptr,
                &KSCATEGORY_AUDIO, index, &data)) {
            const DWORD error = GetLastError();
            if (error == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"枚举音频接口失败: " + Win32ErrorText(error));
            return false;
        }
        std::wstring path;
        std::wstring instance;
        if (!GetDeviceInterfaceDetail(deviceInfoSet, &data, &path, &instance) ||
            !SameName(path, interfaceId) || !SameName(instance, parentInstanceId)) {
            continue;
        }
        RegistryKey openedKey(SetupDiOpenDeviceInterfaceRegKey(
            deviceInfoSet, &data, 0, access | KEY_WOW64_64KEY));
        if (openedKey.get() == INVALID_HANDLE_VALUE || openedKey.get() == nullptr) {
            SetError(errorMessage, L"打开选中音频接口设备参数失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        *interfaceKey = std::move(openedKey);
        return true;
    }
    SetError(errorMessage, L"已映射音频接口不再存在或其 PnP 父设备已变化");
    return false;
}

bool ReadAllValues(HKEY key, std::vector<ApoFxRegistryValue>* values,
    DWORD* subkeyCount, std::wstring* errorMessage);

bool ReadAudioInterfaceFxSnapshotOnce(std::wstring_view endpointId,
    std::wstring_view parentInstanceId,
    ApoAudioInterfaceFxSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) return false;
    *snapshot = {};
    std::wstring interfaceId;
    std::wstring pinCategoryGuid;
    if (!ResolveConnectedAudioInterface(endpointId, parentInstanceId,
            &interfaceId, &pinCategoryGuid, errorMessage)) return false;
    RegistryKey key;
    if (!OpenAudioInterfaceFxKey(interfaceId, parentInstanceId,
            KEY_READ, &key, errorMessage)) return false;
    snapshot->available = true;
    snapshot->interfaceId = std::move(interfaceId);
    snapshot->pinCategoryGuid = std::move(pinCategoryGuid);
    snapshot->keyExists = true;
    DWORD subkeyCount = 0;
    return ReadAllValues(key.get(), &snapshot->values, &subkeyCount, errorMessage);
}

bool SameAudioInterfaceSnapshot(const ApoAudioInterfaceFxSnapshot& left,
    const ApoAudioInterfaceFxSnapshot& right) {
    if (left.available != right.available) return false;
    if (!left.available) return true;
    if (!SameName(left.interfaceId, right.interfaceId) ||
        !SameName(left.pinCategoryGuid, right.pinCategoryGuid) ||
        left.keyExists != right.keyExists || left.values.size() != right.values.size()) {
        return false;
    }
    for (const auto& value : left.values) {
        const auto found = std::find_if(right.values.begin(), right.values.end(),
            [&value](const ApoFxRegistryValue& candidate) {
                return SameName(candidate.name, value.name);
            });
        if (found == right.values.end() || found->type != value.type ||
            found->data != value.data) return false;
    }
    return true;
}

bool ReadAudioInterfaceFxSnapshotStable(std::wstring_view endpointId,
    std::wstring_view parentInstanceId,
    ApoAudioInterfaceFxSnapshot* snapshot, std::wstring* errorMessage) {
    ApoAudioInterfaceFxSnapshot first;
    ApoAudioInterfaceFxSnapshot second;
    if (!ReadAudioInterfaceFxSnapshotOnce(endpointId, parentInstanceId,
            &first, errorMessage) ||
        !ReadAudioInterfaceFxSnapshotOnce(endpointId, parentInstanceId,
            &second, errorMessage)) return false;
    if (!SameAudioInterfaceSnapshot(first, second)) {
        SetError(errorMessage, L"音频接口 FX\\0 在连续只读快照之间发生变化");
        return false;
    }
    *snapshot = std::move(second);
    return true;
}

bool ReadAllValues(HKEY key, std::vector<ApoFxRegistryValue>* values,
    DWORD* subkeyCount, std::wstring* errorMessage) {
    if (key == nullptr || values == nullptr || subkeyCount == nullptr) {
        SetError(errorMessage, L"FxProperties 读取句柄无效。");
        return false;
    }
    DWORD valueCount = 0;
    DWORD maxValueNameLength = 0;
    DWORD maxValueDataLength = 0;
    LSTATUS status = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr,
        subkeyCount, nullptr, nullptr, &valueCount, &maxValueNameLength,
        &maxValueDataLength, nullptr, nullptr);
    if (status != ERROR_SUCCESS) {
        SetError(errorMessage, L"读取 FxProperties 结构失败: " + RegistryErrorText(status));
        return false;
    }
    if (*subkeyCount != 0 || valueCount > kMaximumRegistryValues ||
        maxValueDataLength > kMaximumRegistryValueSize) {
        SetError(errorMessage, L"FxProperties 含未支持的子键或超出事务日志边界。");
        return false;
    }

    std::vector<wchar_t> nameBuffer(static_cast<std::size_t>(maxValueNameLength) + 2);
    std::vector<std::uint8_t> dataBuffer(
        static_cast<std::size_t>(maxValueDataLength) + 1);
    values->clear();
    values->reserve(valueCount);
    for (DWORD index = 0; index < valueCount; ++index) {
        for (;;) {
            DWORD nameLength = static_cast<DWORD>(nameBuffer.size() - 1);
            DWORD dataLength = static_cast<DWORD>(dataBuffer.size());
            DWORD type = REG_NONE;
            status = RegEnumValueW(key, index, nameBuffer.data(), &nameLength,
                nullptr, &type, dataBuffer.data(), &dataLength);
            if (status == ERROR_MORE_DATA) {
                if (dataLength > kMaximumRegistryValueSize) {
                    SetError(errorMessage, L"FxProperties 值超过事务日志边界。");
                    return false;
                }
                nameBuffer.resize((std::max)(nameBuffer.size() * 2,
                    static_cast<std::size_t>(nameLength) + 2));
                dataBuffer.resize((std::max)(dataBuffer.size() * 2,
                    static_cast<std::size_t>(dataLength) + 1));
                continue;
            }
            if (status != ERROR_SUCCESS) {
                SetError(errorMessage, L"枚举 FxProperties 值失败: " + RegistryErrorText(status));
                return false;
            }
            if (nameLength == 0 || dataLength > kMaximumRegistryValueSize) {
                SetError(errorMessage, L"FxProperties 包含事务日志不支持的默认值或超大值。");
                return false;
            }
            ApoFxRegistryValue value;
            value.name.assign(nameBuffer.data(), nameLength);
            value.type = type;
            value.data.assign(dataBuffer.begin(), dataBuffer.begin() + dataLength);
            values->push_back(std::move(value));
            break;
        }
    }
    if (values->size() != valueCount) {
        SetError(errorMessage, L"FxProperties 在枚举期间发生变化。");
        return false;
    }
    return true;
}

bool ReadAudioInterfaceFxNodesAtInterface(std::wstring_view resolvedInterfaceId,
    std::wstring_view parentInstanceId, bool* fxKeyExists,
    std::vector<ApoAudioInterfaceFxNodeSnapshot>* nodes,
    std::wstring* errorMessage) {
    if (fxKeyExists == nullptr || nodes == nullptr) {
        SetError(errorMessage, L"音频接口效果节点诊断输出无效");
        return false;
    }
    RegistryKey interfaceKey;
    if (!OpenAudioInterfaceParametersKey(resolvedInterfaceId, parentInstanceId,
            KEY_READ, &interfaceKey, errorMessage)) {
        return false;
    }
    RegistryKey fxRoot;
    const LSTATUS fxStatus = RegOpenKeyExW(interfaceKey.get(), L"FX", 0,
        KEY_READ | KEY_WOW64_64KEY, fxRoot.put());
    if (fxStatus == ERROR_FILE_NOT_FOUND || fxStatus == ERROR_PATH_NOT_FOUND) {
        *fxKeyExists = false;
        nodes->clear();
        return true;
    }
    if (fxStatus != ERROR_SUCCESS) {
        SetError(errorMessage, L"读取音频接口 FX 节点失败: " +
            RegistryErrorText(fxStatus));
        return false;
    }

    DWORD subkeyCount = 0;
    DWORD maxSubkeyNameLength = 0;
    LSTATUS status = RegQueryInfoKeyW(fxRoot.get(), nullptr, nullptr, nullptr,
        &subkeyCount, &maxSubkeyNameLength, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr);
    if (status != ERROR_SUCCESS) {
        SetError(errorMessage, L"读取音频接口 FX 节点数量失败: " +
            RegistryErrorText(status));
        return false;
    }
    if (subkeyCount > 128 || maxSubkeyNameLength > 256) {
        SetError(errorMessage, L"音频接口 FX 节点数量超出诊断边界");
        return false;
    }

    std::vector<ApoAudioInterfaceFxNodeSnapshot> capturedNodes;
    capturedNodes.reserve(subkeyCount);
    std::vector<wchar_t> nameBuffer(
        static_cast<std::size_t>(maxSubkeyNameLength) + 2);
    for (DWORD index = 0; index < subkeyCount; ++index) {
        DWORD nameLength = static_cast<DWORD>(nameBuffer.size() - 1);
        FILETIME lastWrite{};
        status = RegEnumKeyExW(fxRoot.get(), index, nameBuffer.data(),
            &nameLength, nullptr, nullptr, nullptr, &lastWrite);
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"枚举音频接口 FX 节点失败: " +
                RegistryErrorText(status));
            return false;
        }
        ApoAudioInterfaceFxNodeSnapshot node;
        node.nodeName.assign(nameBuffer.data(), nameLength);
        RegistryKey nodeKey;
        status = RegOpenKeyExW(fxRoot.get(), node.nodeName.c_str(), 0,
            KEY_READ | KEY_WOW64_64KEY, nodeKey.put());
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"打开音频接口 FX 节点失败: " +
                RegistryErrorText(status));
            return false;
        }
        DWORD nestedSubkeyCount = 0;
        if (!ReadAllValues(nodeKey.get(), &node.values,
                &nestedSubkeyCount, errorMessage)) {
            return false;
        }
        capturedNodes.push_back(std::move(node));
    }
    std::sort(capturedNodes.begin(), capturedNodes.end(),
        [](const auto& left, const auto& right) {
            return CompareStringOrdinal(left.nodeName.c_str(), -1,
                right.nodeName.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
    *fxKeyExists = true;
    *nodes = std::move(capturedNodes);
    return true;
}

bool ReadAudioInterfaceFxNodes(std::wstring_view endpointId,
    std::wstring_view parentInstanceId, std::wstring_view expectedInterfaceId,
    std::wstring_view expectedPinCategoryGuid, std::wstring* interfaceId,
    std::wstring* pinCategoryGuid, bool* fxKeyExists,
    std::vector<ApoAudioInterfaceFxNodeSnapshot>* nodes,
    std::wstring* errorMessage,
    std::vector<std::wstring>* topologyConnectedDeviceIds = nullptr) {
    if (interfaceId == nullptr || pinCategoryGuid == nullptr ||
        fxKeyExists == nullptr || nodes == nullptr) {
        SetError(errorMessage, L"音频接口效果节点诊断输出无效");
        return false;
    }
    std::wstring resolvedInterfaceId;
    std::wstring resolvedPinCategory;
    if (!ResolveConnectedAudioInterface(endpointId, parentInstanceId,
            &resolvedInterfaceId, &resolvedPinCategory, errorMessage,
            topologyConnectedDeviceIds)) {
        return false;
    }
    if ((!expectedInterfaceId.empty() &&
            !SameName(expectedInterfaceId, resolvedInterfaceId)) ||
        (!expectedPinCategoryGuid.empty() &&
            !SameName(expectedPinCategoryGuid, resolvedPinCategory))) {
        SetError(errorMessage, L"音频端点到接口的映射在诊断期间发生变化");
        return false;
    }
    *interfaceId = resolvedInterfaceId;
    *pinCategoryGuid = resolvedPinCategory;
    if (!ReadAudioInterfaceFxNodesAtInterface(resolvedInterfaceId,
            parentInstanceId, fxKeyExists, nodes, errorMessage)) {
        return false;
    }
    return true;
}

bool CaptureAudioInterfaceFxCandidates(
    std::wstring_view parentInstanceId,
    std::vector<ApoAudioInterfaceFxCandidateSnapshot>* candidates,
    std::wstring* errorMessage) {
    if (parentInstanceId.empty() || candidates == nullptr) {
        SetError(errorMessage, L"音频接口候选枚举参数无效");
        return false;
    }
    candidates->clear();
    HDEVINFO deviceInfoSet = SetupDiGetClassDevsW(&KSCATEGORY_AUDIO, nullptr,
        nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfoSet == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举 KSCATEGORY_AUDIO 接口失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    struct DeviceInfoSetGuard final {
        HDEVINFO value;
        ~DeviceInfoSetGuard() {
            if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value);
        }
    } deviceInfoGuard{deviceInfoSet};

    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA data{};
        data.cbSize = sizeof(data);
        if (!SetupDiEnumDeviceInterfaces(deviceInfoSet, nullptr,
                &KSCATEGORY_AUDIO, index, &data)) {
            const DWORD error = GetLastError();
            if (error == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"枚举 KSCATEGORY_AUDIO 接口失败: " +
                Win32ErrorText(error));
            return false;
        }
        std::wstring path;
        std::wstring instance;
        if (!GetDeviceInterfaceDetail(deviceInfoSet, &data, &path, &instance) ||
            !SameName(instance, parentInstanceId)) {
            continue;
        }
        ApoAudioInterfaceFxCandidateSnapshot candidate;
        candidate.interfaceId = std::move(path);
        if (!ReadAudioInterfaceFxNodesAtInterface(candidate.interfaceId,
                parentInstanceId, &candidate.fxKeyExists, &candidate.nodes,
                &candidate.errorMessage)) {
            if (candidate.errorMessage.empty()) {
                candidate.errorMessage = L"读取接口 FX 节点失败，未返回具体错误";
            }
        }
        candidates->push_back(std::move(candidate));
    }
    std::sort(candidates->begin(), candidates->end(),
        [](const auto& left, const auto& right) {
            return CompareStringOrdinal(left.interfaceId.c_str(), -1,
                right.interfaceId.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
    return true;
}

bool ReadFxSnapshotOnce(std::wstring_view endpointId, std::wstring_view endpointGuid,
    ApoEndpointFxSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        SetError(errorMessage, L"端点快照输出为空。");
        return false;
    }
    *snapshot = {};
    snapshot->endpointId.assign(endpointId);
    snapshot->endpointGuid.assign(endpointGuid);
    const std::wstring path = FxPropertiesPath(endpointGuid);
    RegistryKey key;
    const LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, key.put());
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return true;
    if (status != ERROR_SUCCESS) {
        SetError(errorMessage, L"打开所选端点 FxProperties 失败: " + RegistryErrorText(status));
        return false;
    }
    snapshot->keyExists = true;
    DWORD subkeyCount = 0;
    return ReadAllValues(key.get(), &snapshot->values, &subkeyCount, errorMessage);
}

bool ReadFxSnapshotStable(std::wstring_view endpointId,
    std::wstring_view endpointGuid, ApoEndpointFxSnapshot* snapshot,
    std::wstring* errorMessage) {
    ApoEndpointFxSnapshot first;
    ApoEndpointFxSnapshot second;
    if (!ReadFxSnapshotOnce(endpointId, endpointGuid, &first, errorMessage) ||
        !ReadFxSnapshotOnce(endpointId, endpointGuid, &second, errorMessage)) {
        return false;
    }
    if (!SameSnapshot(first, second)) {
        SetError(errorMessage, L"FxProperties 在连续只读快照之间发生变化。");
        return false;
    }
    *snapshot = std::move(second);
    return true;
}

bool ReadRegistryValue(HKEY key, std::wstring_view name,
    std::optional<ApoFxRegistryValue>* value, std::wstring* errorMessage) {
    if (key == nullptr || value == nullptr || name.empty() ||
        name.size() >= (std::numeric_limits<DWORD>::max)()) {
        SetError(errorMessage, L"注册表值读取参数无效。");
        return false;
    }
    value->reset();
    const std::wstring terminatedName(name);
    DWORD type = REG_NONE;
    DWORD byteCount = 0;
    LSTATUS status = RegQueryValueExW(key, terminatedName.c_str(), nullptr,
        &type, nullptr, &byteCount);
    if (status == ERROR_FILE_NOT_FOUND) return true;
    if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA) {
        SetError(errorMessage, L"读取端点效果值失败: " + RegistryErrorText(status));
        return false;
    }
    if (byteCount > kMaximumRegistryValueSize) {
        SetError(errorMessage, L"端点效果值超过事务日志边界。");
        return false;
    }
    std::vector<std::uint8_t> data(byteCount);
    for (;;) {
        DWORD actualBytes = static_cast<DWORD>(data.size());
        DWORD actualType = REG_NONE;
        status = RegQueryValueExW(key, terminatedName.c_str(), nullptr,
            &actualType, data.empty() ? nullptr : data.data(), &actualBytes);
        if (status == ERROR_MORE_DATA) {
            if (actualBytes > kMaximumRegistryValueSize) {
                SetError(errorMessage, L"端点效果值超过事务日志边界。");
                return false;
            }
            data.resize(actualBytes);
            continue;
        }
        if (status == ERROR_FILE_NOT_FOUND) return true;
        if (status != ERROR_SUCCESS || actualBytes > data.size()) {
            SetError(errorMessage, L"读取端点效果值失败: " + RegistryErrorText(status));
            return false;
        }
        data.resize(actualBytes);
        ApoFxRegistryValue captured;
        captured.name = terminatedName;
        captured.type = actualType;
        captured.data = std::move(data);
        *value = std::move(captured);
        return true;
    }
}

bool VerifyPackageFiles(const ApoInstallJournal& journal,
    std::wstring* errorMessage) {
    if (journal.packageInfName.empty() || journal.publishedInfPath.empty() ||
        journal.packageSha256.size() != 64 || journal.catalogSha256.size() != 64) {
        SetError(errorMessage, L"事务日志缺少预期 INF/CAT 身份或 SHA-256。");
        return false;
    }
    const std::filesystem::path publishedName(journal.publishedInfPath);
    if (publishedName.has_parent_path() ||
        !SameName(publishedName.extension().native(), L".inf")) {
        SetError(errorMessage, L"PnP 已发布 INF 名称无效。");
        return false;
    }
    std::array<wchar_t, MAX_PATH> windowsDirectory{};
    const UINT windowsLength = GetWindowsDirectoryW(windowsDirectory.data(),
        static_cast<UINT>(windowsDirectory.size()));
    if (windowsLength == 0 || windowsLength >= windowsDirectory.size()) {
        SetError(errorMessage, L"无法定位 Windows INF 目录。");
        return false;
    }
    const std::filesystem::path publishedInf =
        std::filesystem::path(windowsDirectory.data()) / L"INF" / publishedName;
    std::filesystem::path driverStoreInf;
    if (!GetApoDriverStoreInfPath(publishedInf.native(), &driverStoreInf, errorMessage)) {
        return false;
    }
    if (!SameName(driverStoreInf.filename().native(), journal.packageInfName)) {
        SetError(errorMessage, L"已发布 INF 指向的原始包名称与事务记录不一致。");
        return false;
    }

    ApoPnpDriverPackageIdentity expected;
    expected.infName = journal.packageInfName;
    expected.infSha256 = journal.packageSha256;
    expected.catalogSha256 = journal.catalogSha256;
    return VerifySignedApoDriverPackage(driverStoreInf, expected, nullptr,
        errorMessage);
}
bool ValidateOperation(const ApoInstallJournalOperation& operation,
    std::wstring* errorMessage) {
    if (operation.storeKind > ApoInstallJournalStoreKind::AudioInterfaceFx ||
        (operation.storeKind == ApoInstallJournalStoreKind::AudioInterfaceFx &&
            ((operation.kind != ApoInstallJournalOperationKind::SetFxValue &&
                operation.kind != ApoInstallJournalOperationKind::DeleteFxValue) ||
                (!SameName(operation.valueName,
                        kCompositeEfxEndpointEffectValueName) &&
                    !SameName(operation.valueName,
                        kLegacyEfxEndpointEffectValueName))))) {
        SetError(errorMessage, L"不允许的事务目标效果存储或接口级值");
        return false;
    }
    switch (operation.kind) {
    case ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
        if (!operation.expectedKeyExists && operation.desiredKeyExists &&
            !operation.expectedCurrent.has_value() &&
            !operation.desiredValue.has_value()) return true;
        break;
    case ApoInstallJournalOperationKind::SetFxValue:
        if (operation.expectedKeyExists && operation.desiredKeyExists &&
            operation.desiredValue.has_value() &&
            !operation.valueName.empty() &&
            SameName(operation.valueName, operation.desiredValue->name)) return true;
        break;
    case ApoInstallJournalOperationKind::DeleteFxValue:
        if (operation.expectedKeyExists && operation.desiredKeyExists &&
            operation.expectedCurrent.has_value() &&
            !operation.desiredValue.has_value() && !operation.valueName.empty()) return true;
        break;
    case ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
        if (operation.expectedKeyExists && !operation.desiredKeyExists &&
            !operation.expectedCurrent.has_value() &&
            !operation.desiredValue.has_value()) return true;
        break;
    }
    SetError(errorMessage, L"FxProperties 事务操作的键状态或目标值无效。");
    return false;
}

}  // namespace

bool ApoAudioTopologyDeviceIdMatchesInterfacePath(
    std::wstring_view interfacePath,
    std::wstring_view topologyConnectedDeviceId) noexcept {
    if (SameName(interfacePath, topologyConnectedDeviceId)) return true;
    if (topologyConnectedDeviceId.size() < 4 ||
        topologyConnectedDeviceId.front() != L'{') {
        return false;
    }
    const std::size_t closeBrace = topologyConnectedDeviceId.find(L'}');
    if (closeBrace == std::wstring_view::npos || closeBrace < 2 ||
        closeBrace + 1 >= topologyConnectedDeviceId.size() ||
        topologyConnectedDeviceId[closeBrace + 1] != L'.') {
        return false;
    }
    for (std::size_t index = 1; index < closeBrace; ++index) {
        if (topologyConnectedDeviceId[index] < L'0' ||
            topologyConnectedDeviceId[index] > L'9') {
            return false;
        }
    }
    return SameName(interfacePath,
        topologyConnectedDeviceId.substr(closeBrace + 2));
}

bool CaptureApoAudioInterfaceFxNodes(
    std::wstring_view endpointId,
    std::wstring_view parentInstanceId,
    std::wstring* interfaceId,
    std::wstring* pinCategoryGuid,
    bool* fxKeyExists,
    std::vector<ApoAudioInterfaceFxNodeSnapshot>* nodes,
    std::wstring* errorMessage,
    std::vector<std::wstring>* topologyConnectedDeviceIds) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (endpointId.empty() || parentInstanceId.empty() || interfaceId == nullptr ||
        pinCategoryGuid == nullptr || fxKeyExists == nullptr || nodes == nullptr) {
        SetError(errorMessage, L"音频接口 FX 诊断输入或输出无效");
        return false;
    }
    return ReadAudioInterfaceFxNodes(endpointId, parentInstanceId, {}, {},
        interfaceId, pinCategoryGuid, fxKeyExists, nodes, errorMessage,
        topologyConnectedDeviceIds);
}

bool CaptureApoAudioInterfaceFxCandidates(
    std::wstring_view parentInstanceId,
    std::vector<ApoAudioInterfaceFxCandidateSnapshot>* candidates,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (parentInstanceId.empty() || candidates == nullptr) {
        SetError(errorMessage, L"音频接口候选枚举输入或输出无效");
        return false;
    }
    return CaptureAudioInterfaceFxCandidates(parentInstanceId, candidates,
        errorMessage);
}

Win32ApoInstallJournalDeviceStore::Win32ApoInstallJournalDeviceStore(
    std::wstring endpointId)
    : endpointId_(std::move(endpointId)) {}

bool Win32ApoInstallJournalDeviceStore::Capture(
    ApoInstallJournalDeviceSnapshot* snapshot, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (snapshot == nullptr || endpointId_.empty()) {
        SetError(errorMessage, L"端点快照输出或绑定 endpoint ID 无效。");
        return false;
    }
    *snapshot = {};
    if (!IsRenderEndpoint(endpointId_, errorMessage)) return false;
    std::wstring endpointGuid;
    if (!ParseEndpointGuid(endpointId_, &endpointGuid)) {
        SetError(errorMessage, L"绑定的完整 endpoint ID 不含有效 GUID。");
        return false;
    }
    ApoEndpointFxSnapshot firstFx;
    if (!ReadFxSnapshotStable(endpointId_, endpointGuid,
            &firstFx, errorMessage)) return false;
    ApoEndpointComponentSnapshot componentSnapshot;
    if (!CaptureApoEndpointComponentSnapshot(endpointId_, &componentSnapshot,
            errorMessage)) return false;
    const ApoComponentPreflightResult componentResult =
        ClassifyApoEndpointComponentSnapshot(componentSnapshot);
    if (componentResult.status != ApoComponentPreflightStatus::Ready ||
        componentSnapshot.components.size() != 1) {
        SetError(errorMessage, L"所选端点当前没有唯一、已启动且匹配的 APO 组件: " +
            componentResult.reason);
        return false;
    }
    ApoEndpointFxSnapshot stableFx;
    if (!ReadFxSnapshotStable(endpointId_, endpointGuid,
            &stableFx, errorMessage)) return false;
    if (!SameSnapshot(firstFx, stableFx)) {
        SetError(errorMessage, L"端点效果链在快照过程中发生变化。");
        return false;
    }
    ApoAudioInterfaceFxSnapshot interfaceFx;
    std::wstring interfaceError;
    if (!ReadAudioInterfaceFxSnapshotStable(endpointId_,
            componentSnapshot.audioParentInstanceId, &interfaceFx,
            &interfaceError)) {
        // Legacy endpoint-only journals remain recoverable on hardware whose
        // topology does not expose a unique KSCATEGORY_AUDIO interface.
        interfaceFx = {};
    }
    const auto& component = componentSnapshot.components.front();
    snapshot->endpointFx = std::move(stableFx);
    snapshot->audioInterfaceFx = std::move(interfaceFx);
    snapshot->endpointInstanceId = componentSnapshot.endpointInstanceId;
    snapshot->parentInstanceId = componentSnapshot.audioParentInstanceId;
    snapshot->componentInstanceId = component.instanceId;
    snapshot->componentHardwareId = component.hardwareId;
    snapshot->publishedInfPath = component.publishedInfPath;
    snapshot->driverVersion = component.driverVersion;
    snapshot->osBuild = componentSnapshot.osBuild;
    return true;
}

bool Win32ApoInstallJournalDeviceStore::VerifyPackage(
    const ApoInstallJournal& journal,
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!MatchesJournalIdentity(journal, current) ||
        !SameName(endpointId_, journal.endpointId) ||
        !SameName(journal.componentHardwareId, kSystemGainApoComponentHardwareId) ||
        !SameName(journal.packageInfName, kSystemGainApoComponentInfName) ||
        !SameName(journal.driverVersion, kSystemGainApoComponentDriverVersion)) {
        SetError(errorMessage, L"安装包校验目标与所选端点的事务身份不一致。");
        return false;
    }
    ApoInstallJournalDeviceSnapshot live;
    if (!Capture(&live, errorMessage)) return false;
    if (!SameDeviceSnapshot(current, live)) {
        SetError(errorMessage, L"安装包校验期间端点或 APO 组件身份发生变化。");
        return false;
    }
    return VerifyPackageFiles(journal, errorMessage);
}

bool Win32ApoInstallJournalDeviceStore::ApplyIfExpected(
    const ApoInstallJournal& journal,
    const ApoInstallJournalDeviceSnapshot& expected,
    const ApoInstallJournalOperation& operation,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!ValidateOperation(operation, errorMessage) ||
        !SameName(endpointId_, journal.endpointId) ||
        !MatchesJournalIdentity(journal, expected)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"系统注册表操作未绑定到事务记录的端点。";
        }
        return false;
    }
    ApoInstallJournalDeviceSnapshot live;
    if (!Capture(&live, errorMessage)) return false;
    if (!SameDeviceSnapshot(expected, live)) {
        SetError(errorMessage, L"写入前端点、FxProperties 或 APO 组件状态发生变化。");
        return false;
    }

    const bool interfaceStore = operation.storeKind ==
        ApoInstallJournalStoreKind::AudioInterfaceFx;
    const bool liveKeyExists = interfaceStore
        ? live.audioInterfaceFx.available && live.audioInterfaceFx.keyExists
        : live.endpointFx.keyExists;
    const auto& liveValues = interfaceStore
        ? live.audioInterfaceFx.values : live.endpointFx.values;
    const std::wstring path = FxPropertiesPath(expected.endpointFx.endpointGuid);
    if (operation.kind == ApoInstallJournalOperationKind::EnsureFxPropertiesKey) {
        if (interfaceStore || live.endpointFx.keyExists || !live.endpointFx.values.empty()) {
            SetError(errorMessage, L"仅能在端点 FxProperties 键缺失时创建该键。");
            return false;
        }
        RegistryKey parent;
        const std::wstring parentPath = std::wstring(kRenderEndpointRegistryPath) +
            expected.endpointFx.endpointGuid;
        LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, parentPath.c_str(), 0,
            KEY_CREATE_SUB_KEY | KEY_WOW64_64KEY, parent.put());
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"打开端点父键以创建 FxProperties 失败: " +
                RegistryErrorText(status));
            return false;
        }
        HKEY rawKey = nullptr;
        DWORD disposition = 0;
        status = RegCreateKeyExW(parent.get(), L"FxProperties", 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_READ | KEY_SET_VALUE | KEY_WOW64_64KEY,
            nullptr, &rawKey, &disposition);
        RegistryKey created(rawKey);
        if (status != ERROR_SUCCESS || disposition != REG_CREATED_NEW_KEY) {
            SetError(errorMessage, status == ERROR_SUCCESS
                ? L"FxProperties 键已由其他写入者创建，事务不再匹配。"
                : L"创建所选端点 FxProperties 失败: " + RegistryErrorText(status));
            return false;
        }
        ApoInstallJournalDeviceSnapshot finalIdentity;
        if (!Capture(&finalIdentity, errorMessage) ||
            !SameDeviceSnapshot(live, finalIdentity)) {
            SetError(errorMessage, L"创建 FxProperties 前端点状态发生变化。");
            return false;
        }
        return true;
    }

    if (!operation.expectedKeyExists || !liveKeyExists ||
        liveKeyExists != operation.expectedKeyExists) {
        SetError(errorMessage, L"事务目标 FxProperties 键不存在。");
        return false;
    }

    if (operation.kind == ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty) {
        if (interfaceStore || !liveValues.empty()) {
            SetError(errorMessage, L"FxProperties 含有值，不能删除键。");
            return false;
        }
        ApoInstallJournalDeviceSnapshot finalIdentity;
        if (!Capture(&finalIdentity, errorMessage) ||
            !SameDeviceSnapshot(live, finalIdentity)) {
            SetError(errorMessage, L"删除 FxProperties 前端点状态发生变化。");
            return false;
        }
        const std::wstring parentPath = std::wstring(kRenderEndpointRegistryPath) +
            expected.endpointFx.endpointGuid;
        RegistryKey parent;
        LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, parentPath.c_str(), 0,
            DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, parent.put());
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"打开端点父键以删除空 FxProperties 失败: " +
                RegistryErrorText(status));
            return false;
        }
        status = RegDeleteKeyExW(parent.get(), L"FxProperties", KEY_WOW64_64KEY, 0);
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"删除空的 FxProperties 键失败: " +
                RegistryErrorText(status));
            return false;
        }
        return true;
    }

    RegistryKey key;
    LSTATUS status = ERROR_SUCCESS;
    if (interfaceStore) {
        if (!live.audioInterfaceFx.available ||
            !OpenAudioInterfaceFxKey(live.audioInterfaceFx.interfaceId,
                live.parentInstanceId, KEY_QUERY_VALUE | KEY_SET_VALUE,
                &key, errorMessage)) return false;
    } else {
        status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0,
            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, key.put());
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"写入前打开所选端点 FxProperties 失败: " +
                RegistryErrorText(status));
            return false;
        }
    }
    ApoInstallJournalDeviceSnapshot finalIdentity;
    if (!Capture(&finalIdentity, errorMessage) ||
        !SameDeviceSnapshot(live, finalIdentity)) {
        SetError(errorMessage, L"写入效果值前端点状态发生变化。");
        return false;
    }
    std::optional<ApoFxRegistryValue> currentValue;
    if (!ReadRegistryValue(key.get(), operation.valueName,
            &currentValue, errorMessage)) return false;
    if (!SameOptionalValue(currentValue ? &*currentValue : nullptr,
            operation.expectedCurrent)) {
        SetError(errorMessage, L"紧邻写入前的事务效果值与期望前值不一致。");
        return false;
    }

    if (operation.kind == ApoInstallJournalOperationKind::SetFxValue) {
        const auto& desired = *operation.desiredValue;
        if (desired.data.size() > (std::numeric_limits<DWORD>::max)()) {
            SetError(errorMessage, L"目标效果值过大。");
            return false;
        }
        status = RegSetValueExW(key.get(), operation.valueName.c_str(), 0,
            desired.type, desired.data.empty() ? nullptr : desired.data.data(),
            static_cast<DWORD>(desired.data.size()));
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"写入所选端点效果值失败: " + RegistryErrorText(status));
            return false;
        }
        return true;
    }
    if (operation.kind == ApoInstallJournalOperationKind::DeleteFxValue) {
        status = RegDeleteValueW(key.get(), operation.valueName.c_str());
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"删除所选端点效果值失败: " + RegistryErrorText(status));
            return false;
        }
        return true;
    }
    SetError(errorMessage, L"FxProperties 事务操作类型不受支持。");
    return false;
}

}  // namespace meeting_audio
