#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "meeting_audio/win32_apo_pnp_provision_device_store.h"

#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/win32_apo_driver_package.h"

#include <Windows.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <newdev.h>
#include <setupapi.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace meeting_audio {
namespace {

void SetError(std::wstring* errorMessage, std::wstring message) {
    if (errorMessage != nullptr) *errorMessage = std::move(message);
}

std::wstring Win32ErrorText(DWORD error) {
    return L"Win32 error " + std::to_wstring(error);
}

bool SameName(std::wstring_view left, std::wstring_view right) {
    if (left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
        right.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool SamePackageIdentity(const ApoPnpDriverPackageIdentity& left,
    const ApoPnpDriverPackageIdentity& right) {
    return SameName(left.infName, right.infName) &&
        SameName(left.catalogName, right.catalogName) &&
        SameName(left.infSha256, right.infSha256) &&
        SameName(left.catalogSha256, right.catalogSha256);
}

bool SameTarget(const ApoPnpProvisionTarget& left,
    const ApoPnpProvisionTarget& right) {
    return SameName(left.endpointId, right.endpointId) &&
        SameName(left.endpointGuid, right.endpointGuid) &&
        SameName(left.endpointInstanceId, right.endpointInstanceId) &&
        SameName(left.parentInstanceId, right.parentInstanceId) &&
        left.renderEndpoint == right.renderEndpoint;
}

bool SameTransactionIdentity(const ApoPnpProvisionJournal& left,
    const ApoPnpProvisionJournal& right) {
    if (!SameName(left.transactionId, right.transactionId) ||
        !SameName(left.profile, right.profile) ||
        !SameName(left.parentInstanceId, right.parentInstanceId) ||
        left.osBuild != right.osBuild ||
        !SamePackageIdentity(left.parentBaseDriverPackage,
            right.parentBaseDriverPackage) ||
        !SamePackageIdentity(left.extensionPackage, right.extensionPackage) ||
        !SamePackageIdentity(left.componentPackage, right.componentPackage) ||
        left.targets.size() != right.targets.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.targets.size(); ++index) {
        if (!SameTarget(left.targets[index], right.targets[index])) return false;
    }
    return true;
}

bool SameSnapshot(const ApoPnpProvisionSnapshot& left,
    const ApoPnpProvisionSnapshot& right) {
    return SameName(left.parentInstanceId, right.parentInstanceId) &&
        left.parentPresent == right.parentPresent &&
        left.parentBaseDriverPackage == right.parentBaseDriverPackage &&
        SamePackageIdentity(left.observedParentBaseDriverPackage,
            right.observedParentBaseDriverPackage) &&
        left.extensionPackage == right.extensionPackage &&
        SamePackageIdentity(left.observedExtensionPackage,
            right.observedExtensionPackage) &&
        left.componentPackage == right.componentPackage &&
        SamePackageIdentity(left.observedComponentPackage,
            right.observedComponentPackage) &&
        left.component == right.component;
}

class DeviceInfoSet final {
public:
    explicit DeviceInfoSet(HDEVINFO value) : value_(value) {}
    ~DeviceInfoSet() {
        if (value_ != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value_);
    }
    DeviceInfoSet(const DeviceInfoSet&) = delete;
    DeviceInfoSet& operator=(const DeviceInfoSet&) = delete;
    HDEVINFO get() const noexcept { return value_; }

private:
    HDEVINFO value_;
};

bool ReadDeviceInstanceId(HDEVINFO deviceInfoSet,
    SP_DEVINFO_DATA* deviceInfoData,
    std::wstring* instanceId,
    std::wstring* errorMessage) {
    if (deviceInfoData == nullptr || instanceId == nullptr) {
        SetError(errorMessage, L"PnP 设备实例 ID 输出无效。");
        return false;
    }
    DWORD required = 0;
    SetupDiGetDeviceInstanceIdW(deviceInfoSet, deviceInfoData, nullptr, 0,
        &required);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required == 0) {
        SetError(errorMessage, L"读取 PnP 设备实例 ID 失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    std::vector<wchar_t> buffer(required, L'\0');
    if (!SetupDiGetDeviceInstanceIdW(deviceInfoSet, deviceInfoData,
            buffer.data(), static_cast<DWORD>(buffer.size()), &required)) {
        SetError(errorMessage, L"读取 PnP 设备实例 ID 失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    instanceId->assign(buffer.data());
    return true;
}

bool FindPresentDevice(HDEVINFO deviceInfoSet, std::wstring_view instanceId,
    SP_DEVINFO_DATA* foundDevice, bool* found, std::wstring* errorMessage) {
    if (foundDevice == nullptr || found == nullptr || instanceId.empty()) {
        SetError(errorMessage, L"PnP 设备查找目标无效。");
        return false;
    }
    *found = false;
    for (DWORD index = 0;; ++index) {
        SP_DEVINFO_DATA candidate{};
        candidate.cbSize = sizeof(candidate);
        if (!SetupDiEnumDeviceInfo(deviceInfoSet, index, &candidate)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) return true;
            SetError(errorMessage, L"枚举当前 PnP 设备失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        std::wstring currentId;
        if (!ReadDeviceInstanceId(deviceInfoSet, &candidate, &currentId,
                errorMessage)) {
            return false;
        }
        if (!SameName(currentId, instanceId)) continue;
        *foundDevice = candidate;
        *found = true;
        return true;
    }
}

bool ReadDevicePropertyString(HDEVINFO deviceInfoSet,
    SP_DEVINFO_DATA* deviceInfoData,
    const DEVPROPKEY& key,
    std::wstring* value,
    std::wstring* errorMessage) {
    if (deviceInfoData == nullptr || value == nullptr) {
        SetError(errorMessage, L"PnP 字符串属性输出无效。");
        return false;
    }
    DEVPROPTYPE propertyType = 0;
    DWORD required = 0;
    SetupDiGetDevicePropertyW(deviceInfoSet, deviceInfoData, &key,
        &propertyType, nullptr, 0, &required, 0);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required == 0 ||
        required % sizeof(wchar_t) != 0) {
        SetError(errorMessage, L"读取 PnP 字符串属性长度失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    std::vector<wchar_t> buffer(required / sizeof(wchar_t), L'\0');
    if (!SetupDiGetDevicePropertyW(deviceInfoSet, deviceInfoData, &key,
            &propertyType, reinterpret_cast<PBYTE>(buffer.data()), required,
            &required, 0) || propertyType != DEVPROP_TYPE_STRING) {
        SetError(errorMessage, L"读取 PnP 字符串属性失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    const auto end = std::find(buffer.begin(), buffer.end(), L'\0');
    if (end == buffer.end()) {
        SetError(errorMessage, L"PnP 字符串属性没有终止符。");
        return false;
    }
    value->assign(buffer.begin(), end);
    return true;
}

bool GetWindowsRootDirectory(std::filesystem::path* windowsDirectory,
    std::wstring* errorMessage) {
    if (windowsDirectory == nullptr) {
        SetError(errorMessage, L"Windows 目录输出无效。");
        return false;
    }
    std::vector<wchar_t> buffer(32768, L'\0');
    const UINT length = GetWindowsDirectoryW(buffer.data(),
        static_cast<UINT>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        SetError(errorMessage, L"读取 Windows 目录失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    *windowsDirectory = std::filesystem::path(buffer.data());
    return true;
}

ApoPnpPackageObservation ObserveDriverStorePackage(
    const ApoPnpDriverPackageIdentity& expected,
    ApoPnpDriverPackageIdentity* observed,
    std::wstring* errorMessage) {
    if (observed == nullptr || expected.infName.empty() ||
        std::filesystem::path(expected.infName).has_parent_path()) {
        SetError(errorMessage, L"Driver Store 包观测目标无效。");
        return ApoPnpPackageObservation::Unknown;
    }
    std::filesystem::path windowsDirectory;
    if (!GetWindowsRootDirectory(&windowsDirectory, errorMessage)) {
        return ApoPnpPackageObservation::Unknown;
    }
    const auto repository = windowsDirectory / L"System32" /
        L"DriverStore" / L"FileRepository";
    std::error_code iterationError;
    std::filesystem::directory_iterator iterator(repository, iterationError);
    if (iterationError) {
        SetError(errorMessage, L"枚举 Driver Store 失败。");
        return ApoPnpPackageObservation::Unknown;
    }

    bool foundCandidate = false;
    bool foundDifferent = false;
    bool foundUntrusted = false;
    bool foundExact = false;
    ApoPnpDriverPackageIdentity exactIdentity;
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        const auto entry = *iterator;
        std::error_code entryError;
        if (!entry.is_directory(entryError)) {
            if (entryError) {
                SetError(errorMessage, L"读取 Driver Store 目录项失败。");
                return ApoPnpPackageObservation::Unknown;
            }
        } else {
            const std::wstring directoryName = entry.path().filename().native();
            if (IsApoDriverStoreDirectoryNameForInf(
                    directoryName, expected.infName)) {
                const auto infPath = entry.path() / expected.infName;
                entryError.clear();
                const bool infExists = std::filesystem::is_regular_file(infPath,
                    entryError);
                if (entryError) {
                    SetError(errorMessage, L"读取 Driver Store INF 状态失败。");
                    return ApoPnpPackageObservation::Unknown;
                }
                if (infExists) {
                    foundCandidate = true;
                    ApoPnpDriverPackageIdentity candidateIdentity;
                    std::wstring candidateError;
                    if (!ReadSignedApoDriverPackageIdentity(infPath,
                            &candidateIdentity, nullptr, &candidateError)) {
                        foundUntrusted = true;
                    } else if (SamePackageIdentity(candidateIdentity, expected)) {
                        foundExact = true;
                        exactIdentity = std::move(candidateIdentity);
                    } else {
                        foundDifferent = true;
                        if (observed->infName.empty()) {
                            *observed = std::move(candidateIdentity);
                        }
                    }
                }
            }
        }
        iterationError.clear();
        iterator.increment(iterationError);
        if (iterationError) {
            SetError(errorMessage, L"枚举 Driver Store 目录失败。");
            return ApoPnpPackageObservation::Unknown;
        }
    }
    if (foundUntrusted) {
        return ApoPnpPackageObservation::Untrusted;
    }
    if (foundDifferent) return ApoPnpPackageObservation::Different;
    if (foundExact) {
        *observed = std::move(exactIdentity);
        return ApoPnpPackageObservation::ExactTrusted;
    }
    if (foundCandidate) return ApoPnpPackageObservation::Untrusted;
    return ApoPnpPackageObservation::Missing;
}

bool ObserveParentBaseDriver(HDEVINFO deviceInfoSet,
    SP_DEVINFO_DATA* parentDevice,
    const ApoPnpDriverPackageIdentity* expected,
    ApoPnpProvisionSnapshot* snapshot,
    std::wstring* errorMessage) {
    std::wstring publishedInfPath;
    if (!ReadDevicePropertyString(deviceInfoSet, parentDevice,
            DEVPKEY_Device_DriverInfPath, &publishedInfPath, errorMessage)) {
        return false;
    }
    std::filesystem::path driverStoreInf;
    std::wstring packageError;
    if (!GetApoDriverStoreInfPath(publishedInfPath, &driverStoreInf,
            &packageError)) {
        snapshot->parentBaseDriverPackage = ApoPnpPackageObservation::Untrusted;
        return true;
    }
    ApoPnpDriverPackageIdentity observed;
    if (!ReadSignedApoDriverPackageIdentity(driverStoreInf, &observed, nullptr,
            &packageError)) {
        snapshot->parentBaseDriverPackage = ApoPnpPackageObservation::Untrusted;
        return true;
    }
    snapshot->observedParentBaseDriverPackage = observed;
    snapshot->parentBaseDriverPackage = expected == nullptr ||
            SamePackageIdentity(observed, *expected)
        ? ApoPnpPackageObservation::ExactTrusted
        : ApoPnpPackageObservation::Different;
    return true;
}

bool SameComponent(const ApoComponentDeviceSnapshot& left,
    const ApoComponentDeviceSnapshot& right) {
    return SameName(left.instanceId, right.instanceId) &&
        SameName(left.parentInstanceId, right.parentInstanceId) &&
        SameName(left.hardwareId, right.hardwareId) &&
        SameName(left.deviceClass, right.deviceClass) &&
        SameName(left.publishedInfPath, right.publishedInfPath) &&
        SameName(left.driverVersion, right.driverVersion) &&
        left.parentMatchesEndpointPath == right.parentMatchesEndpointPath &&
        left.present == right.present && left.started == right.started;
}

bool ObserveComponents(std::wstring_view parentInstanceId, std::uint32_t osBuild,
    std::span<const ApoPnpProvisionTarget> targets,
    const ApoPnpDriverPackageIdentity& componentPackage,
    ApoPnpProvisionSnapshot* provisionSnapshot,
    std::wstring* errorMessage) {
    if (targets.empty()) {
        SetError(errorMessage, L"父设备事务没有端点目标。");
        return false;
    }
    for (const auto& target : targets) {
        if (!target.renderEndpoint ||
            !SameName(target.parentInstanceId, parentInstanceId)) {
            provisionSnapshot->component = ApoPnpComponentObservation::Different;
            return true;
        }
    }

    std::vector<ApoEndpointComponentSnapshot> endpointSnapshots;
    if (!CaptureApoActiveRenderEndpointComponentSnapshots(
            &endpointSnapshots, errorMessage)) {
        return false;
    }

    std::vector<const ApoEndpointComponentSnapshot*> parentEndpoints;
    parentEndpoints.reserve(endpointSnapshots.size());
    for (const auto& endpoint : endpointSnapshots) {
        if (endpoint.supportedAudioParentFound &&
            SameName(endpoint.audioParentInstanceId, parentInstanceId)) {
            parentEndpoints.push_back(&endpoint);
        }
    }
    if (parentEndpoints.empty()) {
        provisionSnapshot->component = ApoPnpComponentObservation::Unknown;
        return true;
    }

    const ApoComponentDeviceSnapshot* commonComponent = nullptr;
    bool anyEndpointMissingComponent = false;
    bool allEndpointsMissingComponent = true;
    std::size_t endpointsWithComponent = 0;
    for (const auto* endpointPointer : parentEndpoints) {
        const auto& endpoint = *endpointPointer;
        if (!endpoint.endpointPresent || !endpoint.audioParentPresent ||
            !endpoint.audioParentStarted) {
            provisionSnapshot->component = ApoPnpComponentObservation::Unknown;
            return true;
        }
        if (!IsApoInstallParentHardwareIdSupported(
                endpoint.audioParentMatchingIds)) {
            provisionSnapshot->component = ApoPnpComponentObservation::Different;
            return true;
        }
        if (!endpoint.supportedAudioParentFound ||
            !SameName(endpoint.audioParentInstanceId, parentInstanceId)) {
            provisionSnapshot->component = ApoPnpComponentObservation::Different;
            return true;
        }
        const auto classified = ClassifyApoEndpointComponentSnapshot(endpoint);
        if (classified.status == ApoComponentPreflightStatus::NotInstalled) {
            anyEndpointMissingComponent = true;
            continue;
        }
        if (classified.status != ApoComponentPreflightStatus::Ready &&
            classified.status != ApoComponentPreflightStatus::ComponentNotStarted) {
            provisionSnapshot->component = classified.status ==
                    ApoComponentPreflightStatus::Ambiguous
                ? ApoPnpComponentObservation::Ambiguous
                : ApoPnpComponentObservation::Different;
            return true;
        }
        allEndpointsMissingComponent = false;
        if (endpoint.components.size() != 1) {
            provisionSnapshot->component = ApoPnpComponentObservation::Ambiguous;
            return true;
        }
        ++endpointsWithComponent;
        const auto& component = endpoint.components.front();
        if (commonComponent == nullptr) {
            commonComponent = &component;
        } else if (!SameComponent(*commonComponent, component)) {
            provisionSnapshot->component = ApoPnpComponentObservation::Ambiguous;
            return true;
        }
    }
    if (anyEndpointMissingComponent) {
        provisionSnapshot->component = allEndpointsMissingComponent
            ? ApoPnpComponentObservation::Missing
            : ApoPnpComponentObservation::Ambiguous;
        return true;
    }
    if (commonComponent == nullptr) {
        provisionSnapshot->component = ApoPnpComponentObservation::Unknown;
        return true;
    }
    if (endpointsWithComponent != parentEndpoints.size()) {
        provisionSnapshot->component = ApoPnpComponentObservation::Ambiguous;
        return true;
    }

    const std::wstring_view expectedClass = osBuild >= 22000
        ? L"AudioProcessingObject" : L"SoftwareComponent";
    if (!commonComponent->present || !commonComponent->parentMatchesEndpointPath ||
        !SameName(commonComponent->parentInstanceId, parentInstanceId) ||
        !SameName(commonComponent->hardwareId,
            kSystemGainApoComponentHardwareId) ||
        !SameName(commonComponent->deviceClass, expectedClass) ||
        !SameName(commonComponent->driverVersion,
            kSystemGainApoComponentDriverVersion) ||
        commonComponent->publishedInfPath.empty()) {
        provisionSnapshot->component = ApoPnpComponentObservation::Different;
        return true;
    }
    std::filesystem::path componentInf;
    std::wstring packageError;
    if (!GetApoDriverStoreInfPath(commonComponent->publishedInfPath,
            &componentInf, &packageError)) {
        provisionSnapshot->component = ApoPnpComponentObservation::Different;
        return true;
    }
    ApoPnpDriverPackageIdentity componentIdentity;
    if (!ReadSignedApoDriverPackageIdentity(componentInf, &componentIdentity,
            nullptr, &packageError) ||
        !SamePackageIdentity(componentIdentity, componentPackage)) {
        provisionSnapshot->component = ApoPnpComponentObservation::Different;
        return true;
    }
    provisionSnapshot->component = commonComponent->started
        ? ApoPnpComponentObservation::ExactReady
        : ApoPnpComponentObservation::ExactNotStarted;
    return true;
}

bool CaptureProvisioningSnapshot(std::wstring_view parentInstanceId,
    std::uint32_t osBuild, std::span<const ApoPnpProvisionTarget> targets,
    const ApoPnpDriverPackageIdentity& extensionPackage,
    const ApoPnpDriverPackageIdentity& componentPackage,
    const ApoPnpDriverPackageIdentity* expectedParentBaseDriverPackage,
    ApoPnpProvisionSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        SetError(errorMessage, L"PnP 快照输出为空。");
        return false;
    }
    *snapshot = {};

    DeviceInfoSet set(SetupDiGetClassDevsW(nullptr, nullptr, nullptr,
        DIGCF_ALLCLASSES | DIGCF_PRESENT));
    if (set.get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举当前 PnP 设备失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    SP_DEVINFO_DATA parentDevice{};
    parentDevice.cbSize = sizeof(parentDevice);
    bool parentFound = false;
    if (!FindPresentDevice(set.get(), parentInstanceId, &parentDevice,
            &parentFound, errorMessage)) {
        return false;
    }
    snapshot->parentPresent = parentFound;
    if (parentFound) {
        snapshot->parentInstanceId = parentInstanceId;
        if (!ObserveParentBaseDriver(set.get(), &parentDevice,
                expectedParentBaseDriverPackage, snapshot, errorMessage)) {
            return false;
        }
    }

    snapshot->extensionPackage = ObserveDriverStorePackage(extensionPackage,
        &snapshot->observedExtensionPackage, errorMessage);
    if (snapshot->extensionPackage == ApoPnpPackageObservation::Unknown) return false;
    snapshot->componentPackage = ObserveDriverStorePackage(componentPackage,
        &snapshot->observedComponentPackage, errorMessage);
    if (snapshot->componentPackage == ApoPnpPackageObservation::Unknown) return false;

    if (parentFound && !ObserveComponents(parentInstanceId, osBuild, targets,
            componentPackage, snapshot, errorMessage)) {
        return false;
    }
    return true;
}

template <typename CaptureFunction>
bool InstallCurrentParentDriver(const ApoPnpProvisionJournal& journal,
    const ApoPnpProvisionSnapshot& expected,
    CaptureFunction&& capture,
    bool* rebootRequired,
    std::wstring* errorMessage) {
    if (rebootRequired != nullptr) *rebootRequired = false;
    DeviceInfoSet set(SetupDiGetClassDevsW(nullptr, nullptr, nullptr,
        DIGCF_ALLCLASSES | DIGCF_PRESENT));
    if (set.get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举当前父设备失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    SP_DEVINFO_DATA parentDevice{};
    parentDevice.cbSize = sizeof(parentDevice);
    bool parentFound = false;
    if (!FindPresentDevice(set.get(), journal.parentInstanceId, &parentDevice,
            &parentFound, errorMessage)) {
        return false;
    }
    if (!parentFound) {
        SetError(errorMessage, L"事务指定的音频父设备已不在当前设备枚举中。");
        return false;
    }
    ULONG statusFlags = 0;
    ULONG problemNumber = 0;
    if (CM_Get_DevNode_Status(&statusFlags, &problemNumber,
            parentDevice.DevInst, 0) != CR_SUCCESS ||
        (statusFlags & DN_STARTED) == 0) {
        SetError(errorMessage, L"事务指定的音频父设备当前未启动，拒绝重新安装驱动。");
        return false;
    }
    std::wstring currentPublishedInfPath;
    if (!ReadDevicePropertyString(set.get(), &parentDevice,
            DEVPKEY_Device_DriverInfPath, &currentPublishedInfPath,
            errorMessage)) {
        return false;
    }
    std::filesystem::path currentDriverStoreInf;
    if (!GetApoDriverStoreInfPath(currentPublishedInfPath,
            &currentDriverStoreInf, errorMessage) ||
        !VerifySignedApoDriverPackage(currentDriverStoreInf,
            journal.parentBaseDriverPackage, nullptr, errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"当前父设备基础驱动包与事务身份不一致。";
        }
        return false;
    }

    SP_DEVINSTALL_PARAMS_W installParameters{};
    installParameters.cbSize = sizeof(installParameters);
    if (!SetupDiGetDeviceInstallParamsW(set.get(), &parentDevice,
            &installParameters)) {
        SetError(errorMessage, L"读取父设备安装参数失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    installParameters.FlagsEx |= DI_FLAGSEX_INSTALLEDDRIVER |
        DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (!SetupDiSetDeviceInstallParamsW(set.get(), &parentDevice,
            &installParameters)) {
        SetError(errorMessage, L"限制为当前父设备驱动项失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    if (!SetupDiBuildDriverInfoList(set.get(), &parentDevice,
            SPDIT_COMPATDRIVER)) {
        SetError(errorMessage, L"枚举当前父设备的已安装驱动项失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }

    std::vector<std::wstring> candidateInfPaths;
    std::vector<SP_DRVINFO_DATA_W> candidates;
    for (DWORD index = 0;; ++index) {
        SP_DRVINFO_DATA_W driver{};
        driver.cbSize = sizeof(driver);
        if (!SetupDiEnumDriverInfoW(set.get(), &parentDevice,
                SPDIT_COMPATDRIVER, index, &driver)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"读取当前父设备驱动项失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        DWORD required = 0;
        SetupDiGetDriverInfoDetailW(set.get(), &parentDevice, &driver,
            nullptr, 0, &required);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required <
                sizeof(SP_DRVINFO_DETAIL_DATA_W)) {
            SetError(errorMessage, L"读取当前父设备驱动 INF 身份失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        const std::size_t units = (required + sizeof(std::max_align_t) - 1) /
            sizeof(std::max_align_t);
        std::vector<std::max_align_t> detailStorage(units);
        auto* detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(
            detailStorage.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDriverInfoDetailW(set.get(), &parentDevice, &driver,
                detail, required, &required)) {
            SetError(errorMessage, L"读取当前父设备驱动 INF 路径失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        const auto terminator = std::find(std::begin(detail->InfFileName),
            std::end(detail->InfFileName), L'\0');
        if (terminator == std::end(detail->InfFileName)) {
            SetError(errorMessage, L"SetupAPI 驱动 INF 路径未终止。");
            return false;
        }
        candidateInfPaths.emplace_back(detail->InfFileName);
        candidates.push_back(driver);
    }
    if (!detail::HasExactCurrentBaseDriverCandidate(candidateInfPaths,
            currentPublishedInfPath, journal.parentBaseDriverPackage.infName)) {
        SetError(errorMessage, L"SetupAPI 未返回唯一且与事务一致的当前基础驱动项。");
        return false;
    }
    const std::wstring candidateInfPath = candidateInfPaths.front();
    const std::wstring currentPublishedName =
        std::filesystem::path(currentPublishedInfPath).filename().native();
    std::filesystem::path selectedDriverStoreInf;
    if (SameName(std::filesystem::path(candidateInfPath).filename().native(),
            currentPublishedName)) {
        if (!GetApoDriverStoreInfPath(candidateInfPath,
                &selectedDriverStoreInf, errorMessage)) {
            return false;
        }
    } else {
        selectedDriverStoreInf = std::filesystem::path(candidateInfPath);
    }
    if (!VerifySignedApoDriverPackage(selectedDriverStoreInf,
            journal.parentBaseDriverPackage, nullptr, errorMessage)) {
        return false;
    }

    ApoPnpProvisionSnapshot live;
    if (!capture(&live, errorMessage) || !SameSnapshot(expected, live)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"枚举驱动项期间父设备或包状态发生变化。";
        }
        return false;
    }
    BOOL needReboot = FALSE;
    if (!DiInstallDevice(nullptr, set.get(), &parentDevice,
            &candidates.front(), 0, &needReboot)) {
        SetError(errorMessage, L"按选定父设备重装当前基础驱动失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    if (rebootRequired != nullptr) *rebootRequired = needReboot != FALSE;
    return true;
}

}  // namespace

namespace detail {

bool HasExactCurrentBaseDriverCandidate(
    std::span<const std::wstring> candidateInfPaths,
    std::wstring_view currentPublishedInfPath,
    std::wstring_view expectedInfName) {
    if (candidateInfPaths.size() != 1 || currentPublishedInfPath.empty() ||
        expectedInfName.empty()) {
        return false;
    }
    const std::wstring candidateName =
        std::filesystem::path(candidateInfPaths.front()).filename().native();
    const std::wstring currentPublishedName =
        std::filesystem::path(currentPublishedInfPath).filename().native();
    const std::wstring expectedName =
        std::filesystem::path(expectedInfName).filename().native();
    return SameName(candidateName, currentPublishedName) ||
        SameName(candidateName, expectedName);
}

bool AreApoPnpProvisionTargetsBound(
    std::wstring_view parentInstanceId,
    std::span<const ApoPnpProvisionTarget> targets) {
    if (parentInstanceId.empty() || targets.empty() || targets.size() > 128) {
        return false;
    }
    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto& target = targets[index];
        if (target.endpointId.empty() || target.endpointGuid.empty() ||
            target.endpointInstanceId.empty() || target.parentInstanceId.empty() ||
            !target.renderEndpoint ||
            !SameName(target.parentInstanceId, parentInstanceId)) {
            return false;
        }
        for (std::size_t prior = 0; prior < index; ++prior) {
            const auto& previous = targets[prior];
            if (SameName(previous.endpointId, target.endpointId) ||
                SameName(previous.endpointGuid, target.endpointGuid) ||
                SameName(previous.endpointInstanceId, target.endpointInstanceId)) {
                return false;
            }
        }
    }
    return true;
}

bool MatchesApoComponentInfProfile(
    const std::filesystem::path& componentInfPath,
    std::uint32_t osBuild) {
    if (componentInfPath.empty() || osBuild < 19041) return false;
    const HINF inf = SetupOpenInfFileW(componentInfPath.c_str(), nullptr,
        INF_STYLE_WIN4, nullptr);
    if (inf == INVALID_HANDLE_VALUE) return false;
    struct InfCloser final {
        HINF value;
        ~InfCloser() { SetupCloseInfFile(value); }
    } closer{inf};

    const auto readVersionField = [inf](PCWSTR key, std::wstring* value) {
        INFCONTEXT context{};
        if (value == nullptr || !SetupFindFirstLineW(inf, L"Version", key,
                &context)) {
            return false;
        }
        DWORD required = 0;
        if (!SetupGetStringFieldW(&context, 1, nullptr, 0, &required) ||
            required == 0 || required > 4096) {
            return false;
        }
        std::vector<wchar_t> buffer(required, L'\0');
        if (!SetupGetStringFieldW(&context, 1, buffer.data(), required, nullptr)) {
            return false;
        }
        value->assign(buffer.data());
        return true;
    };

    std::wstring componentClass;
    std::wstring classGuid;
    if (!readVersionField(L"Class", &componentClass) ||
        !readVersionField(L"ClassGuid", &classGuid)) {
        return false;
    }
    if (osBuild >= 22000) {
        return SameName(componentClass, L"AudioProcessingObject") &&
            SameName(classGuid,
                L"{5989fce8-9cd0-467d-8a6a-5419e31529d4}");
    }
    return SameName(componentClass, L"SoftwareComponent") &&
        SameName(classGuid, L"{5c4c3332-344d-483c-8739-259e934c9cc8}");
}

bool AreApoPnpProvisionEndpointFxStatesReady(
    std::span<const ApoInstallPreflightResult> endpointStates) {
    return !endpointStates.empty() && std::all_of(endpointStates.begin(),
        endpointStates.end(), [](const ApoInstallPreflightResult& state) {
            return CanAppendApoToEndpointEfxChain(state.status);
        });
}

}  // namespace detail

bool CaptureApoPnpProvisionPreflight(
    const std::wstring& parentInstanceId,
    std::uint32_t osBuild,
    std::span<const ApoPnpProvisionTarget> targets,
    const std::filesystem::path& packageDirectory,
    ApoPnpProvisionPreflightResult* result,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    const auto fail = [errorMessage](const wchar_t* message) {
        SetError(errorMessage, message);
        return false;
    };
    if (result == nullptr || packageDirectory.empty()) {
        return fail(L"PnP 初始预检输入或输出无效。");
    }
    if (osBuild < 19041) {
        return fail(L"当前 Windows build 不在已定义的 APO 包支持范围内。");
    }
    if (!detail::AreApoPnpProvisionTargetsBound(parentInstanceId, targets)) {
        return fail(L"PnP 初始预检目标必须是唯一且绑定到所选父设备的 Render 端点。");
    }

    ApoPnpProvisionPreflightResult candidate;
    if (!ReadSignedApoDriverPackageIdentity(
            packageDirectory / L"AudioDeviceExtension.inf",
            &candidate.extensionPackage, nullptr, errorMessage) ||
        !SameName(candidate.extensionPackage.catalogName,
            L"MeetingAudioNormalizerAudioExtension.cat")) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"Extension 包的签名目录名称与产品包不匹配。";
        }
        return false;
    }
    Win32ApoPnpPackageStager packageStager(packageDirectory);
    if (!packageStager.VerifySourcePackage(candidate.extensionPackage,
            errorMessage)) {
        return false;
    }
    if (!ReadSignedApoDriverPackageIdentity(
            packageDirectory / L"MeetingAudioNormalizerSystemGainAPO.inf",
            &candidate.componentPackage, nullptr, errorMessage) ||
        !SameName(candidate.componentPackage.catalogName,
            L"MeetingAudioNormalizerSystemGainAPO.cat")) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"APO 组件包的签名目录名称与产品包不匹配。";
        }
        return false;
    }
    if (!packageStager.VerifySourcePackage(candidate.componentPackage,
            errorMessage)) {
        return false;
    }
    if (!detail::MatchesApoComponentInfProfile(
            packageDirectory / L"MeetingAudioNormalizerSystemGainAPO.inf",
            osBuild)) {
        return fail(L"APO 组件 INF 的 Class/ClassGuid 与当前 Windows build 不匹配。");
    }
    if (!CaptureProvisioningSnapshot(parentInstanceId, osBuild, targets,
            candidate.extensionPackage, candidate.componentPackage, nullptr,
            &candidate.snapshot, errorMessage)) {
        return false;
    }
    std::vector<ApoInstallPreflightResult> endpointFxStates;
    endpointFxStates.reserve(targets.size());
    candidate.endpointFxSnapshots.reserve(targets.size());
    for (const auto& target : targets) {
        ApoEndpointFxSnapshot endpointFx;
        if (!CaptureApoEndpointFxSnapshot(target.endpointId, &endpointFx,
                errorMessage)) {
            return false;
        }
        endpointFxStates.push_back(ClassifyApoEndpointFxSnapshot(endpointFx));
        candidate.endpointFxSnapshots.push_back(std::move(endpointFx));
    }
    if (!detail::AreApoPnpProvisionEndpointFxStatesReady(endpointFxStates)) {
        for (std::size_t index = 0; index < endpointFxStates.size(); ++index) {
            const auto& state = endpointFxStates[index];
            if (!CanAppendApoToEndpointEfxChain(state.status)) {
                SetError(errorMessage, L"所选端点 " + targets[index].endpointId +
                    L" 的现有 FxProperties 效果链尚未确认安全：" + state.reason);
                return false;
            }
        }
        return fail(L"PnP 初始预检未能确认所有目标端点的 FxProperties 效果链。");
    }
    *result = std::move(candidate);
    return true;
}

Win32ApoPnpProvisionDeviceStore::Win32ApoPnpProvisionDeviceStore(
    const ApoPnpProvisionJournal& journal,
    std::filesystem::path extensionPackageDirectory,
    std::filesystem::path componentPackageDirectory)
    : boundJournal_(journal),
      extensionPackageStager_(std::move(extensionPackageDirectory)),
      componentPackageStager_(std::move(componentPackageDirectory)) {}

bool Win32ApoPnpProvisionDeviceStore::Capture(
    ApoPnpProvisionSnapshot* snapshot, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (snapshot == nullptr || !ValidateApoPnpProvisionJournal(boundJournal_)) {
        SetError(errorMessage, L"PnP 设备存储绑定的事务日志无效。");
        return false;
    }
    return CaptureProvisioningSnapshot(boundJournal_.parentInstanceId,
        boundJournal_.osBuild, boundJournal_.targets,
        boundJournal_.extensionPackage, boundJournal_.componentPackage,
        &boundJournal_.parentBaseDriverPackage, snapshot, errorMessage);
}

bool Win32ApoPnpProvisionDeviceStore::VerifyPackagesForOperation(
    const ApoPnpProvisionJournal& journal,
    std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!SameTransactionIdentity(boundJournal_, journal) ||
        operationIndex >= journal.operations.size()) {
        SetError(errorMessage, L"包校验请求与绑定事务或操作索引不一致。");
        return false;
    }
    ApoPnpProvisionSnapshot live;
    if (!Capture(&live, errorMessage) || !SameSnapshot(current, live)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"包校验期间 PnP 状态发生变化。";
        }
        return false;
    }
    switch (journal.operations[operationIndex].kind) {
    case ApoPnpProvisionOperationKind::StageExtensionPackage:
        return extensionPackageStager_.VerifySourcePackage(
            journal.extensionPackage, errorMessage);
    case ApoPnpProvisionOperationKind::StageComponentPackage:
        if (current.extensionPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedExtensionPackage,
                journal.extensionPackage)) {
            SetError(errorMessage, L"暂存组件前必须确认精确可信的 Extension 包已存在。");
            return false;
        }
        return componentPackageStager_.VerifySourcePackage(
            journal.componentPackage, errorMessage);
    case ApoPnpProvisionOperationKind::InstallParentExtension:
        if (current.parentBaseDriverPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedParentBaseDriverPackage,
                journal.parentBaseDriverPackage) ||
            current.extensionPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedExtensionPackage,
                journal.extensionPackage) ||
            current.componentPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedComponentPackage,
                journal.componentPackage)) {
            SetError(errorMessage, L"父设备安装前必须确认基础驱动及两个候选包的精确签名身份。");
            return false;
        }
        return true;
    default:
        SetError(errorMessage, L"未知的 PnP provisioning 操作。");
        return false;
    }
}

bool Win32ApoPnpProvisionDeviceStore::ApplyIfExpected(
    const ApoPnpProvisionJournal& journal,
    const ApoPnpProvisionSnapshot& expected,
    const ApoPnpProvisionOperation& operation,
    bool* rebootRequired,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (rebootRequired != nullptr) *rebootRequired = false;
    if (!SameTransactionIdentity(boundJournal_, journal) ||
        operation.state != ApoPnpProvisionOperationState::IntentDurable) {
        SetError(errorMessage, L"PnP 应用请求与绑定事务或持久化意图不一致。");
        return false;
    }
    std::size_t operationIndex = journal.operations.size();
    for (std::size_t index = 0; index < journal.operations.size(); ++index) {
        if (journal.operations[index].state !=
                ApoPnpProvisionOperationState::IntentDurable) continue;
        if (operationIndex != journal.operations.size() ||
            journal.operations[index].kind != operation.kind) {
            SetError(errorMessage, L"事务中存在多个或不匹配的持久化 PnP 意图。");
            return false;
        }
        operationIndex = index;
    }
    if (operationIndex == journal.operations.size()) {
        SetError(errorMessage, L"没有与设备操作匹配的持久化意图。");
        return false;
    }

    ApoPnpProvisionSnapshot live;
    if (!Capture(&live, errorMessage) || !SameSnapshot(expected, live)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"PnP 写入前设备或驱动包状态发生变化。";
        }
        return false;
    }
    if (!VerifyPackagesForOperation(journal, operationIndex, live, errorMessage)) {
        return false;
    }

    switch (operation.kind) {
    case ApoPnpProvisionOperationKind::StageExtensionPackage: {
        std::wstring publishedInfName;
        return extensionPackageStager_.StagePackage(journal.extensionPackage,
            &publishedInfName, errorMessage);
    }
    case ApoPnpProvisionOperationKind::StageComponentPackage: {
        std::wstring publishedInfName;
        return componentPackageStager_.StagePackage(journal.componentPackage,
            &publishedInfName, errorMessage);
    }
    case ApoPnpProvisionOperationKind::InstallParentExtension:
        return InstallCurrentParentDriver(journal, expected,
            [this](ApoPnpProvisionSnapshot* snapshot, std::wstring* error) {
                return Capture(snapshot, error);
            }, rebootRequired, errorMessage);
    default:
        SetError(errorMessage, L"未知的 PnP provisioning 操作。");
        return false;
    }
}

}  // namespace meeting_audio
