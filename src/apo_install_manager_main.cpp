#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_journal_executor.h"
#include "meeting_audio/apo_install_manager_request.h"
#include "meeting_audio/apo_install_workflow_store.h"
#include "meeting_audio/session_manager.h"
#include "meeting_audio/win32_apo_install_journal_device_store.h"
#include "meeting_audio/win32_apo_pnp_provision_device_store.h"

#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using namespace meeting_audio;

constexpr int kExitUsage = 2;
constexpr int kExitBlocked = 3;
constexpr int kExitCancelled = 4;
constexpr int kExitPending = 5;
constexpr int kExitRuntimeValidation = 6;
constexpr unsigned int kMaximumWorkflowSteps = 512;

struct ManagerResult {
    int exitCode = kExitBlocked;
    std::wstring message;
};

struct PlannedParentTransaction {
    ApoPnpProvisionJournal journal;
};

class ScopedCom final {
public:
    HRESULT Initialize() {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized_ = SUCCEEDED(result);
        return result;
    }

    ~ScopedCom() {
        if (initialized_) CoUninitialize();
    }

private:
    bool initialized_ = false;
};

bool SameName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size() ||
        left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool IsProcessElevated(std::wstring* errorMessage) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        if (errorMessage != nullptr) *errorMessage = L"无法确认安装管理器的令牌权限。";
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD returned = 0;
    const BOOL queried = GetTokenInformation(token, TokenElevation,
        &elevation, sizeof(elevation), &returned);
    CloseHandle(token);
    if (!queried || returned < sizeof(elevation)) {
        if (errorMessage != nullptr) *errorMessage = L"无法读取管理员提升状态。";
        return false;
    }
    if (elevation.TokenIsElevated == 0) {
        if (errorMessage != nullptr) *errorMessage = L"安装管理器没有管理员提升权限。";
        return false;
    }
    return true;
}

bool GetExecutableDirectory(std::filesystem::path* directory,
    std::wstring* errorMessage) {
    if (directory == nullptr) return false;
    std::array<wchar_t, 32768> buffer{};
    const DWORD length = GetModuleFileNameW(nullptr,
        buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        if (errorMessage != nullptr) *errorMessage = L"无法定位 APO 安装管理器程序目录。";
        return false;
    }
    *directory = std::filesystem::path(buffer.data(), buffer.data() + length)
        .parent_path();
    return !directory->empty();
}

bool GetProgramDataDirectory(std::filesystem::path* directory,
    std::wstring* errorMessage) {
    if (directory == nullptr) return false;
    PWSTR knownFolder = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_ProgramData,
        KF_FLAG_DEFAULT, nullptr, &knownFolder);
    if (FAILED(result) || knownFolder == nullptr) {
        if (knownFolder != nullptr) CoTaskMemFree(knownFolder);
        if (errorMessage != nullptr) *errorMessage = L"无法定位 ProgramData。";
        return false;
    }
    *directory = std::filesystem::path(knownFolder) /
        L"MeetingAudioNormalizerApoTransactions";
    CoTaskMemFree(knownFolder);
    return true;
}

bool ParseEndpointGuidFromId(std::wstring_view endpointId,
    std::wstring* endpointGuid) {
    if (endpointGuid == nullptr || endpointId.empty() || endpointId.back() != L'}') {
        return false;
    }
    const std::size_t start = endpointId.rfind(L".{");
    if (start == std::wstring_view::npos) return false;
    const std::wstring_view guid = endpointId.substr(start + 1);
    ApoInstallManagerRequest request;
    const std::array<std::wstring_view, 2> arguments{L"--resume", guid};
    if (!ParseApoInstallManagerRequest(arguments, &request) ||
        request.transactionId.empty()) {
        return false;
    }
    *endpointGuid = std::move(request.transactionId);
    return true;
}

bool CreateGuid(std::wstring* value) {
    if (value == nullptr) return false;
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return false;
    std::array<wchar_t, 40> buffer{};
    if (StringFromGUID2(guid, buffer.data(),
            static_cast<int>(buffer.size())) == 0) {
        return false;
    }
    *value = buffer.data();
    return true;
}

bool EnumerateRequestedEndpoints(
    std::span<const std::wstring> requestedGuids,
    std::vector<AudioEndpointInfo>* selectedEndpoints,
    std::wstring* errorMessage) {
    if (selectedEndpoints == nullptr || requestedGuids.empty()) return false;
    std::vector<AudioEndpointInfo> renderEndpoints;
    if (!EnumerateRenderEndpoints(&renderEndpoints, errorMessage)) return false;

    std::vector<AudioEndpointInfo> selected;
    selected.reserve(requestedGuids.size());
    for (const auto& requestedGuid : requestedGuids) {
        const AudioEndpointInfo* match = nullptr;
        for (const auto& endpoint : renderEndpoints) {
            if ((endpoint.state & DEVICE_STATE_ACTIVE) == 0) continue;
            std::wstring endpointGuid;
            if (!ParseEndpointGuidFromId(endpoint.id, &endpointGuid) ||
                !SameName(endpointGuid, requestedGuid)) {
                continue;
            }
            if (match != nullptr) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"端点 GUID 在当前播放设备列表中不唯一。";
                }
                return false;
            }
            match = &endpoint;
        }
        if (match == nullptr) {
            if (errorMessage != nullptr) {
                *errorMessage = L"请求的播放端点不存在、未启用或已重新枚举。";
            }
            return false;
        }
        selected.push_back(*match);
    }
    *selectedEndpoints = std::move(selected);
    return true;
}

const ApoEndpointComponentSnapshot* FindComponentSnapshot(
    std::span<const ApoEndpointComponentSnapshot> snapshots,
    std::wstring_view endpointId) {
    const ApoEndpointComponentSnapshot* match = nullptr;
    for (const auto& snapshot : snapshots) {
        if (!SameName(snapshot.endpointId, endpointId)) continue;
        if (match != nullptr) return nullptr;
        match = &snapshot;
    }
    return match;
}

bool BuildInstallTransactions(
    std::span<const std::wstring> requestedGuids,
    const std::filesystem::path& packageDirectory,
    std::vector<PlannedParentTransaction>* transactions,
    std::vector<AudioEndpointInfo>* selectedEndpoints,
    std::wstring* errorMessage) {
    if (transactions == nullptr || selectedEndpoints == nullptr ||
        requestedGuids.empty()) {
        return false;
    }
    std::vector<AudioEndpointInfo> endpoints;
    if (!EnumerateRequestedEndpoints(requestedGuids, &endpoints, errorMessage)) {
        return false;
    }
    std::vector<std::wstring> endpointIds;
    endpointIds.reserve(endpoints.size());
    for (const auto& endpoint : endpoints) endpointIds.push_back(endpoint.id);

    std::vector<ApoEndpointComponentSnapshot> componentSnapshots;
    if (!CaptureApoEndpointComponentSnapshots(endpointIds,
            &componentSnapshots, errorMessage)) {
        return false;
    }
    std::vector<ApoPnpProvisionTarget> targets;
    targets.reserve(endpoints.size());
    std::uint32_t osBuild = 0;
    for (std::size_t index = 0; index < endpoints.size(); ++index) {
        const auto* snapshot = FindComponentSnapshot(componentSnapshots,
            endpoints[index].id);
        if (snapshot == nullptr || !snapshot->endpointPresent ||
            !snapshot->supportedAudioParentFound ||
            snapshot->endpointInstanceId.empty() ||
            snapshot->audioParentInstanceId.empty() ||
            !IsApoInstallParentHardwareIdSupported(
                snapshot->audioParentMatchingIds)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"所选播放端点缺少匹配首个已审核硬件 profile 的 PnP 父设备。";
            }
            return false;
        }
        const auto component = ClassifyApoEndpointComponentSnapshot(*snapshot);
        if (component.status != ApoComponentPreflightStatus::NotInstalled) {
            if (errorMessage != nullptr) {
                *errorMessage = L"安装请求只接受尚未安装本产品组件的干净播放端点；修复或恢复需走独立流程。";
            }
            return false;
        }
        if (osBuild == 0) osBuild = snapshot->osBuild;
        if (osBuild != snapshot->osBuild) {
            if (errorMessage != nullptr) *errorMessage = L"当前端点的 Windows build 快照不一致。";
            return false;
        }
        ApoPnpProvisionTarget target;
        target.endpointId = endpoints[index].id;
        target.endpointGuid = requestedGuids[index];
        target.endpointInstanceId = snapshot->endpointInstanceId;
        target.parentInstanceId = snapshot->audioParentInstanceId;
        target.renderEndpoint = true;
        targets.push_back(std::move(target));
    }

    std::vector<ApoPnpProvisionTargetGroup> groups;
    if (!GroupApoPnpProvisionTargets(targets, &groups, errorMessage)) return false;
    std::vector<PlannedParentTransaction> planned;
    planned.reserve(groups.size());
    for (const auto& group : groups) {
        ApoPnpProvisionPreflightResult preflight;
        if (!CaptureApoPnpProvisionPreflight(group.parentInstanceId, osBuild,
                group.targets, packageDirectory, &preflight, errorMessage)) {
            return false;
        }
        std::wstring transactionId;
        if (!CreateGuid(&transactionId)) {
            if (errorMessage != nullptr) *errorMessage = L"无法创建父设备事务 GUID。";
            return false;
        }
        ApoPnpProvisionJournal journal;
        const std::wstring profile = osBuild >= 22000
            ? L"windows-11-x64" : L"windows-10-x64";
        if (!BuildApoPnpProvisionJournal(std::move(transactionId), profile,
                group.parentInstanceId, osBuild,
                preflight.extensionPackage, preflight.componentPackage,
                group.targets, preflight.endpointFxSnapshots,
                preflight.snapshot, &journal, errorMessage)) {
            return false;
        }
        planned.push_back({std::move(journal)});
    }
    *transactions = std::move(planned);
    *selectedEndpoints = std::move(endpoints);
    return true;
}

std::wstring BuildInstallConfirmation(
    std::span<const AudioEndpointInfo> endpoints,
    std::span<const PlannedParentTransaction> transactions) {
    std::wstring text = L"Meeting Audio Normalizer 将在以下播放设备安装 APO 组件：\n\n";
    for (const auto& endpoint : endpoints) {
        text += L"• " + endpoint.friendlyName + L"\n";
    }
    text += L"\n将创建 " + std::to_wstring(transactions.size()) +
        L" 个父设备事务，并可能重新安装对应的当前音频父驱动。";
    text += L"\n\n此操作只会在每个事务保存写前日志后逐步执行。继续吗？";
    return text;
}

bool Confirm(const std::wstring& text, const wchar_t* title) {
    return MessageBoxW(nullptr, text.c_str(), title,
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES;
}

bool CreateOrLoadStorageDirectory(std::filesystem::path* storageDirectory,
    std::wstring* errorMessage) {
    if (!GetProgramDataDirectory(storageDirectory, errorMessage)) return false;
    return CreateOrVerifyApoInstallWorkflowStorageDirectory(
        *storageDirectory, errorMessage);
}

bool SavePreparedTransactions(std::span<const PlannedParentTransaction> transactions,
    const std::filesystem::path& storageDirectory,
    std::vector<std::wstring>* transactionIds,
    std::wstring* errorMessage) {
    if (transactionIds == nullptr) return false;
    std::vector<std::wstring> savedIds;
    savedIds.reserve(transactions.size());
    for (const auto& transaction : transactions) {
        std::filesystem::path savedPath;
        if (!SaveApoInstallWorkflowPnpJournal(storageDirectory,
                transaction.journal, &savedPath, errorMessage)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"父设备事务 " + transaction.journal.transactionId +
                    L" 无法持久化：" + *errorMessage;
            }
            *transactionIds = std::move(savedIds);
            return false;
        }
        savedIds.push_back(transaction.journal.transactionId);
    }
    *transactionIds = std::move(savedIds);
    return true;
}

bool ExistingEndpointJournalsAreUnstarted(
    const ApoInstallWorkflowJournalSet& journalSet,
    std::wstring* errorMessage) {
    for (const auto& stored : journalSet.endpointJournals) {
        const auto& journal = stored.journal;
        if (journal.phase != ApoInstallJournalPhase::Prepared ||
            std::any_of(journal.operations.begin(), journal.operations.end(),
                [](const ApoInstallJournalOperation& operation) {
                    return operation.state != ApoInstallJournalOperationState::Planned;
                })) {
            if (errorMessage != nullptr) {
                *errorMessage = L"端点事务已开始执行；不会为部分事务补建端点日志。";
            }
            return false;
        }
    }
    return true;
}

bool PrepareMissingEndpointJournals(
    const std::filesystem::path& storageDirectory,
    ApoInstallWorkflowJournalSet* journalSet,
    std::wstring* errorMessage) {
    if (journalSet == nullptr ||
        journalSet->pnpJournal.phase != ApoPnpProvisionPhase::ComponentReady ||
        !ExistingEndpointJournalsAreUnstarted(*journalSet, errorMessage)) {
        return false;
    }
    std::vector<std::wstring> missingGuids;
    for (const auto& target : journalSet->pnpJournal.targets) {
        const auto found = std::find_if(journalSet->endpointJournals.begin(),
            journalSet->endpointJournals.end(), [&target](const auto& stored) {
                return SameName(stored.journal.endpointGuid, target.endpointGuid);
            });
        if (found == journalSet->endpointJournals.end()) {
            missingGuids.push_back(target.endpointGuid);
        }
    }
    if (missingGuids.empty()) return true;

    std::vector<ApoInstallJournalDeviceSnapshot> snapshots;
    std::vector<ApoEndpointFxSnapshot> endpointFxSnapshots;
    snapshots.reserve(journalSet->pnpJournal.targets.size());
    endpointFxSnapshots.reserve(journalSet->pnpJournal.targets.size());
    for (const auto& target : journalSet->pnpJournal.targets) {
        Win32ApoInstallJournalDeviceStore deviceStore(target.endpointId);
        ApoInstallJournalDeviceSnapshot snapshot;
        if (!deviceStore.Capture(&snapshot, errorMessage)) return false;
        if (!SameName(snapshot.endpointFx.endpointId, target.endpointId) ||
            !SameName(snapshot.endpointFx.endpointGuid, target.endpointGuid) ||
            !SameName(snapshot.endpointInstanceId, target.endpointInstanceId) ||
            !SameName(snapshot.parentInstanceId, target.parentInstanceId) ||
            snapshot.osBuild != journalSet->pnpJournal.osBuild) {
            if (errorMessage != nullptr) {
                *errorMessage = L"组件就绪后的端点、父设备或系统身份与父事务不匹配。";
            }
            return false;
        }
        endpointFxSnapshots.push_back(snapshot.endpointFx);
        snapshots.push_back(std::move(snapshot));
    }
    if (!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
            journalSet->pnpJournal, endpointFxSnapshots, errorMessage)) {
        return false;
    }

    for (std::size_t index = 0; index < journalSet->pnpJournal.targets.size(); ++index) {
        const auto& target = journalSet->pnpJournal.targets[index];
        const auto found = std::find_if(journalSet->endpointJournals.begin(),
            journalSet->endpointJournals.end(), [&target](const auto& stored) {
                return SameName(stored.journal.endpointGuid, target.endpointGuid);
            });
        if (found != journalSet->endpointJournals.end()) continue;
        std::wstring transactionId;
        if (!CreateGuid(&transactionId)) {
            if (errorMessage != nullptr) *errorMessage = L"无法创建端点事务 GUID。";
            return false;
        }
        ApoInstallJournal endpointJournal;
        if (!BuildApoInstallJournalForEndpoint(snapshots[index], transactionId,
                journalSet->pnpJournal.componentPackage.infSha256,
                journalSet->pnpJournal.componentPackage.catalogSha256,
                &endpointJournal, errorMessage)) {
            return false;
        }
        endpointJournal.relatedTransactionId = journalSet->pnpJournal.transactionId;
        std::filesystem::path savedPath;
        if (!SaveApoInstallWorkflowEndpointJournal(storageDirectory,
                journalSet->pnpJournal, endpointJournal, &savedPath, errorMessage)) {
            return false;
        }
    }

    ApoInstallWorkflowJournalSet reloaded;
    if (!LoadApoInstallWorkflowJournalSet(storageDirectory,
            journalSet->pnpJournal.transactionId, &reloaded, errorMessage)) {
        return false;
    }
    *journalSet = std::move(reloaded);
    return journalSet->endpointJournals.size() ==
        journalSet->pnpJournal.targets.size();
}

ManagerResult RunTransaction(const std::filesystem::path& storageDirectory,
    const std::filesystem::path& packageDirectory,
    const std::wstring& transactionId) {
    ApoInstallWorkflowJournalSet journalSet;
    std::wstring error;
    if (!LoadApoInstallWorkflowJournalSet(storageDirectory, transactionId,
            &journalSet, &error)) {
        return {kExitBlocked, L"无法载入受保护事务日志：" + error};
    }

    for (unsigned int step = 0; step < kMaximumWorkflowSteps; ++step) {
        Win32ApoPnpProvisionDeviceStore pnpDeviceStore(
            journalSet.pnpJournal, packageDirectory, packageDirectory);
        std::vector<std::unique_ptr<Win32ApoInstallJournalDeviceStore>> stores;
        std::vector<ApoInstallWorkflowEndpointStoreBinding> bindings;
        stores.reserve(journalSet.endpointJournals.size());
        bindings.reserve(journalSet.endpointJournals.size());
        for (const auto& stored : journalSet.endpointJournals) {
            auto store = std::make_unique<Win32ApoInstallJournalDeviceStore>(
                stored.journal.endpointId);
            bindings.push_back({stored.journal.endpointGuid, store.get()});
            stores.push_back(std::move(store));
        }
        const auto result = ExecuteNextApoInstallWorkflowJournalSetStep(
            &journalSet, pnpDeviceStore, bindings);
        switch (result.status) {
        case ApoInstallWorkflowStatus::PnpOperationApplied:
        case ApoInstallWorkflowStatus::EndpointOperationApplied:
            continue;
        case ApoInstallWorkflowStatus::AwaitingEndpointJournals:
            if (!PrepareMissingEndpointJournals(
                    storageDirectory, &journalSet, &error)) {
                return {kExitBlocked, L"无法安全准备端点事务：" + error};
            }
            continue;
        case ApoInstallWorkflowStatus::ReadyForRuntimeValidation:
            return {kExitRuntimeValidation,
                L"安装日志已完成；APO 仍待 AudioDG 加载、回调与实际增益验证。\n\n父事务：" +
                    transactionId};
        case ApoInstallWorkflowStatus::Pending:
            return {kExitPending, L"事务已安全暂停，可用 --resume 恢复。\n\n父事务：" +
                transactionId + L"\n\n" + result.reason};
        case ApoInstallWorkflowStatus::Blocked:
            return {kExitBlocked, L"事务已停止，未自动越过冲突或恢复门禁。\n\n父事务：" +
                transactionId + L"\n\n" + result.reason};
        }
    }
    return {kExitBlocked, L"事务步骤数超过安全上限，已停止。\n\n父事务：" +
        transactionId};
}

ManagerResult RunInstallRequest(const ApoInstallManagerRequest& request) {
    std::wstring error;
    std::filesystem::path executableDirectory;
    if (!GetExecutableDirectory(&executableDirectory, &error)) {
        return {kExitBlocked, error};
    }
    const auto packageDirectory = executableDirectory / L"apo-packages";
    std::vector<PlannedParentTransaction> transactions;
    std::vector<AudioEndpointInfo> endpoints;
    if (!BuildInstallTransactions(request.endpointGuids, packageDirectory,
            &transactions, &endpoints, &error)) {
        return {kExitBlocked, L"只读安装预检拒绝了请求；设备和注册表未修改。\n\n" + error};
    }
    if (!Confirm(BuildInstallConfirmation(endpoints, transactions),
            L"Meeting Audio Normalizer APO 安装")) {
        return {kExitCancelled, L"用户取消了 APO 安装请求。"};
    }

    std::filesystem::path storageDirectory;
    if (!CreateOrLoadStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"无法建立或核验受保护事务目录；尚未执行设备操作。\n\n" + error};
    }
    std::vector<std::wstring> transactionIds;
    if (!SavePreparedTransactions(transactions, storageDirectory,
            &transactionIds, &error)) {
        std::wstring message = L"无法持久化全部父设备事务；尚未执行设备操作。\n\n" + error;
        for (const auto& id : transactionIds) message += L"\n已保存事务：" + id;
        return {kExitBlocked, std::move(message)};
    }

    std::wstring summary;
    for (const auto& transactionId : transactionIds) {
        const auto result = RunTransaction(storageDirectory, packageDirectory,
            transactionId);
        if (result.exitCode != kExitRuntimeValidation) {
            if (!summary.empty()) summary += L"\n\n";
            summary += result.message;
            return {result.exitCode, std::move(summary)};
        }
        if (!summary.empty()) summary += L"\n\n";
        summary += result.message;
    }
    return {kExitRuntimeValidation, std::move(summary)};
}

ManagerResult RunResumeRequest(const ApoInstallManagerRequest& request) {
    std::wstring error;
    std::filesystem::path executableDirectory;
    if (!GetExecutableDirectory(&executableDirectory, &error)) {
        return {kExitBlocked, L"无法定位安装管理器程序目录。\n\n" + error};
    }
    if (!Confirm(L"将从受保护事务日志恢复并继续执行已预检的 APO 操作。\n\n父事务：" +
            request.transactionId + L"\n\n继续吗？",
            L"Meeting Audio Normalizer APO 恢复")) {
        return {kExitCancelled, L"用户取消了事务恢复。"};
    }
    std::filesystem::path storageDirectory;
    if (!CreateOrLoadStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"无法核验受保护事务目录。\n\n" + error};
    }
    return RunTransaction(storageDirectory,
        executableDirectory / L"apo-packages", request.transactionId);
}

bool GuidToken(std::wstring_view canonicalGuid, std::wstring* token) {
    if (token == nullptr || canonicalGuid.size() != 38 ||
        canonicalGuid.front() != L'{' || canonicalGuid.back() != L'}') {
        return false;
    }
    token->clear();
    token->reserve(32);
    for (std::size_t index = 1; index + 1 < canonicalGuid.size(); ++index) {
        if (canonicalGuid[index] != L'-') token->push_back(canonicalGuid[index]);
    }
    return token->size() == 32;
}

bool IsEndpointJournalForGuid(const std::filesystem::path& path,
    std::wstring_view endpointToken) {
    const std::wstring name = path.filename().wstring();
    constexpr std::wstring_view prefix = L"endpoint-";
    constexpr std::wstring_view suffix = L".apo-journal";
    if (name.size() != prefix.size() + 32 + 1 + endpointToken.size() + suffix.size() ||
        !std::wstring_view(name).starts_with(prefix) ||
        !std::wstring_view(name).ends_with(suffix)) {
        return false;
    }
    const std::size_t tokenStart = name.size() - suffix.size() - endpointToken.size();
    return tokenStart > 0 && name[tokenStart - 1] == L'-' &&
        SameName(std::wstring_view(name).substr(tokenStart, endpointToken.size()),
            endpointToken);
}

bool FindExistingRestoreJournal(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    ApoInstallJournal* restoreJournal,
    bool* found,
    std::wstring* errorMessage);

bool FindCompletedInstallationForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid,
    ApoInstallJournal* installation,
    bool* alreadyRestored,
    std::wstring* errorMessage) {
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
        if (candidate.phase != ApoInstallJournalPhase::AppliedPendingValidation) {
            if (errorMessage != nullptr) {
                *errorMessage = L"目标端点存在未完成或冲突的安装事务，请先用 --resume 处理其父事务";
            }
            return false;
        }
        ApoInstallJournal previousRestore;
        bool hasPreviousRestore = false;
        if (!FindExistingRestoreJournal(storageDirectory, candidate.transactionId,
                candidate.endpointGuid, &previousRestore, &hasPreviousRestore,
                errorMessage)) {
            return false;
        }
        if (hasPreviousRestore &&
            previousRestore.phase == ApoInstallJournalPhase::Restored) {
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
        *alreadyRestored = true;
        return true;
    }
    if (!found && errorMessage != nullptr) {
        *errorMessage = L"找不到该端点唯一且已完成的 APO 安装日志";
    }
    return found;
}

bool FindExistingRestoreJournal(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    ApoInstallJournal* restoreJournal,
    bool* found,
    std::wstring* errorMessage) {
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

ManagerResult ExecuteRestoreJournal(const std::filesystem::path& path,
    ApoInstallJournal* journal) {
    if (journal == nullptr) return {kExitBlocked, L"恢复事务日志为空。"};
    if (journal->phase == ApoInstallJournalPhase::Restored) {
        return {0, L"该端点的 FxProperties 已与安装前状态一致；没有执行新的设备写入。"};
    }
    Win32ApoInstallJournalDeviceStore deviceStore(journal->endpointId);
    const unsigned int maximumSteps =
        static_cast<unsigned int>(journal->operations.size()) + 1;
    for (unsigned int step = 0; step < maximumSteps; ++step) {
        const auto result = ExecuteNextApoInstallJournalOperation(
            path.wstring(), journal, deviceStore);
        switch (result.status) {
        case ApoInstallJournalExecutionStatus::Applied:
        case ApoInstallJournalExecutionStatus::RecoveredApplied:
            continue;
        case ApoInstallJournalExecutionStatus::AlreadyComplete:
            return {0, L"已恢复该端点安装前的 FxProperties 状态。\n\nAPO 软件组件和 Driver Store 包仍保留；本次操作只恢复所选端点的效果链。"};
        case ApoInstallJournalExecutionStatus::PendingRetry:
        case ApoInstallJournalExecutionStatus::DeviceUnavailable:
            return {kExitPending,
                L"恢复事务已安全暂停，可用 --resume-restore 恢复。\n\n恢复事务：" +
                    journal->transactionId + L"\n\n" + result.reason};
        case ApoInstallJournalExecutionStatus::Conflict:
        case ApoInstallJournalExecutionStatus::PackageRejected:
        case ApoInstallJournalExecutionStatus::JournalInvalid:
        case ApoInstallJournalExecutionStatus::PersistenceFailure:
        case ApoInstallJournalExecutionStatus::OutOfOrder:
            return {kExitBlocked,
                L"恢复事务已停止，未越过设备状态冲突或日志门禁。\n\n" + result.reason};
        }
    }
    return {kExitBlocked, L"恢复事务步骤数超过安全上限，已停止。"};
}

bool GetExistingProtectedStorageDirectory(std::filesystem::path* directory,
    std::wstring* errorMessage) {
    if (!GetProgramDataDirectory(directory, errorMessage)) return false;
    std::error_code error;
    if (!std::filesystem::is_directory(*directory, error) || error) {
        if (errorMessage != nullptr) {
            *errorMessage = L"尚无 APO 事务日志目录；所选端点没有可恢复的安装记录。";
        }
        return false;
    }
    return CreateOrVerifyApoInstallWorkflowStorageDirectory(*directory, errorMessage);
}

ManagerResult RunRestoreRequest(const ApoInstallManagerRequest& request) {
    if (request.endpointGuids.size() != 1) {
        return {kExitUsage, L"恢复请求必须且只能包含一个播放端点 GUID。"};
    }
    std::filesystem::path storageDirectory;
    std::wstring error;
    if (!GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"没有可安全读取的受保护 APO 安装事务目录。\n\n" + error};
    }
    ApoInstallJournal installation;
    bool alreadyRestored = false;
    if (!FindCompletedInstallationForEndpoint(storageDirectory,
            request.endpointGuids.front(), &installation, &alreadyRestored,
            &error)) {
        return {kExitBlocked, L"无法安全恢复所选端点。\n\n" + error};
    }
    if (alreadyRestored) {
        return {0, L"该端点已有已完成的恢复事务；没有执行新的设备写入。"};
    }

    ApoInstallJournal existingRestore;
    bool hasExistingRestore = false;
    if (!FindExistingRestoreJournal(storageDirectory, installation.transactionId,
            installation.endpointGuid, &existingRestore,
            &hasExistingRestore, &error)) {
        return {kExitBlocked, L"无法核验该端点的既有恢复事务。\n\n" + error};
    }
    if (hasExistingRestore) {
        if (existingRestore.phase == ApoInstallJournalPhase::Restored) {
            return {0, L"该端点的 FxProperties 已恢复；APO 软件组件和 Driver Store 包仍保留。"};
        }
        if (existingRestore.phase == ApoInstallJournalPhase::RestorePending ||
            existingRestore.phase == ApoInstallJournalPhase::Restoring) {
            const std::wstring confirmation =
                L"该端点已有未完成的 FxProperties 恢复事务。将按原写前日志继续逐项核验并恢复：\n\n" +
                installation.endpointId + L"\n\n恢复事务：" +
                existingRestore.transactionId + L"\n\n继续吗？";
            if (!Confirm(confirmation, L"Meeting Audio Normalizer APO 恢复")) {
                return {kExitCancelled, L"用户取消了 APO 恢复事务继续操作。"};
            }
            const auto existingRestorePath = storageDirectory /
                (L"restore-" + existingRestore.transactionId + L".apo-journal");
            return ExecuteRestoreJournal(existingRestorePath, &existingRestore);
        }
        return {kExitBlocked, L"该端点的既有恢复事务处于冲突状态，请先检查日志。"};
    }

    Win32ApoInstallJournalDeviceStore deviceStore(installation.endpointId);
    ApoInstallJournalDeviceSnapshot current;
    if (!deviceStore.Capture(&current, &error)) {
        return {kExitBlocked, L"无法取得稳定的端点恢复快照；没有修改设备。\n\n" + error};
    }
    std::wstring restoreTransactionId;
    if (!CreateGuid(&restoreTransactionId)) {
        return {kExitBlocked, L"无法创建恢复事务 GUID；没有修改设备。"};
    }
    ApoInstallJournal restoreJournal;
    if (!BuildApoInstallRestoreJournal(installation, current,
            restoreTransactionId, &restoreJournal, &error)) {
        return {kExitBlocked,
            L"当前 FxProperties 与可恢复的安装状态不匹配；没有修改设备。\n\n" + error};
    }
    if (restoreJournal.phase == ApoInstallJournalPhase::Restored) {
        const std::filesystem::path restorePath = storageDirectory /
            (L"restore-" + restoreJournal.transactionId + L".apo-journal");
        std::error_code pathError;
        if (std::filesystem::exists(restorePath, pathError) || pathError) {
            return {kExitBlocked, L"恢复日志路径已存在或无法检查；没有修改设备。"};
        }
        if (!SaveApoInstallJournal(restorePath.wstring(), restoreJournal, &error)) {
            return {kExitBlocked,
                L"无法记录端点已恢复到安装前状态；没有执行设备写入。\n\n" + error};
        }
        return {0, L"当前端点已经与安装前的 FxProperties 状态一致；没有执行设备写入。"};
    }

    const std::wstring confirmation =
        L"将把以下播放端点的 FxProperties 恢复到本次 APO 安装前记录的状态：\n\n" +
        installation.endpointId +
        L"\n\n只恢复该端点的效果链。APO 软件组件和 Driver Store 包会保留。\n\n继续吗？";
    if (!Confirm(confirmation, L"Meeting Audio Normalizer APO 恢复")) {
        return {kExitCancelled, L"用户取消了 APO 效果链恢复。"};
    }

    const std::filesystem::path restorePath = storageDirectory /
        (L"restore-" + restoreJournal.transactionId + L".apo-journal");
    std::error_code pathError;
    if (std::filesystem::exists(restorePath, pathError) || pathError) {
        return {kExitBlocked, L"恢复日志路径已存在或无法检查；没有修改设备。"};
    }
    if (!SaveApoInstallJournal(restorePath.wstring(), restoreJournal, &error)) {
        return {kExitBlocked, L"无法先行保存恢复写前日志；没有修改设备。\n\n" + error};
    }
    return ExecuteRestoreJournal(restorePath, &restoreJournal);
}

ManagerResult RunResumeRestoreRequest(const ApoInstallManagerRequest& request) {
    std::filesystem::path storageDirectory;
    std::wstring error;
    if (!GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"无法核验受保护恢复事务目录。\n\n" + error};
    }
    const std::filesystem::path restorePath = storageDirectory /
        (L"restore-" + request.transactionId + L".apo-journal");
    ApoInstallJournal restoreJournal;
    if (!LoadApoInstallJournal(restorePath.wstring(), &restoreJournal, &error) ||
        !SameName(restoreJournal.transactionId, request.transactionId) ||
        (restoreJournal.phase != ApoInstallJournalPhase::RestorePending &&
            restoreJournal.phase != ApoInstallJournalPhase::Restoring &&
            restoreJournal.phase != ApoInstallJournalPhase::Restored)) {
        return {kExitBlocked, L"恢复事务 GUID、文件或阶段无效。\n\n" + error};
    }
    if (restoreJournal.phase == ApoInstallJournalPhase::Restored) {
        return {0, L"该恢复事务已完成；APO 软件组件和 Driver Store 包仍保留。"};
    }
    ApoInstallJournal installation;
    bool alreadyRestored = false;
    if (!FindCompletedInstallationForEndpoint(storageDirectory,
            restoreJournal.endpointGuid, &installation, &alreadyRestored,
            &error) || alreadyRestored ||
        !SameName(installation.transactionId, restoreJournal.relatedTransactionId)) {
        return {kExitBlocked, L"恢复事务无法绑定到仍有效的已完成端点安装日志。"};
    }
    if (!Confirm(L"将继续执行受保护恢复日志中的单个端点 FxProperties 操作。\n\n恢复事务：" +
            request.transactionId +
            L"\n\nAPO 软件组件和 Driver Store 包仍会保留。继续吗？",
            L"Meeting Audio Normalizer APO 恢复")) {
        return {kExitCancelled, L"用户取消了 APO 恢复事务继续操作。"};
    }
    return ExecuteRestoreJournal(restorePath, &restoreJournal);
}

ManagerResult RunRequest(const ApoInstallManagerRequest& request) {
    std::wstring elevationError;
    if (!IsProcessElevated(&elevationError)) {
        return {kExitBlocked, elevationError};
    }
    if (request.action == ApoInstallManagerAction::InstallSelectedEndpoints) {
        return RunInstallRequest(request);
    }
    if (request.action == ApoInstallManagerAction::ResumeTransaction) {
        return RunResumeRequest(request);
    }
    if (request.action == ApoInstallManagerAction::RestoreSelectedEndpoint) {
        return RunRestoreRequest(request);
    }
    return RunResumeRestoreRequest(request);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argumentCount = 0;
    LPWSTR* rawArguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (rawArguments == nullptr) {
        MessageBoxW(nullptr, L"无法解析安装管理器命令行。", L"APO 安装管理器",
            MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return kExitUsage;
    }
    std::vector<std::wstring_view> arguments;
    if (argumentCount > 1) {
        arguments.reserve(static_cast<std::size_t>(argumentCount - 1));
        for (int index = 1; index < argumentCount; ++index) {
            arguments.emplace_back(rawArguments[index]);
        }
    }
    LocalFree(rawArguments);

    ApoInstallManagerRequest request;
    std::wstring error;
    if (!ParseApoInstallManagerRequest(arguments, &request, &error)) {
        MessageBoxW(nullptr,
            (error + L"\n\n支持的请求：--install {endpoint-guid} [...]、--resume {transaction-guid}、--restore {endpoint-guid} 或 --resume-restore {restore-guid}")
                .c_str(),
            L"APO 安装管理器请求无效",
            MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return kExitUsage;
    }

    ScopedCom com;
    const HRESULT initialized = com.Initialize();
    if (FAILED(initialized)) {
        MessageBoxW(nullptr, L"无法初始化 Windows 音频设备枚举。",
            L"APO 安装管理器", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
        return kExitBlocked;
    }
    const ManagerResult result = RunRequest(request);
    const UINT icon = result.exitCode == kExitRuntimeValidation
        ? MB_ICONINFORMATION
        : result.exitCode == kExitCancelled ? MB_ICONINFORMATION : MB_ICONERROR;
    MessageBoxW(nullptr, result.message.c_str(),
        L"Meeting Audio Normalizer APO 安装管理器",
        MB_OK | icon | MB_SETFOREGROUND);
    return result.exitCode;
}
