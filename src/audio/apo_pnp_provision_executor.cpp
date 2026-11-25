#include "meeting_audio/apo_pnp_provision_executor.h"

#include <algorithm>
#include <thread>
#include <utility>

namespace meeting_audio {
namespace {

std::size_t NextOperation(const ApoPnpProvisionJournal& journal) {
    const auto found = std::find_if(journal.operations.begin(), journal.operations.end(),
        [](const ApoPnpProvisionOperation& operation) {
            return operation.state != ApoPnpProvisionOperationState::Applied;
        });
    return static_cast<std::size_t>(found - journal.operations.begin());
}

ApoPnpProvisionExecutionResult MakeResult(
    ApoPnpProvisionExecutionStatus status, std::wstring reason) {
    return {status, std::move(reason)};
}

ApoPnpProvisionExecutionResult PersistConflict(
    const std::wstring& journalPath,
    ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    std::wstring reason,
    ApoPnpProvisionExecutionStatus status) {
    const ApoPnpProvisionJournal before = *journal;
    std::wstring error;
    if (!MarkApoPnpProvisionConflict(journal, operationIndex, reason, &error) ||
        !SaveApoPnpProvisionJournal(journalPath, *journal, &error)) {
        *journal = before;
        return MakeResult(ApoPnpProvisionExecutionStatus::PersistenceFailure,
            L"无法持久化 PnP 冲突: " + error);
    }
    return MakeResult(status, std::move(reason));
}

ApoPnpProvisionExecutionResult FinishAppliedOperation(
    const std::wstring& journalPath,
    ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current,
    ApoPnpProvisionExecutionStatus successStatus) {
    const ApoPnpProvisionJournal before = *journal;
    std::wstring error;
    if (!RecordApoPnpProvisionOperationRecovered(
            journal, operationIndex, current, &error)) {
        *journal = before;
        return MakeResult(ApoPnpProvisionExecutionStatus::PendingRetry,
            L"系统状态已符合目标，但无法更新 PnP 事务日志: " + error);
    }
    if (!SaveApoPnpProvisionJournal(journalPath, *journal, &error)) {
        *journal = before;
        return MakeResult(ApoPnpProvisionExecutionStatus::PersistenceFailure,
            L"系统状态已符合目标，但完成状态未能持久化: " + error);
    }
    return MakeResult(successStatus, L"PnP 状态已核对并记录完成");
}

ApoPnpProvisionExecutionResult PersistAwaitingReboot(
    const std::wstring& journalPath,
    ApoPnpProvisionJournal* journal,
    std::size_t operationIndex) {
    const ApoPnpProvisionJournal before = *journal;
    std::wstring error;
    if (!MarkApoPnpProvisionOperationAwaitingReboot(
            journal, operationIndex, &error) ||
        !SaveApoPnpProvisionJournal(journalPath, *journal, &error)) {
        *journal = before;
        return MakeResult(ApoPnpProvisionExecutionStatus::PersistenceFailure,
            L"Windows 要求重启，但无法持久化等待重启状态；请保留当前事务并检查日志: " +
                error);
    }
    return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingDevice,
        L"Windows 已报告父设备安装需要重启；重启并重新枚举后再用 --resume 核验，不会重复安装");
}

bool IsTransientInstallSnapshotAction(ApoPnpProvisionRecoveryAction action) {
    return action == ApoPnpProvisionRecoveryAction::AwaitingDevice ||
        action == ApoPnpProvisionRecoveryAction::AwaitingSnapshot;
}

struct InstallSnapshotObservation {
    bool captured = false;
    ApoPnpProvisionSnapshot snapshot;
    ApoPnpProvisionRecoveryPlan recovery;
    std::wstring captureError;
};

InstallSnapshotObservation ObserveInstallParentOutcome(
    const ApoPnpProvisionJournal& journal,
    std::size_t operationIndex,
    ApoPnpProvisionDeviceStore& deviceStore,
    const ApoPnpProvisionWaitPolicy& waitPolicy) {
    InstallSnapshotObservation observation;
    const unsigned int maxWaits = (std::min)(waitPolicy.maxWaits, 30u);
    const auto interval = (std::clamp)(waitPolicy.interval,
        std::chrono::milliseconds::zero(), std::chrono::milliseconds(2000));
    for (unsigned int attempt = 0; attempt <= maxWaits; ++attempt) {
        observation.captureError.clear();
        observation.captured = deviceStore.Capture(
            &observation.snapshot, &observation.captureError);
        if (observation.captured) {
            observation.recovery = PlanApoPnpProvisionRecovery(
                journal, operationIndex, observation.snapshot);
            if (!IsTransientInstallSnapshotAction(observation.recovery.action)) {
                return observation;
            }
        }
        if (attempt == maxWaits) break;
        if (waitPolicy.wait) {
            waitPolicy.wait(interval);
        } else {
            std::this_thread::sleep_for(interval);
        }
    }
    return observation;
}

ApoPnpProvisionExecutionResult AwaitingInstallSnapshot(
    const InstallSnapshotObservation& observation) {
    if (!observation.captured) {
        return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingSnapshot,
            L"PnP 操作结果仍待确认；持久化意图已保留，读取设备状态失败: " +
                observation.captureError);
    }
    const auto status = observation.recovery.action ==
            ApoPnpProvisionRecoveryAction::AwaitingDevice
        ? ApoPnpProvisionExecutionStatus::AwaitingDevice
        : ApoPnpProvisionExecutionStatus::AwaitingSnapshot;
    return MakeResult(status,
        observation.recovery.reason + L"；本次只读等待已到上限，持久化意图仍保留，未重复安装");
}

ApoPnpProvisionExecutionResult ResolveApplyOutcome(
    const std::wstring& journalPath,
    ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    ApoPnpProvisionDeviceStore& deviceStore,
    bool applyReportedSuccess,
    bool rebootRequired,
    const std::wstring& applyError,
    const ApoPnpProvisionWaitPolicy& waitPolicy) {
    if (rebootRequired && operationIndex < journal->operations.size() &&
        journal->operations[operationIndex].kind ==
            ApoPnpProvisionOperationKind::InstallParentExtension) {
        return PersistAwaitingReboot(journalPath, journal, operationIndex);
    }
    ApoPnpProvisionSnapshot current;
    ApoPnpProvisionRecoveryPlan recovery;
    if (journal->operations[operationIndex].kind ==
        ApoPnpProvisionOperationKind::InstallParentExtension) {
        const auto observation = ObserveInstallParentOutcome(
            *journal, operationIndex, deviceStore, waitPolicy);
        if (!observation.captured || IsTransientInstallSnapshotAction(
                observation.recovery.action)) {
            return AwaitingInstallSnapshot(observation);
        }
        current = observation.snapshot;
        recovery = observation.recovery;
    } else {
        std::wstring captureError;
        if (!deviceStore.Capture(&current, &captureError)) {
            return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingSnapshot,
                L"PnP 操作结果待确认；持久化意图已保留: " + captureError);
        }
        recovery = PlanApoPnpProvisionRecovery(*journal, operationIndex, current);
    }
    switch (recovery.action) {
    case ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash:
        return FinishAppliedOperation(journalPath, journal, operationIndex,
            current, applyReportedSuccess
                ? ApoPnpProvisionExecutionStatus::Applied
                : ApoPnpProvisionExecutionStatus::RecoveredApplied);
    case ApoPnpProvisionRecoveryAction::RetryAfterCrash:
        return MakeResult(ApoPnpProvisionExecutionStatus::PendingRetry,
            applyError.empty()
                ? L"PnP 状态仍是操作前状态；持久化意图已保留，可安全重试"
                : L"PnP 操作未完成，持久化意图已保留: " + applyError);
    case ApoPnpProvisionRecoveryAction::Conflict:
    case ApoPnpProvisionRecoveryAction::ParentMismatch:
        if (!applyError.empty()) {
            return PersistConflict(journalPath, journal, operationIndex,
                recovery.reason + L"。Windows 安装结果: " + applyError,
                ApoPnpProvisionExecutionStatus::Conflict);
        }
        return PersistConflict(journalPath, journal, operationIndex,
            recovery.reason, ApoPnpProvisionExecutionStatus::Conflict);
    case ApoPnpProvisionRecoveryAction::AwaitingDevice:
        return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingDevice,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::AwaitingSnapshot:
        return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingSnapshot,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::InvalidJournal:
        return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::OutOfOrder:
        return MakeResult(ApoPnpProvisionExecutionStatus::OutOfOrder,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::Execute:
        return MakeResult(ApoPnpProvisionExecutionStatus::PendingRetry,
            L"PnP 操作后的状态仍无法判定，持久化意图已保留");
    case ApoPnpProvisionRecoveryAction::AlreadyComplete:
        return MakeResult(ApoPnpProvisionExecutionStatus::AlreadyComplete,
            recovery.reason);
    }
    return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid,
        L"未知的 PnP 恢复状态");
}

}  // namespace

ApoPnpProvisionExecutionResult ExecuteNextApoPnpProvisionOperation(
    const std::wstring& journalPath,
    ApoPnpProvisionJournal* journal,
    ApoPnpProvisionDeviceStore& deviceStore,
    const ApoPnpProvisionWaitPolicy& waitPolicy) {
    if (journal == nullptr) {
        return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid,
            L"PnP 事务日志为空");
    }
    std::wstring error;
    if (!ValidateApoPnpProvisionJournal(*journal, &error)) {
        return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid, error);
    }
    if (journal->phase == ApoPnpProvisionPhase::Conflict) {
        return MakeResult(ApoPnpProvisionExecutionStatus::Conflict,
            journal->lastError);
    }
    const std::size_t operationIndex = NextOperation(*journal);
    if (journal->phase == ApoPnpProvisionPhase::ComponentReady ||
        operationIndex == journal->operations.size()) {
        return MakeResult(ApoPnpProvisionExecutionStatus::AlreadyComplete,
            L"PnP 事务中没有待执行操作");
    }
    if (journal->operations[operationIndex].state ==
        ApoPnpProvisionOperationState::Conflict) {
        return MakeResult(ApoPnpProvisionExecutionStatus::Conflict,
            journal->lastError);
    }

    if (journal->operations[operationIndex].state ==
        ApoPnpProvisionOperationState::IntentDurable) {
        ApoPnpProvisionJournal durable;
        std::wstring loadError;
        if (!LoadApoPnpProvisionJournal(journalPath, &durable, &loadError) ||
            durable.transactionId != journal->transactionId ||
            durable.revision != journal->revision ||
            durable.phase != journal->phase ||
            operationIndex >= durable.operations.size() ||
            durable.operations[operationIndex].kind !=
                journal->operations[operationIndex].kind ||
            durable.operations[operationIndex].state !=
                ApoPnpProvisionOperationState::IntentDurable) {
            return MakeResult(ApoPnpProvisionExecutionStatus::PersistenceFailure,
                L"重试没有匹配的持久化 PnP 意图: " + loadError);
        }
        if (!ValidateApoPnpProvisionJournal(durable, &error)) {
            return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid, error);
        }
        *journal = std::move(durable);
    }

    ApoPnpProvisionSnapshot current;
    ApoPnpProvisionRecoveryPlan recovery;
    const bool waitForInstallRecovery =
        journal->operations[operationIndex].kind ==
            ApoPnpProvisionOperationKind::InstallParentExtension &&
        journal->operations[operationIndex].state ==
            ApoPnpProvisionOperationState::IntentDurable;
    if (waitForInstallRecovery) {
        const auto observation = ObserveInstallParentOutcome(
            *journal, operationIndex, deviceStore, waitPolicy);
        if (!observation.captured) return AwaitingInstallSnapshot(observation);
        current = observation.snapshot;
        recovery = observation.recovery;
        if (IsTransientInstallSnapshotAction(recovery.action)) {
            return AwaitingInstallSnapshot(observation);
        }
    } else {
        if (!deviceStore.Capture(&current, &error)) {
            return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingSnapshot,
                L"无法读取当前 PnP 状态: " + error);
        }
        recovery = PlanApoPnpProvisionRecovery(
            *journal, operationIndex, current);
    }
    switch (recovery.action) {
    case ApoPnpProvisionRecoveryAction::Conflict:
    case ApoPnpProvisionRecoveryAction::ParentMismatch:
        return PersistConflict(journalPath, journal, operationIndex,
            recovery.reason, ApoPnpProvisionExecutionStatus::Conflict);
    case ApoPnpProvisionRecoveryAction::InvalidJournal:
        return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::AwaitingDevice:
        return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingDevice,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::AwaitingSnapshot:
        return MakeResult(ApoPnpProvisionExecutionStatus::AwaitingSnapshot,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::OutOfOrder:
        return MakeResult(ApoPnpProvisionExecutionStatus::OutOfOrder,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::AlreadyComplete:
        return MakeResult(ApoPnpProvisionExecutionStatus::AlreadyComplete,
            recovery.reason);
    case ApoPnpProvisionRecoveryAction::Execute:
    case ApoPnpProvisionRecoveryAction::RetryAfterCrash:
    case ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash:
        break;
    }

    if (!deviceStore.VerifyPackagesForOperation(
            *journal, operationIndex, current, &error)) {
        return PersistConflict(journalPath, journal, operationIndex,
            L"PnP 操作所需驱动包身份或签名校验失败: " + error,
            ApoPnpProvisionExecutionStatus::PackageRejected);
    }

    if (recovery.action == ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash) {
        return FinishAppliedOperation(journalPath, journal, operationIndex,
            current, ApoPnpProvisionExecutionStatus::RecoveredApplied);
    }

    if (recovery.action == ApoPnpProvisionRecoveryAction::Execute) {
        const ApoPnpProvisionJournal beforeIntent = *journal;
        if (!BeginApoPnpProvisionOperation(journal, operationIndex, current, &error)) {
            return MakeResult(ApoPnpProvisionExecutionStatus::JournalInvalid, error);
        }
        if (!SaveApoPnpProvisionJournal(journalPath, *journal, &error)) {
            *journal = beforeIntent;
            return MakeResult(ApoPnpProvisionExecutionStatus::PersistenceFailure,
                L"PnP 意图保存失败，系统尚未修改: " + error);
        }
    }

    const auto operation = journal->operations[operationIndex];
    bool rebootRequired = false;
    const bool applyReportedSuccess = deviceStore.ApplyIfExpected(
        *journal, current, operation, &rebootRequired, &error);
    return ResolveApplyOutcome(journalPath, journal, operationIndex,
        deviceStore, applyReportedSuccess, rebootRequired, error, waitPolicy);
}

}  // namespace meeting_audio
