#include "meeting_audio/apo_install_workflow.h"

#include <Windows.h>

#include <algorithm>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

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

ApoInstallWorkflowResult MakeResult(ApoInstallWorkflowStatus status,
    std::wstring reason = {}) {
    return {status, std::move(reason)};
}

bool IsInstallPhase(ApoInstallJournalPhase phase) {
    return phase == ApoInstallJournalPhase::Prepared ||
        phase == ApoInstallJournalPhase::Applying ||
        phase == ApoInstallJournalPhase::AppliedPendingValidation;
}

std::wstring DescribeIdentityMismatch(const ApoInstallJournal& journal,
    const ApoPnpProvisionJournal& pnpJournal,
    const ApoPnpProvisionTarget& target) {
    std::vector<std::wstring_view> fields;
    if (!SameName(journal.relatedTransactionId, pnpJournal.transactionId)) {
        fields.push_back(L"父事务 ID");
    }
    if (!SameName(journal.endpointId, target.endpointId)) {
        fields.push_back(L"端点 ID");
    }
    if (!SameName(journal.endpointGuid, target.endpointGuid)) {
        fields.push_back(L"端点 GUID");
    }
    if (!SameName(journal.endpointInstanceId, target.endpointInstanceId)) {
        fields.push_back(L"端点 PnP 实例");
    }
    if (!SameName(journal.parentInstanceId, target.parentInstanceId) ||
        !SameName(journal.parentInstanceId, pnpJournal.parentInstanceId)) {
        fields.push_back(L"音频父设备实例");
    }
    if (journal.osBuild != pnpJournal.osBuild) {
        fields.push_back(L"Windows build");
    }
    if (!SameName(journal.packageInfName, pnpJournal.componentPackage.infName)) {
        fields.push_back(L"组件 INF 名称");
    }
    if (!SameName(journal.packageSha256,
            pnpJournal.componentPackage.infSha256)) {
        fields.push_back(L"组件 INF SHA-256");
    }
    if (!SameName(journal.catalogSha256,
            pnpJournal.componentPackage.catalogSha256)) {
        fields.push_back(L"组件 CAT SHA-256");
    }

    if (fields.empty()) return {};
    std::wstring reason = L"端点效果链事务身份字段不匹配：";
    for (std::size_t index = 0; index < fields.size(); ++index) {
        if (index != 0) reason += L"、";
        reason += fields[index];
    }
    return reason;
}

std::wstring_view InstallPhaseName(ApoInstallJournalPhase phase) {
    switch (phase) {
    case ApoInstallJournalPhase::Prepared: return L"Prepared";
    case ApoInstallJournalPhase::Applying: return L"Applying";
    case ApoInstallJournalPhase::AppliedPendingValidation:
        return L"AppliedPendingValidation";
    case ApoInstallJournalPhase::RestorePending: return L"RestorePending";
    case ApoInstallJournalPhase::Restoring: return L"Restoring";
    case ApoInstallJournalPhase::Restored: return L"Restored";
    case ApoInstallJournalPhase::Conflict: return L"Conflict";
    }
    return L"Unknown";
}

}  // namespace

ApoInstallWorkflowResult ExecuteNextApoInstallWorkflowStep(
    const std::wstring& pnpJournalPath,
    ApoPnpProvisionJournal* pnpJournal,
    ApoPnpProvisionDeviceStore& pnpDeviceStore,
    std::span<const ApoInstallWorkflowEndpointTransaction> endpointTransactions) {
    if (pnpJournal == nullptr) {
        return MakeResult(ApoInstallWorkflowStatus::Blocked,
            L"父设备 PnP 事务日志为空");
    }

    const auto pnpResult = ExecuteNextApoPnpProvisionOperation(
        pnpJournalPath, pnpJournal, pnpDeviceStore);
    if (pnpResult.status == ApoPnpProvisionExecutionStatus::Applied ||
        pnpResult.status == ApoPnpProvisionExecutionStatus::RecoveredApplied) {
        return MakeResult(ApoInstallWorkflowStatus::PnpOperationApplied,
            pnpResult.reason);
    }
    if (pnpResult.status == ApoPnpProvisionExecutionStatus::AwaitingDevice ||
        pnpResult.status == ApoPnpProvisionExecutionStatus::AwaitingSnapshot ||
        pnpResult.status == ApoPnpProvisionExecutionStatus::PendingRetry) {
        return MakeResult(ApoInstallWorkflowStatus::Pending,
            pnpResult.reason);
    }
    if (pnpResult.status != ApoPnpProvisionExecutionStatus::AlreadyComplete ||
        pnpJournal->phase != ApoPnpProvisionPhase::ComponentReady) {
        return MakeResult(ApoInstallWorkflowStatus::Blocked,
            pnpResult.reason.empty() ? L"父设备 provisioning 尚未就绪" : pnpResult.reason);
    }

    if (endpointTransactions.size() < pnpJournal->targets.size()) {
        return MakeResult(ApoInstallWorkflowStatus::AwaitingEndpointJournals,
            L"PnP 组件已就绪；需要为每个所选播放端点准备持久化效果链事务");
    }
    if (endpointTransactions.size() != pnpJournal->targets.size()) {
        return MakeResult(ApoInstallWorkflowStatus::Blocked,
            L"端点事务数量与父设备 PnP 日志中的目标列表不一致");
    }

    std::vector<const ApoInstallWorkflowEndpointTransaction*> orderedTransactions;
    orderedTransactions.reserve(pnpJournal->targets.size());
    for (const auto& target : pnpJournal->targets) {
        const ApoInstallWorkflowEndpointTransaction* match = nullptr;
        for (const auto& transaction : endpointTransactions) {
            if (transaction.journal != nullptr &&
                SameName(transaction.journal->endpointId, target.endpointId)) {
                if (match != nullptr) {
                    return MakeResult(ApoInstallWorkflowStatus::Blocked,
                        L"同一播放端点存在多个效果链事务");
                }
                match = &transaction;
            }
        }
        if (match == nullptr || match->journal == nullptr ||
            match->deviceStore == nullptr || match->journalPath.empty()) {
            return MakeResult(ApoInstallWorkflowStatus::Blocked,
                L"所选播放端点缺少有效的持久化效果链事务或设备适配器");
        }

        const auto& journal = *match->journal;
        std::wstring validationError;
        if (!ValidateApoInstallJournal(journal, &validationError)) {
            return MakeResult(ApoInstallWorkflowStatus::Blocked,
                L"端点效果链事务无效: " + validationError);
        }
        const auto identityMismatch = DescribeIdentityMismatch(
            journal, *pnpJournal, target);
        if (!identityMismatch.empty()) {
            return MakeResult(ApoInstallWorkflowStatus::Blocked,
                identityMismatch);
        }
        if (!IsInstallPhase(journal.phase) &&
            journal.phase != ApoInstallJournalPhase::Conflict) {
            return MakeResult(ApoInstallWorkflowStatus::Blocked,
                L"端点效果链事务当前阶段为 " +
                    std::wstring(InstallPhaseName(journal.phase)) +
                    L"，不能通过安装续跑；请使用对应的恢复事务入口。");
        }

        for (const auto* previous : orderedTransactions) {
            if (SameName(previous->journalPath, match->journalPath) ||
                SameName(previous->journal->transactionId, journal.transactionId)) {
                return MakeResult(ApoInstallWorkflowStatus::Blocked,
                    L"端点效果链事务重复使用了日志路径或事务 ID");
            }
        }
        orderedTransactions.push_back(match);
    }

    std::vector<ApoEndpointFxSnapshot> endpointOriginalSnapshots;
    endpointOriginalSnapshots.reserve(orderedTransactions.size());
    for (const auto* transaction : orderedTransactions) {
        endpointOriginalSnapshots.push_back(transaction->journal->originalFx);
    }
    std::wstring baselineError;
    if (!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
            *pnpJournal, endpointOriginalSnapshots, &baselineError)) {
        return MakeResult(ApoInstallWorkflowStatus::Blocked,
            L"端点事务没有保留安装前的 FxProperties 基线: " + baselineError);
    }

    for (const auto* transaction : orderedTransactions) {
        auto result = ExecuteNextApoInstallJournalOperation(
            transaction->journalPath, transaction->journal,
            *transaction->deviceStore);
        if (result.status == ApoInstallJournalExecutionStatus::Applied ||
            result.status == ApoInstallJournalExecutionStatus::RecoveredApplied) {
            return MakeResult(ApoInstallWorkflowStatus::EndpointOperationApplied,
                result.reason);
        }
        if (result.status == ApoInstallJournalExecutionStatus::AlreadyComplete) {
            continue;
        }
        if (result.status == ApoInstallJournalExecutionStatus::DeviceUnavailable ||
            result.status == ApoInstallJournalExecutionStatus::PendingRetry) {
            return MakeResult(ApoInstallWorkflowStatus::Pending,
                result.reason);
        }
        return MakeResult(ApoInstallWorkflowStatus::Blocked, result.reason);
    }

    return MakeResult(ApoInstallWorkflowStatus::ReadyForRuntimeValidation,
        L"所选端点效果链事务均已写入；仍需单独验证 AudioDG APO 加载、回调和实际增益");
}

}  // namespace meeting_audio
