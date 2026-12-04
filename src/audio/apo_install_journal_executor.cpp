#include "meeting_audio/apo_install_journal_executor.h"

#include <algorithm>
#include <utility>

namespace meeting_audio {
namespace {

std::size_t NextOperation(const ApoInstallJournal& journal) {
    const auto found = std::find_if(journal.operations.begin(), journal.operations.end(),
        [](const ApoInstallJournalOperation& operation) {
            return operation.state != ApoInstallJournalOperationState::Applied;
        });
    return static_cast<std::size_t>(found - journal.operations.begin());
}

bool IsRestorePhase(ApoInstallJournalPhase phase) {
    return phase == ApoInstallJournalPhase::RestorePending ||
        phase == ApoInstallJournalPhase::Restoring;
}

ApoInstallJournalExecutionResult MakeResult(
    ApoInstallJournalExecutionStatus status, std::wstring reason) {
    ApoInstallJournalExecutionResult result;
    result.status = status;
    result.reason = std::move(reason);
    return result;
}

ApoInstallJournalExecutionResult PersistConflict(const std::wstring& journalPath,
    ApoInstallJournal* journal, std::size_t operationIndex, std::wstring reason,
    ApoInstallJournalExecutionStatus status) {
    const ApoInstallJournal before = *journal;
    std::wstring error;
    if (!MarkApoInstallJournalConflict(journal, operationIndex,
            reason, &error) ||
        !SaveApoInstallJournal(journalPath, *journal, &error)) {
        *journal = before;
        return MakeResult(ApoInstallJournalExecutionStatus::PersistenceFailure,
            L"无法持久化设备冲突: " + error);
    }
    return MakeResult(status, std::move(reason));
}

ApoInstallJournalExecutionResult FinishAppliedOperation(
    const std::wstring& journalPath, ApoInstallJournal* journal,
    std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current,
    ApoInstallJournalExecutionStatus successStatus) {
    const ApoInstallJournal before = *journal;
    std::wstring error;
    if (!RecordApoInstallJournalOperationRecovered(
            journal, operationIndex, current, &error)) {
        *journal = before;
        return MakeResult(ApoInstallJournalExecutionStatus::PendingRetry,
            L"系统值已符合目标，但无法更新事务日志状态: " + error);
    }
    if (!SaveApoInstallJournal(journalPath, *journal, &error)) {
        *journal = before;
        return MakeResult(ApoInstallJournalExecutionStatus::PersistenceFailure,
            L"系统值已符合目标，但完成状态未能持久化: " + error);
    }
    return MakeResult(successStatus, L"端点值已核对并记录完成");
}

ApoInstallJournalExecutionResult ResolveApplyOutcome(
    const std::wstring& journalPath, ApoInstallJournal* journal,
    std::size_t operationIndex, ApoInstallJournalDeviceStore& deviceStore,
    bool applyReportedSuccess, const std::wstring& applyError) {
    ApoInstallJournalDeviceSnapshot current;
    std::wstring captureError;
    if (!deviceStore.Capture(&current, &captureError)) {
        return MakeResult(ApoInstallJournalExecutionStatus::PendingRetry,
            L"写入结果待确认；持久化意图已保留: " + captureError);
    }
    const auto recovery = PlanApoInstallJournalRecovery(*journal,
        operationIndex, current);
    if (recovery.action == ApoInstallJournalRecoveryAction::RecordAppliedAfterCrash) {
        return FinishAppliedOperation(journalPath, journal, operationIndex,
            current, applyReportedSuccess
                ? ApoInstallJournalExecutionStatus::Applied
                : ApoInstallJournalExecutionStatus::RecoveredApplied);
    }
    if (recovery.action == ApoInstallJournalRecoveryAction::RetryAfterCrash) {
        return MakeResult(ApoInstallJournalExecutionStatus::PendingRetry,
            applyError.empty()
                ? L"写入后读回仍是原值；持久化意图已保留，可安全重试"
                : L"写入未完成，持久化意图已保留: " + applyError);
    }
    if (recovery.action == ApoInstallJournalRecoveryAction::Conflict ||
        recovery.action == ApoInstallJournalRecoveryAction::EndpointMismatch) {
        return PersistConflict(journalPath, journal, operationIndex,
            recovery.reason, ApoInstallJournalExecutionStatus::Conflict);
    }
    return MakeResult(ApoInstallJournalExecutionStatus::PendingRetry,
        recovery.reason.empty() ? L"写入后状态尚不能确定" : recovery.reason);
}

}  // namespace

ApoInstallJournalExecutionResult ExecuteNextApoInstallJournalOperation(
    const std::wstring& journalPath, ApoInstallJournal* journal,
    ApoInstallJournalDeviceStore& deviceStore, bool restoreSide) {
    if (journal == nullptr) {
        return MakeResult(ApoInstallJournalExecutionStatus::JournalInvalid,
            L"事务日志为空");
    }
    std::wstring validationError;
    if (!ValidateApoInstallJournal(*journal, &validationError)) {
        return MakeResult(ApoInstallJournalExecutionStatus::JournalInvalid,
            validationError);
    }
    if (journal->phase == ApoInstallJournalPhase::Conflict) {
        ApoInstallJournalDeviceSnapshot current;
        std::wstring captureError;
        if (!deviceStore.Capture(&current, &captureError)) {
            return MakeResult(ApoInstallJournalExecutionStatus::Conflict,
                journal->lastError + L"\n\n无法核验冲突后的当前设备状态: " +
                    captureError);
        }
        if (!restoreSide && !deviceStore.VerifyPackage(*journal, current,
                &captureError)) {
            return MakeResult(ApoInstallJournalExecutionStatus::PackageRejected,
                L"冲突事务的组件包未通过当前签名与身份校验: " + captureError);
        }
        const ApoInstallJournal beforeReconciliation = *journal;
        std::wstring reconciliationError;
        if (!ResolveApoInstallJournalConflictIfAlreadyApplied(journal, current,
                restoreSide, &reconciliationError)) {
            return MakeResult(ApoInstallJournalExecutionStatus::Conflict,
                journal->lastError + L"\n\n当前状态未完全达到日志目标；保留冲突，未修改设备: " +
                    reconciliationError);
        }
        std::wstring saveError;
        if (!SaveApoInstallJournal(journalPath, *journal, &saveError)) {
            *journal = beforeReconciliation;
            return MakeResult(ApoInstallJournalExecutionStatus::PersistenceFailure,
                L"当前设备已满足事务目标，但冲突核验结果未能写入日志；未修改设备: " +
                    saveError);
        }
        return MakeResult(ApoInstallJournalExecutionStatus::RecoveredApplied,
            restoreSide
                ? L"冲突后回读确认恢复目标已全部满足；仅更新事务日志，未写入设备"
                : L"冲突后回读确认安装目标已全部满足；仅更新事务日志，未写入设备");
    }
    if (journal->phase == ApoInstallJournalPhase::AppliedPendingValidation ||
        journal->phase == ApoInstallJournalPhase::Restored ||
        NextOperation(*journal) == journal->operations.size()) {
        return MakeResult(ApoInstallJournalExecutionStatus::AlreadyComplete,
            L"事务中没有待执行操作");
    }
    const std::size_t operationIndex = NextOperation(*journal);
    if (journal->operations[operationIndex].state ==
        ApoInstallJournalOperationState::Conflict) {
        return MakeResult(ApoInstallJournalExecutionStatus::Conflict,
            journal->lastError);
    }
    if (journal->operations[operationIndex].state ==
        ApoInstallJournalOperationState::IntentDurable) {
        ApoInstallJournal durable;
        std::wstring loadError;
        if (!LoadApoInstallJournal(journalPath, &durable, &loadError) ||
            durable.transactionId != journal->transactionId ||
            durable.revision != journal->revision ||
            durable.phase != journal->phase ||
            operationIndex >= durable.operations.size() ||
            durable.operations[operationIndex].state !=
                ApoInstallJournalOperationState::IntentDurable) {
            return MakeResult(ApoInstallJournalExecutionStatus::PersistenceFailure,
                L"恢复重试没有匹配的持久化写入意图: " + loadError);
        }
        if (!ValidateApoInstallJournal(durable, &validationError)) {
            return MakeResult(ApoInstallJournalExecutionStatus::JournalInvalid,
                validationError);
        }
        *journal = std::move(durable);
    }

    ApoInstallJournalDeviceSnapshot current;
    std::wstring error;
    if (!deviceStore.Capture(&current, &error)) {
        return MakeResult(ApoInstallJournalExecutionStatus::DeviceUnavailable,
            L"无法读取当前设备状态: " + error);
    }
    const auto recovery = PlanApoInstallJournalRecovery(
        *journal, operationIndex, current);
    switch (recovery.action) {
    case ApoInstallJournalRecoveryAction::EndpointMismatch:
    case ApoInstallJournalRecoveryAction::Conflict:
        return PersistConflict(journalPath, journal, operationIndex,
            recovery.reason, ApoInstallJournalExecutionStatus::Conflict);
    case ApoInstallJournalRecoveryAction::InvalidJournal:
        return MakeResult(ApoInstallJournalExecutionStatus::JournalInvalid,
            recovery.reason);
    case ApoInstallJournalRecoveryAction::InvalidSnapshot:
        return MakeResult(ApoInstallJournalExecutionStatus::DeviceUnavailable,
            recovery.reason);
    case ApoInstallJournalRecoveryAction::OutOfOrder:
        return MakeResult(ApoInstallJournalExecutionStatus::OutOfOrder,
            recovery.reason);
    case ApoInstallJournalRecoveryAction::AlreadyApplied:
        return MakeResult(ApoInstallJournalExecutionStatus::AlreadyComplete,
            recovery.reason);
    case ApoInstallJournalRecoveryAction::Execute:
    case ApoInstallJournalRecoveryAction::RetryAfterCrash:
    case ApoInstallJournalRecoveryAction::RecordAppliedAfterCrash:
        break;
    }

    const bool isRestorePhase = IsRestorePhase(journal->phase);
    if (!isRestorePhase) {
        if (!deviceStore.VerifyPackage(*journal, current, &error)) {
            return PersistConflict(journalPath, journal, operationIndex,
                L"组件包身份或签名校验失败: " + error,
                ApoInstallJournalExecutionStatus::PackageRejected);
        }
    }

    if (recovery.action == ApoInstallJournalRecoveryAction::RecordAppliedAfterCrash) {
        return FinishAppliedOperation(journalPath, journal, operationIndex,
            current, ApoInstallJournalExecutionStatus::RecoveredApplied);
    }

    if (recovery.action == ApoInstallJournalRecoveryAction::Execute) {
        const ApoInstallJournal beforeIntent = *journal;
        if (!BeginApoInstallJournalOperation(journal, operationIndex, current, &error)) {
            return MakeResult(ApoInstallJournalExecutionStatus::JournalInvalid, error);
        }
        if (!SaveApoInstallJournal(journalPath, *journal, &error)) {
            *journal = beforeIntent;
            return MakeResult(ApoInstallJournalExecutionStatus::PersistenceFailure,
                L"写入意图保存失败，设备尚未修改: " + error);
        }
    }

    const auto operation = journal->operations[operationIndex];
    const bool applyReportedSuccess = deviceStore.ApplyIfExpected(
        *journal, current, operation, &error);
    return ResolveApplyOutcome(journalPath, journal, operationIndex,
        deviceStore, applyReportedSuccess, error);
}

}  // namespace meeting_audio
