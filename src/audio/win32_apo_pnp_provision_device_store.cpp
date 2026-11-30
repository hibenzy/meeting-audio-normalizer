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
#include <array>
#include <cstddef>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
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

struct InfDriverVersion {
    std::array<std::uint32_t, 3> date{}; // year, month, day
    std::array<std::uint32_t, 4> version{};
};

template <std::size_t N>
bool ParseInfNumberList(std::wstring_view text, wchar_t separator,
    std::array<std::uint32_t, N>* values) {
    if (values == nullptr) return false;
    std::array<std::uint32_t, N> parsed{};
    std::size_t start = 0;
    for (std::size_t index = 0; index < N; ++index) {
        const std::size_t end = index + 1 == N
            ? text.size() : text.find(separator, start);
        if (end == std::wstring_view::npos || end == start) return false;
        std::uint32_t value = 0;
        for (std::size_t digit = start; digit < end; ++digit) {
            const wchar_t character = text[digit];
            if (character < L'0' || character > L'9') return false;
            const std::uint32_t number =
                static_cast<std::uint32_t>(character - L'0');
            if (value > ((std::numeric_limits<std::uint32_t>::max)() - number) / 10) {
                return false;
            }
            value = value * 10 + number;
        }
        parsed[index] = value;
        start = end + 1;
    }
    if (start != text.size() + 1) return false;
    *values = parsed;
    return true;
}

bool ReadInfDriverVersion(const std::filesystem::path& infPath,
    InfDriverVersion* version) {
    if (version == nullptr) return false;
    UINT errorLine = 0;
    const HINF inf = SetupOpenInfFileW(infPath.c_str(), nullptr,
        INF_STYLE_WIN4, &errorLine);
    if (inf == INVALID_HANDLE_VALUE) return false;
    INFCONTEXT context{};
    std::array<wchar_t, MAX_PATH> dateText{};
    std::array<wchar_t, MAX_PATH> versionText{};
    const bool found = SetupFindFirstLineW(inf, L"Version", L"DriverVer",
            &context) != FALSE &&
        SetupGetStringFieldW(&context, 1, dateText.data(),
            static_cast<DWORD>(dateText.size()), nullptr) != FALSE &&
        SetupGetStringFieldW(&context, 2, versionText.data(),
            static_cast<DWORD>(versionText.size()), nullptr) != FALSE;
    SetupCloseInfFile(inf);
    if (!found) return false;

    std::wstring_view date(dateText.data());
    std::array<std::uint32_t, 3> monthDayYear{};
    std::array<std::uint32_t, 4> fileVersion{};
    if (!ParseInfNumberList(date, L'/', &monthDayYear) ||
        !ParseInfNumberList(std::wstring_view(versionText.data()), L'.',
            &fileVersion) ||
        monthDayYear[0] == 0 || monthDayYear[0] > 12 ||
        monthDayYear[1] == 0 || monthDayYear[1] > 31 ||
        monthDayYear[2] < 1980) {
        return false;
    }
    version->date = {monthDayYear[2], monthDayYear[0], monthDayYear[1]};
    version->version = fileVersion;
    return true;
}

bool IsNotNewerDriverVersion(const InfDriverVersion& candidate,
    const InfDriverVersion& expected) {
    if (candidate.version != expected.version) {
        return std::lexicographical_compare(candidate.version.begin(),
            candidate.version.end(), expected.version.begin(),
            expected.version.end());
    }
    return !std::lexicographical_compare(expected.date.begin(),
        expected.date.end(), candidate.date.begin(), candidate.date.end());
}

bool ReadTrustedInfSignerName(const std::filesystem::path& infPath,
    std::wstring* signerName) {
    if (signerName == nullptr) return false;
    SP_INF_SIGNER_INFO_W signerInfo{};
    signerInfo.cbSize = sizeof(signerInfo);
    const BOOL verified = SetupVerifyInfFileW(infPath.c_str(), nullptr,
        &signerInfo);
    const DWORD verifyError = verified ? ERROR_SUCCESS : GetLastError();
    if (ClassifyApoInfSignatureResult(verified != FALSE, verifyError) ==
        ApoInfSignatureStatus::Rejected) {
        return false;
    }
    const auto end = std::find(std::begin(signerInfo.DigitalSigner),
        std::end(signerInfo.DigitalSigner), L'\0');
    if (end == std::begin(signerInfo.DigitalSigner) ||
        end == std::end(signerInfo.DigitalSigner)) {
        return false;
    }
    signerName->assign(std::begin(signerInfo.DigitalSigner), end);
    return true;
}

bool ReadInfWithoutDriverVer(const std::filesystem::path& infPath,
    std::string* normalized) {
    if (normalized == nullptr) return false;
    std::ifstream input(infPath, std::ios::binary);
    if (!input) return false;
    std::string contents((std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    if (!input.eof() && input.fail()) return false;

    std::size_t driverVerStart = std::string::npos;
    std::size_t driverVerEnd = std::string::npos;
    std::size_t lineStart = 0;
    std::size_t driverVerCount = 0;
    while (lineStart < contents.size()) {
        const std::size_t newline = contents.find('\n', lineStart);
        const std::size_t lineEnd = newline == std::string::npos
            ? contents.size() : newline;
        std::size_t keyStart = lineStart;
        while (keyStart < lineEnd &&
            (contents[keyStart] == ' ' || contents[keyStart] == '\t' ||
                contents[keyStart] == '\r')) {
            ++keyStart;
        }
        const std::size_t equals = contents.find('=', keyStart);
        if (equals != std::string::npos && equals < lineEnd) {
            std::size_t keyEnd = equals;
            while (keyEnd > keyStart &&
                (contents[keyEnd - 1] == ' ' || contents[keyEnd - 1] == '\t')) {
                --keyEnd;
            }
            std::string key = contents.substr(keyStart, keyEnd - keyStart);
            std::transform(key.begin(), key.end(), key.begin(),
                [](unsigned char character) {
                    return static_cast<char>(std::tolower(character));
                });
            if (key == "driverver") {
                ++driverVerCount;
                driverVerStart = lineStart;
                driverVerEnd = newline == std::string::npos
                    ? lineEnd : newline + 1;
            }
        }
        if (newline == std::string::npos) break;
        lineStart = newline + 1;
    }
    if (driverVerCount != 1) return false;
    contents.erase(driverVerStart, driverVerEnd - driverVerStart);
    *normalized = std::move(contents);
    return true;
}

bool IsTrustedCompatiblePackage(const std::filesystem::path& candidateInf,
    const std::filesystem::path& expectedInf,
    const ApoPnpDriverPackageIdentity& expectedIdentity,
    const ApoPnpDriverPackageIdentity& candidateIdentity) {
    if (!SameName(candidateIdentity.infName, expectedIdentity.infName) ||
        !SameName(candidateIdentity.catalogName, expectedIdentity.catalogName)) {
        return false;
    }
    std::wstring candidateSigner;
    std::wstring expectedSigner;
    InfDriverVersion candidateVersion;
    InfDriverVersion expectedVersion;
    std::string candidateInfContent;
    std::string expectedInfContent;
    return ReadTrustedInfSignerName(candidateInf, &candidateSigner) &&
        ReadTrustedInfSignerName(expectedInf, &expectedSigner) &&
        SameName(candidateSigner, expectedSigner) &&
        ReadInfDriverVersion(candidateInf, &candidateVersion) &&
        ReadInfDriverVersion(expectedInf, &expectedVersion) &&
        IsNotNewerDriverVersion(candidateVersion, expectedVersion) &&
        ReadInfWithoutDriverVer(candidateInf, &candidateInfContent) &&
        ReadInfWithoutDriverVer(expectedInf, &expectedInfContent) &&
        detail::AreApoComponentInfContentsCompatibleForUpgrade(
            candidateInfContent, expectedInfContent);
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
        left.component == right.component &&
        SameName(left.componentInstanceId, right.componentInstanceId) &&
        SameName(left.componentPublishedInfPath,
            right.componentPublishedInfPath);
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

bool ReadInfStringField(INFCONTEXT* context, DWORD fieldIndex,
    std::wstring* value) {
    if (context == nullptr || value == nullptr) return false;
    DWORD required = 0;
    if (!SetupGetStringFieldW(context, fieldIndex, nullptr, 0, &required) ||
        required == 0 || required > 4096) {
        return false;
    }
    std::vector<wchar_t> buffer(required, L'\0');
    if (!SetupGetStringFieldW(context, fieldIndex, buffer.data(), required,
            nullptr)) {
        return false;
    }
    value->assign(buffer.data());
    return true;
}

bool ReadDeviceHardwareIds(DEVINST devInst,
    std::vector<std::wstring>* hardwareIds, bool* hasHardwareIds,
    std::wstring* errorMessage) {
    if (hardwareIds == nullptr || hasHardwareIds == nullptr) {
        SetError(errorMessage, L"PnP 硬件 ID 输出无效。");
        return false;
    }
    hardwareIds->clear();
    *hasHardwareIds = false;
    ULONG registryType = 0;
    ULONG requiredBytes = 0;
    CONFIGRET status = CM_Get_DevNode_Registry_PropertyW(devInst,
        CM_DRP_HARDWAREID, &registryType, nullptr, &requiredBytes, 0);
    if (status == CR_NO_SUCH_VALUE) return true;
    if ((status != CR_BUFFER_SMALL && status != CR_SUCCESS) ||
        requiredBytes == 0 || requiredBytes % sizeof(wchar_t) != 0 ||
        requiredBytes > 1024 * 1024) {
        SetError(errorMessage, L"读取设备硬件 ID 列表失败: ConfigMgr status " +
            std::to_wstring(status));
        return false;
    }
    std::vector<wchar_t> buffer(requiredBytes / sizeof(wchar_t) + 1, L'\0');
    ULONG bufferBytes = static_cast<ULONG>(buffer.size() * sizeof(wchar_t));
    status = CM_Get_DevNode_Registry_PropertyW(devInst, CM_DRP_HARDWAREID,
        &registryType, buffer.data(), &bufferBytes, 0);
    if (status != CR_SUCCESS || registryType != REG_MULTI_SZ ||
        bufferBytes > buffer.size() * sizeof(wchar_t)) {
        SetError(errorMessage, L"读取设备硬件 ID 多字符串失败: ConfigMgr status " +
            std::to_wstring(status));
        return false;
    }
    const std::size_t characterCount = bufferBytes / sizeof(wchar_t);
    std::size_t offset = 0;
    while (offset < characterCount && buffer[offset] != L'\0') {
        const auto begin = buffer.begin() + static_cast<std::ptrdiff_t>(offset);
        const auto end = std::find(begin,
            buffer.begin() + static_cast<std::ptrdiff_t>(characterCount), L'\0');
        if (end == buffer.begin() + static_cast<std::ptrdiff_t>(characterCount)) {
            SetError(errorMessage, L"设备硬件 ID 多字符串未正确终止。");
            return false;
        }
        hardwareIds->emplace_back(begin, end);
        offset = static_cast<std::size_t>(std::distance(buffer.begin(), end)) + 1;
    }
    *hasHardwareIds = !hardwareIds->empty();
    return true;
}

bool ReadExtensionModelHardwareIds(const std::filesystem::path& infPath,
    std::vector<std::wstring>* hardwareIds, std::wstring* errorMessage) {
    if (hardwareIds == nullptr || infPath.empty()) {
        SetError(errorMessage, L"Extension INF 硬件 ID 查询输入无效。");
        return false;
    }
    hardwareIds->clear();
    const HINF inf = SetupOpenInfFileW(infPath.c_str(), nullptr,
        INF_STYLE_WIN4, nullptr);
    if (inf == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"打开 Extension INF 以读取模型失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    struct InfCloser final {
        HINF value;
        ~InfCloser() { SetupCloseInfFile(value); }
    } closer{inf};

    bool foundApplicableModelSection = false;
    INFCONTEXT manufacturer{};
    if (!SetupFindFirstLineW(inf, L"Manufacturer", nullptr, &manufacturer)) {
        SetError(errorMessage, L"Extension INF 缺少可读取的 Manufacturer 节。");
        return false;
    }
    do {
        std::array<wchar_t, 256> actualSection{};
        DWORD required = 0;
        if (!SetupDiGetActualModelsSectionW(&manufacturer, nullptr,
                actualSection.data(), static_cast<DWORD>(actualSection.size()),
                &required, nullptr)) {
            continue;
        }
        INFCONTEXT model{};
        if (!SetupFindFirstLineW(inf, actualSection.data(), nullptr, &model)) {
            continue;
        }
        foundApplicableModelSection = true;
        do {
            const DWORD fieldCount = SetupGetFieldCount(&model);
            for (DWORD field = 2; field <= fieldCount; ++field) {
                std::wstring hardwareId;
                if (!ReadInfStringField(&model, field, &hardwareId)) {
                    SetError(errorMessage, L"读取 Extension INF 模型硬件 ID 失败。");
                    return false;
                }
                hardwareIds->push_back(std::move(hardwareId));
            }
        } while (SetupFindNextLine(&model, &model));
    } while (SetupFindNextLine(&manufacturer, &manufacturer));

    if (!foundApplicableModelSection || hardwareIds->empty()) {
        SetError(errorMessage, L"Extension INF 没有当前 Windows 架构和版本适用的设备模型。");
        return false;
    }
    return true;
}

bool ResolveUniqueApoExtensionHardwareId(
    std::wstring_view parentInstanceId,
    const std::filesystem::path& extensionInfPath,
    std::wstring* selectedHardwareId,
    std::wstring* errorMessage) {
    if (selectedHardwareId == nullptr || parentInstanceId.empty()) {
        SetError(errorMessage, L"Extension 硬件 ID 解析输入无效。");
        return false;
    }
    selectedHardwareId->clear();
    DeviceInfoSet set(SetupDiGetClassDevsW(nullptr, nullptr, nullptr,
        DIGCF_ALLCLASSES | DIGCF_PRESENT));
    if (set.get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举当前设备以解析 Extension 硬件 ID 失败: " +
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
    if (!parentFound) {
        SetError(errorMessage, L"Extension 硬件 ID 解析时目标父设备已离线。");
        return false;
    }

    std::vector<std::wstring> parentHardwareIds;
    bool parentHasHardwareIds = false;
    if (!ReadDeviceHardwareIds(parentDevice.DevInst, &parentHardwareIds,
            &parentHasHardwareIds, errorMessage) || !parentHasHardwareIds) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"父设备没有可读取的硬件 ID，拒绝安装 Extension 包。";
        }
        return false;
    }
    std::vector<std::wstring> extensionModelHardwareIds;
    if (!ReadExtensionModelHardwareIds(extensionInfPath,
            &extensionModelHardwareIds, errorMessage)) {
        return false;
    }
    if (!detail::SelectMostSpecificApoExtensionHardwareId(parentHardwareIds,
            extensionModelHardwareIds, selectedHardwareId)) {
        SetError(errorMessage,
            L"当前父设备硬件 ID 与已签名 Extension INF 的模型不匹配。");
        return false;
    }

    std::vector<std::wstring> matchingInstanceIds;
    for (DWORD index = 0;; ++index) {
        SP_DEVINFO_DATA candidate{};
        candidate.cbSize = sizeof(candidate);
        if (!SetupDiEnumDeviceInfo(set.get(), index, &candidate)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"核对 Extension 硬件 ID 设备范围失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        std::vector<std::wstring> candidateHardwareIds;
        bool candidateHasHardwareIds = false;
        if (!ReadDeviceHardwareIds(candidate.DevInst, &candidateHardwareIds,
                &candidateHasHardwareIds, errorMessage)) {
            return false;
        }
        if (!candidateHasHardwareIds ||
            std::none_of(candidateHardwareIds.begin(), candidateHardwareIds.end(),
                [selectedHardwareId](const std::wstring& candidateHardwareId) {
                    return SameName(candidateHardwareId, *selectedHardwareId);
                })) {
            continue;
        }
        std::wstring instanceId;
        if (!ReadDeviceInstanceId(set.get(), &candidate, &instanceId,
                errorMessage)) {
            return false;
        }
        matchingInstanceIds.push_back(std::move(instanceId));
    }
    if (!detail::IsUniqueApoPnpHardwareIdTarget(matchingInstanceIds,
            parentInstanceId)) {
        SetError(errorMessage, L"Extension INF 硬件 ID " + *selectedHardwareId +
            L" 当前匹配 " + std::to_wstring(matchingInstanceIds.size()) +
            L" 个在线设备，无法唯一限定到目标父设备；安装已拒绝。");
        return false;
    }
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
    const std::filesystem::path& expectedInfPath,
    ApoPnpDriverPackageIdentity* observed,
    std::wstring* errorMessage) {
    if (observed == nullptr || expected.infName.empty() ||
        std::filesystem::path(expected.infName).has_parent_path() ||
        expectedInfPath.empty()) {
        SetError(errorMessage, L"Driver Store 包观测目标无效。");
        return ApoPnpPackageObservation::Unknown;
    }
    ApoPnpDriverPackageIdentity sourceIdentity;
    std::wstring sourceError;
    if (!ReadSignedApoDriverPackageIdentity(expectedInfPath, &sourceIdentity,
            nullptr, &sourceError) ||
        !SamePackageIdentity(sourceIdentity, expected)) {
        SetError(errorMessage, L"当前源包无法通过精确 INF/CAT 身份核验。" +
            (sourceError.empty() ? std::wstring{} : L" " + sourceError));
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
    bool foundCompatible = false;
    ApoPnpDriverPackageIdentity exactIdentity;
    ApoPnpDriverPackageIdentity compatibleIdentity;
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
                    } else if (IsTrustedCompatiblePackage(infPath,
                                   expectedInfPath, expected,
                                   candidateIdentity)) {
                        foundCompatible = true;
                        if (compatibleIdentity.infName.empty()) {
                            compatibleIdentity = std::move(candidateIdentity);
                        }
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
    if (foundCompatible) {
        *observed = std::move(compatibleIdentity);
        return ApoPnpPackageObservation::Compatible;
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
        SameName(left.driverProvider, right.driverProvider) &&
        SameName(left.driverVersion, right.driverVersion) &&
        left.parentMatchesEndpointPath == right.parentMatchesEndpointPath &&
        left.present == right.present && left.started == right.started;
}

bool ObserveComponents(std::wstring_view parentInstanceId, std::uint32_t osBuild,
    std::span<const ApoPnpProvisionTarget> targets,
    const ApoPnpDriverPackageIdentity& componentPackage,
    const std::filesystem::path& componentPackageInfPath,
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
    std::size_t inboxFallbackEndpoints = 0;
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
            classified.status !=
                ApoComponentPreflightStatus::PriorPackageUpdateCandidate &&
            classified.status !=
                ApoComponentPreflightStatus::MicrosoftInboxFallbackReady &&
            classified.status != ApoComponentPreflightStatus::ComponentNotStarted) {
            provisionSnapshot->component = classified.status ==
                    ApoComponentPreflightStatus::Ambiguous
                ? ApoPnpComponentObservation::Ambiguous
                : ApoPnpComponentObservation::Different;
            return true;
        }
        if (classified.status ==
                ApoComponentPreflightStatus::MicrosoftInboxFallbackReady) {
            ++inboxFallbackEndpoints;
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
    provisionSnapshot->componentInstanceId = commonComponent->instanceId;
    provisionSnapshot->componentPublishedInfPath =
        commonComponent->publishedInfPath;

    if (inboxFallbackEndpoints != 0) {
        if (inboxFallbackEndpoints != parentEndpoints.size()) {
            provisionSnapshot->component =
                ApoPnpComponentObservation::Ambiguous;
            return true;
        }
        std::filesystem::path componentInf;
        std::wstring signerName;
        std::wstring packageError;
        if (!SameName(commonComponent->deviceClass, L"SoftwareComponent") ||
            !SameName(commonComponent->hardwareId,
                kSystemGainApoComponentHardwareId) ||
            !SameName(commonComponent->publishedInfPath,
                kApoWin10MicrosoftInboxComponentInf) ||
            !SameName(commonComponent->driverProvider,
                kApoWin10MicrosoftInboxComponentProvider) ||
            !SameName(commonComponent->driverVersion,
                kApoWin10MicrosoftInboxComponentVersion) ||
            !GetApoDriverStoreInfPath(commonComponent->publishedInfPath,
                &componentInf, &packageError) ||
            !ReadTrustedInfSignerName(componentInf, &signerName) ||
            !SameName(signerName, L"Microsoft Windows")) {
            provisionSnapshot->component = ApoPnpComponentObservation::Different;
            return true;
        }
        provisionSnapshot->component =
            ApoPnpComponentObservation::MicrosoftInboxFallbackReady;
        return true;
    }

    const std::wstring_view expectedClass = osBuild >= 22000
        ? L"AudioProcessingObject" : L"SoftwareComponent";
    const bool expectedProductVersion = SameName(
        commonComponent->driverVersion,
        kSystemGainApoComponentDriverVersion);
    const bool expectedPreviousProductVersion =
        IsKnownSystemGainApoPreviousComponentDriverVersion(
            commonComponent->driverVersion) &&
        SameName(commonComponent->driverProvider,
            kSystemGainApoComponentProvider);
    if (!commonComponent->present || !commonComponent->parentMatchesEndpointPath ||
        !SameName(commonComponent->parentInstanceId, parentInstanceId) ||
        !SameName(commonComponent->hardwareId,
            kSystemGainApoComponentHardwareId) ||
        !SameName(commonComponent->deviceClass, expectedClass) ||
        (!expectedProductVersion && !expectedPreviousProductVersion) ||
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
            nullptr, &packageError)) {
        provisionSnapshot->component = ApoPnpComponentObservation::Different;
        return true;
    }
    if (SamePackageIdentity(componentIdentity, componentPackage)) {
        provisionSnapshot->component = commonComponent->started
            ? ApoPnpComponentObservation::ExactReady
            : ApoPnpComponentObservation::ExactNotStarted;
        return true;
    }
    if (commonComponent->started && IsTrustedCompatiblePackage(componentInf,
            componentPackageInfPath, componentPackage, componentIdentity)) {
        provisionSnapshot->component =
            ApoPnpComponentObservation::TrustedOlderReady;
        return true;
    }
    provisionSnapshot->component = ApoPnpComponentObservation::Different;
    return true;
}

bool CaptureProvisioningSnapshot(std::wstring_view parentInstanceId,
    std::uint32_t osBuild, std::span<const ApoPnpProvisionTarget> targets,
    const ApoPnpDriverPackageIdentity& extensionPackage,
    const ApoPnpDriverPackageIdentity& componentPackage,
    const std::filesystem::path& extensionPackageInfPath,
    const std::filesystem::path& componentPackageInfPath,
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
        extensionPackageInfPath,
        &snapshot->observedExtensionPackage, errorMessage);
    if (snapshot->extensionPackage == ApoPnpPackageObservation::Unknown) return false;
    snapshot->componentPackage = ObserveDriverStorePackage(componentPackage,
        componentPackageInfPath,
        &snapshot->observedComponentPackage, errorMessage);
    if (snapshot->componentPackage == ApoPnpPackageObservation::Unknown) return false;

    if (parentFound && !ObserveComponents(parentInstanceId, osBuild, targets,
            componentPackage, componentPackageInfPath, snapshot, errorMessage)) {
        return false;
    }
    return true;
}

bool InstallExtensionPackageForCurrentParent(
    const ApoPnpProvisionJournal& journal,
    const std::filesystem::path& extensionInfPath,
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

    std::wstring selectedHardwareId;
    if (!ResolveUniqueApoExtensionHardwareId(journal.parentInstanceId,
            extensionInfPath, &selectedHardwareId, errorMessage)) {
        return false;
    }

    std::error_code pathError;
    const std::filesystem::path absoluteInfPath =
        std::filesystem::absolute(extensionInfPath, pathError);
    if (pathError || absoluteInfPath.native().size() >= MAX_PATH) {
        SetError(errorMessage,
            L"无法解析 Extension INF 的完整路径，或路径超过 MAX_PATH。");
        return false;
    }
    BOOL needReboot = FALSE;
    if (!UpdateDriverForPlugAndPlayDevicesW(nullptr, selectedHardwareId.c_str(),
            absoluteInfPath.c_str(), 0, &needReboot)) {
        SetError(errorMessage, L"按目标父设备硬件 ID 安装 Extension 包失败: " +
            selectedHardwareId + L"; " + Win32ErrorText(GetLastError()));
        return false;
    }
    if (rebootRequired != nullptr) *rebootRequired = needReboot != FALSE;
    return true;
}

bool InstallComponentPackageForCurrentParent(
    const ApoPnpProvisionJournal& journal,
    std::wstring_view componentInstanceId,
    ApoPnpComponentObservation expectedComponent,
    const std::filesystem::path& componentInfPath,
    bool* rebootRequired,
    std::wstring* errorMessage) {
    if (rebootRequired != nullptr) *rebootRequired = false;
    if (componentInstanceId.empty()) {
        SetError(errorMessage, L"所选父设备缺少唯一 APO 软件组件实例 ID。");
        return false;
    }
    if (!VerifySignedApoDriverPackage(componentInfPath,
            journal.componentPackage, nullptr, errorMessage)) {
        return false;
    }

    DeviceInfoSet set(SetupDiGetClassDevsW(nullptr, nullptr, nullptr,
        DIGCF_ALLCLASSES | DIGCF_PRESENT));
    if (set.get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"枚举当前 APO 组件设备失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    SP_DEVINFO_DATA componentDevice{};
    componentDevice.cbSize = sizeof(componentDevice);
    bool componentFound = false;
    if (!FindPresentDevice(set.get(), componentInstanceId, &componentDevice,
            &componentFound, errorMessage)) {
        return false;
    }
    if (!componentFound) {
        SetError(errorMessage, L"所选父设备的 APO 软件组件实例已不在当前设备枚举中。");
        return false;
    }
    std::wstring actualParentInstanceId;
    if (!ReadDevicePropertyString(set.get(), &componentDevice,
            DEVPKEY_Device_Parent, &actualParentInstanceId, errorMessage) ||
        !SameName(actualParentInstanceId, journal.parentInstanceId)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"APO 软件组件实例的父设备与所选 Realtek 端点不一致。";
        }
        return false;
    }
    ULONG statusFlags = 0;
    ULONG problemNumber = 0;
    if (CM_Get_DevNode_Status(&statusFlags, &problemNumber,
            componentDevice.DevInst, 0) != CR_SUCCESS ||
        (statusFlags & DN_STARTED) == 0) {
        SetError(errorMessage, L"所选 APO 软件组件当前未启动，拒绝更新驱动。");
        return false;
    }

    std::wstring currentPublishedInfPath;
    if (!ReadDevicePropertyString(set.get(), &componentDevice,
            DEVPKEY_Device_DriverInfPath, &currentPublishedInfPath,
            errorMessage)) {
        return false;
    }
    if (expectedComponent ==
            ApoPnpComponentObservation::MicrosoftInboxFallbackReady) {
        std::wstring currentProvider;
        std::wstring currentVersion;
        std::wstring currentClass;
        std::vector<std::wstring> hardwareIds;
        bool hasHardwareIds = false;
        std::filesystem::path inboxInf;
        std::wstring signerName;
        const bool win10Target = journal.osBuild >= 19041 &&
            journal.osBuild < 22000 &&
            SameName(journal.profile, L"windows-10-x64");
        if (!win10Target ||
            !SameName(currentPublishedInfPath,
                kApoWin10MicrosoftInboxComponentInf) ||
            !ReadDevicePropertyString(set.get(), &componentDevice,
                DEVPKEY_Device_DriverProvider, &currentProvider, errorMessage) ||
            !ReadDevicePropertyString(set.get(), &componentDevice,
                DEVPKEY_Device_DriverVersion, &currentVersion, errorMessage) ||
            !ReadDevicePropertyString(set.get(), &componentDevice,
                DEVPKEY_Device_Class, &currentClass, errorMessage) ||
            !ReadDeviceHardwareIds(componentDevice.DevInst, &hardwareIds,
                &hasHardwareIds, errorMessage) ||
            !hasHardwareIds ||
            std::none_of(hardwareIds.begin(), hardwareIds.end(),
                [](const std::wstring& id) {
                    return SameName(id, kSystemGainApoComponentHardwareId);
                }) ||
            !SameName(currentProvider,
                kApoWin10MicrosoftInboxComponentProvider) ||
            !SameName(currentVersion,
                kApoWin10MicrosoftInboxComponentVersion) ||
            !SameName(currentClass, L"SoftwareComponent") ||
            !GetApoDriverStoreInfPath(currentPublishedInfPath, &inboxInf,
                errorMessage) ||
            !ReadTrustedInfSignerName(inboxInf, &signerName) ||
            !SameName(signerName, L"Microsoft Windows")) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                *errorMessage = L"组件已不再匹配经过 Microsoft 签名核验的 Windows 10 通用占位驱动；拒绝迁移。";
            }
            return false;
        }
    } else {
        std::filesystem::path currentDriverStoreInf;
        ApoPnpDriverPackageIdentity currentIdentity;
        if (!GetApoDriverStoreInfPath(currentPublishedInfPath,
                &currentDriverStoreInf, errorMessage) ||
            !ReadSignedApoDriverPackageIdentity(currentDriverStoreInf,
                &currentIdentity, nullptr, errorMessage)) {
            return false;
        }
        if (SamePackageIdentity(currentIdentity, journal.componentPackage)) {
            return true;
        }
        if (!IsTrustedCompatiblePackage(currentDriverStoreInf, componentInfPath,
                journal.componentPackage, currentIdentity)) {
            SetError(errorMessage,
                L"所选软件组件当前绑定的驱动包既不是目标包，也不是同签名者的兼容旧版包。");
            return false;
        }
    }

    if (!SetupDiBuildDriverInfoList(set.get(), &componentDevice,
            SPDIT_COMPATDRIVER)) {
        SetError(errorMessage, L"枚举所选 APO 组件的兼容驱动失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }

    SP_DRVINFO_DATA_W selectedDriver{};
    selectedDriver.cbSize = sizeof(selectedDriver);
    std::size_t exactCandidateCount = 0;
    for (DWORD index = 0;; ++index) {
        SP_DRVINFO_DATA_W driverInfo{};
        driverInfo.cbSize = sizeof(driverInfo);
        if (!SetupDiEnumDriverInfoW(set.get(), &componentDevice,
                SPDIT_COMPATDRIVER, index, &driverInfo)) {
            const DWORD enumError = GetLastError();
            if (enumError == ERROR_NO_MORE_ITEMS) break;
            SetError(errorMessage, L"读取所选 APO 组件的兼容驱动列表失败: " +
                Win32ErrorText(enumError));
            return false;
        }

        DWORD requiredSize = 0;
        SetupDiGetDriverInfoDetailW(set.get(), &componentDevice,
            &driverInfo, nullptr, 0, &requiredSize);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
            requiredSize < sizeof(SP_DRVINFO_DETAIL_DATA_W)) {
            continue;
        }
        std::vector<std::byte> detailBytes(requiredSize);
        auto* detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(
            detailBytes.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDriverInfoDetailW(set.get(), &componentDevice,
                &driverInfo, detail, requiredSize, nullptr)) {
            continue;
        }
        std::filesystem::path publishedInfPath(detail->InfFileName);
        std::filesystem::path candidateInfPath;
        std::wstring candidateError;
        if (!GetApoDriverStoreInfPath(publishedInfPath, &candidateInfPath,
                &candidateError)) {
            continue;
        }
        ApoPnpDriverPackageIdentity candidateIdentity;
        if (!ReadSignedApoDriverPackageIdentity(candidateInfPath,
                &candidateIdentity, nullptr, &candidateError) ||
            !SamePackageIdentity(candidateIdentity, journal.componentPackage)) {
            continue;
        }
        selectedDriver = driverInfo;
        ++exactCandidateCount;
    }
    if (exactCandidateCount != 1) {
        SetError(errorMessage, exactCandidateCount == 0
            ? L"目标签名 APO 组件包未出现在所选 Realtek 软件组件的兼容驱动列表中。"
            : L"所选 Realtek 软件组件存在多个完全相同的目标驱动包，拒绝猜测选择。");
        return false;
    }

    SP_DEVINSTALL_PARAMS_W installParams{};
    installParams.cbSize = sizeof(installParams);
    if (!SetupDiGetDeviceInstallParamsW(set.get(), &componentDevice,
            &installParams)) {
        SetError(errorMessage, L"读取所选 APO 组件安装参数失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    installParams.Flags |= DI_QUIETINSTALL;
    if (!SetupDiSetDeviceInstallParamsW(set.get(), &componentDevice,
            &installParams) ||
        !SetupDiSetSelectedDriverW(set.get(), &componentDevice,
            &selectedDriver)) {
        SetError(errorMessage, L"选择所选 APO 组件的精确签名驱动包失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    if (!SetupDiCallClassInstaller(DIF_INSTALLDEVICE, set.get(),
            &componentDevice)) {
        SetError(errorMessage, L"更新所选 Realtek APO 软件组件失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    if (rebootRequired != nullptr) {
        SP_DEVINSTALL_PARAMS_W finalParams{};
        finalParams.cbSize = sizeof(finalParams);
        if (!SetupDiGetDeviceInstallParamsW(set.get(), &componentDevice,
                &finalParams)) {
            SetError(errorMessage, L"组件包已应用，但无法读取重启状态: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        *rebootRequired = (finalParams.Flags &
            (DI_NEEDREBOOT | DI_NEEDRESTART)) != 0;
    }
    return true;
}

}  // namespace

namespace detail {

bool SelectMostSpecificApoExtensionHardwareId(
    std::span<const std::wstring> deviceHardwareIds,
    std::span<const std::wstring> extensionModelHardwareIds,
    std::wstring* selectedHardwareId) {
    if (selectedHardwareId == nullptr) return false;
    selectedHardwareId->clear();
    for (const auto& deviceHardwareId : deviceHardwareIds) {
        const auto match = std::find_if(extensionModelHardwareIds.begin(),
            extensionModelHardwareIds.end(),
            [&deviceHardwareId](const std::wstring& modelHardwareId) {
                return SameName(deviceHardwareId, modelHardwareId);
            });
        if (match == extensionModelHardwareIds.end()) continue;
        *selectedHardwareId = deviceHardwareId;
        return true;
    }
    return false;
}

bool IsUniqueApoPnpHardwareIdTarget(
    std::span<const std::wstring> matchingDeviceInstanceIds,
    std::wstring_view targetParentInstanceId) {
    return matchingDeviceInstanceIds.size() == 1 &&
        SameName(matchingDeviceInstanceIds.front(), targetParentInstanceId);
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

bool AreApoComponentInfContentsCompatibleForUpgrade(
    std::string_view installedInfWithoutDriverVer,
    std::string_view targetInfWithoutDriverVer) {
    constexpr std::string_view win10Model =
        "NTamd64.10.0...19041";
    constexpr std::string_view win11Model =
        "NTamd64.10.0...22000";
    constexpr std::string_view win11ExclusionSection =
        "[ApoComponents.NTamd64.10.0...22000]";

    const auto trim = [](std::string_view value) {
        while (!value.empty() && std::isspace(
                   static_cast<unsigned char>(value.front())) != 0) {
            value.remove_prefix(1);
        }
        while (!value.empty() && std::isspace(
                   static_cast<unsigned char>(value.back())) != 0) {
            value.remove_suffix(1);
        }
        return value;
    };
    const auto equalsAsciiInsensitive = [](std::string_view left,
            std::string_view right) {
        if (left.size() != right.size()) return false;
        for (std::size_t index = 0; index < left.size(); ++index) {
            const auto leftCharacter = static_cast<unsigned char>(left[index]);
            const auto rightCharacter = static_cast<unsigned char>(right[index]);
            if (std::tolower(leftCharacter) != std::tolower(rightCharacter)) {
                return false;
            }
        }
        return true;
    };
    const auto normalize = [&](std::string_view contents,
            std::string* normalized) {
        if (normalized == nullptr) return false;
        normalized->clear();
        bool inManufacturer = false;
        bool inWin11Exclusion = false;
        std::size_t manufacturerWin11ModelCount = 0;
        std::size_t win11ExclusionSectionCount = 0;
        std::size_t start = 0;
        while (start < contents.size()) {
            const std::size_t newline = contents.find('\n', start);
            const std::size_t end = newline == std::string_view::npos
                ? contents.size() : newline;
            std::string_view line = contents.substr(start, end - start);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            const std::string_view trimmed = trim(line);
            start = newline == std::string_view::npos
                ? contents.size() : newline + 1;

            if (trimmed.empty() || trimmed.front() == ';') continue;
            if (trimmed.front() == '[' && trimmed.back() == ']') {
                inWin11Exclusion = false;
                if (equalsAsciiInsensitive(trimmed, win11ExclusionSection)) {
                    if (++win11ExclusionSectionCount != 1) return false;
                    inWin11Exclusion = true;
                    inManufacturer = false;
                    continue;
                }
                inManufacturer = equalsAsciiInsensitive(
                    trimmed, "[Manufacturer]");
                normalized->append(line);
                normalized->push_back('\n');
                continue;
            }
            if (inWin11Exclusion) {
                // A non-comment directive in this section changes install
                // behavior, so it cannot be treated as an inert profile guard.
                return false;
            }
            if (inManufacturer &&
                line.find(win11Model) != std::string_view::npos) {
                const std::size_t equals = trimmed.find('=');
                if (equals == std::string_view::npos) return false;
                const std::string_view manufacturer =
                    trim(trimmed.substr(0, equals));
                std::string_view models = trim(trimmed.substr(equals + 1));
                const std::size_t firstComma = models.find(',');
                if (firstComma == std::string_view::npos) return false;
                const std::string_view baseSection =
                    trim(models.substr(0, firstComma));
                models.remove_prefix(firstComma + 1);
                const std::size_t secondComma = models.find(',');
                if (secondComma == std::string_view::npos) return false;
                const std::string_view firstModel =
                    trim(models.substr(0, secondComma));
                const std::string_view secondModel =
                    trim(models.substr(secondComma + 1));
                if (!equalsAsciiInsensitive(baseSection, "ApoComponents") ||
                    !equalsAsciiInsensitive(firstModel, win10Model) ||
                    !equalsAsciiInsensitive(secondModel, win11Model) ||
                    ++manufacturerWin11ModelCount != 1) {
                    return false;
                }
                normalized->append(manufacturer);
                normalized->append(" = ApoComponents,");
                normalized->append(win10Model);
                normalized->push_back('\n');
                continue;
            }
            normalized->append(line);
            normalized->push_back('\n');
        }

        return manufacturerWin11ModelCount == win11ExclusionSectionCount;
    };

    std::string normalizedInstalled;
    std::string normalizedTarget;
    return normalize(installedInfWithoutDriverVer, &normalizedInstalled) &&
        normalize(targetInfWithoutDriverVer, &normalizedTarget) &&
        normalizedInstalled == normalizedTarget;
}

bool AreApoPnpProvisionEndpointFxSnapshotsReady(
    std::span<const ApoEndpointFxSnapshot> endpointSnapshots,
    bool existingComponentReady,
    bool allowClassicGlobalMigration) {
    return !endpointSnapshots.empty() &&
        std::all_of(endpointSnapshots.begin(), endpointSnapshots.end(),
            [existingComponentReady,
                allowClassicGlobalMigration](const ApoEndpointFxSnapshot& snapshot) {
                const auto status =
                    ClassifyApoEndpointFxSnapshot(snapshot).status;
                return CanAppendApoToEndpointEfxChain(status) ||
                    (existingComponentReady &&
                        CanPreserveExistingApoComponentizedEfxReference(
                            snapshot)) ||
                    (allowClassicGlobalMigration &&
                        CanPreserveExistingApoClassicGlobalEfxReference(
                            snapshot));
            });
}

}  // namespace detail

bool CaptureApoPnpProvisionPreflight(
    const std::wstring& parentInstanceId,
    std::uint32_t osBuild,
    std::span<const ApoPnpProvisionTarget> targets,
    const std::filesystem::path& packageDirectory,
    ApoPnpProvisionPreflightResult* result,
    std::wstring* errorMessage,
    bool allowClassicGlobalMigration) {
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
    std::wstring targetExtensionHardwareId;
    if (!ResolveUniqueApoExtensionHardwareId(parentInstanceId,
            packageDirectory / L"AudioDeviceExtension.inf",
            &targetExtensionHardwareId, errorMessage)) {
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
            candidate.extensionPackage, candidate.componentPackage,
            packageDirectory / candidate.extensionPackage.infName,
            packageDirectory / candidate.componentPackage.infName, nullptr,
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
    const bool existingComponentReady =
        candidate.snapshot.component == ApoPnpComponentObservation::ExactReady ||
        candidate.snapshot.component ==
            ApoPnpComponentObservation::TrustedOlderReady;
    if (!detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
            candidate.endpointFxSnapshots, existingComponentReady,
            allowClassicGlobalMigration)) {
        for (std::size_t index = 0; index < endpointFxStates.size(); ++index) {
            const auto& state = endpointFxStates[index];
            if (!CanAppendApoToEndpointEfxChain(state.status) &&
                !(existingComponentReady &&
                    CanPreserveExistingApoComponentizedEfxReference(
                        candidate.endpointFxSnapshots[index])) &&
                !(allowClassicGlobalMigration &&
                    CanPreserveExistingApoClassicGlobalEfxReference(
                        candidate.endpointFxSnapshots[index]))) {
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
      extensionPackageDirectory_(extensionPackageDirectory),
      componentPackageDirectory_(componentPackageDirectory),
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
        extensionPackageDirectory_ / boundJournal_.extensionPackage.infName,
        componentPackageDirectory_ / boundJournal_.componentPackage.infName,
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
        if (current.extensionPackage != ApoPnpPackageObservation::ExactTrusted &&
            current.extensionPackage != ApoPnpPackageObservation::Compatible) {
            SetError(errorMessage, L"暂存组件前必须确认当前 Extension 包为精确或同产品兼容签名包。");
            return false;
        }
        return componentPackageStager_.VerifySourcePackage(
            journal.componentPackage, errorMessage);
    case ApoPnpProvisionOperationKind::InstallParentExtension:
        if (current.parentBaseDriverPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedParentBaseDriverPackage,
                journal.parentBaseDriverPackage) ||
            (current.extensionPackage != ApoPnpPackageObservation::ExactTrusted &&
                current.extensionPackage != ApoPnpPackageObservation::Compatible) ||
            (current.extensionPackage == ApoPnpPackageObservation::ExactTrusted &&
                !SamePackageIdentity(current.observedExtensionPackage,
                    journal.extensionPackage)) ||
            current.componentPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedComponentPackage,
                journal.componentPackage)) {
            SetError(errorMessage, L"所选设备更新前必须确认基础驱动、组件包及精确或兼容 Extension 包身份。");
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
        if (live.component == ApoPnpComponentObservation::TrustedOlderReady ||
            live.component ==
                ApoPnpComponentObservation::MicrosoftInboxFallbackReady) {
            return InstallComponentPackageForCurrentParent(journal,
                live.componentInstanceId,
                live.component,
                componentPackageDirectory_ / journal.componentPackage.infName,
                rebootRequired, errorMessage);
        }
        if (live.component == ApoPnpComponentObservation::Missing) {
            return InstallExtensionPackageForCurrentParent(journal,
                extensionPackageDirectory_ / journal.extensionPackage.infName,
                rebootRequired, errorMessage);
        }
        SetError(errorMessage, L"所选音频父设备的组件状态不允许安装或更新。");
        return false;
    default:
        SetError(errorMessage, L"未知的 PnP provisioning 操作。");
        return false;
    }
}

}  // namespace meeting_audio
