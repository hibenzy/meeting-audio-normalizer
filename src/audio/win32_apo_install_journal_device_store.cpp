#include "meeting_audio/win32_apo_install_journal_device_store.h"

#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_preflight.h"

#include <Windows.h>
#include <bcrypt.h>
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
    HKEY* put() noexcept { return &key_; }
    HKEY get() const noexcept { return key_; }

private:
    HKEY key_ = nullptr;
};

class AlgorithmHandle final {
public:
    ~AlgorithmHandle() { if (handle_ != nullptr) BCryptCloseAlgorithmProvider(handle_, 0); }
    BCRYPT_ALG_HANDLE* put() noexcept { return &handle_; }
    BCRYPT_ALG_HANDLE get() const noexcept { return handle_; }

private:
    BCRYPT_ALG_HANDLE handle_ = nullptr;
};

class HashHandle final {
public:
    ~HashHandle() { if (handle_ != nullptr) BCryptDestroyHash(handle_); }
    BCRYPT_HASH_HANDLE* put() noexcept { return &handle_; }
    BCRYPT_HASH_HANDLE get() const noexcept { return handle_; }

private:
    BCRYPT_HASH_HANDLE handle_ = nullptr;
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
    return SameSnapshot(left.endpointFx, right.endpointFx) &&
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
        journal.osBuild == current.osBuild;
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

bool ReadFileSha256(const std::filesystem::path& path, std::wstring* digest,
    std::wstring* errorMessage) {
    if (digest == nullptr) {
        SetError(errorMessage, L"SHA-256 输出为空。");
        return false;
    }
    AlgorithmHandle algorithm;
    NTSTATUS cryptoStatus = BCryptOpenAlgorithmProvider(algorithm.put(),
        BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (cryptoStatus < 0) {
        SetError(errorMessage, std::format(L"打开 SHA-256 提供程序失败: 0x{:08X}",
            static_cast<unsigned long>(cryptoStatus)));
        return false;
    }
    DWORD objectLength = 0;
    DWORD resultLength = 0;
    cryptoStatus = BCryptGetProperty(algorithm.get(), BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength),
        &resultLength, 0);
    if (cryptoStatus < 0 || objectLength == 0) {
        SetError(errorMessage, L"读取 SHA-256 对象长度失败。");
        return false;
    }
    DWORD hashLength = 0;
    cryptoStatus = BCryptGetProperty(algorithm.get(), BCRYPT_HASH_LENGTH,
        reinterpret_cast<PUCHAR>(&hashLength), sizeof(hashLength),
        &resultLength, 0);
    if (cryptoStatus < 0 || hashLength != 32) {
        SetError(errorMessage, L"读取 SHA-256 摘要长度失败。");
        return false;
    }
    std::vector<std::uint8_t> hashObject(objectLength);
    HashHandle hash;
    cryptoStatus = BCryptCreateHash(algorithm.get(), hash.put(), hashObject.data(),
        objectLength, nullptr, 0, 0);
    if (cryptoStatus < 0) {
        SetError(errorMessage, L"创建 SHA-256 对象失败。");
        return false;
    }

    HANDLE rawFile = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (rawFile == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"打开驱动包文件失败: " + Win32ErrorText(GetLastError()));
        return false;
    }
    struct FileHandle final {
        explicit FileHandle(HANDLE handle) : value(handle) {}
        ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
        HANDLE value;
    } file(rawFile);

    std::array<std::uint8_t, 64 * 1024> buffer{};
    for (;;) {
        DWORD bytesRead = 0;
        if (!ReadFile(file.value, buffer.data(), static_cast<DWORD>(buffer.size()),
                &bytesRead, nullptr)) {
            SetError(errorMessage, L"读取驱动包文件失败: " + Win32ErrorText(GetLastError()));
            return false;
        }
        if (bytesRead == 0) break;
        cryptoStatus = BCryptHashData(hash.get(), buffer.data(), bytesRead, 0);
        if (cryptoStatus < 0) {
            SetError(errorMessage, L"计算 SHA-256 失败。");
            return false;
        }
    }
    std::array<std::uint8_t, 32> bytes{};
    cryptoStatus = BCryptFinishHash(hash.get(), bytes.data(),
        static_cast<ULONG>(bytes.size()), 0);
    if (cryptoStatus < 0) {
        SetError(errorMessage, L"完成 SHA-256 失败。");
        return false;
    }
    constexpr wchar_t hex[] = L"0123456789abcdef";
    digest->clear();
    digest->reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes) {
        digest->push_back(hex[byte >> 4]);
        digest->push_back(hex[byte & 0x0f]);
    }
    return true;
}

bool GetDriverStoreInfPath(const std::wstring& publishedInfPath,
    std::filesystem::path* driverStoreInf, std::wstring* errorMessage) {
    if (driverStoreInf == nullptr) {
        SetError(errorMessage, L"驱动存储 INF 路径输出为空。");
        return false;
    }
    DWORD requiredSize = 0;
    SetLastError(ERROR_SUCCESS);
    SetupGetInfDriverStoreLocationW(publishedInfPath.c_str(), nullptr, nullptr,
        nullptr, 0, &requiredSize);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || requiredSize == 0) {
        SetError(errorMessage, L"无法解析已发布 INF 对应的驱动存储包: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    std::vector<wchar_t> path(requiredSize, L'\0');
    if (!SetupGetInfDriverStoreLocationW(publishedInfPath.c_str(), nullptr, nullptr,
            path.data(), static_cast<DWORD>(path.size()), &requiredSize)) {
        SetError(errorMessage, L"读取驱动存储 INF 路径失败: " + Win32ErrorText(GetLastError()));
        return false;
    }
    *driverStoreInf = std::filesystem::path(path.data());
    return true;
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
    if (!GetDriverStoreInfPath(publishedInf.native(), &driverStoreInf, errorMessage)) {
        return false;
    }
    if (!SameName(driverStoreInf.filename().native(), journal.packageInfName)) {
        SetError(errorMessage, L"已发布 INF 指向的原始包名称与事务记录不一致。");
        return false;
    }

    std::wstring infDigest;
    if (!ReadFileSha256(driverStoreInf, &infDigest, errorMessage)) return false;
    if (!SameName(infDigest, journal.packageSha256)) {
        SetError(errorMessage, L"DriverStore INF SHA-256 与事务记录不一致。");
        return false;
    }

    SP_INF_SIGNER_INFO_W signerInfo{};
    signerInfo.cbSize = sizeof(signerInfo);
    if (!SetupVerifyInfFileW(driverStoreInf.c_str(), nullptr, &signerInfo)) {
        SetError(errorMessage, L"Windows SetupAPI 未能验证 APO INF 对应的受信任签名目录: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    const wchar_t* catalogEnd = std::find(std::begin(signerInfo.CatalogFile),
        std::end(signerInfo.CatalogFile), L'\0');
    if (catalogEnd == std::end(signerInfo.CatalogFile)) {
        SetError(errorMessage, L"SetupAPI 返回的 CAT 路径未终止。");
        return false;
    }
    const std::filesystem::path catalogPath(signerInfo.CatalogFile);
    std::error_code existsError;
    if (catalogPath.empty() || !std::filesystem::exists(catalogPath, existsError) ||
        existsError) {
        SetError(errorMessage, L"SetupAPI 返回的签名 CAT 文件不存在。");
        return false;
    }
    std::wstring catalogDigest;
    if (!ReadFileSha256(catalogPath, &catalogDigest, errorMessage)) return false;
    if (!SameName(catalogDigest, journal.catalogSha256)) {
        SetError(errorMessage, L"签名 CAT SHA-256 与事务记录不一致。");
        return false;
    }
    return true;
}

bool ValidateOperation(const ApoInstallJournalOperation& operation,
    std::wstring* errorMessage) {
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
    const auto& component = componentSnapshot.components.front();
    snapshot->endpointFx = std::move(stableFx);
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

    const std::wstring path = FxPropertiesPath(expected.endpointFx.endpointGuid);
    if (operation.kind == ApoInstallJournalOperationKind::EnsureFxPropertiesKey) {
        if (live.endpointFx.keyExists || !live.endpointFx.values.empty()) {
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

    if (!operation.expectedKeyExists ||
        live.endpointFx.keyExists != operation.expectedKeyExists) {
        SetError(errorMessage, L"所选端点 FxProperties 键不存在。");
        return false;
    }

    if (operation.kind == ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty) {
        if (!live.endpointFx.values.empty()) {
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
    LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, key.put());
    if (status != ERROR_SUCCESS) {
        SetError(errorMessage, L"写入前打开所选端点 FxProperties 失败: " +
            RegistryErrorText(status));
        return false;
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
        SetError(errorMessage, L"紧邻写入前的端点效果值与事务期望前值不一致。");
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
