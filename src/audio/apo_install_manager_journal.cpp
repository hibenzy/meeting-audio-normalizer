#include "meeting_audio/apo_install_manager_journal.h"

#include "meeting_audio/apo_install_workflow_store.h"

#include <Windows.h>

#include <algorithm>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace meeting_audio {
namespace {

bool SameName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size() ||
        left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool GuidToken(std::wstring_view canonicalGuid, std::wstring* token) {
    if (token == nullptr || canonicalGuid.size() != 38 ||
        canonicalGuid.front() != L'{' || canonicalGuid.back() != L'}') {
        return false;
    }
    const std::wstring terminated(canonicalGuid);
    GUID guid{};
    if (CLSIDFromString(terminated.c_str(), &guid) != S_OK) return false;
    wchar_t formatted[39]{};
    if (StringFromGUID2(guid, formatted, 39) != 39) {
        return false;
    }
    token->assign(formatted + 1, formatted + 37);
    return true;
}

bool IsEndpointJournalForGuid(const std::filesystem::path& path,
    std::wstring_view endpointToken) {
    const std::wstring name = path.filename().wstring();
    constexpr std::wstring_view prefix = L"endpoint-";
    constexpr std::wstring_view suffix = L".apo-journal";
    if (name.size() != prefix.size() + 36 + 1 + endpointToken.size() + suffix.size() ||
        !std::wstring_view(name).starts_with(prefix) ||
        !std::wstring_view(name).ends_with(suffix)) {
        return false;
    }
    const std::size_t tokenStart = name.size() - suffix.size() - endpointToken.size();
    return tokenStart > 0 && name[tokenStart - 1] == L'-' &&
        SameName(std::wstring_view(name).substr(tokenStart, endpointToken.size()),
            endpointToken);
}

}  // namespace

bool FindExistingApoInstallRestoreJournal(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    ApoInstallJournal* restoreJournal,
    bool* found,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (restoreJournal == nullptr || found == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"恢复日志查找输出为空";
        return false;
    }
    *found = false;
    std::error_code iterationError;
    std::filesystem::directory_iterator entry(storageDirectory, iterationError);
    const std::filesystem::directory_iterator end;
    if (iterationError) {
        if (errorMessage != nullptr) *errorMessage = L"无法枚举恢复事务日志";
        return false;
    }
    std::size_t inspected = 0;
    for (; entry != end; entry.increment(iterationError)) {
        if (iterationError) {
            if (errorMessage != nullptr) *errorMessage = L"枚举恢复事务日志时发生文件系统错误";
            return false;
        }
        const std::wstring name = entry->path().filename().wstring();
        if (!std::wstring_view(name).starts_with(L"restore-") ||
            !std::wstring_view(name).ends_with(L".apo-journal")) continue;
        if (++inspected > 4096) {
            if (errorMessage != nullptr) *errorMessage = L"恢复事务日志数量超过安全上限";
            return false;
        }
        ApoInstallJournal candidate;
        if (!LoadApoInstallJournal(entry->path().wstring(), &candidate, errorMessage)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"受保护恢复事务日志损坏或无法读取: " + *errorMessage;
            }
            return false;
        }
        if (!SameName(name,
                L"restore-" + candidate.transactionId + L".apo-journal")) {
            if (errorMessage != nullptr) *errorMessage = L"恢复日志文件名与事务 GUID 不一致";
            return false;
        }
        if (!SameName(candidate.relatedTransactionId, relatedTransactionId) ||
            !SameName(candidate.endpointGuid, endpointGuid)) continue;
        if (*found) {
            if (errorMessage != nullptr) {
                *errorMessage = L"该安装事务存在多个恢复日志，已拒绝新建恢复";
            }
            return false;
        }
        *found = true;
        *restoreJournal = std::move(candidate);
    }
    if (iterationError) {
        if (errorMessage != nullptr) *errorMessage = L"枚举恢复事务日志时发生文件系统错误";
        return false;
    }
    return true;
}

bool FindCompletedApoInstallForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid,
    ApoInstallJournal* installation,
    bool* alreadyRestored,
    std::wstring* errorMessage,
    bool* noInstallationFound) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (noInstallationFound != nullptr) *noInstallationFound = false;
    if (installation == nullptr || alreadyRestored == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"恢复目标输出为空";
        return false;
    }
    *alreadyRestored = false;
    std::wstring endpointToken;
    if (!GuidToken(endpointGuid, &endpointToken)) {
        if (errorMessage != nullptr) *errorMessage = L"恢复端点 GUID 无效";
        return false;
    }

    std::error_code iterationError;
    std::filesystem::directory_iterator entry(storageDirectory, iterationError);
    const std::filesystem::directory_iterator end;
    if (iterationError) {
        if (errorMessage != nullptr) *errorMessage = L"无法枚举受保护的端点事务日志";
        return false;
    }
    std::size_t inspected = 0;
    bool found = false;
    bool completedRestoreFound = false;
    std::optional<std::filesystem::file_time_type> latestRestoreWriteTime;
    ApoInstallJournal latestRestoredInstallation;
    for (; entry != end; entry.increment(iterationError)) {
        if (iterationError) {
            if (errorMessage != nullptr) *errorMessage = L"枚举端点事务日志时发生文件系统错误";
            return false;
        }
        if (!IsEndpointJournalForGuid(entry->path(), endpointToken)) continue;
        if (++inspected > 64) {
            if (errorMessage != nullptr) *errorMessage = L"同一端点存在过多事务记录，已拒绝恢复";
            return false;
        }

        ApoInstallJournal candidate;
        if (!LoadApoInstallJournal(entry->path().wstring(), &candidate, errorMessage)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"端点恢复日志损坏或无法读取: " + *errorMessage;
            }
            return false;
        }
        if (!SameName(candidate.endpointGuid, endpointGuid)) {
            if (errorMessage != nullptr) *errorMessage = L"端点日志文件名与其记录的 GUID 不一致";
            return false;
        }
        if (candidate.phase == ApoInstallJournalPhase::Restored) continue;
        // Prepared endpoint journals are validated as all-Planned, so they
        // have not written FxProperties. Do not let an abandoned plan shadow
        // a later completed installation for the same endpoint.
        if (candidate.phase == ApoInstallJournalPhase::Prepared) continue;
        if (candidate.phase != ApoInstallJournalPhase::AppliedPendingValidation) {
            if (errorMessage != nullptr) {
                *errorMessage = L"目标端点存在未完成或冲突的安装事务（端点事务 " +
                    candidate.transactionId + L"，父事务 " +
                    candidate.relatedTransactionId + L"，阶段 " +
                    std::to_wstring(static_cast<std::uint32_t>(candidate.phase)) +
                    L"）；请先用 --resume " + candidate.relatedTransactionId +
                    L" 处理其父事务";
            }
            return false;
        }
        ApoInstallWorkflowJournalSet candidateWorkflow;
        if (!LoadApoInstallWorkflowJournalSet(storageDirectory,
                candidate.relatedTransactionId, &candidateWorkflow, errorMessage) ||
            candidateWorkflow.pnpJournal.phase != ApoPnpProvisionPhase::ComponentReady) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                *errorMessage = L"目标 APO 组件父事务未处于已就绪状态";
            }
            return false;
        }
        const auto linked = std::find_if(candidateWorkflow.endpointJournals.begin(),
            candidateWorkflow.endpointJournals.end(), [&candidate](const auto& stored) {
                return SameName(stored.journal.transactionId, candidate.transactionId) &&
                    SameName(stored.journal.endpointGuid, candidate.endpointGuid);
            });
        if (linked == candidateWorkflow.endpointJournals.end()) {
            if (errorMessage != nullptr) *errorMessage = L"无法将安装日志绑定到受保护的父设备事务";
            return false;
        }

        ApoInstallJournal previousRestore;
        bool hasPreviousRestore = false;
        if (!FindExistingApoInstallRestoreJournal(storageDirectory,
                candidate.transactionId, candidate.endpointGuid, &previousRestore,
                &hasPreviousRestore, errorMessage)) {
            return false;
        }
        if (hasPreviousRestore &&
            previousRestore.phase == ApoInstallJournalPhase::Restored) {
            std::error_code timestampError;
            const auto restorePath = storageDirectory /
                (L"restore-" + previousRestore.transactionId + L".apo-journal");
            const auto writeTime = std::filesystem::last_write_time(
                restorePath, timestampError);
            if (timestampError) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"无法确定已完成恢复事务的先后顺序";
                }
                return false;
            }
            if (latestRestoreWriteTime.has_value() &&
                writeTime == *latestRestoreWriteTime) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"多个已恢复安装日志的完成时间相同，无法安全选择重新应用基线";
                }
                return false;
            }
            if (!latestRestoreWriteTime.has_value() ||
                writeTime > *latestRestoreWriteTime) {
                latestRestoreWriteTime = writeTime;
                latestRestoredInstallation = candidate;
            }
            completedRestoreFound = true;
            continue;
        }
        if (hasPreviousRestore &&
            previousRestore.phase != ApoInstallJournalPhase::RestorePending &&
            previousRestore.phase != ApoInstallJournalPhase::Restoring) {
            if (errorMessage != nullptr) {
                *errorMessage = L"端点存在冲突状态的恢复事务，已拒绝继续";
            }
            return false;
        }
        if (found) {
            if (errorMessage != nullptr) {
                *errorMessage = L"同一端点存在多个已完成 APO 安装日志，恢复目标不唯一";
            }
            return false;
        }
        found = true;
        *installation = std::move(candidate);
    }
    if (iterationError) {
        if (errorMessage != nullptr) *errorMessage = L"枚举端点事务日志时发生文件系统错误";
        return false;
    }
    if (!found && completedRestoreFound) {
        *installation = std::move(latestRestoredInstallation);
        *alreadyRestored = true;
        return true;
    }
    if (!found) {
        if (noInstallationFound != nullptr) *noInstallationFound = true;
        if (errorMessage != nullptr) {
            *errorMessage = L"找不到该端点唯一且已完成的 APO 安装日志";
        }
    }
    return found;
}

}  // namespace meeting_audio
