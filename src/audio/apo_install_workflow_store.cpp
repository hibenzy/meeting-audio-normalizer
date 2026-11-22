#include "meeting_audio/apo_install_workflow_store.h"

#include "meeting_audio/apo_component_preflight.h"

#include <Windows.h>

#include <algorithm>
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

}  // namespace meeting_audio
