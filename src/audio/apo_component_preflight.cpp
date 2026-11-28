#include "meeting_audio/apo_component_preflight.h"

#include <Windows.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#include <mmdeviceapi.h>
#include <setupapi.h>
#include <winternl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace meeting_audio {
namespace {

constexpr std::size_t kMaximumParentDepth = 32;
constexpr wchar_t kApoComponentInstanceMarker[] = L"SYSTEMGAINAPO";
constexpr wchar_t kHdaudioFunctionPrefix[] = L"HDAUDIO\\FUNC_01";
constexpr wchar_t kIntelAudioFunctionPrefix[] = L"INTELAUDIO\\FUNC_01";
constexpr wchar_t kBluetoothA2dpPrefix[] =
    L"BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}";
constexpr wchar_t kUsbAudioControlPrefix[] =
    L"USB\\CLASS_01&SUBCLASS_01";

struct PnpDevice final {
    SP_DEVINFO_DATA info{};
    std::wstring instanceId;
    std::wstring deviceClass;
    bool deviceClassKnown = false;
};

class DeviceInfoSet final {
public:
    explicit DeviceInfoSet(HDEVINFO handle) noexcept : handle_(handle) {}
    ~DeviceInfoSet() {
        if (handle_ != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(handle_);
    }
    DeviceInfoSet(const DeviceInfoSet&) = delete;
    DeviceInfoSet& operator=(const DeviceInfoSet&) = delete;
    HDEVINFO get() const noexcept { return handle_; }

private:
    HDEVINFO handle_ = INVALID_HANDLE_VALUE;
};

bool SameText(std::wstring_view left, std::wstring_view right) {
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool StartsWithText(std::wstring_view value, std::wstring_view prefix) {
    return value.size() >= prefix.size() && SameText(value.substr(0, prefix.size()), prefix);
}

bool EndsWithText(std::wstring_view value, std::wstring_view suffix) {
    return value.size() >= suffix.size() &&
        SameText(value.substr(value.size() - suffix.size()), suffix);
}

bool ContainsText(std::wstring_view value, std::wstring_view fragment) {
    if (fragment.empty()) return true;
    return std::search(value.begin(), value.end(), fragment.begin(), fragment.end(),
        [](wchar_t left, wchar_t right) {
            return CompareStringOrdinal(&left, 1, &right, 1, TRUE) == CSTR_EQUAL;
        }) != value.end();
}

void SetError(std::wstring* errorMessage, const wchar_t* message) {
    if (errorMessage != nullptr) *errorMessage = message;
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

bool GetDeviceInstanceId(HDEVINFO devices, SP_DEVINFO_DATA* info,
    std::wstring* instanceId) {
    if (info == nullptr || instanceId == nullptr) return false;
    DWORD required = 0;
    SetupDiGetDeviceInstanceIdW(devices, info, nullptr, 0, &required);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required < 2) return false;
    std::vector<wchar_t> buffer(required);
    if (!SetupDiGetDeviceInstanceIdW(devices, info, buffer.data(), required,
            &required)) {
        return false;
    }
    instanceId->assign(buffer.data());
    return !instanceId->empty();
}

bool GetDeviceClass(HDEVINFO devices, SP_DEVINFO_DATA* info,
    std::wstring* deviceClass) {
    if (info == nullptr || deviceClass == nullptr) return false;
    DWORD required = 0;
    DWORD type = 0;
    SetupDiGetDeviceRegistryPropertyW(devices, info, SPDRP_CLASS, &type,
        nullptr, 0, &required);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required < sizeof(wchar_t) ||
        type != REG_SZ) {
        return false;
    }
    std::vector<wchar_t> buffer(required / sizeof(wchar_t) + 1, L'\0');
    if (!SetupDiGetDeviceRegistryPropertyW(devices, info, SPDRP_CLASS, &type,
            reinterpret_cast<PBYTE>(buffer.data()), required, &required) ||
        type != REG_SZ) {
        return false;
    }
    deviceClass->assign(buffer.data());
    return !deviceClass->empty();
}

bool GetDevicePropertyString(HDEVINFO devices, SP_DEVINFO_DATA* info,
    const DEVPROPKEY& key, std::wstring* value, bool required,
    std::wstring* errorMessage) {
    if (info == nullptr || value == nullptr) return false;
    value->clear();
    DEVPROPTYPE type = 0;
    DWORD requiredBytes = 0;
    if (!SetupDiGetDevicePropertyW(devices, info, &key, &type, nullptr, 0,
            &requiredBytes, 0)) {
        const DWORD error = GetLastError();
        if (!required && (error == ERROR_NOT_FOUND || error == ERROR_INVALID_DATA)) {
            return true;
        }
        if (error != ERROR_INSUFFICIENT_BUFFER) {
            if (errorMessage != nullptr) *errorMessage = L"读取 PnP 设备属性失败。";
            return false;
        }
    }
    if (type != DEVPROP_TYPE_STRING || requiredBytes < sizeof(wchar_t) ||
        requiredBytes % sizeof(wchar_t) != 0) {
        if (errorMessage != nullptr) *errorMessage = L"PnP 字符串属性格式无效。";
        return false;
    }
    std::vector<wchar_t> buffer(requiredBytes / sizeof(wchar_t), L'\0');
    DWORD actualBytes = requiredBytes;
    if (!SetupDiGetDevicePropertyW(devices, info, &key, &type,
            reinterpret_cast<PBYTE>(buffer.data()), requiredBytes,
            &actualBytes, 0) || type != DEVPROP_TYPE_STRING ||
        actualBytes < sizeof(wchar_t) || actualBytes > requiredBytes ||
        actualBytes % sizeof(wchar_t) != 0 ||
        buffer[actualBytes / sizeof(wchar_t) - 1] != L'\0') {
        if (errorMessage != nullptr) *errorMessage = L"读取 PnP 字符串属性失败。";
        return false;
    }
    const std::size_t characterCount = actualBytes / sizeof(wchar_t);
    if (std::find(buffer.begin(), buffer.begin() + characterCount - 1, L'\0') !=
        buffer.begin() + characterCount - 1) {
        if (errorMessage != nullptr) *errorMessage = L"PnP 字符串属性包含无效终止符。";
        return false;
    }
    value->assign(buffer.data(), characterCount - 1);
    return true;
}

bool GetDevicePropertyStringList(HDEVINFO devices, SP_DEVINFO_DATA* info,
    const DEVPROPKEY& key, std::vector<std::wstring>* values,
    std::wstring* errorMessage) {
    if (info == nullptr || values == nullptr) return false;
    values->clear();
    DEVPROPTYPE type = 0;
    DWORD requiredBytes = 0;
    if (!SetupDiGetDevicePropertyW(devices, info, &key, &type, nullptr, 0,
            &requiredBytes, 0)) {
        const DWORD error = GetLastError();
        if (error == ERROR_NOT_FOUND || error == ERROR_INVALID_DATA) return true;
        if (error != ERROR_INSUFFICIENT_BUFFER) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Failed to query a PnP device ID list (Win32 error " +
                    std::to_wstring(error) + L").";
            }
            return false;
        }
    }
    if (type != DEVPROP_TYPE_STRING_LIST || requiredBytes < sizeof(wchar_t) ||
        requiredBytes % sizeof(wchar_t) != 0) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A PnP device ID list has an unexpected type or length (type " +
                std::to_wstring(type) + L", bytes " +
                std::to_wstring(requiredBytes) + L").";
        }
        return false;
    }
    std::vector<wchar_t> buffer(requiredBytes / sizeof(wchar_t), L'\0');
    DWORD actualBytes = requiredBytes;
    if (!SetupDiGetDevicePropertyW(devices, info, &key, &type,
            reinterpret_cast<PBYTE>(buffer.data()), requiredBytes,
            &actualBytes, 0) || type != DEVPROP_TYPE_STRING_LIST ||
        actualBytes < sizeof(wchar_t) || actualBytes > requiredBytes ||
        actualBytes % sizeof(wchar_t) != 0) {
        const DWORD error = GetLastError();
        if (errorMessage != nullptr) {
            *errorMessage = L"Failed to read a PnP device ID list (Win32 error " +
                std::to_wstring(error) + L", type " + std::to_wstring(type) +
                L", bytes " + std::to_wstring(actualBytes) + L").";
        }
        return false;
    }
    if (!ParsePnpDevicePropertyStringList(
            std::span<const wchar_t>(buffer.data(), actualBytes / sizeof(wchar_t)),
            values)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A PnP device ID list is not correctly NUL-terminated.";
        }
        return false;
    }
    return true;
}

bool ContainsAudioFamilyId(const std::vector<std::wstring>& hardwareIds,
    const std::vector<std::wstring>& compatibleIds) {
    const auto matches = [](const std::vector<std::wstring>& ids) {
        return std::any_of(ids.begin(), ids.end(), [](const std::wstring& id) {
            return StartsWithText(id, kHdaudioFunctionPrefix) ||
                StartsWithText(id, kIntelAudioFunctionPrefix) ||
                StartsWithText(id, kBluetoothA2dpPrefix) ||
                StartsWithText(id, kUsbAudioControlPrefix);
        });
    };
    return matches(hardwareIds) || matches(compatibleIds);
}

bool GetOsBuild(DWORD* build, std::wstring* errorMessage) {
    using RtlGetVersionFunction = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto getVersion = ntdll == nullptr ? nullptr :
        reinterpret_cast<RtlGetVersionFunction>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (build == nullptr || getVersion == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"无法读取 Windows 内部版本。";
        return false;
    }
    RTL_OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (getVersion(&version) != 0) {
        if (errorMessage != nullptr) *errorMessage = L"无法读取 Windows 内部版本。";
        return false;
    }
    *build = version.dwBuildNumber;
    return true;
}

PnpDevice* FindDevice(std::vector<PnpDevice>& devices,
    std::wstring_view instanceId) {
    const auto found = std::find_if(devices.begin(), devices.end(),
        [instanceId](PnpDevice& device) {
            return SameText(device.instanceId, instanceId);
        });
    return found == devices.end() ? nullptr : &*found;
}

}  // namespace

namespace {

bool CaptureApoEndpointComponentSnapshotFromDevices(std::wstring_view endpointId,
    HDEVINFO deviceInfoSet, std::vector<PnpDevice>& devices, DWORD osBuild,
    ApoEndpointComponentSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        SetError(errorMessage, L"组件快照输出不能为空。");
        return false;
    }
    *snapshot = {};
    snapshot->endpointId.assign(endpointId);
    if (!ParseEndpointGuid(endpointId, &snapshot->endpointGuid)) {
        SetError(errorMessage, L"播放端点 ID 无效。");
        return false;
    }
    snapshot->osBuild = osBuild;

    std::vector<PnpDevice*> endpointMatches;
    for (auto& device : devices) {
        if (!EndsWithText(device.instanceId, snapshot->endpointGuid)) continue;
        if (!device.deviceClassKnown) {
            SetError(errorMessage, L"无法确认所选端点的 PnP 设备类别。");
            return false;
        }
        if (SameText(device.deviceClass, L"AudioEndpoint")) endpointMatches.push_back(&device);
    }
    if (endpointMatches.size() != 1) {
        snapshot->endpointPresent = false;
        return true;
    }
    snapshot->endpointPresent = true;
    snapshot->endpointInstanceId = endpointMatches.front()->instanceId;

    std::vector<std::wstring> endpointAncestry;
    PnpDevice* current = endpointMatches.front();
    for (std::size_t depth = 0; depth < kMaximumParentDepth; ++depth) {
        if (std::any_of(endpointAncestry.begin(), endpointAncestry.end(),
                [current](const std::wstring& id) {
                    return SameText(id, current->instanceId);
                })) {
            SetError(errorMessage, L"PnP 父链包含循环引用。");
            return false;
        }
        endpointAncestry.push_back(current->instanceId);
        std::vector<std::wstring> hardwareIds;
        std::vector<std::wstring> compatibleIds;
        if (!GetDevicePropertyStringList(deviceInfoSet,
                &current->info,
                DEVPKEY_Device_HardwareIds, &hardwareIds, errorMessage) ||
            !GetDevicePropertyStringList(deviceInfoSet,
                &current->info,
                DEVPKEY_Device_CompatibleIds, &compatibleIds, errorMessage)) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                SetError(errorMessage, L"Failed to read audio device IDs.");
            }
            return false;
        }
        ApoEndpointPnpAncestorSnapshot ancestor;
        ancestor.deviceClass = current->deviceClass;
        ancestor.matchingIds = hardwareIds;
        for (const auto& id : compatibleIds) {
            if (std::none_of(ancestor.matchingIds.begin(),
                    ancestor.matchingIds.end(), [&id](const std::wstring& existing) {
                        return SameText(existing, id);
                    })) {
                ancestor.matchingIds.push_back(id);
            }
        }
        ULONG ancestorStatusFlags = 0;
        ULONG ancestorProblemNumber = 0;
        ancestor.started = CM_Get_DevNode_Status(&ancestorStatusFlags,
            &ancestorProblemNumber, current->info.DevInst, 0) == CR_SUCCESS &&
            (ancestorStatusFlags & DN_STARTED) != 0;
        std::wstring ignoredPropertyError;
        GetDevicePropertyString(deviceInfoSet, &current->info,
            DEVPKEY_Device_FriendlyName, &ancestor.friendlyName, false,
            &ignoredPropertyError);
        ignoredPropertyError.clear();
        GetDevicePropertyString(deviceInfoSet, &current->info,
            DEVPKEY_Device_DriverProvider, &ancestor.driverProvider, false,
            &ignoredPropertyError);
        ignoredPropertyError.clear();
        GetDevicePropertyString(deviceInfoSet, &current->info,
            DEVPKEY_Device_DriverVersion, &ancestor.driverVersion, false,
            &ignoredPropertyError);
        ignoredPropertyError.clear();
        GetDevicePropertyString(deviceInfoSet, &current->info,
            DEVPKEY_Device_DriverInfPath, &ancestor.publishedInfPath, false,
            &ignoredPropertyError);
        snapshot->pnpAncestors.push_back(std::move(ancestor));
        const auto& capturedAncestor = snapshot->pnpAncestors.back();
        if (ContainsAudioFamilyId(hardwareIds, compatibleIds)) {
            snapshot->supportedAudioParentFound = true;
            if (snapshot->audioParentInstanceId.empty()) {
                snapshot->audioParentInstanceId = current->instanceId;
                snapshot->audioParentMatchingIds = capturedAncestor.matchingIds;
                ULONG statusFlags = 0;
                ULONG problemNumber = 0;
                snapshot->audioParentPresent = true;
                snapshot->audioParentStarted = CM_Get_DevNode_Status(
                    &statusFlags, &problemNumber, current->info.DevInst, 0) ==
                    CR_SUCCESS && (statusFlags & DN_STARTED) != 0;
                snapshot->audioParentFriendlyName = capturedAncestor.friendlyName;
                snapshot->audioParentDriverProvider =
                    capturedAncestor.driverProvider;
                snapshot->audioParentDriverVersion =
                    capturedAncestor.driverVersion;
                snapshot->audioParentPublishedInfPath =
                    capturedAncestor.publishedInfPath;
            }
        }
        std::wstring parentId;
        if (!GetDevicePropertyString(deviceInfoSet,
                &current->info,
                DEVPKEY_Device_Parent, &parentId, false, errorMessage)) {
            return false;
        }
        if (parentId.empty()) {
            break;
        }
        current = FindDevice(devices, parentId);
        if (current == nullptr) break;
    }

    for (auto& device : devices) {
        if (!ContainsText(device.instanceId, kApoComponentInstanceMarker)) continue;
        std::wstring componentParentInstanceId;
        if (!GetDevicePropertyString(deviceInfoSet, &device.info,
                DEVPKEY_Device_Parent, &componentParentInstanceId, false,
                errorMessage)) return false;
        const bool parentMatchesEndpointPath = std::any_of(
            endpointAncestry.begin(), endpointAncestry.end(),
            [&componentParentInstanceId](const std::wstring& id) {
                return SameText(id, componentParentInstanceId);
            });
        if (!parentMatchesEndpointPath) continue;
        if (!device.deviceClassKnown) {
            SetError(errorMessage, L"无法确认所选设备关联 APO 组件的 PnP 类别。");
            return false;
        }
        if (!SameText(device.deviceClass, L"SoftwareComponent") &&
            !SameText(device.deviceClass, L"AudioProcessingObject")) continue;
        std::vector<std::wstring> hardwareIds;
        if (!GetDevicePropertyStringList(deviceInfoSet,
                &device.info,
                DEVPKEY_Device_HardwareIds, &hardwareIds, errorMessage)) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                SetError(errorMessage, L"Failed to read APO component hardware IDs.");
            }
            return false;
        }
        const auto hardwareId = std::find_if(hardwareIds.begin(), hardwareIds.end(),
            [](const std::wstring& id) {
                return SameText(id, kSystemGainApoComponentHardwareId);
            });
        if (hardwareId == hardwareIds.end()) continue;

        ApoComponentDeviceSnapshot component;
        component.instanceId = device.instanceId;
        component.deviceClass = device.deviceClass;
        component.hardwareId = *hardwareId;
        component.present = true;
        ULONG statusFlags = 0;
        ULONG problemNumber = 0;
        component.started = CM_Get_DevNode_Status(&statusFlags, &problemNumber,
            device.info.DevInst, 0) == CR_SUCCESS && (statusFlags & DN_STARTED) != 0;
        component.parentInstanceId = std::move(componentParentInstanceId);
        std::wstring ignoredProviderError;
        GetDevicePropertyString(deviceInfoSet, &device.info,
            DEVPKEY_Device_DriverProvider, &component.driverProvider, false,
            &ignoredProviderError);
        if (!GetDevicePropertyString(deviceInfoSet,
                &device.info,
                DEVPKEY_Device_DriverInfPath, &component.publishedInfPath, true,
                errorMessage) ||
            !GetDevicePropertyString(deviceInfoSet,
                &device.info,
                DEVPKEY_Device_DriverVersion, &component.driverVersion, true,
                errorMessage)) {
            return false;
        }
        component.parentMatchesEndpointPath = true;
        snapshot->components.push_back(std::move(component));
    }
    return true;
}

}  // namespace

bool ParsePnpDevicePropertyStringList(std::span<const wchar_t> buffer,
    std::vector<std::wstring>* values) {
    if (values == nullptr) return false;
    values->clear();
    if (buffer.empty() || buffer.back() != L'\0') return false;

    std::size_t offset = 0;
    while (offset < buffer.size()) {
        if (buffer[offset] == L'\0') {
            const bool trailingNullsOnly = std::all_of(
                buffer.begin() + offset, buffer.end(),
                [](wchar_t value) { return value == L'\0'; });
            if (!trailingNullsOnly) values->clear();
            return trailingNullsOnly;
        }
        std::size_t end = offset;
        while (end < buffer.size() && buffer[end] != L'\0') ++end;
        if (end == buffer.size()) {
            values->clear();
            return false;
        }
        values->emplace_back(buffer.data() + offset, end - offset);
        offset = end + 1;
    }
    return true;
}

bool CaptureApoEndpointComponentSnapshots(
    const std::vector<std::wstring>& endpointIds,
    std::vector<ApoEndpointComponentSnapshot>* snapshots,
    std::wstring* errorMessage) {
    if (snapshots == nullptr) {
        SetError(errorMessage, L"组件快照输出不能为空。");
        return false;
    }
    snapshots->clear();
    if (endpointIds.empty()) return true;

    DWORD osBuild = 0;
    if (!GetOsBuild(&osBuild, errorMessage)) return false;
    DeviceInfoSet set(SetupDiGetClassDevsW(nullptr, nullptr, nullptr,
        DIGCF_ALLCLASSES | DIGCF_PRESENT));
    if (set.get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举当前 PnP 设备失败。");
        return false;
    }
    std::vector<PnpDevice> devices;
    for (DWORD index = 0;; ++index) {
        PnpDevice device;
        device.info.cbSize = sizeof(device.info);
        if (!SetupDiEnumDeviceInfo(set.get(), index, &device.info)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"枚举当前 PnP 设备失败。");
            return false;
        }
        if (!GetDeviceInstanceId(set.get(), &device.info, &device.instanceId)) {
            SetError(errorMessage, L"读取 PnP 设备实例 ID 失败。");
            return false;
        }
        device.deviceClassKnown = GetDeviceClass(set.get(), &device.info, &device.deviceClass);
        devices.push_back(std::move(device));
    }

    std::vector<ApoEndpointComponentSnapshot> captured;
    captured.reserve(endpointIds.size());
    for (const auto& endpointId : endpointIds) {
        ApoEndpointComponentSnapshot snapshot;
        if (!CaptureApoEndpointComponentSnapshotFromDevices(
                endpointId, set.get(), devices, osBuild, &snapshot, errorMessage)) {
            return false;
        }
        captured.push_back(std::move(snapshot));
    }
    *snapshots = std::move(captured);
    return true;
}

bool CaptureApoActiveRenderEndpointComponentSnapshots(
    std::vector<ApoEndpointComponentSnapshot>* snapshots,
    std::wstring* errorMessage) {
    if (snapshots == nullptr) {
        SetError(errorMessage, L"组件快照输出不能为空。");
        return false;
    }
    snapshots->clear();

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
        CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        SetError(errorMessage, L"无法枚举当前播放端点设备。");
        return false;
    }
    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATEMASK_ALL,
        &collection);
    if (FAILED(hr) || collection == nullptr) {
        SetError(errorMessage, L"无法读取当前播放端点集合。");
        return false;
    }
    UINT endpointCount = 0;
    hr = collection->GetCount(&endpointCount);
    if (FAILED(hr)) {
        SetError(errorMessage, L"无法读取当前播放端点数量。");
        return false;
    }

    std::vector<std::wstring> activeEndpointIds;
    activeEndpointIds.reserve(endpointCount);
    for (UINT index = 0; index < endpointCount; ++index) {
        Microsoft::WRL::ComPtr<IMMDevice> device;
        hr = collection->Item(index, &device);
        if (FAILED(hr) || device == nullptr) {
            SetError(errorMessage, L"无法读取当前播放端点。");
            return false;
        }
        DWORD state = 0;
        hr = device->GetState(&state);
        if (FAILED(hr)) {
            SetError(errorMessage, L"无法读取当前播放端点状态。");
            return false;
        }
        if ((state & DEVICE_STATE_ACTIVE) == 0) {
            continue;
        }
        LPWSTR endpointId = nullptr;
        hr = device->GetId(&endpointId);
        if (FAILED(hr) || endpointId == nullptr) {
            CoTaskMemFree(endpointId);
            SetError(errorMessage, L"无法读取当前播放端点 ID。");
            return false;
        }
        std::wstring currentEndpointId(endpointId);
        CoTaskMemFree(endpointId);
        if (std::any_of(activeEndpointIds.begin(), activeEndpointIds.end(),
                [&currentEndpointId](const std::wstring& existing) {
                    return SameText(existing, currentEndpointId);
                })) {
            SetError(errorMessage, L"当前播放端点枚举包含重复设备 ID。");
            return false;
        }
        activeEndpointIds.push_back(std::move(currentEndpointId));
    }
    return CaptureApoEndpointComponentSnapshots(
        activeEndpointIds, snapshots, errorMessage);
}

bool CaptureApoEndpointComponentSnapshot(std::wstring_view endpointId,
    ApoEndpointComponentSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        SetError(errorMessage, L"组件快照输出不能为空。");
        return false;
    }
    std::vector<ApoEndpointComponentSnapshot> snapshots;
    if (!CaptureApoEndpointComponentSnapshots(
            {std::wstring(endpointId)}, &snapshots, errorMessage)) {
        return false;
    }
    *snapshot = std::move(snapshots.front());
    return true;
}

ApoComponentPreflightResult ClassifyApoEndpointComponentSnapshot(
    const ApoEndpointComponentSnapshot& snapshot) {
    ApoComponentPreflightResult result;
    std::wstring parsedGuid;
    if (!ParseEndpointGuid(snapshot.endpointId, &parsedGuid) ||
        !SameText(parsedGuid, snapshot.endpointGuid)) {
        result.reason = L"The selected endpoint identity is invalid.";
        return result;
    }
    if (!snapshot.endpointPresent) {
        result.status = ApoComponentPreflightStatus::EndpointNotFound;
        result.reason = L"The selected playback endpoint is not present in PnP.";
        return result;
    }
    if (snapshot.osBuild < 19041) {
        result.status = ApoComponentPreflightStatus::UnsupportedWindowsVersion;
        result.reason = L"The component package profiles require Windows build 19041 or later.";
        return result;
    }
    if (!snapshot.supportedAudioParentFound) {
        result.status = ApoComponentPreflightStatus::UnsupportedAudioFamily;
        result.reason = L"The endpoint is not under a supported HDAUDIO, INTELAUDIO, "
            L"USB Audio, or Bluetooth A2DP device.";
        return result;
    }
    if (snapshot.components.empty()) {
        result.status = ApoComponentPreflightStatus::NotInstalled;
        result.reason = L"The product APO component is not installed under this audio device.";
        return result;
    }
    if (snapshot.components.size() != 1) {
        result.status = ApoComponentPreflightStatus::Ambiguous;
        result.reason = L"The audio device has multiple matching product APO components.";
        return result;
    }

    const auto& component = snapshot.components.front();
    result.componentInstanceId = component.instanceId;
    result.publishedInfPath = component.publishedInfPath;
    if (!component.parentMatchesEndpointPath) {
        result.status = ApoComponentPreflightStatus::ParentMismatch;
        result.reason = L"The APO component is not attached to the selected endpoint's PnP parent path.";
        return result;
    }
    if (!component.present || !component.started) {
        result.status = ApoComponentPreflightStatus::ComponentNotStarted;
        result.reason = L"The APO component is present but not started.";
        return result;
    }
    const std::wstring_view expectedClass = snapshot.osBuild >= 22000
        ? L"AudioProcessingObject" : L"SoftwareComponent";
    if (!SameText(component.deviceClass, expectedClass)) {
        result.status = ApoComponentPreflightStatus::ComponentClassMismatch;
        result.reason = snapshot.osBuild >= 22000
            ? L"Windows 11 requires an AudioProcessingObject class component."
            : L"Windows 10 requires a SoftwareComponent class component.";
        return result;
    }
    if (!SameText(component.hardwareId, kSystemGainApoComponentHardwareId)) {
        result.status = ApoComponentPreflightStatus::PackageMismatch;
        result.reason = L"The installed APO component package does not match this build's ID or version.";
        return result;
    }
    if (snapshot.osBuild < 22000 &&
        SameText(component.publishedInfPath,
            kApoWin10MicrosoftInboxComponentInf) &&
        SameText(component.driverProvider,
            kApoWin10MicrosoftInboxComponentProvider) &&
        SameText(component.driverVersion,
            kApoWin10MicrosoftInboxComponentVersion)) {
        result.status = ApoComponentPreflightStatus::MicrosoftInboxFallbackReady;
        result.reason = L"The exact APO child is using the Microsoft Windows 10 inbox fallback; a signed product package can be applied to this device instance.";
        return result;
    }
    if (!component.publishedInfPath.empty() && component.started &&
        SameText(component.driverProvider, kSystemGainApoComponentProvider) &&
        SameText(component.driverVersion,
            kSystemGainApoPreviousComponentDriverVersion)) {
        result.status = ApoComponentPreflightStatus::PriorPackageUpdateCandidate;
        result.reason = L"The exact APO child has the previous product package version; installation must verify its signed Driver Store identity before updating this device instance.";
        return result;
    }
    if (component.publishedInfPath.empty() ||
        !SameText(component.driverProvider,
            kSystemGainApoComponentProvider) ||
        component.driverVersion != kSystemGainApoComponentDriverVersion) {
        result.status = ApoComponentPreflightStatus::PackageMismatch;
        result.reason = L"The installed APO component package does not match this build's ID or version.";
        return result;
    }
    result.status = ApoComponentPreflightStatus::Ready;
    result.reason = L"The matching component package is installed under the selected audio device.";
    return result;
}

bool CanSelectApoEndpointForGain(ApoInstallPreflightStatus endpointStatus,
    ApoProductReferenceKind productReferenceKind,
    ApoComponentPreflightStatus componentStatus,
    bool legacyGlobalRuntimeProbeReady) noexcept {
    if (CanAppendApoToEndpointEfxChain(endpointStatus)) {
        return componentStatus == ApoComponentPreflightStatus::NotInstalled;
    }
    if (endpointStatus == ApoInstallPreflightStatus::ProductApoReferenceFound) {
        if (productReferenceKind == ApoProductReferenceKind::ClassicGlobal) {
            return legacyGlobalRuntimeProbeReady;
        }
        return productReferenceKind == ApoProductReferenceKind::Componentized &&
            componentStatus == ApoComponentPreflightStatus::Ready;
    }
    return false;
}

bool CanInstallApoEndpoint(ApoInstallPreflightStatus endpointStatus,
    ApoProductReferenceKind productReferenceKind,
    ApoComponentPreflightStatus componentStatus,
    bool supportedAudioParent) noexcept {
    if (!supportedAudioParent) {
        return false;
    }
    if (endpointStatus == ApoInstallPreflightStatus::ProductApoReferenceFound) {
        return productReferenceKind == ApoProductReferenceKind::Componentized &&
            (componentStatus == ApoComponentPreflightStatus::Ready ||
                componentStatus ==
                    ApoComponentPreflightStatus::PriorPackageUpdateCandidate);
    }
    if (!CanAppendApoToEndpointEfxChain(endpointStatus)) return false;
    return componentStatus == ApoComponentPreflightStatus::NotInstalled ||
        componentStatus == ApoComponentPreflightStatus::Ready ||
        componentStatus ==
            ApoComponentPreflightStatus::PriorPackageUpdateCandidate ||
        componentStatus == ApoComponentPreflightStatus::MicrosoftInboxFallbackReady;
}

bool CanMigrateClassicGlobalApoEndpoint(
    ApoInstallPreflightStatus endpointStatus,
    ApoProductReferenceKind productReferenceKind,
    ApoComponentPreflightStatus componentStatus,
    bool supportedAudioParent) noexcept {
    if (!supportedAudioParent ||
        endpointStatus != ApoInstallPreflightStatus::ProductApoReferenceFound ||
        productReferenceKind != ApoProductReferenceKind::ClassicGlobal) {
        return false;
    }
    return componentStatus == ApoComponentPreflightStatus::NotInstalled ||
        componentStatus == ApoComponentPreflightStatus::Ready ||
        componentStatus == ApoComponentPreflightStatus::PriorPackageUpdateCandidate ||
        componentStatus == ApoComponentPreflightStatus::MicrosoftInboxFallbackReady;
}

bool IsApoInstallParentHardwareIdSupported(
    std::span<const std::wstring> hardwareAndCompatibleIds) noexcept {
    constexpr std::wstring_view supportedHardwareIds[]{
        kApoRealtek0298ParentHardwareId,
        kApoIntelDisplayAudioParentHardwareId,
        kApoNvidiaDisplayAudioParentHardwareId,
        kApoHdaudioAudioFunctionCompatibleId,
        kApoIntelAudioFunctionCompatibleId,
        kApoXinYiBluetoothA2dpParentHardwareId};
    return std::any_of(hardwareAndCompatibleIds.begin(),
        hardwareAndCompatibleIds.end(), [&](const std::wstring& id) {
            return std::any_of(std::begin(supportedHardwareIds),
                std::end(supportedHardwareIds), [&id](std::wstring_view supported) {
                    return SameText(id, supported);
                });
        });
}

const wchar_t* ToString(ApoComponentPreflightStatus status) noexcept {
    switch (status) {
        case ApoComponentPreflightStatus::Ready: return L"READY";
        case ApoComponentPreflightStatus::InvalidEndpoint: return L"INVALID_ENDPOINT";
        case ApoComponentPreflightStatus::EndpointNotFound: return L"ENDPOINT_NOT_FOUND";
        case ApoComponentPreflightStatus::UnsupportedWindowsVersion: return L"UNSUPPORTED_WINDOWS_VERSION";
        case ApoComponentPreflightStatus::UnsupportedAudioFamily: return L"UNSUPPORTED_AUDIO_FAMILY";
        case ApoComponentPreflightStatus::NotInstalled: return L"NOT_INSTALLED";
        case ApoComponentPreflightStatus::Ambiguous: return L"AMBIGUOUS";
        case ApoComponentPreflightStatus::ParentMismatch: return L"PARENT_MISMATCH";
        case ApoComponentPreflightStatus::ComponentNotStarted: return L"COMPONENT_NOT_STARTED";
        case ApoComponentPreflightStatus::ComponentClassMismatch: return L"COMPONENT_CLASS_MISMATCH";
        case ApoComponentPreflightStatus::PackageMismatch: return L"PACKAGE_MISMATCH";
        case ApoComponentPreflightStatus::PriorPackageUpdateCandidate:
            return L"PRIOR_PACKAGE_UPDATE_CANDIDATE";
        case ApoComponentPreflightStatus::MicrosoftInboxFallbackReady:
            return L"MICROSOFT_INBOX_FALLBACK_READY";
    }
    return L"UNKNOWN";
}

}  // namespace meeting_audio
