#include "meeting_audio/win32_apo_global_install_device_store.h"

#include "meeting_audio/system_gain_apo.h"
#include "meeting_audio/win32_apo_driver_package.h"

#include <Windows.h>
#include <aclapi.h>
#include <audioenginebaseapo.h>
#include <sddl.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <limits>
#include <utility>

namespace meeting_audio {
namespace {

constexpr wchar_t kLegacyClsid[] =
    L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}";
constexpr wchar_t kComClsidPath[] = L"SOFTWARE\\Classes\\CLSID\\";
constexpr wchar_t kAudioEnginePath[] =
    L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\";
constexpr std::size_t kMaxRegistryData = 64 * 1024;

void SetError(std::wstring* errorMessage, std::wstring message) {
    if (errorMessage != nullptr) *errorMessage = std::move(message);
}

bool SameName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.empty() || right.empty()) return left.empty() && right.empty();
    return left.size() == right.size() &&
        left.size() <= static_cast<std::size_t>((std::numeric_limits<int>::max)()) &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
            right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

std::wstring FormatHresult(HRESULT result) {
    return std::format(L"0x{:08X}", static_cast<unsigned long>(result));
}

std::wstring FormatRegistryStatus(LSTATUS status) {
    return std::format(L"Win32 错误 {}", static_cast<unsigned long>(status));
}

std::wstring Hex(const BYTE* bytes, DWORD length) {
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring result;
    result.reserve(static_cast<std::size_t>(length) * 2);
    for (DWORD index = 0; index < length; ++index) {
        result.push_back(digits[bytes[index] >> 4]);
        result.push_back(digits[bytes[index] & 0x0f]);
    }
    return result;
}

bool MakeStringValue(std::wstring name, std::wstring_view text,
    ApoFxRegistryValue* value, std::wstring* errorMessage) {
    if (value == nullptr || text.find(L'\0') != std::wstring_view::npos ||
        text.size() >= (std::numeric_limits<std::size_t>::max)() / sizeof(wchar_t)) {
        SetError(errorMessage, L"APO 注册字符串无效或过长。");
        return false;
    }
    value->name = std::move(name);
    value->type = REG_SZ;
    value->data.resize((text.size() + 1) * sizeof(wchar_t));
    if (!text.empty()) {
        std::memcpy(value->data.data(), text.data(), text.size() * sizeof(wchar_t));
    }
    std::memset(value->data.data() + text.size() * sizeof(wchar_t), 0,
        sizeof(wchar_t));
    return value->data.size() <= kMaxRegistryData;
}

bool MakeDwordValue(std::wstring name, std::uint32_t number,
    ApoFxRegistryValue* value) {
    if (value == nullptr) return false;
    value->name = std::move(name);
    value->type = REG_DWORD;
    value->data.resize(sizeof(DWORD));
    const DWORD raw = static_cast<DWORD>(number);
    std::memcpy(value->data.data(), &raw, sizeof(raw));
    return true;
}

std::wstring BoundedString(const wchar_t* buffer, std::size_t capacity) {
    if (buffer == nullptr) return {};
    const auto terminator = std::find(buffer, buffer + capacity, L'\0');
    if (terminator == buffer + capacity) return {};
    return std::wstring(buffer, terminator);
}

bool OperationMatchesExpected(const ApoGlobalInstallJournalOperation& operation,
    const ApoGlobalInstallOperationSnapshot& current) {
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        if (operation.expectedKeyExists != current.keyExists ||
            operation.expectedValue.has_value() != current.registryValue.has_value()) {
            return false;
        }
        return !operation.expectedValue.has_value() ||
            (SameName(operation.expectedValue->name, current.registryValue->name) &&
                operation.expectedValue->type == current.registryValue->type &&
                operation.expectedValue->data == current.registryValue->data);
    }
    if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) {
        return operation.expectedFileExists == current.fileExists &&
            (!current.fileExists ||
                (SameName(operation.expectedFileSha256, current.fileSha256) &&
                    SameApoGlobalInstallFileDacl(
                        operation.expectedFileDaclSddl, current.fileDaclSddl)));
    }
    return operation.expectedFileExists == current.fileExists &&
        (!current.fileExists || SameName(operation.expectedFileSha256,
            current.fileSha256));
}

bool OperationMatchesDesired(const ApoGlobalInstallJournalOperation& operation,
    const ApoGlobalInstallOperationSnapshot& current) {
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        if (operation.desiredKeyExists != current.keyExists ||
            operation.desiredValue.has_value() != current.registryValue.has_value()) {
            return false;
        }
        return !operation.desiredValue.has_value() ||
            (SameName(operation.desiredValue->name, current.registryValue->name) &&
                operation.desiredValue->type == current.registryValue->type &&
                operation.desiredValue->data == current.registryValue->data);
    }
    if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) {
        return operation.desiredFileExists == current.fileExists &&
            (!current.fileExists ||
                (SameName(operation.desiredFileSha256, current.fileSha256) &&
                    SameApoGlobalInstallFileDacl(
                        operation.desiredFileDaclSddl, current.fileDaclSddl)));
    }
    return operation.desiredFileExists == current.fileExists &&
        (!current.fileExists || SameName(operation.desiredFileSha256,
            current.fileSha256));
}

bool CaptureRegistryValueFromKey(HKEY key,
    const ApoGlobalInstallJournalOperation& operation,
    ApoGlobalInstallOperationSnapshot* snapshot, std::wstring* errorMessage) {
    if (key == nullptr || snapshot == nullptr) {
        SetError(errorMessage, L"注册表键或快照输出无效。");
        return false;
    }
    snapshot->keyExists = true;
    snapshot->registryValue.reset();
    DWORD type = REG_NONE;
    DWORD byteCount = 0;
    const wchar_t* valueName = operation.valueName.empty()
        ? nullptr : operation.valueName.c_str();
    LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type, nullptr,
        &byteCount);
    if (status == ERROR_FILE_NOT_FOUND) return true;
    if (status != ERROR_SUCCESS && status != ERROR_MORE_DATA) {
        SetError(errorMessage, L"无法读取事务目标注册表值: " +
            FormatRegistryStatus(status));
        return false;
    }
    if (byteCount > kMaxRegistryData) {
        SetError(errorMessage, L"事务目标注册表值超过大小限制。");
        return false;
    }
    ApoFxRegistryValue captured;
    captured.name = operation.valueName;
    captured.type = type;
    captured.data.resize(byteCount);
    DWORD actualByteCount = byteCount;
    status = RegQueryValueExW(key, valueName, nullptr, &type,
        captured.data.empty() ? nullptr : captured.data.data(), &actualByteCount);
    if (status != ERROR_SUCCESS || actualByteCount > captured.data.size()) {
        SetError(errorMessage, L"事务目标注册表值在读取期间发生变化: " +
            FormatRegistryStatus(status));
        return false;
    }
    captured.type = type;
    captured.data.resize(actualByteCount);
    snapshot->registryValue = std::move(captured);
    return true;
}

bool CaptureRegistryValue(const ApoGlobalInstallJournalOperation& operation,
    ApoGlobalInstallOperationSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        SetError(errorMessage, L"注册表快照输出为空。");
        return false;
    }
    *snapshot = {};
    HKEY key = nullptr;
    const LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        operation.objectPath.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return true;
    if (status != ERROR_SUCCESS) {
        SetError(errorMessage, L"无法读取事务目标注册表键: " +
            FormatRegistryStatus(status));
        return false;
    }
    struct KeyGuard final {
        HKEY value;
        ~KeyGuard() { if (value != nullptr) RegCloseKey(value); }
    } keyGuard{key};
    return CaptureRegistryValueFromKey(key, operation, snapshot, errorMessage);
}

bool CaptureFile(const ApoGlobalInstallJournalOperation& operation,
    ApoGlobalInstallOperationSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        SetError(errorMessage, L"APO 文件快照输出为空。");
        return false;
    }
    snapshot->fileExists = false;
    snapshot->fileSha256.clear();
    const DWORD attributes = GetFileAttributesW(operation.objectPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return true;
        SetError(errorMessage, L"无法检查目标 APO DLL: " +
            std::to_wstring(error));
        return false;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        SetError(errorMessage, L"目标 APO DLL 是目录或重解析点，拒绝操作。");
        return false;
    }
    if (!ReadApoDriverFileSha256(std::filesystem::path(operation.objectPath),
            &snapshot->fileSha256, errorMessage)) {
        return false;
    }
    PSECURITY_DESCRIPTOR securityDescriptor = nullptr;
    PACL dacl = nullptr;
    const DWORD securityStatus = GetNamedSecurityInfoW(
        const_cast<LPWSTR>(operation.objectPath.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
        &securityDescriptor);
    if (securityStatus != ERROR_SUCCESS || securityDescriptor == nullptr) {
        if (securityDescriptor != nullptr) LocalFree(securityDescriptor);
        SetError(errorMessage, L"无法读取 APO DLL 的访问控制列表: " +
            std::to_wstring(securityStatus));
        return false;
    }
    LPWSTR daclSddl = nullptr;
    const BOOL converted = ConvertSecurityDescriptorToStringSecurityDescriptorW(
        securityDescriptor, SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
        &daclSddl, nullptr);
    LocalFree(securityDescriptor);
    if (!converted || daclSddl == nullptr) {
        if (daclSddl != nullptr) LocalFree(daclSddl);
        SetError(errorMessage, L"无法序列化 APO DLL 的访问控制列表: " +
            std::to_wstring(GetLastError()));
        return false;
    }
    snapshot->fileDaclSddl = daclSddl;
    LocalFree(daclSddl);
    snapshot->fileExists = true;
    return true;
}

bool AddLocalServiceReadExecute(const std::wstring& currentDaclSddl,
    std::wstring* desiredDaclSddl, std::wstring* errorMessage) {
    if (desiredDaclSddl == nullptr) {
        SetError(errorMessage, L"APO DLL 访问权限输出为空。");
        return false;
    }
    PSECURITY_DESCRIPTOR currentDescriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            currentDaclSddl.c_str(), SDDL_REVISION_1,
            &currentDescriptor, nullptr) || currentDescriptor == nullptr) {
        SetError(errorMessage, L"APO DLL 当前访问控制列表格式无效: " +
            std::to_wstring(GetLastError()));
        return false;
    }
    PACL currentDacl = nullptr;
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    if (!GetSecurityDescriptorDacl(currentDescriptor, &daclPresent,
            &currentDacl, &daclDefaulted) || !daclPresent) {
        LocalFree(currentDescriptor);
        SetError(errorMessage, L"APO DLL 当前访问控制列表缺失。");
        return false;
    }

    SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
    PSID localServiceSid = nullptr;
    if (!AllocateAndInitializeSid(&authority, 1, SECURITY_LOCAL_SERVICE_RID,
            0, 0, 0, 0, 0, 0, 0, &localServiceSid)) {
        LocalFree(currentDescriptor);
        SetError(errorMessage, L"无法构造 LocalService 安全标识: " +
            std::to_wstring(GetLastError()));
        return false;
    }

    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    access.grfAccessMode = GRANT_ACCESS;
    access.grfInheritance = NO_INHERITANCE;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    access.Trustee.ptstrName = static_cast<LPWSTR>(localServiceSid);
    PACL desiredDacl = nullptr;
    const DWORD aclStatus = SetEntriesInAclW(1, &access, currentDacl,
        &desiredDacl);
    FreeSid(localServiceSid);
    if (aclStatus != ERROR_SUCCESS || desiredDacl == nullptr) {
        LocalFree(currentDescriptor);
        if (desiredDacl != nullptr) LocalFree(desiredDacl);
        SetError(errorMessage, L"无法为 AudioDG 配置 APO DLL 只读执行权限: " +
            std::to_wstring(aclStatus));
        return false;
    }

    SECURITY_DESCRIPTOR desiredDescriptor{};
    if (!InitializeSecurityDescriptor(&desiredDescriptor,
            SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&desiredDescriptor, TRUE, desiredDacl,
            FALSE)) {
        LocalFree(desiredDacl);
        LocalFree(currentDescriptor);
        SetError(errorMessage, L"无法构造 APO DLL 访问控制列表。");
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL currentControl = 0;
    DWORD revision = 0;
    constexpr SECURITY_DESCRIPTOR_CONTROL daclControlMask =
        SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED |
        SE_DACL_AUTO_INHERIT_REQ;
    if (!GetSecurityDescriptorControl(currentDescriptor, &currentControl,
            &revision) || !SetSecurityDescriptorControl(&desiredDescriptor,
            daclControlMask, currentControl & daclControlMask)) {
        LocalFree(desiredDacl);
        LocalFree(currentDescriptor);
        SetError(errorMessage, L"无法保留 APO DLL 原访问控制继承状态。");
        return false;
    }
    LPWSTR output = nullptr;
    const BOOL converted = ConvertSecurityDescriptorToStringSecurityDescriptorW(
        &desiredDescriptor, SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
        &output, nullptr);
    LocalFree(desiredDacl);
    LocalFree(currentDescriptor);
    if (!converted || output == nullptr) {
        if (output != nullptr) LocalFree(output);
        SetError(errorMessage, L"无法序列化 AudioDG APO DLL 访问权限: " +
            std::to_wstring(GetLastError()));
        return false;
    }
    *desiredDaclSddl = output;
    LocalFree(output);
    return true;
}

bool SetFileDacl(const std::wstring& path, const std::wstring& daclSddl,
    std::wstring* errorMessage) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            daclSddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr) ||
        descriptor == nullptr) {
        SetError(errorMessage, L"事务中的 APO DLL 访问权限格式无效: " +
            std::to_wstring(GetLastError()));
        return false;
    }
    PACL dacl = nullptr;
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    const bool descriptorValid =
        GetSecurityDescriptorDacl(descriptor, &daclPresent, &dacl,
            &daclDefaulted) && daclPresent &&
        GetSecurityDescriptorControl(descriptor, &control, &revision);
    if (!descriptorValid) {
        LocalFree(descriptor);
        SetError(errorMessage, L"事务中的 APO DLL 访问权限缺少有效 DACL。");
        return false;
    }
    SECURITY_INFORMATION securityInformation = DACL_SECURITY_INFORMATION;
    securityInformation |= (control & SE_DACL_PROTECTED) != 0
        ? PROTECTED_DACL_SECURITY_INFORMATION
        : UNPROTECTED_DACL_SECURITY_INFORMATION;
    const DWORD status = SetNamedSecurityInfoW(
        const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, securityInformation,
        nullptr, nullptr, dacl, nullptr);
    LocalFree(descriptor);
    if (status != ERROR_SUCCESS) {
        SetError(errorMessage, L"写入 APO DLL 访问权限失败: " +
            std::to_wstring(status));
        return false;
    }
    return true;
}

bool ApplyFileAccessOperation(
    const ApoGlobalInstallJournalOperation& operation,
    std::wstring* errorMessage) {
    ApoGlobalInstallOperationSnapshot current;
    if (!CaptureFile(operation, &current, errorMessage) ||
        !current.fileExists ||
        !SameName(current.fileSha256, operation.desiredFileSha256)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"APO DLL 文件在访问权限写入前发生变化，拒绝修改 ACL。";
        }
        return false;
    }
    if (SameApoGlobalInstallFileDacl(current.fileDaclSddl,
            operation.desiredFileDaclSddl)) return true;
    if (!SetFileDacl(operation.objectPath, operation.desiredFileDaclSddl,
            errorMessage)) {
        return false;
    }
    ApoGlobalInstallOperationSnapshot after;
    return CaptureFile(operation, &after, errorMessage) && after.fileExists &&
        SameName(after.fileSha256, operation.desiredFileSha256) &&
        SameApoGlobalInstallFileDacl(after.fileDaclSddl,
            operation.desiredFileDaclSddl);
}

bool SetRegistryValue(const ApoGlobalInstallJournalOperation& operation,
    std::wstring* errorMessage) {
    if (operation.desiredKeyExists) {
        HKEY key = nullptr;
        DWORD disposition = 0;
        const REGSAM access = KEY_QUERY_VALUE | KEY_SET_VALUE |
            KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY;
        const LSTATUS status = operation.expectedKeyExists
            ? RegOpenKeyExW(HKEY_LOCAL_MACHINE, operation.objectPath.c_str(),
                0, access, &key)
            : RegCreateKeyExW(HKEY_LOCAL_MACHINE, operation.objectPath.c_str(),
                0, nullptr, REG_OPTION_NON_VOLATILE, access, nullptr, &key,
                &disposition);
        if (status != ERROR_SUCCESS) {
            SetError(errorMessage, L"无法打开或创建事务目标注册表键: " +
                FormatRegistryStatus(status));
            return false;
        }
        struct KeyGuard final {
            HKEY value;
            ~KeyGuard() { if (value != nullptr) RegCloseKey(value); }
        } keyGuard{key};
        if (!operation.expectedKeyExists && disposition != REG_CREATED_NEW_KEY) {
            SetError(errorMessage, L"预期不存在的注册表键已被其他写入创建，拒绝继续。");
            return false;
        }
        if (!operation.expectedKeyExists) {
            DWORD subkeyCount = 0;
            DWORD valueCount = 0;
            const LSTATUS stateStatus = RegQueryInfoKeyW(key, nullptr, nullptr,
                nullptr, &subkeyCount, nullptr, nullptr, &valueCount, nullptr,
                nullptr, nullptr, nullptr);
            if (stateStatus != ERROR_SUCCESS || subkeyCount != 0 || valueCount != 0) {
                SetError(errorMessage,
                    L"新建注册表键已包含外部状态，拒绝写入 APO 注册值。");
                return false;
            }
        }
        ApoGlobalInstallOperationSnapshot current;
        if (!CaptureRegistryValueFromKey(key, operation, &current, errorMessage)) {
            return false;
        }
        const bool expectedValueMatches =
            operation.expectedValue.has_value() == current.registryValue.has_value() &&
            (!operation.expectedValue.has_value() ||
                (operation.expectedValue->type == current.registryValue->type &&
                    SameName(operation.expectedValue->name,
                        current.registryValue->name) &&
                    operation.expectedValue->data == current.registryValue->data));
        if ((!operation.expectedKeyExists && current.registryValue.has_value()) ||
            (operation.expectedKeyExists && !expectedValueMatches)) {
            SetError(errorMessage, L"注册表目标在同句柄写前复核时发生变化，拒绝覆盖。");
            return false;
        }
        if (operation.desiredValue.has_value()) {
            const auto& value = *operation.desiredValue;
            if (value.data.size() > kMaxRegistryData) {
                SetError(errorMessage, L"目标注册表数据超过大小限制。");
                return false;
            }
            const wchar_t* valueName = operation.valueName.empty()
                ? nullptr : operation.valueName.c_str();
            const LSTATUS writeStatus = RegSetValueExW(key, valueName, 0,
                value.type,
                value.data.empty() ? nullptr : value.data.data(),
                static_cast<DWORD>(value.data.size()));
            if (writeStatus != ERROR_SUCCESS) {
                SetError(errorMessage, L"写入事务目标注册表值失败: " +
                    FormatRegistryStatus(writeStatus));
                return false;
            }
        } else if (operation.expectedValue.has_value()) {
            const wchar_t* valueName = operation.valueName.empty()
                ? nullptr : operation.valueName.c_str();
            const LSTATUS deleteStatus = RegDeleteValueW(key, valueName);
            if (deleteStatus != ERROR_SUCCESS && deleteStatus != ERROR_FILE_NOT_FOUND) {
                SetError(errorMessage, L"删除事务目标注册表值失败: " +
                    FormatRegistryStatus(deleteStatus));
                return false;
            }
        }
        return true;
    }

    HKEY key = nullptr;
    const LSTATUS openStatus = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
        operation.objectPath.c_str(), 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_ENUMERATE_SUB_KEYS | DELETE |
            KEY_WOW64_64KEY,
        &key);
    if (openStatus == ERROR_FILE_NOT_FOUND || openStatus == ERROR_PATH_NOT_FOUND) {
        return true;
    }
    if (openStatus != ERROR_SUCCESS) {
        SetError(errorMessage, L"无法打开待移除的空注册表键: " +
            FormatRegistryStatus(openStatus));
        return false;
    }
    struct KeyGuard final {
        HKEY value;
        ~KeyGuard() { if (value != nullptr) RegCloseKey(value); }
    } keyGuard{key};
    ApoGlobalInstallOperationSnapshot current;
    if (!CaptureRegistryValueFromKey(key, operation, &current, errorMessage)) {
        return false;
    }
    const bool expectedValueMatches =
        operation.expectedValue.has_value() == current.registryValue.has_value() &&
        (!operation.expectedValue.has_value() ||
            (operation.expectedValue->type == current.registryValue->type &&
                SameName(operation.expectedValue->name,
                    current.registryValue->name) &&
                operation.expectedValue->data == current.registryValue->data));
    if (!operation.expectedKeyExists || !expectedValueMatches) {
        SetError(errorMessage, L"注册表目标在同句柄写前复核时发生变化，拒绝覆盖。");
        return false;
    }
    if (operation.expectedValue.has_value()) {
        const wchar_t* valueName = operation.valueName.empty()
            ? nullptr : operation.valueName.c_str();
        const LSTATUS deleteValueStatus = RegDeleteValueW(key, valueName);
        if (deleteValueStatus != ERROR_SUCCESS &&
            deleteValueStatus != ERROR_FILE_NOT_FOUND) {
            SetError(errorMessage, L"删除事务目标注册表值失败: " +
                FormatRegistryStatus(deleteValueStatus));
            return false;
        }
    }
    DWORD subkeyCount = 0;
    DWORD valueCount = 0;
    const LSTATUS queryStatus = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr,
        &subkeyCount, nullptr, nullptr, &valueCount, nullptr, nullptr, nullptr, nullptr);
    if (queryStatus != ERROR_SUCCESS || subkeyCount != 0 || valueCount != 0) {
        SetError(errorMessage, L"待移除注册表键非空或读取状态失败。");
        return false;
    }
    const LSTATUS deleteStatus = RegDeleteKeyExW(HKEY_LOCAL_MACHINE,
        operation.objectPath.c_str(), KEY_WOW64_64KEY, 0);
    if (deleteStatus != ERROR_SUCCESS && deleteStatus != ERROR_FILE_NOT_FOUND) {
        SetError(errorMessage, L"移除空注册表键失败: " +
            FormatRegistryStatus(deleteStatus));
        return false;
    }
    return true;
}

bool ApplyFileOperation(const ApoGlobalInstallJournalOperation& operation,
    const std::filesystem::path& sourceDllPath,
    std::wstring* errorMessage) {
    if (operation.desiredFileExists) {
        std::wstring sourceDigest;
        std::wstring signerName;
        std::wstring signerThumbprint;
        if (!VerifyAuthenticodeFileIdentity(sourceDllPath, &signerName,
                &signerThumbprint, &sourceDigest, errorMessage) ||
            !SameName(sourceDigest, operation.desiredFileSha256)) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                *errorMessage = L"签名 APO DLL 的摘要与事务记录不一致。";
            }
            return false;
        }
        if (!CopyFileW(sourceDllPath.c_str(), operation.objectPath.c_str(), TRUE)) {
            SetError(errorMessage, L"将 APO DLL 安置到受保护目录失败: " +
                std::to_wstring(GetLastError()));
            return false;
        }
        ApoGlobalInstallOperationSnapshot copied;
        if (!CaptureFile(operation, &copied, errorMessage) ||
            !copied.fileExists ||
            !SameName(copied.fileSha256, operation.desiredFileSha256)) {
            SetError(errorMessage, L"安置后的 APO DLL 摘要未通过回读校验。");
            return false;
        }
        std::wstring installedSigner;
        std::wstring installedThumbprint;
        std::wstring installedDigest;
        if (!VerifyAuthenticodeFileIdentity(operation.objectPath,
                &installedSigner, &installedThumbprint, &installedDigest,
                errorMessage) ||
            !SameName(installedThumbprint, signerThumbprint) ||
            !SameName(installedDigest, operation.desiredFileSha256)) {
            SetError(errorMessage, L"安置后的 APO DLL 签名身份或摘要与源文件不一致。");
            return false;
        }
        return true;
    }
    if (!DeleteFileW(operation.objectPath.c_str())) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return true;
        SetError(errorMessage, L"移除本产品 APO DLL 失败，文件可能仍被使用: " +
            std::to_wstring(error));
        return false;
    }
    return true;
}

}  // namespace

bool ReadSystemGainApoGlobalRegistrationValues(
    const std::filesystem::path& sourceDllPath,
    const std::filesystem::path& targetDllPath,
    std::vector<ApoGlobalRegistrationValue>* values,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (values == nullptr || sourceDllPath.empty() || targetDllPath.empty()) {
        SetError(errorMessage, L"APO 注册信息读取参数无效。");
        return false;
    }
    values->clear();
    HMODULE module = LoadLibraryExW(sourceDllPath.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr) {
        SetError(errorMessage, L"无法载入已核验的 APO DLL 读取注册信息: " +
            std::to_wstring(GetLastError()));
        return false;
    }
    struct ModuleGuard final {
        HMODULE value;
        ~ModuleGuard() { if (value != nullptr) FreeLibrary(value); }
    } moduleGuard{module};
    using DllGetClassObjectFunction = HRESULT (STDAPICALLTYPE *)(
        REFCLSID, REFIID, void**);
    const auto getClassObject = reinterpret_cast<DllGetClassObjectFunction>(
        GetProcAddress(module, "DllGetClassObject"));
    if (getClassObject == nullptr) {
        SetError(errorMessage, L"已核验 APO DLL 未导出 DllGetClassObject。");
        return false;
    }
    IClassFactory* factory = nullptr;
    HRESULT result = getClassObject(CLSID_SystemGainApo, __uuidof(IClassFactory),
        reinterpret_cast<void**>(&factory));
    if (FAILED(result) || factory == nullptr) {
        SetError(errorMessage, L"传统 APO CLSID 无法创建类工厂: " +
            FormatHresult(result));
        return false;
    }
    struct UnknownGuard final {
        IUnknown* value;
        ~UnknownGuard() { if (value != nullptr) value->Release(); }
    } factoryGuard{factory};

    IAudioProcessingObject* apo = nullptr;
    result = factory->CreateInstance(nullptr, __uuidof(IAudioProcessingObject),
        reinterpret_cast<void**>(&apo));
    if (FAILED(result) || apo == nullptr) {
        SetError(errorMessage, L"无法创建传统系统增益 APO 对象: " +
            FormatHresult(result));
        return false;
    }
    UnknownGuard apoGuard{apo};
    APO_REG_PROPERTIES* properties = nullptr;
    result = apo->GetRegistrationProperties(&properties);
    if (FAILED(result) || properties == nullptr) {
        if (properties != nullptr) CoTaskMemFree(properties);
        SetError(errorMessage, L"APO 未返回有效注册属性: " + FormatHresult(result));
        return false;
    }
    struct PropertiesGuard final {
        APO_REG_PROPERTIES* value;
        ~PropertiesGuard() { if (value != nullptr) CoTaskMemFree(value); }
    } propertiesGuard{properties};
    const std::wstring friendlyName = BoundedString(
        properties->szFriendlyName, std::size(properties->szFriendlyName));
    const std::wstring copyright = BoundedString(
        properties->szCopyrightInfo, std::size(properties->szCopyrightInfo));
    if (properties->clsid != CLSID_SystemGainApo || friendlyName.empty() ||
        copyright.empty() || properties->u32NumAPOInterfaces != 1 ||
        properties->iidAPOInterfaceList == nullptr ||
        properties->u32MaxInstances == 0 ||
        properties->u32MinInputConnections > properties->u32MaxInputConnections ||
        properties->u32MinOutputConnections > properties->u32MaxOutputConnections) {
        SetError(errorMessage, L"APO 返回的传统注册属性与产品/接口约束不匹配。");
        return false;
    }
    std::array<wchar_t, 40> interfaceName{};
    if (StringFromGUID2(properties->iidAPOInterfaceList[0], interfaceName.data(),
            static_cast<int>(interfaceName.size())) == 0) {
        SetError(errorMessage, L"无法格式化 APO 接口 IID。");
        return false;
    }

    const std::wstring classPath = std::wstring(kComClsidPath) + kLegacyClsid;
    const std::wstring inprocPath = classPath + L"\\InProcServer32";
    const std::wstring audioPath = std::wstring(kAudioEnginePath) + kLegacyClsid;
    const std::wstring targetPath = targetDllPath.native();
    std::vector<ApoGlobalRegistrationValue> prepared;
    const auto addString = [&prepared, errorMessage](const std::wstring& path,
        std::wstring name, std::wstring_view text) {
        ApoGlobalRegistrationValue entry;
        entry.keyPath = path;
        if (!MakeStringValue(std::move(name), text, &entry.value, errorMessage)) {
            return false;
        }
        prepared.push_back(std::move(entry));
        return true;
    };
    const auto addDword = [&prepared](const std::wstring& path,
        std::wstring name, std::uint32_t number) {
        ApoGlobalRegistrationValue entry;
        entry.keyPath = path;
        if (!MakeDwordValue(std::move(name), number, &entry.value)) return false;
        prepared.push_back(std::move(entry));
        return true;
    };
    if (!addString(classPath, L"", friendlyName) ||
        !addString(inprocPath, L"", targetPath) ||
        !addString(inprocPath, L"ThreadingModel", L"Both") ||
        !addString(audioPath, L"FriendlyName", friendlyName) ||
        !addString(audioPath, L"Copyright", copyright) ||
        !addDword(audioPath, L"MajorVersion", properties->u32MajorVersion) ||
        !addDword(audioPath, L"MinorVersion", properties->u32MinorVersion) ||
        !addDword(audioPath, L"Flags", static_cast<std::uint32_t>(properties->Flags)) ||
        !addDword(audioPath, L"MinInputConnections", properties->u32MinInputConnections) ||
        !addDword(audioPath, L"MaxInputConnections", properties->u32MaxInputConnections) ||
        !addDword(audioPath, L"MinOutputConnections", properties->u32MinOutputConnections) ||
        !addDword(audioPath, L"MaxOutputConnections", properties->u32MaxOutputConnections) ||
        !addDword(audioPath, L"MaxInstances", properties->u32MaxInstances) ||
        !addDword(audioPath, L"NumAPOInterfaces", properties->u32NumAPOInterfaces) ||
        !addString(audioPath, L"APOInterface0", interfaceName.data())) {
        return false;
    }
    *values = std::move(prepared);
    return true;
}

bool VerifyAuthenticodeFileIdentity(const std::filesystem::path& path,
    std::wstring* signerName, std::wstring* signerThumbprint,
    std::wstring* sha256, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (signerName == nullptr || signerThumbprint == nullptr || sha256 == nullptr ||
        path.empty()) {
        SetError(errorMessage, L"APO DLL 签名验证参数无效。");
        return false;
    }
    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = path.c_str();
    WINTRUST_DATA trustData{};
    trustData.cbStruct = sizeof(trustData);
    trustData.dwUIChoice = WTD_UI_NONE;
    trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
    trustData.dwUnionChoice = WTD_CHOICE_FILE;
    trustData.pFile = &fileInfo;
    trustData.dwStateAction = WTD_STATEACTION_VERIFY;
    trustData.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG trustStatus = WinVerifyTrust(nullptr, &action, &trustData);
    if (trustStatus != ERROR_SUCCESS) {
        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &action, &trustData);
        SetError(errorMessage, L"APO DLL 的 Authenticode 签名未通过系统信任校验: " +
            std::to_wstring(static_cast<unsigned long>(trustStatus)));
        return false;
    }
    CRYPT_PROVIDER_DATA* providerData =
        WTHelperProvDataFromStateData(trustData.hWVTStateData);
    CRYPT_PROVIDER_SGNR* providerSigner =
        providerData != nullptr
            ? WTHelperGetProvSignerFromChain(providerData, 0, FALSE, 0)
            : nullptr;
    CRYPT_PROVIDER_CERT* providerCert = providerSigner != nullptr
        ? WTHelperGetProvCertFromChain(providerSigner, 0)
        : nullptr;
    PCCERT_CONTEXT certificate = providerCert != nullptr
        ? providerCert->pCert : nullptr;
    if (certificate == nullptr) {
        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &action, &trustData);
        SetError(errorMessage, L"APO DLL 签名有效，但无法读取其签名者证书。");
        return false;
    }
    const DWORD nameLength = CertGetNameStringW(certificate,
        CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, nullptr, 0);
    std::vector<wchar_t> name(nameLength == 0 ? 1 : nameLength);
    if (nameLength == 0 || CertGetNameStringW(certificate,
            CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name.data(), nameLength) == 0) {
        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &action, &trustData);
        SetError(errorMessage, L"无法读取 APO DLL 签名者名称。");
        return false;
    }
    DWORD thumbprintLength = 0;
    if (!CertGetCertificateContextProperty(certificate, CERT_SHA256_HASH_PROP_ID,
            nullptr, &thumbprintLength) || thumbprintLength == 0 ||
        thumbprintLength > 64) {
        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &action, &trustData);
        SetError(errorMessage, L"无法读取 APO DLL 签名者 SHA-256 指纹。");
        return false;
    }
    std::vector<BYTE> thumbprint(thumbprintLength);
    if (!CertGetCertificateContextProperty(certificate, CERT_SHA256_HASH_PROP_ID,
            thumbprint.data(), &thumbprintLength)) {
        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust(nullptr, &action, &trustData);
        SetError(errorMessage, L"读取 APO DLL 签名者 SHA-256 指纹失败。");
        return false;
    }
    trustData.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &trustData);
    *signerName = name.data();
    *signerThumbprint = Hex(thumbprint.data(), thumbprintLength);
    return ReadApoDriverFileSha256(path, sha256, errorMessage);
}

bool CaptureApoGlobalInstallOperationSnapshot(
    const ApoGlobalInstallJournalOperation& operation,
    ApoGlobalInstallOperationSnapshot* snapshot,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (snapshot == nullptr || operation.objectPath.empty()) {
        SetError(errorMessage, L"APO 事务操作或快照输出无效。");
        return false;
    }
    *snapshot = {};
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        return CaptureRegistryValue(operation, snapshot, errorMessage);
    }
    return CaptureFile(operation, snapshot, errorMessage);
}

bool PrepareApoDllFileAccessOperation(
    ApoGlobalInstallJournalOperation* operation,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (operation == nullptr ||
        operation->kind != ApoGlobalInstallOperationKind::ApoDllFileAccess ||
        !operation->expectedFileExists || !operation->desiredFileExists ||
        !SameName(operation->expectedFileSha256,
            operation->desiredFileSha256)) {
        SetError(errorMessage, L"APO DLL 服务访问权限操作字段无效。");
        return false;
    }
    ApoGlobalInstallOperationSnapshot current;
    if (!CaptureFile(*operation, &current, errorMessage) ||
        !current.fileExists ||
        !SameName(current.fileSha256, operation->desiredFileSha256)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"APO DLL 文件缺失或摘要已变化，不能准备 AudioDG 访问权限。";
        }
        return false;
    }
    operation->expectedFileDaclSddl = current.fileDaclSddl;
    if (!AddLocalServiceReadExecute(current.fileDaclSddl,
            &operation->desiredFileDaclSddl, errorMessage)) {
        operation->expectedFileDaclSddl.clear();
        return false;
    }
    return true;
}

bool ApplyApoGlobalInstallOperationIfExpected(
    const ApoGlobalInstallJournalOperation& operation,
    const std::filesystem::path& sourceDllPath,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (operation.state != ApoGlobalInstallOperationState::IntentDurable) {
        SetError(errorMessage, L"系统写入要求事务意图已持久化。");
        return false;
    }
    ApoGlobalInstallOperationSnapshot current;
    if (!CaptureApoGlobalInstallOperationSnapshot(operation, &current,
            errorMessage) || !OperationMatchesExpected(operation, current)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"写入前系统状态与传统 APO 事务快照不一致，拒绝覆盖。";
        }
        return false;
    }
    if (OperationMatchesDesired(operation, current)) return true;
    bool applied = false;
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        applied = SetRegistryValue(operation, errorMessage);
    } else if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFile) {
        applied = ApplyFileOperation(operation, sourceDllPath, errorMessage);
    } else {
        applied = ApplyFileAccessOperation(operation, errorMessage);
    }
    if (!applied) return false;
    ApoGlobalInstallOperationSnapshot after;
    if (!CaptureApoGlobalInstallOperationSnapshot(operation, &after, errorMessage) ||
        !OperationMatchesDesired(operation, after)) {
        SetError(errorMessage, L"传统 APO 操作写入后的读回状态不匹配。");
        return false;
    }
    return true;
}

}  // namespace meeting_audio
