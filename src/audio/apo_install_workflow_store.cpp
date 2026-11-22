#include "meeting_audio/apo_install_workflow_store.h"

#include "meeting_audio/apo_component_preflight.h"

#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <utility>

namespace meeting_audio {
namespace {

bool SameName(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size() ||
        left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

void SetError(std::wstring* errorMessage, std::wstring message) {
    if (errorMessage != nullptr) *errorMessage = std::move(message);
}

bool DirectoryExists(const std::filesystem::path& directory,
    std::wstring* errorMessage) {
    std::error_code error;
    if (directory.empty() || !std::filesystem::is_directory(directory, error) || error) {
        SetError(errorMessage, L"APO 事务日志目录必须预先创建并可访问");
        return false;
    }
    return true;
}

bool HasExactMachineOnlyDacl(PACL dacl) {
    if (dacl == nullptr || dacl->AceCount != 2) return false;
    alignas(DWORD) std::array<BYTE, SECURITY_MAX_SID_SIZE> systemSid{};
    DWORD systemSidSize = static_cast<DWORD>(systemSid.size());
    if (!CreateWellKnownSid(WinLocalSystemSid, nullptr, systemSid.data(),
            &systemSidSize)) return false;
    alignas(DWORD) std::array<BYTE, SECURITY_MAX_SID_SIZE> administratorsSid{};
    DWORD administratorsSidSize = static_cast<DWORD>(administratorsSid.size());
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr,
            administratorsSid.data(), &administratorsSidSize)) return false;

    bool hasSystem = false;
    bool hasAdministrators = false;
    for (DWORD index = 0; index < dacl->AceCount; ++index) {
        LPVOID rawAce = nullptr;
        if (!GetAce(dacl, index, &rawAce) || rawAce == nullptr) return false;
        const auto* header = static_cast<const ACE_HEADER*>(rawAce);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE ||
            header->AceFlags != (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)) {
            return false;
        }
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(rawAce);
        PSID sid = reinterpret_cast<PSID>(&ace->SidStart);
        if (ace->Mask != FILE_ALL_ACCESS) return false;
        if (EqualSid(systemSid.data(), sid)) {
            hasSystem = true;
        } else if (EqualSid(administratorsSid.data(), sid)) {
            hasAdministrators = true;
        } else {
            return false;
        }
    }
    return hasSystem && hasAdministrators;
}

bool VerifyMachineOnlyStorageDirectory(const std::filesystem::path& directory,
    std::wstring* errorMessage) {
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        SetError(errorMessage, L"APO 事务存储路径不是普通目录或无法读取");
        return false;
    }
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD securityResult = GetNamedSecurityInfoW(
        const_cast<LPWSTR>(directory.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &descriptor);
    if (securityResult != ERROR_SUCCESS || descriptor == nullptr) {
        if (descriptor != nullptr) LocalFree(descriptor);
        SetError(errorMessage, L"无法读取 APO 事务存储目录 DACL");
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    const bool protectedDacl = GetSecurityDescriptorControl(
        descriptor, &control, &revision) &&
        (control & SE_DACL_PROTECTED) != 0 &&
        revision == SECURITY_DESCRIPTOR_REVISION;
    const bool allowed = protectedDacl && HasExactMachineOnlyDacl(dacl);
    LocalFree(descriptor);
    if (!allowed) {
        SetError(errorMessage,
            L"APO 事务存储目录 DACL 必须只授予 LocalSystem 与 Administrators");
    }
    return allowed;
}

bool GuidToken(const std::wstring& value, std::wstring* token) {
    if (token == nullptr || (value.size() != 36 && value.size() != 38)) return false;
    if (value.size() == 38 && (value.front() != L'{' || value.back() != L'}')) {
        return false;
    }
    const std::wstring terminated(value);
    GUID guid{};
    if (CLSIDFromString(terminated.c_str(), &guid) != S_OK) return false;
    wchar_t formatted[39]{};
    if (StringFromGUID2(guid, formatted, static_cast<int>(std::size(formatted))) !=
        static_cast<int>(std::size(formatted))) {
        return false;
    }
    *token = std::wstring(formatted + 1, formatted + 37);
    return true;
}

bool FindUniqueTarget(const ApoPnpProvisionJournal& pnpJournal,
    const ApoInstallJournal& endpointJournal,
    const ApoPnpProvisionTarget** target) {
    if (target == nullptr) return false;
    *target = nullptr;
    for (const auto& candidate : pnpJournal.targets) {
        if (!SameName(candidate.endpointGuid, endpointJournal.endpointGuid)) continue;
        if (*target != nullptr) return false;
        *target = &candidate;
    }
    return *target != nullptr;
}

bool ValidateLinkedEndpointJournal(const ApoPnpProvisionJournal& pnpJournal,
    const ApoInstallJournal& endpointJournal, bool newJournal,
    std::wstring* errorMessage) {
    std::wstring validationError;
    const ApoPnpProvisionTarget* target = nullptr;
    if (!ValidateApoPnpProvisionJournal(pnpJournal, &validationError) ||
        !ValidateApoInstallJournal(endpointJournal, &validationError) ||
        !FindUniqueTarget(pnpJournal, endpointJournal, &target) || target == nullptr ||
        !SameName(endpointJournal.relatedTransactionId, pnpJournal.transactionId) ||
        !SameName(endpointJournal.endpointId, target->endpointId) ||
        !SameName(endpointJournal.endpointGuid, target->endpointGuid) ||
        !SameName(endpointJournal.endpointInstanceId, target->endpointInstanceId) ||
        !SameName(endpointJournal.parentInstanceId, target->parentInstanceId) ||
        !SameName(endpointJournal.parentInstanceId, pnpJournal.parentInstanceId) ||
        endpointJournal.osBuild != pnpJournal.osBuild ||
        !SameName(endpointJournal.packageInfName, pnpJournal.componentPackage.infName) ||
        !SameName(endpointJournal.packageSha256, pnpJournal.componentPackage.infSha256) ||
        !SameName(endpointJournal.catalogSha256,
            pnpJournal.componentPackage.catalogSha256) ||
        !SameName(endpointJournal.componentHardwareId,
            kSystemGainApoComponentHardwareId) ||
        (newJournal && (pnpJournal.phase != ApoPnpProvisionPhase::ComponentReady ||
            endpointJournal.phase != ApoInstallJournalPhase::Prepared ||
            std::any_of(endpointJournal.operations.begin(),
                endpointJournal.operations.end(), [](const auto& operation) {
                    return operation.state != ApoInstallJournalOperationState::Planned;
                }))) ||
        (!newJournal && pnpJournal.phase != ApoPnpProvisionPhase::ComponentReady)) {
        SetError(errorMessage, validationError.empty()
            ? L"端点日志未绑定到同一父设备事务、目标端点或组件包身份"
            : L"端点日志校验失败: " + validationError);
        return false;
    }
    return true;
}

}  // namespace

bool CreateOrVerifyApoInstallWorkflowStorageDirectory(
    const std::filesystem::path& directory,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (directory.empty() || !directory.is_absolute() ||
        directory.parent_path().empty()) {
        SetError(errorMessage, L"APO 事务目录必须是绝对路径且其父目录必须存在");
        return false;
    }
    std::error_code parentError;
    if (!std::filesystem::is_directory(directory.parent_path(), parentError) ||
        parentError) {
        SetError(errorMessage, L"APO 事务目录的父目录必须预先存在且可访问");
        return false;
    }

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    constexpr wchar_t kStorageSddl[] =
        L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            kStorageSddl, SDDL_REVISION_1, &descriptor, nullptr)) {
        SetError(errorMessage, L"无法构造 APO 事务目录安全描述符");
        return false;
    }
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.lpSecurityDescriptor = descriptor;
    const BOOL created = CreateDirectoryW(directory.c_str(), &attributes);
    const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
    LocalFree(descriptor);
    if (!created && createError != ERROR_ALREADY_EXISTS &&
        createError != ERROR_FILE_EXISTS) {
        SetError(errorMessage, L"无法创建 APO 事务存储目录");
        return false;
    }
    return VerifyMachineOnlyStorageDirectory(directory, errorMessage);
}

bool BuildApoInstallWorkflowPnpJournalPath(
    const std::filesystem::path& storageDirectory,
    const std::wstring& transactionId,
    std::filesystem::path* path,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (path == nullptr || !DirectoryExists(storageDirectory, errorMessage)) return false;
    std::wstring token;
    if (!GuidToken(transactionId, &token)) {
        SetError(errorMessage, L"父设备事务 ID 必须是有效 GUID");
        return false;
    }
    *path = storageDirectory / (L"pnp-" + token + L".apo-journal");
    return true;
}

bool BuildApoInstallWorkflowEndpointJournalPath(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    std::filesystem::path* path,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (path == nullptr || !DirectoryExists(storageDirectory, errorMessage)) return false;
    std::wstring parentToken;
    std::wstring endpointToken;
    if (!GuidToken(relatedTransactionId, &parentToken) ||
        !GuidToken(endpointGuid, &endpointToken)) {
        SetError(errorMessage, L"父事务 ID 与端点 GUID 必须是有效 GUID");
        return false;
    }
    *path = storageDirectory /
        (L"endpoint-" + parentToken + L"-" + endpointToken + L".apo-journal");
    return true;
}

bool SaveApoInstallWorkflowPnpJournal(
    const std::filesystem::path& storageDirectory,
    const ApoPnpProvisionJournal& journal,
    std::filesystem::path* savedPath,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (savedPath == nullptr || !ValidateApoPnpProvisionJournal(journal, errorMessage) ||
        !DirectoryExists(storageDirectory, errorMessage)) return false;
    if (journal.phase != ApoPnpProvisionPhase::Prepared &&
        journal.phase != ApoPnpProvisionPhase::ComponentReady) {
        SetError(errorMessage, L"新建父设备日志只能处于 Prepared 或 ComponentReady 阶段");
        return false;
    }
    std::filesystem::path path;
    if (!BuildApoInstallWorkflowPnpJournalPath(storageDirectory,
            journal.transactionId, &path, errorMessage)) return false;
    std::error_code error;
    if (std::filesystem::exists(path, error) || error) {
        SetError(errorMessage, L"父设备事务日志已存在或无法检查；请加载日志恢复，不得重建覆盖");
        return false;
    }
    if (!SaveApoPnpProvisionJournal(path.wstring(), journal, errorMessage)) return false;
    *savedPath = std::move(path);
    return true;
}

bool SaveApoInstallWorkflowEndpointJournal(
    const std::filesystem::path& storageDirectory,
    const ApoPnpProvisionJournal& pnpJournal,
    const ApoInstallJournal& endpointJournal,
    std::filesystem::path* savedPath,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (savedPath == nullptr || !DirectoryExists(storageDirectory, errorMessage) ||
        !ValidateLinkedEndpointJournal(pnpJournal, endpointJournal, true,
            errorMessage)) return false;
    std::filesystem::path path;
    if (!BuildApoInstallWorkflowEndpointJournalPath(storageDirectory,
            pnpJournal.transactionId, endpointJournal.endpointGuid,
            &path, errorMessage)) return false;
    std::error_code error;
    if (std::filesystem::exists(path, error) || error) {
        SetError(errorMessage, L"端点事务日志已存在或无法检查；请加载日志恢复，不得重建覆盖");
        return false;
    }
    if (!SaveApoInstallJournal(path.wstring(), endpointJournal, errorMessage)) return false;
    *savedPath = std::move(path);
    return true;
}

bool LoadApoInstallWorkflowJournalSet(
    const std::filesystem::path& storageDirectory,
    const std::wstring& transactionId,
    ApoInstallWorkflowJournalSet* journalSet,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journalSet == nullptr || !DirectoryExists(storageDirectory, errorMessage)) {
        return false;
    }
    std::filesystem::path pnpPath;
    if (!BuildApoInstallWorkflowPnpJournalPath(storageDirectory,
            transactionId, &pnpPath, errorMessage)) return false;
    ApoInstallWorkflowJournalSet candidate;
    candidate.pnpJournalPath = pnpPath;
    if (!LoadApoPnpProvisionJournal(pnpPath.wstring(), &candidate.pnpJournal,
            errorMessage) ||
        !SameName(candidate.pnpJournal.transactionId, transactionId)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"已加载的父设备事务 ID 与请求不一致";
        }
        return false;
    }

    for (const auto& target : candidate.pnpJournal.targets) {
        std::filesystem::path endpointPath;
        if (!BuildApoInstallWorkflowEndpointJournalPath(storageDirectory,
                candidate.pnpJournal.transactionId, target.endpointGuid,
                &endpointPath, errorMessage)) return false;
        std::error_code error;
        if (!std::filesystem::exists(endpointPath, error)) {
            if (error) {
                SetError(errorMessage, L"无法检查逐端点事务日志");
                return false;
            }
            continue;
        }
        ApoInstallWorkflowStoredEndpointJournal stored;
        stored.path = endpointPath;
        if (!LoadApoInstallJournal(endpointPath.wstring(), &stored.journal,
                errorMessage) ||
            !ValidateLinkedEndpointJournal(candidate.pnpJournal,
                stored.journal, false, errorMessage)) return false;
        candidate.endpointJournals.push_back(std::move(stored));
    }
    *journalSet = std::move(candidate);
    return true;
}

ApoInstallWorkflowResult ExecuteNextApoInstallWorkflowJournalSetStep(
    ApoInstallWorkflowJournalSet* journalSet,
    ApoPnpProvisionDeviceStore& pnpDeviceStore,
    std::span<const ApoInstallWorkflowEndpointStoreBinding> endpointDeviceStores) {
    if (journalSet == nullptr || journalSet->pnpJournalPath.empty()) {
        return {ApoInstallWorkflowStatus::Blocked,
            L"已载入的 APO 父设备事务或日志路径为空"};
    }

    for (std::size_t index = 0; index < endpointDeviceStores.size(); ++index) {
        if (endpointDeviceStores[index].endpointGuid.empty()) {
            return {ApoInstallWorkflowStatus::Blocked,
                L"端点设备适配器绑定缺少 endpoint GUID"};
        }
        for (std::size_t previous = 0; previous < index; ++previous) {
            if (SameName(endpointDeviceStores[index].endpointGuid,
                    endpointDeviceStores[previous].endpointGuid)) {
                return {ApoInstallWorkflowStatus::Blocked,
                    L"同一 endpoint GUID 提供了多个设备适配器"};
            }
        }
    }

    std::vector<ApoInstallWorkflowEndpointTransaction> transactions;
    transactions.reserve(journalSet->endpointJournals.size());
    for (auto& stored : journalSet->endpointJournals) {
        const ApoInstallWorkflowEndpointStoreBinding* binding = nullptr;
        for (const auto& candidate : endpointDeviceStores) {
            if (!SameName(candidate.endpointGuid, stored.journal.endpointGuid)) continue;
            binding = &candidate;
            break;
        }
        if (binding == nullptr || binding->deviceStore == nullptr) {
            return {ApoInstallWorkflowStatus::Pending,
                L"等待所选端点重新连接或创建其设备适配器"};
        }
        transactions.push_back({stored.path.wstring(), &stored.journal,
            binding->deviceStore});
    }

    return ExecuteNextApoInstallWorkflowStep(journalSet->pnpJournalPath.wstring(),
        &journalSet->pnpJournal, pnpDeviceStore, transactions);
}

}  // namespace meeting_audio
