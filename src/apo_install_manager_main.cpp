#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_global_install_journal.h"
#include "meeting_audio/apo_install_journal_executor.h"
#include "meeting_audio/apo_install_manager_journal.h"
#include "meeting_audio/apo_install_manager_request.h"
#include "meeting_audio/apo_install_manager_result.h"
#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/apo_install_workflow_store.h"
#include "meeting_audio/session_manager.h"
#include "meeting_audio/win32_apo_driver_package.h"
#include "meeting_audio/win32_apo_global_install_device_store.h"
#include "meeting_audio/win32_apo_install_journal_device_store.h"
#include "meeting_audio/win32_apo_install_manager_result.h"
#include "meeting_audio/win32_apo_pnp_provision_device_store.h"

#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using namespace meeting_audio;
using namespace meeting_audio::apo_manager;

constexpr unsigned int kMaximumWorkflowSteps = 512;
constexpr wchar_t kSystemGainApoDllName[] =
    L"MeetingAudioNormalizerSystemGainAPO.dll";
constexpr wchar_t kAudioPolicyRegistryPath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
constexpr wchar_t kLegacyEfxRegistryValueName[] =
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7";
constexpr wchar_t kCompositeEfxRegistryValueName[] =
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15";

struct ManagerResult {
    int exitCode = kExitBlocked;
    std::wstring message;
    std::vector<ApoInstallManagerEndpointResult> endpoints;
    std::vector<std::wstring> recoveryTransactionIds;
};

ApoInstallManagerEndpointState EndpointStateForExitCode(int exitCode) {
    if (exitCode == 0) return ApoInstallManagerEndpointState::Completed;
    if (exitCode == kExitCancelled) return ApoInstallManagerEndpointState::Cancelled;
    if (exitCode == kExitPending) return ApoInstallManagerEndpointState::Paused;
    return ApoInstallManagerEndpointState::Failed;
}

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
    if (left.empty() || right.empty()) return left.empty() && right.empty();
    if (left.size() != right.size() ||
        left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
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

bool SameEndpointFxSnapshot(const ApoEndpointFxSnapshot& left,
    const ApoEndpointFxSnapshot& right) {
    if (!SameName(left.endpointId, right.endpointId) ||
        !SameName(left.endpointGuid, right.endpointGuid) ||
        left.keyExists != right.keyExists ||
        left.values.size() != right.values.size()) {
        return false;
    }
    for (const auto& value : left.values) {
        const auto match = std::find_if(right.values.begin(), right.values.end(),
            [&value](const ApoFxRegistryValue& candidate) {
                return SameName(value.name, candidate.name);
            });
        if (match == right.values.end() || value.type != match->type ||
            value.data != match->data) {
            return false;
        }
    }
    return true;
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
    bool classicGlobalMigration,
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
        if (component.status != ApoComponentPreflightStatus::NotInstalled &&
            component.status != ApoComponentPreflightStatus::Ready &&
            component.status !=
                ApoComponentPreflightStatus::PriorPackageUpdateCandidate &&
            component.status !=
                ApoComponentPreflightStatus::MicrosoftInboxFallbackReady) {
            if (errorMessage != nullptr) {
                *errorMessage = L"安装请求只接受组件尚未安装、本版本组件已精确就绪，或已核验的 Windows 10 Microsoft 通用回退组件；其他状态需先独立修复或恢复。";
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
                group.targets, packageDirectory, &preflight, errorMessage,
                classicGlobalMigration)) {
            return false;
        }
        for (std::size_t targetIndex = 0;
                targetIndex < group.targets.size(); ++targetIndex) {
            const auto* componentSnapshot = FindComponentSnapshot(
                componentSnapshots, group.targets[targetIndex].endpointId);
            if (componentSnapshot == nullptr ||
                targetIndex >= preflight.endpointFxSnapshots.size()) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"所选端点缺少组件或效果链预检快照。";
                }
                return false;
            }
            const auto endpointPreflight = ClassifyApoEndpointFxSnapshot(
                preflight.endpointFxSnapshots[targetIndex]);
            const auto componentPreflight =
                ClassifyApoEndpointComponentSnapshot(*componentSnapshot);
            const bool supportedAudioParent = IsApoInstallParentHardwareIdSupported(
                componentSnapshot->audioParentMatchingIds);
            const bool allowed = classicGlobalMigration
                ? CanMigrateClassicGlobalApoEndpoint(
                    endpointPreflight.status,
                    endpointPreflight.productReferenceKind,
                    componentPreflight.status, supportedAudioParent)
                : CanInstallApoEndpoint(
                    endpointPreflight.status,
                    endpointPreflight.productReferenceKind,
                    componentPreflight.status, supportedAudioParent);
            if (!allowed) {
                if (errorMessage != nullptr) {
                    *errorMessage = classicGlobalMigration
                        ? L"迁移只接受唯一 ClassicGlobal EFX 引用、受支持父设备，以及可由事务安装器安全处理的组件状态。"
                        : L"所选端点必须具有可安全追加的效果链、受支持父设备，以及未安装或精确就绪的本产品组件。";
                }
                return false;
            }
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
    std::span<const PlannedParentTransaction> transactions,
    bool classicGlobalMigration = false) {
    std::wstring text = classicGlobalMigration
        ? L"Meeting Audio Normalizer 将把以下播放设备从 ClassicGlobal APO 迁移到组件化 APO：\n\n"
        : L"Meeting Audio Normalizer 将在以下播放设备安装或关联 APO：\n\n";
    for (const auto& endpoint : endpoints) {
        text += L"• " + endpoint.friendlyName + L"\n";
    }
    const auto readyTransactions = static_cast<std::size_t>(std::count_if(
        transactions.begin(), transactions.end(), [](const auto& transaction) {
            return transaction.journal.phase == ApoPnpProvisionPhase::ComponentReady;
        }));
    const auto provisionTransactions = transactions.size() - readyTransactions;
    text += L"\n将创建 " + std::to_wstring(transactions.size()) + L" 个父设备事务。";
    if (readyTransactions != 0) {
        text += L"\n其中 " + std::to_wstring(readyTransactions) +
            (classicGlobalMigration
                ? L" 个父设备的精确 APO 组件已安装并启动；迁移只会使用写前日志替换所选端点的唯一产品 CLSID，不重新安装父驱动。"
                : L" 个父设备的精确 APO 组件已安装并启动；只会为所选端点追加 EFX，不重新安装父驱动。");
    }
    if (provisionTransactions != 0) {
        text += L"\n另有 " + std::to_wstring(provisionTransactions) +
            L" 个父设备需要完成组件包与 Extension INF 配置，可能重新安装对应的当前音频父驱动。";
    }
    if (classicGlobalMigration) {
        text += L"\nClassicGlobal 注册和 DLL 保留；Composite EFX 中其他 APO 的值与顺序保留。"
            L"若组件化运行验证失败，可通过端点恢复日志恢复原 Global 链。";
    }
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

bool GetExistingProtectedStorageDirectory(std::filesystem::path* directory,
    std::wstring* errorMessage);

struct GlobalInstallJournalSet {
    std::vector<std::pair<std::filesystem::path, ApoGlobalInstallJournal>> installs;
    std::vector<std::pair<std::filesystem::path, ApoGlobalInstallJournal>> restores;
};

bool BuildGlobalJournalPath(const std::filesystem::path& storageDirectory,
    const std::wstring& transactionId, bool isRestore,
    std::filesystem::path* path) {
    if (path == nullptr) return false;
    *path = storageDirectory / ((isRestore ? L"global-restore-" : L"global-") +
        transactionId + L".apo-journal");
    return true;
}

bool LoadGlobalInstallJournalSet(const std::filesystem::path& storageDirectory,
    GlobalInstallJournalSet* journalSet, std::wstring* errorMessage) {
    if (journalSet == nullptr) return false;
    GlobalInstallJournalSet loaded;
    std::error_code iteratorError;
    std::filesystem::directory_iterator iterator(storageDirectory, iteratorError);
    if (iteratorError) {
        if (errorMessage != nullptr) {
            *errorMessage = L"无法枚举受保护的全局 APO 事务目录: " +
                std::to_wstring(iteratorError.value());
        }
        return false;
    }
    for (const auto& entry : iterator) {
        const std::wstring filename = entry.path().filename().native();
        if (filename.size() < 7 || filename.substr(0, 7) != L"global-" ||
            entry.path().extension().native() != L".apo-journal") {
            continue;
        }
        const DWORD attributes = GetFileAttributesW(entry.path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if (errorMessage != nullptr) {
                *errorMessage = L"全局 APO 事务路径不是普通文件: " + filename;
            }
            return false;
        }
        ApoGlobalInstallJournal journal;
        std::wstring loadError;
        if (!LoadApoGlobalInstallJournal(entry.path().wstring(), &journal,
                &loadError)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"拒绝忽略损坏的全局 APO 事务日志 " + filename +
                    L"：" + loadError;
            }
            return false;
        }
        const bool filenameIsRestore = filename.rfind(L"global-restore-", 0) == 0;
        if (filenameIsRestore != journal.isRestore) {
            if (errorMessage != nullptr) {
                *errorMessage = L"全局 APO 事务文件名与日志类型不一致: " + filename;
            }
            return false;
        }
        std::filesystem::path expectedPath;
        if (!BuildGlobalJournalPath(storageDirectory, journal.transactionId,
                journal.isRestore, &expectedPath) ||
            !SameName(expectedPath.filename().native(), filename)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"全局 APO 事务文件名与 GUID 不一致: " + filename;
            }
            return false;
        }
        auto& destination = journal.isRestore ? loaded.restores : loaded.installs;
        destination.emplace_back(entry.path(), std::move(journal));
    }
    *journalSet = std::move(loaded);
    return true;
}

const ApoGlobalInstallJournal* FindRestoreForInstall(
    const GlobalInstallJournalSet& journalSet, std::wstring_view installId) {
    const ApoGlobalInstallJournal* match = nullptr;
    for (const auto& entry : journalSet.restores) {
        if (!SameName(entry.second.relatedTransactionId, installId)) continue;
        if (match != nullptr) return nullptr;
        match = &entry.second;
    }
    return match;
}

bool CollectActiveGlobalInstallations(const GlobalInstallJournalSet& journalSet,
    std::vector<const ApoGlobalInstallJournal*>* active,
    std::wstring* errorMessage) {
    if (active == nullptr) return false;
    std::vector<const ApoGlobalInstallJournal*> found;
    for (const auto& entry : journalSet.installs) {
        const auto& journal = entry.second;
        if (journal.phase == ApoGlobalInstallJournalPhase::Prepared &&
            std::all_of(journal.operations.begin(), journal.operations.end(),
                [](const auto& operation) {
                    return operation.state == ApoGlobalInstallOperationState::Planned;
                })) {
            continue;
        }
        if (journal.phase != ApoGlobalInstallJournalPhase::AppliedPendingValidation) {
            if (errorMessage != nullptr) {
                *errorMessage = L"存在未完成或冲突的全局 APO 安装事务，请先用 --resume 处理：" +
                    journal.transactionId;
            }
            return false;
        }
        const auto* restore = FindRestoreForInstall(journalSet, journal.transactionId);
        if (restore == nullptr) {
            const bool anyRelatedRestore = std::any_of(
                journalSet.restores.begin(), journalSet.restores.end(),
                [&journal](const auto& candidate) {
                    return SameName(candidate.second.relatedTransactionId,
                        journal.transactionId);
                });
            if (anyRelatedRestore) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"安装端点已有多个或损坏的关联恢复事务，拒绝修改共享 APO 注册。";
                }
                return false;
            }
            found.push_back(&journal);
        } else if (restore->phase != ApoGlobalInstallJournalPhase::Restored) {
            if (errorMessage != nullptr) {
                *errorMessage = L"存在未完成的全局 APO 恢复事务，请先用 --resume-restore 处理：" +
                    restore->transactionId;
            }
            return false;
        }
    }
    *active = std::move(found);
    return true;
}

bool GetWindowsBuildNumber(std::uint32_t* buildNumber) {
    if (buildNumber == nullptr) return false;
    using RtlGetVersionFunction = LONG (WINAPI *)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto rtlGetVersion = ntdll != nullptr
        ? reinterpret_cast<RtlGetVersionFunction>(GetProcAddress(ntdll, "RtlGetVersion"))
        : nullptr;
    if (rtlGetVersion == nullptr) return false;
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (rtlGetVersion(&version) < 0) return false;
    *buildNumber = version.dwBuildNumber;
    return true;
}

bool SameRegistryValue(const std::optional<ApoFxRegistryValue>& left,
    const std::optional<ApoFxRegistryValue>& right) {
    if (left.has_value() != right.has_value()) return false;
    return !left.has_value() || (SameName(left->name, right->name) &&
        left->type == right->type && left->data == right->data);
}

const ApoFxRegistryValue* FindEndpointFxValue(
    const ApoEndpointFxSnapshot& snapshot, std::wstring_view name) {
    const auto found = std::find_if(snapshot.values.begin(), snapshot.values.end(),
        [name](const auto& value) { return SameName(value.name, name); });
    return found == snapshot.values.end() ? nullptr : &*found;
}

ApoFxRegistryValue MakeCompositeEfxValue(
    std::span<const std::wstring> clsids) {
    ApoFxRegistryValue value;
    value.name = kCompositeEfxRegistryValueName;
    value.type = REG_MULTI_SZ;
    std::wstring data;
    for (const auto& clsid : clsids) {
        data.append(clsid);
        data.push_back(L'\0');
    }
    data.push_back(L'\0');
    value.data.resize(data.size() * sizeof(wchar_t));
    std::memcpy(value.data.data(), data.data(), value.data.size());
    return value;
}

bool AppendEndpointFxInstallOperation(ApoGlobalInstallJournal* journal,
    const ApoEndpointFxSnapshot& original, std::wstring valueName,
    std::optional<ApoFxRegistryValue> desired) {
    ApoGlobalInstallJournalOperation operation;
    operation.kind = ApoGlobalInstallOperationKind::RegistryValue;
    operation.objectPath = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" +
        journal->endpointGuid + L"\\FxProperties";
    operation.valueName = std::move(valueName);
    operation.expectedKeyExists = original.keyExists;
    operation.desiredKeyExists = true;
    const auto* existing = FindEndpointFxValue(original, operation.valueName);
    if (existing != nullptr) operation.expectedValue = *existing;
    operation.desiredValue = std::move(desired);
    journal->operations.push_back(std::move(operation));
    return true;
}

bool IsGlobalRegistrationPath(std::wstring_view path) {
    constexpr std::wstring_view classBase =
        L"SOFTWARE\\Classes\\CLSID\\{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}";
    return (path.size() >= classBase.size() &&
            SameName(path.substr(0, classBase.size()), classBase) &&
            (path.size() == classBase.size() || path[classBase.size()] == L'\\')) ||
        SameName(path,
            L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}") ||
        SameName(path, kAudioPolicyRegistryPath);
}

bool BuildGlobalInstallJournal(const std::wstring& endpointGuid,
    const AudioEndpointInfo& endpoint, const std::filesystem::path& sourceDllPath,
    const std::filesystem::path& targetDllPath, bool allowUnprotectedAudio,
    const GlobalInstallJournalSet& existingJournals,
    ApoGlobalInstallJournal* journal, std::wstring* errorMessage) {
    if (journal == nullptr) return false;
    std::uint32_t osBuild = 0;
    if (!GetWindowsBuildNumber(&osBuild) || osBuild < 19041 || osBuild >= 22000) {
        if (errorMessage != nullptr) {
            *errorMessage = L"传统全局 APO 路径仅支持 Windows 10 build 19041 及以上；Windows 11 使用组件化安装。";
        }
        return false;
    }
    std::wstring transactionId;
    if (!CreateGuid(&transactionId)) {
        if (errorMessage != nullptr) *errorMessage = L"无法创建全局 APO 事务 GUID。";
        return false;
    }
    ApoGlobalInstallJournal prepared;
    prepared.transactionId = std::move(transactionId);
    prepared.endpointId = endpoint.id;
    prepared.endpointGuid = endpointGuid;
    prepared.osBuild = osBuild;
    prepared.sourceDllPath = sourceDllPath.native();
    prepared.targetDllPath = targetDllPath.native();
    prepared.allowUnprotectedAudio = allowUnprotectedAudio;
    FILETIME startedAt{};
    GetSystemTimeAsFileTime(&startedAt);
    prepared.startedAtFileTime = (static_cast<std::uint64_t>(startedAt.dwHighDateTime) << 32) |
        startedAt.dwLowDateTime;
    std::array<wchar_t, 32768> managerPath{};
    const DWORD managerPathLength = GetModuleFileNameW(nullptr,
        managerPath.data(), static_cast<DWORD>(managerPath.size()));
    std::wstring managerSignerName;
    std::wstring managerSignerThumbprint;
    if (managerPathLength == 0 || managerPathLength >= managerPath.size() ||
        !VerifyAuthenticodeFileIdentity(
            std::filesystem::path(managerPath.data()), &managerSignerName,
            &managerSignerThumbprint, &prepared.managerSha256, errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"无法验证安装管理器的 Authenticode 签名与 SHA-256 摘要。";
        }
        return false;
    }
    if (!VerifyAuthenticodeFileIdentity(sourceDllPath,
            &prepared.dllSignerName, &prepared.dllSignerThumbprint,
            &prepared.dllSha256, errorMessage)) {
        return false;
    }
    if (!SameName(managerSignerThumbprint, prepared.dllSignerThumbprint)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"安装管理器与 APO DLL 的签名者不同，拒绝混装。";
        }
        return false;
    }
    std::vector<ApoGlobalRegistrationValue> registrationValues;
    if (!ReadSystemGainApoGlobalRegistrationValues(sourceDllPath, targetDllPath,
            &registrationValues, errorMessage) || registrationValues.size() != 15) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"从签名 APO DLL 读取的注册元数据数量异常。";
        }
        return false;
    }
    if (!CaptureApoEndpointFxSnapshot(endpoint.id, &prepared.originalFx,
            errorMessage)) {
        return false;
    }
    if (!SameName(prepared.originalFx.endpointGuid, endpointGuid)) {
        if (errorMessage != nullptr) *errorMessage = L"端点完整 ID 与请求 GUID 不一致。";
        return false;
    }
    std::vector<const ApoGlobalInstallJournal*> active;
    if (!CollectActiveGlobalInstallations(existingJournals, &active,
            errorMessage)) {
        return false;
    }
    if (std::any_of(active.begin(), active.end(), [&endpointGuid](const auto* install) {
            return SameName(install->endpointGuid, endpointGuid);
        })) {
        if (errorMessage != nullptr) *errorMessage = L"所选端点已有未恢复的全局 APO 安装事务。";
        return false;
    }

    const auto fxPreflight = ClassifyApoEndpointFxSnapshot(prepared.originalFx);
    std::vector<std::wstring> efxChain;
    if (!BuildClassicGlobalApoEndpointEfxChain(prepared.originalFx,
            &efxChain)) {
        if (errorMessage != nullptr) *errorMessage = L"无法安全解析端点现有 EFX 链。";
        return false;
    }
    const bool replacingComponentizedApo =
        fxPreflight.status == ApoInstallPreflightStatus::ProductApoReferenceFound;
    if (replacingComponentizedApo) {
        std::vector<std::wstring> migratedChain;
        if (!BuildClassicGlobalApoMigrationChain(efxChain, &migratedChain)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"端点已引用产品 APO，但没有恰好一个可迁移的组件化 CLSID；拒绝重复安装或覆盖效果链。";
            }
            return false;
        }
        const std::vector<std::wstring> endpointIds{endpoint.id};
        std::vector<ApoEndpointComponentSnapshot> componentSnapshots;
        if (!CaptureApoEndpointComponentSnapshots(endpointIds,
                &componentSnapshots, errorMessage) || componentSnapshots.size() != 1) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                *errorMessage = L"无法核验组件化 APO 与所选端点的父设备关系。";
            }
            return false;
        }
        const auto& componentSnapshot = componentSnapshots.front();
        const auto componentPreflight =
            ClassifyApoEndpointComponentSnapshot(componentSnapshot);
        if (componentPreflight.status != ApoComponentPreflightStatus::Ready ||
            !componentSnapshot.endpointPresent ||
            !componentSnapshot.supportedAudioParentFound ||
            !componentSnapshot.audioParentStarted ||
            !SameName(componentSnapshot.endpointGuid, endpointGuid)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"组件化 APO 的 PnP 身份、父设备或端点不匹配；拒绝迁移到经典全局 APO。";
            }
            return false;
        }
        efxChain = std::move(migratedChain);
    } else if (!CanAppendApoToEndpointEfxChain(fxPreflight.status)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"端点 EFX 预检拒绝安装：" + fxPreflight.reason;
        }
        return false;
    }

    for (const auto* install : active) {
        if (!SameName(install->targetDllPath, prepared.targetDllPath) ||
            !SameName(install->dllSha256, prepared.dllSha256) ||
            !SameName(install->dllSignerThumbprint, prepared.dllSignerThumbprint)) {
            if (errorMessage != nullptr) *errorMessage = L"其他端点正在使用不同身份的全局 APO，拒绝共享注册。";
            return false;
        }
    }
    ApoGlobalRegistrationSnapshot registrationSnapshot;
    if (!CaptureApoGlobalRegistrationSnapshot(&registrationSnapshot,
            errorMessage)) {
        return false;
    }
    const auto registrationStatus =
        ClassifyApoGlobalRegistrationSnapshot(registrationSnapshot);
    std::wstring audioEngineRegistrationPath;
    std::uint32_t expectedAudioEngineValueCount = 0;
    for (const auto& registration : registrationValues) {
        if (SameName(registration.value.name, L"FriendlyName")) {
            audioEngineRegistrationPath = registration.keyPath;
            break;
        }
    }
    if (audioEngineRegistrationPath.empty()) {
        if (errorMessage != nullptr) *errorMessage = L"签名 APO DLL 未提供唯一 AudioEngine 注册路径。";
        return false;
    }
    for (const auto& registration : registrationValues) {
        if (SameName(registration.keyPath, audioEngineRegistrationPath)) {
            ++expectedAudioEngineValueCount;
        }
    }
    const bool adoptingAudioEngineOnlyRegistration =
        registrationStatus == ApoGlobalRegistrationStatus::RegistrationIncomplete &&
        CanAdoptApoGlobalAudioEngineOnlyRegistration(registrationSnapshot,
            expectedAudioEngineValueCount);
    if (active.empty() && registrationStatus != ApoGlobalRegistrationStatus::NotRegistered &&
        !adoptingAudioEngineOnlyRegistration) {
        if (errorMessage != nullptr) {
            *errorMessage = L"发现没有本产品活动事务可归属的全局 APO 注册；只读快照要求先人工核实，不接管或覆盖。";
        }
        return false;
    }
    if (!active.empty() && registrationStatus != ApoGlobalRegistrationStatus::Registered) {
        if (errorMessage != nullptr) *errorMessage = L"已有端点事务存在，但全局 APO 注册不完整；请先恢复原事务。";
        return false;
    }

    ApoGlobalInstallJournalOperation fileOperation;
    fileOperation.kind = ApoGlobalInstallOperationKind::ApoDllFile;
    fileOperation.objectPath = targetDllPath.native();
    ApoGlobalInstallOperationSnapshot fileSnapshot;
    if (!CaptureApoGlobalInstallOperationSnapshot(fileOperation, &fileSnapshot,
            errorMessage)) {
        return false;
    }
    if (active.empty() && fileSnapshot.fileExists) {
        if (errorMessage != nullptr) *errorMessage = L"受保护安装路径已有未归属 DLL，拒绝覆盖或接管。";
        return false;
    }
    if (!active.empty() && (!fileSnapshot.fileExists ||
            !SameName(fileSnapshot.fileSha256, prepared.dllSha256))) {
        if (errorMessage != nullptr) *errorMessage = L"活动端点的受保护 APO DLL 摘要与本次制品不一致。";
        return false;
    }
    fileOperation.expectedFileExists = fileSnapshot.fileExists;
    fileOperation.expectedFileSha256 = fileSnapshot.fileSha256;
    fileOperation.desiredFileExists = true;
    fileOperation.desiredFileSha256 = prepared.dllSha256;
    prepared.operations.push_back(std::move(fileOperation));

    ApoGlobalInstallJournalOperation fileAccessOperation;
    fileAccessOperation.kind =
        ApoGlobalInstallOperationKind::ApoDllFileAccess;
    fileAccessOperation.objectPath = targetDllPath.native();
    fileAccessOperation.expectedFileExists = true;
    fileAccessOperation.expectedFileSha256 = prepared.dllSha256;
    fileAccessOperation.desiredFileExists = true;
    fileAccessOperation.desiredFileSha256 = prepared.dllSha256;
    prepared.operations.push_back(std::move(fileAccessOperation));

    std::map<std::wstring, bool> simulatedKeyStates;
    for (const auto& registration : registrationValues) {
        ApoGlobalInstallJournalOperation probe;
        probe.kind = ApoGlobalInstallOperationKind::RegistryValue;
        probe.objectPath = registration.keyPath;
        probe.valueName = registration.value.name;
        ApoGlobalInstallOperationSnapshot current;
        if (!CaptureApoGlobalInstallOperationSnapshot(probe, &current,
                errorMessage)) {
            return false;
        }
        if (active.empty() && current.registryValue.has_value()) {
            const bool exactExistingAudioEngineValue =
                adoptingAudioEngineOnlyRegistration &&
                SameName(registration.keyPath, audioEngineRegistrationPath) &&
                current.registryValue.has_value() &&
                AreApoGlobalAudioEngineRegistrationValuesCompatible(
                    *current.registryValue, registration.value);
            if (!exactExistingAudioEngineValue) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"全局 APO 注册值与签名制品不匹配，拒绝覆盖或接管：" +
                        registration.keyPath + L"\\" + registration.value.name;
                }
                return false;
            }
        } else if (adoptingAudioEngineOnlyRegistration &&
            SameName(registration.keyPath, audioEngineRegistrationPath)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"残留 AudioEngine 注册值集合与签名制品不完整；拒绝补写。";
            }
            return false;
        }
        if (!active.empty() && !SameRegistryValue(current.registryValue,
                registration.value)) {
            if (errorMessage != nullptr) *errorMessage = L"全局 APO 注册与活动制品元数据不一致。";
            return false;
        }
        ApoGlobalInstallJournalOperation operation = std::move(probe);
        operation.expectedKeyExists = simulatedKeyStates.contains(operation.objectPath)
            ? simulatedKeyStates[operation.objectPath] : current.keyExists;
        operation.expectedValue = current.registryValue;
        operation.desiredKeyExists = true;
        operation.desiredValue = registration.value;
        simulatedKeyStates[operation.objectPath] = true;
        prepared.operations.push_back(std::move(operation));
    }

    ApoGlobalInstallJournalOperation policyProbe;
    policyProbe.kind = ApoGlobalInstallOperationKind::RegistryValue;
    policyProbe.objectPath = kAudioPolicyRegistryPath;
    policyProbe.valueName = L"DisableProtectedAudioDG";
    ApoGlobalInstallOperationSnapshot policySnapshot;
    if (!CaptureApoGlobalInstallOperationSnapshot(policyProbe, &policySnapshot,
            errorMessage)) {
        return false;
    }
    policyProbe.expectedKeyExists = policySnapshot.keyExists;
    policyProbe.expectedValue = policySnapshot.registryValue;
    policyProbe.desiredKeyExists = policySnapshot.keyExists;
    policyProbe.desiredValue = policySnapshot.registryValue;
    if (allowUnprotectedAudio) {
        ApoFxRegistryValue enabled;
        enabled.name = policyProbe.valueName;
        enabled.type = REG_DWORD;
        const DWORD one = 1;
        enabled.data.resize(sizeof(one));
        std::memcpy(enabled.data.data(), &one, sizeof(one));
        policyProbe.desiredKeyExists = true;
        policyProbe.desiredValue = std::move(enabled);
    }
    prepared.operations.push_back(std::move(policyProbe));

    if (!replacingComponentizedApo) {
        efxChain.push_back(L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}");
    }
    AppendEndpointFxInstallOperation(&prepared, prepared.originalFx,
        kCompositeEfxRegistryValueName, MakeCompositeEfxValue(efxChain));
    if (FindEndpointFxValue(prepared.originalFx,
            kLegacyEfxRegistryValueName) != nullptr) {
        AppendEndpointFxInstallOperation(&prepared, prepared.originalFx,
            kLegacyEfxRegistryValueName, std::nullopt);
    }
    if (!ValidateApoGlobalInstallJournal(prepared, errorMessage)) return false;
    *journal = std::move(prepared);
    return true;
}

bool GlobalOperationCurrentMatches(const ApoGlobalInstallJournalOperation& operation,
    std::wstring* errorMessage, bool allowMissingRegistryKey = false) {
    ApoGlobalInstallOperationSnapshot current;
    if (!CaptureApoGlobalInstallOperationSnapshot(operation, &current,
            errorMessage)) return false;
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        const bool keyMatches = operation.desiredKeyExists == current.keyExists ||
            (allowMissingRegistryKey && !current.keyExists &&
                !current.registryValue.has_value());
        return keyMatches && SameRegistryValue(operation.desiredValue,
            current.registryValue);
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

bool SaveGlobalJournal(const std::filesystem::path& path,
    const ApoGlobalInstallJournal& journal, std::wstring* errorMessage) {
    return SaveApoGlobalInstallJournal(path.wstring(), journal, errorMessage);
}

ManagerResult RunGlobalInstallTransaction(
    const std::filesystem::path& journalPath,
    ApoGlobalInstallJournal* journal) {
    if (journal == nullptr) return {kExitBlocked, L"全局 APO 事务日志为空。"};
    if (journal->phase == ApoGlobalInstallJournalPhase::Conflict) {
        return {kExitBlocked, L"全局 APO 事务处于冲突状态，拒绝覆盖。\n\n" + journal->lastError};
    }
    std::wstring error;
    for (unsigned int step = 0; step < 1024; ++step) {
        std::size_t operationIndex = journal->operations.size();
        for (std::size_t index = 0; index < journal->operations.size(); ++index) {
            if (journal->operations[index].state != ApoGlobalInstallOperationState::Applied) {
                operationIndex = index;
                break;
            }
            const bool operationWasSuperseded =
                IsApoGlobalRestoreOperationSupersededByAppliedRemoval(*journal, index);
            if (!operationWasSuperseded &&
                !GlobalOperationCurrentMatches(journal->operations[index], &error)) {
                const auto changedKind = journal->operations[index].kind;
                const auto changedObjectPath = journal->operations[index].objectPath;
                const auto changedValueName = journal->operations[index].valueName;
                if (!MarkApoGlobalInstallJournalConflict(journal, index,
                        L"先前完成的全局 APO 操作已被外部修改，拒绝继续。",
                        &error)) {
                    return {kExitBlocked,
                        L"全局 APO 事务发现已完成操作发生变化，但无法记录冲突状态。\n\n" + error};
                }
                if (!SaveGlobalJournal(journalPath, *journal, &error)) {
                    return {kExitBlocked,
                        L"全局 APO 事务发现已完成操作发生变化，但无法保存冲突状态。\n\n" + error};
                }
                std::wstring location = changedObjectPath;
                if (changedKind == ApoGlobalInstallOperationKind::RegistryValue) {
                    if (changedValueName.empty()) {
                        location += L"\n默认值";
                    } else {
                        location += L"\n值：" + changedValueName;
                    }
                }
                return {kExitBlocked,
                    L"全局 APO 事务发现已完成操作与当前系统状态不一致。事务已保存为冲突状态并停止后续写入。\n\n事务：" +
                        journal->transactionId + L"\n操作：" +
                        std::to_wstring(index + 1) + L"\n位置：" + location +
                        L"\n\n没有覆盖该位置的当前状态。请先核对外部变更，再使用事务恢复流程。"};
            }
        }
        if (operationIndex == journal->operations.size()) {
            return journal->isRestore
                ? ManagerResult{0, L"全局 APO 注册、受保护策略与端点 EFX 已恢复到写前状态。\n\n恢复事务：" + journal->transactionId}
                : ManagerResult{kExitRuntimeValidation, L"全局 APO 注册和端点 EFX 已按事务日志写入并逐项读回；AudioDG 加载与实际增益仍待验证。\n\n事务：" + journal->transactionId};
        }
        auto& operation = journal->operations[operationIndex];
        if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess &&
            operation.state == ApoGlobalInstallOperationState::Planned &&
            operation.expectedFileDaclSddl.empty() &&
            operation.desiredFileDaclSddl.empty()) {
            if (!PrepareApoDllFileAccessOperation(&operation, &error)) {
                return {kExitBlocked,
                    L"无法准备 AudioDG 对 APO DLL 的最小只读访问权限；尚未修改该权限。\n\n" + error};
            }
            ++journal->revision;
            if (!SaveGlobalJournal(journalPath, *journal, &error)) {
                return {kExitBlocked,
                    L"AudioDG DLL 访问权限写前状态无法落盘；尚未修改该权限。\n\n" + error};
            }
        }
        auto recovery = PlanApoGlobalInstallJournalRecovery(*journal,
            operationIndex, [&]() {
                ApoGlobalInstallOperationSnapshot current;
                CaptureApoGlobalInstallOperationSnapshot(
                    journal->operations[operationIndex], &current, &error);
                return current;
            }());
        if (recovery.action == ApoGlobalInstallRecoveryAction::Conflict ||
            recovery.action == ApoGlobalInstallRecoveryAction::InvalidJournal ||
            recovery.action == ApoGlobalInstallRecoveryAction::OutOfOrder) {
            if (!MarkApoGlobalInstallJournalConflict(journal, operationIndex,
                    recovery.reason, &error)) {
                return {kExitBlocked,
                    L"事务冲突，但无法将冲突状态写入内存日志。\n\n" + error};
            }
            if (!SaveGlobalJournal(journalPath, *journal, &error)) {
                return {kExitBlocked, L"事务冲突且无法持久化冲突状态。\n\n" + error};
            }
            return {kExitBlocked, L"事务停止于状态冲突，未覆盖外部修改。\n\n" + recovery.reason};
        }
        if (operation.state == ApoGlobalInstallOperationState::Planned) {
            if (!BeginApoGlobalInstallJournalOperation(journal, operationIndex,
                    &error) || !SaveGlobalJournal(journalPath, *journal, &error)) {
                return {kExitBlocked, L"无法持久化全局 APO 写入意图；未执行该操作。\n\n" + error};
            }
        } else if (recovery.action == ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash) {
            ApoGlobalInstallOperationSnapshot current;
            if (!CaptureApoGlobalInstallOperationSnapshot(operation, &current, &error) ||
                !RecordApoGlobalInstallJournalOperationRecovered(journal,
                    operationIndex, current, &error) ||
                !SaveGlobalJournal(journalPath, *journal, &error)) {
                return {kExitBlocked, L"无法确认已写入的全局 APO 操作。\n\n" + error};
            }
            continue;
        }
        if (operation.state != ApoGlobalInstallOperationState::IntentDurable) {
            return {kExitBlocked, L"全局 APO 事务阶段不允许继续执行。"};
        }
        if (recovery.action == ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash) {
            ApoGlobalInstallOperationSnapshot current;
            if (!CaptureApoGlobalInstallOperationSnapshot(operation, &current, &error) ||
                !RecordApoGlobalInstallJournalOperationRecovered(journal,
                    operationIndex, current, &error) ||
                !SaveGlobalJournal(journalPath, *journal, &error)) {
                return {kExitBlocked, L"无法确认写入前已完成的全局 APO 操作。\n\n" + error};
            }
            continue;
        }
        if (recovery.action == ApoGlobalInstallRecoveryAction::RetryAfterCrash ||
            recovery.action == ApoGlobalInstallRecoveryAction::Execute) {
            std::wstring applyError;
            if (!ApplyApoGlobalInstallOperationIfExpected(operation,
                    std::filesystem::path(journal->sourceDllPath), &applyError)) {
                ApoGlobalInstallOperationSnapshot afterFailure;
                if (CaptureApoGlobalInstallOperationSnapshot(operation,
                        &afterFailure, &error)) {
                    const auto afterPlan = PlanApoGlobalInstallJournalRecovery(
                        *journal, operationIndex, afterFailure);
                    if (afterPlan.action == ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash &&
                        RecordApoGlobalInstallJournalOperationRecovered(journal,
                            operationIndex, afterFailure, &error) &&
                        SaveGlobalJournal(journalPath, *journal, &error)) {
                        continue;
                    }
                    if (afterPlan.action == ApoGlobalInstallRecoveryAction::Conflict) {
                        if (!MarkApoGlobalInstallJournalConflict(journal,
                                operationIndex, afterPlan.reason, &error)) {
                            return {kExitBlocked,
                                L"全局 APO 写后发现冲突，但无法记录冲突状态。\n\n" + error};
                        }
                        if (!SaveGlobalJournal(journalPath, *journal, &error)) {
                            return {kExitBlocked,
                                L"写入冲突状态时无法持久化事务日志。\n\n" + error};
                        }
                        return {kExitBlocked,
                            L"全局 APO 写入后发现外部冲突，已停止覆盖。\n\n" +
                                afterPlan.reason};
                    }
                }
                error = std::move(applyError);
                journal->lastError = error;
                ++journal->revision;
                SaveGlobalJournal(journalPath, *journal, nullptr);
                return {kExitPending, L"全局 APO 事务已安全暂停，可用相同事务 ID 恢复。\n\n事务：" +
                    journal->transactionId + L"\n\n" + error,
                    {}, {journal->transactionId}};
            }
            ApoGlobalInstallOperationSnapshot after;
            if (!CaptureApoGlobalInstallOperationSnapshot(operation, &after,
                    &error) || !CompleteApoGlobalInstallJournalOperation(
                    journal, operationIndex, after, &error) ||
                !SaveGlobalJournal(journalPath, *journal, &error)) {
                return {kExitPending, L"全局 APO 写后核验或日志落盘尚未完成，可用同一事务恢复。\n\n事务：" +
                    journal->transactionId + L"\n\n" + error,
                    {}, {journal->transactionId}};
            }
        }
    }
    return {kExitBlocked, L"全局 APO 事务步骤数超过上限。"};
}

ManagerResult RunGlobalInstallRequest(const ApoInstallManagerRequest& request) {
    if (request.endpointGuids.size() != 1) {
        return {kExitUsage, L"全局 APO 安装一次只接受一个播放端点 GUID。"};
    }
    std::wstring error;
    std::filesystem::path storageDirectory;
    if (!CreateOrLoadStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"无法建立或核验受保护事务目录；没有改动设备。\n\n" + error};
    }
    std::filesystem::path executableDirectory;
    if (!GetExecutableDirectory(&executableDirectory, &error)) {
        return {kExitBlocked, error};
    }
    const auto sourceDllPath = executableDirectory / L"apo-packages" /
        kSystemGainApoDllName;
    const auto targetDllPath = storageDirectory / kSystemGainApoDllName;
    std::vector<AudioEndpointInfo> endpoints;
    if (!EnumerateRequestedEndpoints(request.endpointGuids, &endpoints, &error) ||
        endpoints.size() != 1) {
        return {kExitBlocked, L"只读预检拒绝了端点请求；没有修改设备。\n\n" + error};
    }
    GlobalInstallJournalSet existing;
    if (!LoadGlobalInstallJournalSet(storageDirectory, &existing, &error)) {
        return {kExitBlocked, L"无法核验已有全局 APO 事务。\n\n" + error};
    }
    ApoGlobalInstallJournal journal;
    if (!BuildGlobalInstallJournal(request.endpointGuids.front(), endpoints.front(),
            sourceDllPath, targetDllPath, request.allowUnprotectedAudio,
            existing, &journal, &error)) {
        return {kExitBlocked, L"只读全局 APO 安装预检拒绝了请求；设备和注册表未修改。\n\n" + error};
    }
    std::wstring confirmation = L"将对以下活动播放端点安装 TEST_ONLY 全局 APO：\n\n" +
        endpoints.front().friendlyName + L"\n" + endpoints.front().id +
        L"\n\nDLL SHA-256：" + journal.dllSha256 +
        L"\n签名者：" + journal.dllSignerName +
        L"\n将写入 APO 注册并只修改该端点 EFX；仅向 AudioDG 的 LocalService 账户授予本产品 DLL 读取/执行权限，不开放事务日志。系统音量、默认设备和其他端点保持不变。";
    if (request.allowUnprotectedAudio) {
        confirmation += L"\n\n同时按显式选项设置 DisableProtectedAudioDG=1。";
    }
    confirmation += L"\n\n先保存完整写前日志，再逐项执行。继续吗？";
    if (!Confirm(confirmation, L"Meeting Audio Normalizer 全局 APO 安装")) {
        return {kExitCancelled, L"用户取消了全局 APO 安装请求。"};
    }
    std::filesystem::path journalPath;
    BuildGlobalJournalPath(storageDirectory, journal.transactionId, false,
        &journalPath);
    std::error_code pathError;
    if (std::filesystem::exists(journalPath, pathError) || pathError) {
        return {kExitBlocked, L"全局 APO 事务日志路径已存在或无法检查；没有执行设备写入。"};
    }
    if (!SaveGlobalJournal(journalPath, journal, &error)) {
        return {kExitBlocked, L"无法先行保存全局 APO 写前日志；没有执行设备写入。\n\n" + error};
    }
    return RunGlobalInstallTransaction(journalPath, &journal);
}

ManagerResult RunGlobalResumeRequest(const ApoInstallManagerRequest& request,
    const std::filesystem::path& journalPath,
    const std::filesystem::path& storageDirectory) {
    std::wstring error;
    ApoGlobalInstallJournal journal;
    if (!LoadApoGlobalInstallJournal(journalPath.wstring(), &journal, &error) ||
        journal.isRestore || !SameName(journal.transactionId, request.transactionId)) {
        return {kExitBlocked, L"全局 APO 安装事务 GUID、文件或类型无效。\n\n" + error};
    }
    if (journal.phase == ApoGlobalInstallJournalPhase::Conflict) {
        const auto conflict = std::find_if(journal.operations.begin(),
            journal.operations.end(), [](const auto& operation) {
                return operation.state == ApoGlobalInstallOperationState::Conflict;
            });
        if (conflict == journal.operations.end() ||
            std::find_if(std::next(conflict), journal.operations.end(),
                [](const auto& operation) {
                    return operation.state == ApoGlobalInstallOperationState::Conflict;
                }) != journal.operations.end()) {
            return {kExitBlocked,
                L"事务包含多个冲突操作；未修改设备或事务日志。"};
        }
        const auto operationIndex = static_cast<std::size_t>(
            std::distance(journal.operations.begin(), conflict));
        ApoGlobalInstallOperationSnapshot current;
        if (!CaptureApoGlobalInstallOperationSnapshot(*conflict, &current, &error)) {
            return {kExitBlocked,
                L"无法读取冲突对象当前状态；事务保持冲突且没有执行写入。\n\n" + error};
        }
        if (!ResolveApoGlobalInstallJournalConflict(&journal, operationIndex,
                current, &error)) {
            return {kExitBlocked,
                L"冲突对象未匹配记录的写前状态或目标状态；事务保持冲突，未执行写入。\n\n对象：" +
                    conflict->objectPath + L"\n\n" + error};
        }
        if (!SaveGlobalJournal(journalPath, journal, &error)) {
            return {kExitBlocked,
                L"冲突状态已核对，但无法保存恢复日志；没有继续设备写入。\n\n" + error};
        }
        return RunGlobalInstallTransaction(journalPath, &journal);
    }
    if (journal.phase == ApoGlobalInstallJournalPhase::AppliedPendingValidation) {
        if (journal.schemaVersion == 2) {
            if (journal.operations.size() >= 128 ||
                !std::all_of(journal.operations.begin(), journal.operations.end(),
                    [](const auto& operation) {
                        return operation.state == ApoGlobalInstallOperationState::Applied;
                    })) {
                return {kExitBlocked,
                    L"旧版全局 APO 日志未完整写入，不能安全追加 AudioDG DLL 权限事务。"};
            }
            const auto fileOperation = std::find_if(
                journal.operations.begin(), journal.operations.end(),
                [](const auto& operation) {
                    return operation.kind == ApoGlobalInstallOperationKind::ApoDllFile &&
                        operation.desiredFileExists;
                });
            if (fileOperation == journal.operations.end() ||
                !SameName(fileOperation->objectPath, journal.targetDllPath) ||
                !SameName(fileOperation->desiredFileSha256, journal.dllSha256)) {
                return {kExitBlocked,
                    L"旧版全局 APO 日志缺少可核验的受保护 DLL 操作，未修改设备。"};
            }
            ApoGlobalInstallOperationSnapshot currentDll;
            if (!CaptureApoGlobalInstallOperationSnapshot(*fileOperation,
                    &currentDll, &error) || !currentDll.fileExists ||
                !SameName(currentDll.fileSha256, journal.dllSha256)) {
                return {kExitBlocked,
                    L"旧版全局 APO 日志中的 DLL 当前状态不匹配，未修改设备。\n\n" + error};
            }
            journal.schemaVersion = 3;
            ApoGlobalInstallJournalOperation fileAccessOperation;
            fileAccessOperation.kind =
                ApoGlobalInstallOperationKind::ApoDllFileAccess;
            fileAccessOperation.objectPath = journal.targetDllPath;
            fileAccessOperation.expectedFileExists = true;
            fileAccessOperation.expectedFileSha256 = journal.dllSha256;
            fileAccessOperation.desiredFileExists = true;
            fileAccessOperation.desiredFileSha256 = journal.dllSha256;
            journal.operations.push_back(std::move(fileAccessOperation));
            journal.phase = ApoGlobalInstallJournalPhase::Applying;
            ++journal.revision;
            if (!ValidateApoGlobalInstallJournal(journal, &error) ||
                !SaveGlobalJournal(journalPath, journal, &error)) {
                return {kExitBlocked,
                    L"无法将旧版全局 APO 日志安全升级为 AudioDG 权限事务；未修改 DLL ACL。\n\n" + error};
            }
        }
        return RunGlobalInstallTransaction(journalPath, &journal);
    }
    if (!request.confirmResume &&
        !Confirm(L"将按受保护全局 APO 日志恢复并继续逐项操作。\n\n事务：" +
                journal.transactionId + L"\n\n继续吗？",
            L"Meeting Audio Normalizer APO 安装恢复")) {
        return {kExitCancelled, L"用户取消了全局 APO 事务恢复。"};
    }
    (void)storageDirectory;
    auto result = RunGlobalInstallTransaction(journalPath, &journal);
    if (request.confirmResume) {
        result.message += L"\n\n本次通过显式 --confirm-resume 确认；事务身份、包校验和当前状态门禁仍已执行。";
    }
    return result;
}

bool IsEndpointFxRegistryPath(std::wstring_view path,
    std::wstring_view endpointGuid) {
    const std::wstring expected =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" +
        std::wstring(endpointGuid) + L"\\FxProperties";
    return SameName(path, expected);
}

bool IsGlobalCleanupRestore(const ApoGlobalInstallJournal& journal) {
    return journal.isRestore &&
        journal.phase == ApoGlobalInstallJournalPhase::Restored &&
        std::any_of(journal.operations.begin(), journal.operations.end(),
            [](const auto& operation) {
                return operation.kind == ApoGlobalInstallOperationKind::ApoDllFile ||
                    (operation.kind == ApoGlobalInstallOperationKind::RegistryValue &&
                        IsGlobalRegistrationPath(operation.objectPath));
            });
}

bool SameSharedOperationIdentity(const ApoGlobalInstallJournalOperation& left,
    const ApoGlobalInstallJournalOperation& right) {
    if (left.kind != right.kind) return false;
    if (left.kind == ApoGlobalInstallOperationKind::ApoDllFile ||
        left.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) {
        return SameName(left.objectPath, right.objectPath);
    }
    return SameName(left.objectPath, right.objectPath) &&
        SameName(left.valueName, right.valueName);
}

const ApoGlobalInstallJournalOperation* FindSharedOperation(
    const ApoGlobalInstallJournal& journal,
    const ApoGlobalInstallJournalOperation& identity) {
    const ApoGlobalInstallJournalOperation* match = nullptr;
    for (const auto& operation : journal.operations) {
        if (!SameSharedOperationIdentity(operation, identity)) continue;
        if (match != nullptr) return nullptr;
        match = &operation;
    }
    return match;
}

bool BuildCurrentSharedInstallCohort(
    const ApoGlobalInstallJournal& installation,
    const GlobalInstallJournalSet& journalSet,
    std::vector<const ApoGlobalInstallJournal*>* cohort,
    const ApoGlobalInstallJournal** baseline,
    std::wstring* errorMessage) {
    if (cohort == nullptr || baseline == nullptr) return false;
    std::uint64_t lastCleanupTime = 0;
    for (const auto& entry : journalSet.restores) {
        const auto& restore = entry.second;
        if (!IsGlobalCleanupRestore(restore) ||
            !SameName(restore.targetDllPath, installation.targetDllPath) ||
            !SameName(restore.dllSha256, installation.dllSha256) ||
            !SameName(restore.dllSignerThumbprint,
                installation.dllSignerThumbprint)) {
            continue;
        }
        lastCleanupTime = std::max(lastCleanupTime, restore.startedAtFileTime);
    }
    std::vector<const ApoGlobalInstallJournal*> currentCohort;
    for (const auto& entry : journalSet.installs) {
        const auto& candidate = entry.second;
        if (!SameName(candidate.targetDllPath, installation.targetDllPath) ||
            !SameName(candidate.dllSha256, installation.dllSha256) ||
            !SameName(candidate.dllSignerThumbprint,
                installation.dllSignerThumbprint) ||
            candidate.startedAtFileTime <= lastCleanupTime ||
            candidate.phase == ApoGlobalInstallJournalPhase::Prepared) {
            continue;
        }
        currentCohort.push_back(&candidate);
    }
    if (currentCohort.empty()) {
        if (errorMessage != nullptr) *errorMessage = L"找不到当前全局 APO 共享注册周期的写前基线。";
        return false;
    }
    const auto first = std::min_element(currentCohort.begin(), currentCohort.end(),
        [](const auto* left, const auto* right) {
            return left->startedAtFileTime < right->startedAtFileTime;
        });
    *baseline = *first;
    *cohort = std::move(currentCohort);
    return true;
}

const ApoGlobalInstallJournalOperation* FindLatestOwnedSharedDesired(
    std::span<const ApoGlobalInstallJournal* const> cohort,
    const ApoGlobalInstallJournalOperation& identity,
    const ApoGlobalInstallJournalOperation& baselineOperation) {
    const ApoGlobalInstallJournal* latestJournal = nullptr;
    const ApoGlobalInstallJournalOperation* latestOperation = nullptr;
    for (const auto* journal : cohort) {
        const auto* operation = FindSharedOperation(*journal, identity);
        if (operation == nullptr) continue;
        if (SameName(identity.objectPath, kAudioPolicyRegistryPath)) {
            if (!journal->allowUnprotectedAudio ||
                SameRegistryValue(operation->expectedValue,
                    operation->desiredValue)) {
                continue;
            }
        }
        if (latestJournal == nullptr || journal->startedAtFileTime >
                latestJournal->startedAtFileTime) {
            latestJournal = journal;
            latestOperation = operation;
        }
    }
    return latestOperation != nullptr ? latestOperation : &baselineOperation;
}

bool BuildGlobalRestoreJournal(const ApoGlobalInstallJournal& installation,
    const GlobalInstallJournalSet& journalSet,
    ApoGlobalInstallJournal* restore, std::wstring* errorMessage) {
    if (restore == nullptr || installation.isRestore ||
        installation.phase != ApoGlobalInstallJournalPhase::AppliedPendingValidation ||
        !std::all_of(installation.operations.begin(), installation.operations.end(),
            [](const auto& operation) {
                return operation.state == ApoGlobalInstallOperationState::Applied;
            })) {
        if (errorMessage != nullptr) {
            *errorMessage = L"只能恢复已经完整写入且逐项读回的全局 APO 安装事务。";
        }
        return false;
    }
    std::vector<const ApoGlobalInstallJournal*> active;
    if (!CollectActiveGlobalInstallations(journalSet, &active, errorMessage)) return false;
    std::vector<const ApoGlobalInstallJournal*> otherActive;
    for (const auto* candidate : active) {
        if (SameName(candidate->transactionId, installation.transactionId)) continue;
        if (!SameName(candidate->targetDllPath, installation.targetDllPath) ||
            !SameName(candidate->dllSha256, installation.dllSha256) ||
            !SameName(candidate->dllSignerThumbprint,
                installation.dllSignerThumbprint)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"其他端点仍使用不同身份的全局 APO，拒绝修改共享注册。";
            }
            return false;
        }
        otherActive.push_back(candidate);
    }

    ApoGlobalInstallJournal prepared = installation;
    if (!CreateGuid(&prepared.transactionId)) {
        if (errorMessage != nullptr) *errorMessage = L"无法创建全局 APO 恢复事务 GUID。";
        return false;
    }
    prepared.relatedTransactionId = installation.transactionId;
    prepared.isRestore = true;
    prepared.phase = ApoGlobalInstallJournalPhase::RestorePending;
    prepared.revision = 1;
    FILETIME startedAt{};
    GetSystemTimeAsFileTime(&startedAt);
    prepared.startedAtFileTime =
        (static_cast<std::uint64_t>(startedAt.dwHighDateTime) << 32) |
        startedAt.dwLowDateTime;
    prepared.operations.clear();

    for (auto iterator = installation.operations.rbegin();
         iterator != installation.operations.rend(); ++iterator) {
        const auto& original = *iterator;
        if (original.kind != ApoGlobalInstallOperationKind::RegistryValue ||
            !IsEndpointFxRegistryPath(original.objectPath,
                installation.endpointGuid)) {
            continue;
        }
        if (!GlobalOperationCurrentMatches(original, errorMessage)) {
            if (errorMessage != nullptr && errorMessage->empty()) {
                *errorMessage = L"端点 EFX 已被外部修改，不能按安装前日志恢复。";
            }
            return false;
        }
        ApoGlobalInstallJournalOperation inverse = original;
        inverse.state = ApoGlobalInstallOperationState::Planned;
        inverse.expectedKeyExists = original.desiredKeyExists;
        inverse.expectedValue = original.desiredValue;
        inverse.desiredKeyExists = original.expectedKeyExists;
        inverse.desiredValue = original.expectedValue;
        prepared.operations.push_back(std::move(inverse));
    }

    if (otherActive.empty()) {
        std::vector<const ApoGlobalInstallJournal*> cohort;
        const ApoGlobalInstallJournal* baseline = nullptr;
        if (!BuildCurrentSharedInstallCohort(installation, journalSet,
                &cohort, &baseline, errorMessage)) return false;
        prepared.allowUnprotectedAudio = baseline->allowUnprotectedAudio ||
            std::any_of(cohort.begin(), cohort.end(), [](const auto* journal) {
                if (!journal->allowUnprotectedAudio) return false;
                return std::any_of(journal->operations.begin(),
                    journal->operations.end(), [](const auto& operation) {
                        return SameName(operation.objectPath,
                                kAudioPolicyRegistryPath) &&
                            !SameRegistryValue(operation.expectedValue,
                                operation.desiredValue);
                    });
            });
        for (auto iterator = baseline->operations.rbegin();
             iterator != baseline->operations.rend(); ++iterator) {
            const auto& original = *iterator;
            if (original.kind == ApoGlobalInstallOperationKind::RegistryValue &&
                !IsGlobalRegistrationPath(original.objectPath)) {
                continue;
            }
            if (original.kind != ApoGlobalInstallOperationKind::ApoDllFile &&
                original.kind != ApoGlobalInstallOperationKind::ApoDllFileAccess &&
                !IsGlobalRegistrationPath(original.objectPath)) {
                continue;
            }
            ApoGlobalInstallJournalOperation probe = original;
            ApoGlobalInstallOperationSnapshot current;
            if (!CaptureApoGlobalInstallOperationSnapshot(probe, &current,
                    errorMessage)) {
                return false;
            }
            const auto* latest = FindLatestOwnedSharedDesired(cohort,
                original, original);
            bool matchesInstalled = false;
            if (original.kind == ApoGlobalInstallOperationKind::RegistryValue) {
                matchesInstalled = latest->desiredKeyExists == current.keyExists &&
                    SameRegistryValue(latest->desiredValue, current.registryValue);
            } else if (original.kind ==
                ApoGlobalInstallOperationKind::ApoDllFileAccess) {
                matchesInstalled = latest->desiredFileExists == current.fileExists &&
                    (!current.fileExists ||
                        (SameName(latest->desiredFileSha256, current.fileSha256) &&
                            SameApoGlobalInstallFileDacl(
                                latest->desiredFileDaclSddl,
                                current.fileDaclSddl)));
            } else {
                matchesInstalled = latest->desiredFileExists == current.fileExists &&
                    (!current.fileExists || SameName(latest->desiredFileSha256,
                        current.fileSha256));
            }
            if (!matchesInstalled) {
                if (errorMessage != nullptr && errorMessage->empty()) {
                    *errorMessage = L"共享 APO 注册或 DLL 不再匹配最初安装结果，拒绝删除。";
                }
                return false;
            }
            ApoGlobalInstallJournalOperation inverse = original;
            inverse.state = ApoGlobalInstallOperationState::Planned;
            if (original.kind == ApoGlobalInstallOperationKind::RegistryValue) {
                inverse.expectedKeyExists = current.keyExists;
                inverse.expectedValue = current.registryValue;
                inverse.desiredKeyExists = original.expectedKeyExists;
                inverse.desiredValue = original.expectedValue;
            } else {
                inverse.expectedFileExists = current.fileExists;
                inverse.expectedFileSha256 = current.fileSha256;
                inverse.desiredFileExists = original.expectedFileExists;
                inverse.desiredFileSha256 = original.expectedFileSha256;
                if (original.kind ==
                    ApoGlobalInstallOperationKind::ApoDllFileAccess) {
                    inverse.expectedFileDaclSddl = current.fileDaclSddl;
                    inverse.desiredFileDaclSddl =
                        original.expectedFileDaclSddl;
                }
            }
            prepared.operations.push_back(std::move(inverse));
        }
    }
    if (prepared.operations.empty()) {
        if (errorMessage != nullptr) *errorMessage = L"全局 APO 恢复事务没有可安全恢复的操作。";
        return false;
    }
    if (!ValidateApoGlobalInstallJournal(prepared, errorMessage)) return false;
    *restore = std::move(prepared);
    return true;
}

ManagerResult RunGlobalRestoreTransaction(
    const std::filesystem::path& restorePath,
    ApoGlobalInstallJournal* journal) {
    if (journal == nullptr || !journal->isRestore) {
        return {kExitBlocked, L"全局 APO 恢复日志类型无效。"};
    }
    return RunGlobalInstallTransaction(restorePath, journal);
}

ManagerResult RunGlobalRestoreRequestForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid, bool* handled) {
    if (handled == nullptr) return {kExitBlocked, L"全局 APO 恢复请求状态为空。"};
    *handled = false;
    GlobalInstallJournalSet journalSet;
    std::wstring error;
    if (!LoadGlobalInstallJournalSet(storageDirectory, &journalSet, &error)) {
        return {kExitBlocked, L"无法安全读取全局 APO 事务目录。\n\n" + error};
    }
    std::vector<const ApoGlobalInstallJournal*> allActive;
    if (!CollectActiveGlobalInstallations(journalSet, &allActive, &error)) {
        *handled = true;
        return {kExitBlocked, L"存在其他未完成的全局 APO 事务；为避免影响共享注册，暂停恢复。\n\n" + error};
    }
    (void)allActive;
    std::vector<const ApoGlobalInstallJournal*> candidates;
    for (const auto& entry : journalSet.installs) {
        if (!SameName(entry.second.endpointGuid, endpointGuid)) continue;
        const auto* existingRestore = FindRestoreForInstall(journalSet,
            entry.second.transactionId);
        if (existingRestore != nullptr &&
            existingRestore->phase == ApoGlobalInstallJournalPhase::Restored) {
            continue;
        }
        if (entry.second.phase == ApoGlobalInstallJournalPhase::Prepared &&
            std::all_of(entry.second.operations.begin(), entry.second.operations.end(),
                [](const auto& operation) {
                    return operation.state == ApoGlobalInstallOperationState::Planned;
                })) {
            continue;
        }
        candidates.push_back(&entry.second);
    }
    if (candidates.empty()) return {0, L""};
    *handled = true;
    if (candidates.size() != 1) {
        return {kExitBlocked, L"所选端点存在多个未恢复的全局 APO 安装事务，拒绝猜测恢复对象。"};
    }
    const auto& installation = *candidates.front();
    const auto* existingRestore = FindRestoreForInstall(journalSet,
        installation.transactionId);
    if (existingRestore != nullptr) {
        if (existingRestore->phase == ApoGlobalInstallJournalPhase::Restored) {
            return {0, L"所选端点的全局 APO 已恢复。"};
        }
        const auto pathEntry = std::find_if(journalSet.restores.begin(),
            journalSet.restores.end(), [existingRestore](const auto& entry) {
                return &entry.second == existingRestore;
            });
        if (pathEntry == journalSet.restores.end()) {
            return {kExitBlocked, L"找不到既有全局 APO 恢复日志路径。"};
        }
        if (!Confirm(L"将继续受保护日志中的全局 APO 恢复事务。\n\n恢复事务：" +
                existingRestore->transactionId + L"\n\n继续吗？",
                L"Meeting Audio Normalizer 全局 APO 恢复")) {
            return {kExitCancelled, L"用户取消了全局 APO 恢复。", {},
                {existingRestore->transactionId}};
        }
        ApoGlobalInstallJournal journal = *existingRestore;
        return RunGlobalRestoreTransaction(pathEntry->first, &journal);
    }
    if (installation.phase != ApoGlobalInstallJournalPhase::AppliedPendingValidation) {
        return {kExitBlocked,
            L"该端点全局 APO 安装未完成；请先使用 --resume 加安装事务 GUID 恢复，再执行恢复。\n\n事务：" +
                installation.transactionId};
    }
    ApoGlobalInstallJournal restore;
    if (!BuildGlobalRestoreJournal(installation, journalSet, &restore, &error)) {
        return {kExitBlocked, L"全局 APO 只读恢复预检拒绝了请求；未修改设备。\n\n" + error};
    }
    std::wstring confirmation = L"将把以下端点恢复至本次全局 APO 安装前的 EFX 状态：\n\n" +
        installation.endpointId;
    std::vector<const ApoGlobalInstallJournal*> active;
    if (!CollectActiveGlobalInstallations(journalSet, &active, &error)) {
        return {kExitBlocked, L"无法确认共享 APO 当前使用端点。\n\n" + error};
    }
    const bool anotherEndpointActive = std::any_of(active.begin(), active.end(),
        [&installation](const auto* candidate) {
            return !SameName(candidate->transactionId, installation.transactionId) &&
                !SameName(candidate->endpointGuid, installation.endpointGuid);
        });
    confirmation += anotherEndpointActive
        ? L"\n\n其他端点仍使用共享 APO 注册；只恢复此端点的 EFX。"
        : L"\n\n此端点是最后一个活动设备，将同时恢复共享注册、兼容策略及 DLL。";
    confirmation += L"\n\n先保存恢复日志。继续吗？";
    if (!Confirm(confirmation, L"Meeting Audio Normalizer 全局 APO 恢复")) {
        return {kExitCancelled, L"用户取消了全局 APO 恢复。"};
    }
    std::filesystem::path restorePath;
    BuildGlobalJournalPath(storageDirectory, restore.transactionId, true,
        &restorePath);
    std::error_code pathError;
    if (std::filesystem::exists(restorePath, pathError) || pathError) {
        return {kExitBlocked, L"全局 APO 恢复日志路径已存在或无法检查。"};
    }
    if (!SaveGlobalJournal(restorePath, restore, &error)) {
        return {kExitBlocked, L"无法保存全局 APO 恢复写前日志；未修改设备。\n\n" + error};
    }
    return RunGlobalRestoreTransaction(restorePath, &restore);
}

ManagerResult RunGlobalResumeRestoreRequest(
    const ApoInstallManagerRequest& request,
    const std::filesystem::path& storageDirectory,
    const std::filesystem::path& restorePath) {
    std::wstring error;
    ApoGlobalInstallJournal journal;
    if (!LoadApoGlobalInstallJournal(restorePath.wstring(), &journal, &error) ||
        !journal.isRestore || !SameName(journal.transactionId, request.transactionId)) {
        return {kExitBlocked, L"全局 APO 恢复事务 GUID、文件或类型无效。\n\n" + error};
    }
    ApoGlobalInstallJournal installation;
    std::filesystem::path installPath;
    BuildGlobalJournalPath(storageDirectory, journal.relatedTransactionId, false,
        &installPath);
    if (!LoadApoGlobalInstallJournal(installPath.wstring(), &installation, &error) ||
        installation.isRestore || !SameName(installation.endpointGuid,
            journal.endpointGuid)) {
        return {kExitBlocked, L"全局 APO 恢复事务无法绑定到原始安装日志。\n\n" + error};
    }
    if (!Confirm(L"将继续执行受保护全局 APO 恢复日志中的剩余操作。\n\n恢复事务：" +
            journal.transactionId + L"\n\n继续吗？",
            L"Meeting Audio Normalizer 全局 APO 恢复")) {
        return {kExitCancelled, L"用户取消了全局 APO 恢复事务继续操作。"};
    }
    if (journal.phase == ApoGlobalInstallJournalPhase::Conflict) {
        std::size_t conflictIndex = journal.operations.size();
        for (std::size_t index = 0; index < journal.operations.size(); ++index) {
            if (journal.operations[index].state !=
                ApoGlobalInstallOperationState::Conflict) {
                continue;
            }
            if (conflictIndex != journal.operations.size()) {
                return {kExitBlocked,
                    L"全局 APO 恢复日志包含多个冲突操作，拒绝自动修复。"};
            }
            conflictIndex = index;
        }
        if (conflictIndex == journal.operations.size() ||
            !IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
                journal, conflictIndex)) {
            return {kExitBlocked,
                L"全局 APO 恢复冲突不属于已完成删除覆盖的状态，拒绝自动修复。"};
        }
        for (std::size_t index = 0; index < journal.operations.size(); ++index) {
            if (index == conflictIndex) continue;
            const auto& operation = journal.operations[index];
            if (operation.state != ApoGlobalInstallOperationState::Applied) {
                return {kExitBlocked,
                    L"全局 APO 恢复冲突仍有其他未完成操作，拒绝自动修复。"};
            }
            if (IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
                    journal, index)) {
                continue;
            }
            if (!GlobalOperationCurrentMatches(operation, &error)) {
                return {kExitBlocked,
                    L"全局 APO 恢复只读冲突核验发现其他系统状态已变化；未改写恢复日志。\n\n" +
                        error};
            }
        }
        if (!ResolveApoGlobalInstallJournalConflictAfterAppliedRemoval(
                &journal, conflictIndex, &error) ||
            !SaveGlobalJournal(restorePath, journal, &error)) {
            return {kExitBlocked,
                L"已完成删除的冲突核验通过，但无法安全记录恢复完成状态。\n\n" +
                    error};
        }
    }
    return RunGlobalRestoreTransaction(restorePath, &journal);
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
    std::vector<ApoEndpointComponentSnapshot> currentEndpoints;
    if (!CaptureApoActiveRenderEndpointComponentSnapshots(
            &currentEndpoints, errorMessage)) {
        return false;
    }
    std::vector<const ApoEndpointComponentSnapshot*> parentEndpoints;
    for (const auto& endpoint : currentEndpoints) {
        if (!endpoint.supportedAudioParentFound ||
            !SameName(endpoint.audioParentInstanceId,
                journalSet->pnpJournal.parentInstanceId)) {
            continue;
        }
        if (!endpoint.endpointPresent || !endpoint.audioParentPresent ||
            !endpoint.audioParentStarted ||
            !IsApoInstallParentHardwareIdSupported(
                endpoint.audioParentMatchingIds)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"当前同父设备播放端点尚未通过 PnP 身份和启动状态核验。";
            }
            return false;
        }
        parentEndpoints.push_back(&endpoint);
    }
    if (parentEndpoints.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"无法在当前活动播放端点中找到事务记录的音频父设备。";
        }
        return false;
    }

    std::vector<ApoPnpProvisionTarget> currentTargets;
    currentTargets.reserve(journalSet->pnpJournal.targets.size());
    bool targetIdentityChanged = false;
    for (const auto& target : journalSet->pnpJournal.targets) {
        const ApoEndpointComponentSnapshot* exactMatch = nullptr;
        for (const auto* endpoint : parentEndpoints) {
            if (!SameName(endpoint->endpointId, target.endpointId) ||
                !SameName(endpoint->endpointGuid, target.endpointGuid) ||
                !SameName(endpoint->endpointInstanceId,
                    target.endpointInstanceId)) {
                continue;
            }
            if (exactMatch != nullptr) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"当前设备枚举包含重复的已选端点身份。";
                }
                return false;
            }
            exactMatch = endpoint;
        }
        if (exactMatch == nullptr) {
            targetIdentityChanged = true;
            continue;
        }
        ApoPnpProvisionTarget currentTarget;
        currentTarget.endpointId = exactMatch->endpointId;
        currentTarget.endpointGuid = exactMatch->endpointGuid;
        currentTarget.endpointInstanceId = exactMatch->endpointInstanceId;
        currentTarget.parentInstanceId = exactMatch->audioParentInstanceId;
        currentTarget.renderEndpoint = true;
        currentTargets.push_back(std::move(currentTarget));
    }

    if (targetIdentityChanged) {
        if (journalSet->pnpJournal.targets.size() != 1 ||
            parentEndpoints.size() != 1) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Windows 已重建所选端点；同一父设备下存在多个可能目标，拒绝猜测重绑定。";
            }
            return false;
        }
        currentTargets.clear();
        const auto& endpoint = *parentEndpoints.front();
        currentTargets.push_back({endpoint.endpointId, endpoint.endpointGuid,
            endpoint.endpointInstanceId, endpoint.audioParentInstanceId, true});
    }

    std::vector<ApoInstallJournalDeviceSnapshot> snapshots;
    std::vector<ApoEndpointFxSnapshot> endpointFxSnapshots;
    snapshots.reserve(currentTargets.size());
    endpointFxSnapshots.reserve(currentTargets.size());
    for (const auto& target : currentTargets) {
        Win32ApoInstallJournalDeviceStore deviceStore(target.endpointId);
        ApoInstallJournalDeviceSnapshot snapshot;
        if (!deviceStore.Capture(&snapshot, errorMessage)) return false;
        if (!SameName(snapshot.endpointFx.endpointId, target.endpointId) ||
            !SameName(snapshot.endpointFx.endpointGuid, target.endpointGuid) ||
            !SameName(snapshot.endpointInstanceId, target.endpointInstanceId) ||
            !SameName(snapshot.parentInstanceId, target.parentInstanceId) ||
            !SameName(snapshot.parentInstanceId,
                journalSet->pnpJournal.parentInstanceId) ||
            snapshot.osBuild != journalSet->pnpJournal.osBuild) {
            if (errorMessage != nullptr) {
                *errorMessage = L"组件就绪后的端点、父设备或系统身份与父事务不匹配。";
            }
            return false;
        }
        endpointFxSnapshots.push_back(snapshot.endpointFx);
        snapshots.push_back(std::move(snapshot));
    }

    if (targetIdentityChanged) {
        ApoPnpProvisionJournal reboundJournal = journalSet->pnpJournal;
        if (!RebindApoPnpProvisionJournalTargets(&reboundJournal,
                currentTargets, endpointFxSnapshots, errorMessage)) {
            return false;
        }
        if (reboundJournal.revision != journalSet->pnpJournal.revision &&
            !SaveApoPnpProvisionJournal(journalSet->pnpJournalPath.wstring(),
                reboundJournal, errorMessage)) {
            return false;
        }
        journalSet->pnpJournal = std::move(reboundJournal);
    } else if (!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
            journalSet->pnpJournal, endpointFxSnapshots, errorMessage)) {
        return false;
    }

    for (std::size_t index = 0; index < currentTargets.size(); ++index) {
        const auto& target = currentTargets[index];
        const auto found = std::find_if(journalSet->endpointJournals.begin(),
            journalSet->endpointJournals.end(), [&target](const auto& stored) {
                return SameName(stored.journal.endpointGuid, target.endpointGuid);
            });
        if (found != journalSet->endpointJournals.end()) {
            if (!SameName(found->journal.endpointId, target.endpointId) ||
                !SameName(found->journal.endpointInstanceId,
                    target.endpointInstanceId)) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"现有端点日志使用相同 GUID、但绑定了不同设备实例；拒绝覆盖。";
                }
                return false;
            }
            continue;
        }
        std::wstring transactionId;
        if (!CreateGuid(&transactionId)) {
            if (errorMessage != nullptr) *errorMessage = L"无法创建端点事务 GUID。";
            return false;
        }
        ApoInstallJournal endpointJournal;
        const bool classicGlobalMigration =
            index < journalSet->pnpJournal.originalEndpointFxBaselines.size() &&
            CanPreserveExistingApoClassicGlobalEfxReference(
                journalSet->pnpJournal.originalEndpointFxBaselines[index]);
        const bool journalBuilt = classicGlobalMigration
            ? BuildApoComponentizedMigrationJournalForEndpoint(
                snapshots[index], transactionId,
                journalSet->pnpJournal.componentPackage.infSha256,
                journalSet->pnpJournal.componentPackage.catalogSha256,
                &endpointJournal, errorMessage)
            : BuildApoInstallJournalForEndpoint(snapshots[index], transactionId,
                journalSet->pnpJournal.componentPackage.infSha256,
                journalSet->pnpJournal.componentPackage.catalogSha256,
                &endpointJournal, errorMessage);
        if (!journalBuilt) {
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
            for (const auto& target : journalSet.pnpJournal.targets) {
                Win32ApoInstallJournalDeviceStore deviceStore(target.endpointId);
                ApoInstallJournalDeviceSnapshot current;
                if (!deviceStore.Capture(&current, &error)) {
                    return {kExitBlocked,
                        L"事务日志已完成，但无法重新读取当前目标端点；停止运行时验证。请刷新设备列表并对当前端点重新执行安装。\n\n" + error};
                }
                if (!SameName(current.endpointFx.endpointId, target.endpointId) ||
                    !SameName(current.endpointFx.endpointGuid, target.endpointGuid) ||
                    !SameName(current.endpointInstanceId,
                        target.endpointInstanceId) ||
                    !SameName(current.parentInstanceId, target.parentInstanceId) ||
                    !SameName(current.parentInstanceId,
                        journalSet.pnpJournal.parentInstanceId)) {
                    return {kExitBlocked,
                        L"事务日志已完成，但当前活动端点身份或父设备与写入目标不符；停止运行时验证。请刷新设备列表并对当前端点重新执行安装。"};
                }
                const auto endpointPreflight =
                    ClassifyApoEndpointFxSnapshot(current.endpointFx);
                if (endpointPreflight.status !=
                        ApoInstallPreflightStatus::ProductApoReferenceFound ||
                    endpointPreflight.productReferenceKind !=
                        ApoProductReferenceKind::Componentized) {
                    return {kExitBlocked,
                        L"事务日志已完成，但当前目标端点未回读到唯一的组件化本产品 EFX 引用；停止运行时验证。请刷新设备列表并恢复或重新执行迁移。"};
                }
            }
            return {kExitRuntimeValidation,
                L"安装日志已完成；APO 仍待 AudioDG 加载、回调与实际增益验证。\n\n父事务：" +
                    transactionId};
        case ApoInstallWorkflowStatus::Pending:
            return {kExitPending, L"事务已安全暂停，可用 --resume 恢复。\n\n父事务：" +
                transactionId + L"\n\n" + result.reason,
                {}, {transactionId}};
        case ApoInstallWorkflowStatus::Blocked:
            return {kExitBlocked, L"事务已停止，未自动越过冲突或恢复门禁。\n\n父事务：" +
                transactionId + L"\n\n" + result.reason};
        }
    }
    return {kExitBlocked, L"事务步骤数超过安全上限，已停止。\n\n父事务：" +
        transactionId};
}

ManagerResult RunInstallOrMigrationRequest(
    const ApoInstallManagerRequest& request,
    bool classicGlobalMigration) {
    std::wstring error;
    std::filesystem::path executableDirectory;
    if (!GetExecutableDirectory(&executableDirectory, &error)) {
        return {kExitBlocked, error};
    }
    const auto packageDirectory = executableDirectory / L"apo-packages";
    std::vector<PlannedParentTransaction> transactions;
    std::vector<AudioEndpointInfo> endpoints;
    if (!BuildInstallTransactions(request.endpointGuids, packageDirectory,
            classicGlobalMigration,
            &transactions, &endpoints, &error)) {
        return {kExitBlocked,
            (classicGlobalMigration
                ? L"只读 ClassicGlobal 迁移预检拒绝了请求；设备和注册表未修改。\n\n"
                : L"只读安装预检拒绝了请求；设备和注册表未修改。\n\n") + error};
    }
    if (!Confirm(BuildInstallConfirmation(endpoints, transactions,
                classicGlobalMigration),
            classicGlobalMigration
                ? L"Meeting Audio Normalizer APO 组件化迁移"
                : L"Meeting Audio Normalizer APO 安装")) {
        return {kExitCancelled,
            classicGlobalMigration
                ? L"用户取消了 ClassicGlobal APO 迁移请求。"
                : L"用户取消了 APO 安装请求。"};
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

ManagerResult RunInstallRequest(const ApoInstallManagerRequest& request) {
    return RunInstallOrMigrationRequest(request, false);
}

ManagerResult RunClassicGlobalMigrationRequest(
    const ApoInstallManagerRequest& request) {
    if (request.endpointGuids.empty() || request.endpointGuids.size() > 128) {
        return {kExitUsage, L"--migrate-global 需要 1 到 128 个播放端点 GUID。"};
    }
    return RunInstallOrMigrationRequest(request, true);
}

ManagerResult RunReapplyRequest(const ApoInstallManagerRequest& request) {
    if (request.endpointGuids.size() != 1) {
        return {kExitUsage, L"--reapply 只接受一个播放端点 GUID。"};
    }

    std::wstring error;
    std::filesystem::path storageDirectory;
    if (!GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"重新应用需要可读取的受保护事务目录。\n\n" + error};
    }
    ApoInstallJournal previousInstallation;
    bool alreadyRestored = false;
    if (!FindCompletedApoInstallForEndpoint(storageDirectory,
            request.endpointGuids.front(), &previousInstallation,
            &alreadyRestored, &error) || !alreadyRestored) {
        return {kExitBlocked,
            L"重新应用只接受存在唯一且已完成恢复记录的端点；未修改设备。\n\n" +
                (error.empty()
                    ? L"请先通过 --restore 完整恢复该端点，再重新应用。"
                    : error)};
    }

    std::filesystem::path executableDirectory;
    if (!GetExecutableDirectory(&executableDirectory, &error)) {
        return {kExitBlocked, L"无法定位 APO 包目录；未修改设备。\n\n" + error};
    }
    const auto packageDirectory = executableDirectory / L"apo-packages";

    std::vector<AudioEndpointInfo> endpoints;
    if (!EnumerateRequestedEndpoints(request.endpointGuids, &endpoints, &error) ||
        endpoints.size() != 1) {
        return {kExitBlocked, L"重新应用只读设备预检失败；未修改设备。\n\n" + error};
    }
    std::vector<ApoEndpointComponentSnapshot> componentSnapshots;
    const std::vector<std::wstring> endpointIds{endpoints.front().id};
    if (!CaptureApoEndpointComponentSnapshots(endpointIds,
            &componentSnapshots, &error) || componentSnapshots.size() != 1) {
        return {kExitBlocked, L"无法核验目标端点及其 PnP 组件；未修改设备。\n\n" + error};
    }
    const auto& componentSnapshot = componentSnapshots.front();
    const auto componentResult =
        ClassifyApoEndpointComponentSnapshot(componentSnapshot);
    if (componentResult.status != ApoComponentPreflightStatus::Ready ||
        !componentSnapshot.supportedAudioParentFound ||
        !componentSnapshot.audioParentStarted ||
        !IsApoInstallParentHardwareIdSupported(
            componentSnapshot.audioParentMatchingIds) ||
        !SameName(previousInstallation.endpointId, endpoints.front().id) ||
        !SameName(previousInstallation.endpointGuid,
            request.endpointGuids.front()) ||
        !SameName(previousInstallation.endpointInstanceId,
            componentSnapshot.endpointInstanceId) ||
        !SameName(previousInstallation.parentInstanceId,
            componentSnapshot.audioParentInstanceId) ||
        !SameName(previousInstallation.componentInstanceId,
            componentResult.componentInstanceId) ||
        !SameName(previousInstallation.componentHardwareId,
            kSystemGainApoComponentHardwareId) ||
        !SameName(previousInstallation.publishedInfPath,
            componentResult.publishedInfPath) ||
        !SameName(previousInstallation.driverVersion,
            kSystemGainApoComponentDriverVersion) ||
        previousInstallation.osBuild != componentSnapshot.osBuild) {
        return {kExitBlocked,
            L"重新应用只读设备预检拒绝了请求：端点、父设备或已安装组件与最近一次已恢复事务不一致；未修改设备。\n\n" +
                componentResult.reason};
    }

    ApoInstallWorkflowJournalSet previousWorkflow;
    if (!LoadApoInstallWorkflowJournalSet(storageDirectory,
            previousInstallation.relatedTransactionId, &previousWorkflow,
            &error) || previousWorkflow.pnpJournal.phase !=
                ApoPnpProvisionPhase::ComponentReady ||
        !SameName(previousWorkflow.pnpJournal.componentPackage.infSha256,
            previousInstallation.packageSha256) ||
        !SameName(previousWorkflow.pnpJournal.componentPackage.catalogSha256,
            previousInstallation.catalogSha256)) {
        return {kExitBlocked,
            L"无法将已恢复端点绑定到其原始受保护父设备事务；未修改设备。\n\n" + error};
    }
    std::vector<ApoEndpointFxSnapshot> previousBaselines;
    previousBaselines.reserve(previousWorkflow.pnpJournal.targets.size());
    for (const auto& target : previousWorkflow.pnpJournal.targets) {
        const auto linked = std::find_if(previousWorkflow.endpointJournals.begin(),
            previousWorkflow.endpointJournals.end(), [&target](const auto& stored) {
                return SameName(stored.journal.endpointGuid, target.endpointGuid);
            });
        if (linked == previousWorkflow.endpointJournals.end()) {
            return {kExitBlocked,
                L"原始父设备事务缺少目标端点写前基线；未修改设备。"};
        }
        previousBaselines.push_back(linked->journal.originalFx);
    }
    if (!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
            previousWorkflow.pnpJournal, previousBaselines, &error)) {
        return {kExitBlocked,
            L"原始端点写前基线与父设备事务不一致；未修改设备。\n\n" + error};
    }

    Win32ApoInstallJournalDeviceStore endpointStore(endpoints.front().id);
    ApoInstallJournalDeviceSnapshot current;
    if (!endpointStore.Capture(&current, &error) ||
        !SameName(current.endpointInstanceId,
            previousInstallation.endpointInstanceId) ||
        !SameName(current.parentInstanceId,
            previousInstallation.parentInstanceId) ||
        !SameName(current.componentInstanceId,
            previousInstallation.componentInstanceId) ||
        !SameName(current.publishedInfPath,
            previousInstallation.publishedInfPath) ||
        !SameName(current.driverVersion,
            previousInstallation.driverVersion) ||
        current.osBuild != previousInstallation.osBuild ||
        !SameEndpointFxSnapshot(current.endpointFx,
            previousInstallation.originalFx)) {
        return {kExitBlocked,
            L"当前设备快照与最近一次安装前基线不完全相同；拒绝覆盖任何效果链值。\n\n" + error};
    }

    ApoPnpProvisionTarget target;
    target.endpointId = endpoints.front().id;
    target.endpointGuid = request.endpointGuids.front();
    target.endpointInstanceId = current.endpointInstanceId;
    target.parentInstanceId = current.parentInstanceId;
    target.renderEndpoint = true;
    const std::array<ApoPnpProvisionTarget, 1> targets{target};
    ApoPnpProvisionPreflightResult preflight;
    if (!CaptureApoPnpProvisionPreflight(current.parentInstanceId,
            current.osBuild, targets, packageDirectory, &preflight, &error) ||
        preflight.endpointFxSnapshots.size() != 1 ||
        !SameEndpointFxSnapshot(preflight.endpointFxSnapshots.front(),
            current.endpointFx) ||
        preflight.snapshot.component != ApoPnpComponentObservation::ExactReady ||
        preflight.snapshot.extensionPackage != ApoPnpPackageObservation::ExactTrusted ||
        preflight.snapshot.componentPackage != ApoPnpPackageObservation::ExactTrusted ||
        preflight.snapshot.parentBaseDriverPackage !=
            ApoPnpPackageObservation::ExactTrusted ||
        !SamePackageIdentity(preflight.extensionPackage,
            previousWorkflow.pnpJournal.extensionPackage) ||
        !SamePackageIdentity(preflight.componentPackage,
            previousWorkflow.pnpJournal.componentPackage)) {
        return {kExitBlocked,
            L"已安装组件、签名包或端点基线未通过重新应用预检；未修改设备。\n\n" + error};
    }

    std::wstring parentTransactionId;
    std::wstring endpointTransactionId;
    if (!CreateGuid(&parentTransactionId) ||
        !CreateGuid(&endpointTransactionId)) {
        return {kExitBlocked, L"无法创建重新应用事务 GUID；未修改设备。"};
    }
    ApoPnpProvisionJournal pnpJournal;
    const std::wstring profile = current.osBuild >= 22000
        ? L"windows-11-x64" : L"windows-10-x64";
    if (!BuildApoPnpProvisionJournal(std::move(parentTransactionId), profile,
            current.parentInstanceId, current.osBuild,
            preflight.extensionPackage, preflight.componentPackage,
            std::vector<ApoPnpProvisionTarget>(targets.begin(), targets.end()),
            preflight.endpointFxSnapshots, preflight.snapshot,
            &pnpJournal, &error) ||
        pnpJournal.phase != ApoPnpProvisionPhase::ComponentReady) {
        return {kExitBlocked,
            L"无法为现有已就绪组件生成新的受保护事务；未修改设备。\n\n" + error};
    }
    ApoInstallJournal endpointJournal;
    if (!BuildApoInstallJournalForEndpoint(current,
            std::move(endpointTransactionId),
            pnpJournal.componentPackage.infSha256,
            pnpJournal.componentPackage.catalogSha256,
            &endpointJournal, &error)) {
        return {kExitBlocked,
            L"无法构造新的端点效果链写前日志；未修改设备。\n\n" + error};
    }
    endpointJournal.relatedTransactionId = pnpJournal.transactionId;

    const std::wstring confirmation =
        L"将仅对以下已恢复播放端点重新追加 Meeting Audio Normalizer APO：\n\n" +
        endpoints.front().friendlyName + L"\n\n" +
        L"已核验组件、签名包及安装前 FxProperties 基线。不会重新安装父驱动；" +
        L"操作前会保存新的受保护写前日志。完成后仍需单独验证 AudioDG 加载、回调和实际增益。继续吗？";
    if (!request.confirmReapply &&
        !Confirm(confirmation, L"Meeting Audio Normalizer APO 重新应用")) {
        return {kExitCancelled, L"用户取消了 APO 重新应用请求。"};
    }

    std::filesystem::path savedPnpPath;
    if (!SaveApoInstallWorkflowPnpJournal(storageDirectory, pnpJournal,
            &savedPnpPath, &error)) {
        return {kExitBlocked,
            L"无法持久化新的父设备事务；尚未执行设备操作。\n\n" + error};
    }
    std::filesystem::path savedEndpointPath;
    if (!SaveApoInstallWorkflowEndpointJournal(storageDirectory, pnpJournal,
            endpointJournal, &savedEndpointPath, &error)) {
        return {kExitBlocked,
            L"父设备事务已保存但端点写前日志保存失败；未执行设备操作。请检查父事务日志。\n\n父事务：" +
                pnpJournal.transactionId + L"\n\n" + error};
    }
    const auto result = RunTransaction(storageDirectory, packageDirectory,
        pnpJournal.transactionId);
    std::wstring message = L"重新应用事务：" + pnpJournal.transactionId +
        L"\n\n" + result.message;
    if (request.confirmReapply) {
        message += L"\n\n本次由显式命令行 --confirm-reapply 确认；组件、包签名和端点写前基线预检及恢复日志仍已执行。";
    }
    return {result.exitCode, std::move(message)};
}

ManagerResult RunResumeRequest(const ApoInstallManagerRequest& request) {
    std::wstring error;
    std::filesystem::path storageDirectory;
    if (GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        std::filesystem::path globalPath;
        BuildGlobalJournalPath(storageDirectory, request.transactionId, false,
            &globalPath);
        std::error_code pathError;
        const bool globalExists = std::filesystem::exists(globalPath, pathError);
        if (pathError) {
            return {kExitBlocked, L"无法检查全局 APO 恢复日志路径。"};
        }
        if (globalExists) {
            return RunGlobalResumeRequest(request, globalPath, storageDirectory);
        }
    }
    std::filesystem::path executableDirectory;
    if (!GetExecutableDirectory(&executableDirectory, &error)) {
        return {kExitBlocked, L"无法定位安装管理器程序目录。\n\n" + error};
    }
    if (!request.confirmResume &&
        !Confirm(L"将从受保护事务日志恢复并继续执行已预检的 APO 操作。\n\n父事务：" +
                request.transactionId + L"\n\n继续吗？",
            L"Meeting Audio Normalizer APO 恢复")) {
        return {kExitCancelled, L"用户取消了事务恢复。", {},
            {request.transactionId}};
    }
    if (!CreateOrLoadStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"无法核验受保护事务目录。\n\n" + error};
    }
    auto result = RunTransaction(storageDirectory,
        executableDirectory / L"apo-packages", request.transactionId);
    if (request.confirmResume) {
        result.message += L"\n\n本次通过显式 --confirm-resume 确认；提升权限、事务身份、包校验和当前设备状态门禁仍已执行。";
    }
    return result;
}

bool FindExistingRestoreJournal(
    const std::filesystem::path& storageDirectory,
    const std::wstring& relatedTransactionId,
    const std::wstring& endpointGuid,
    ApoInstallJournal* restoreJournal,
    bool* found,
    std::wstring* errorMessage) {
    return FindExistingApoInstallRestoreJournal(storageDirectory,
        relatedTransactionId, endpointGuid, restoreJournal, found, errorMessage);
}

bool FindCompletedInstallationForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid,
    ApoInstallJournal* installation,
    bool* alreadyRestored,
    std::wstring* errorMessage,
    bool* noInstallationFound = nullptr) {
    return FindCompletedApoInstallForEndpoint(storageDirectory, endpointGuid,
        installation, alreadyRestored, errorMessage, noInstallationFound);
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
            path.wstring(), journal, deviceStore, true);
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
                    journal->transactionId + L"\n\n" + result.reason,
                {}, {journal->transactionId}};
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

ManagerResult RunComponentRestoreRequestForEndpoint(
    const std::filesystem::path& storageDirectory,
    const std::wstring& endpointGuid,
    bool* noInstallationFound) {
    if (noInstallationFound == nullptr) {
        return {kExitBlocked, L"组件化 APO 恢复选择状态为空。"};
    }
    *noInstallationFound = false;
    std::wstring error;
    ApoInstallJournal installation;
    bool alreadyRestored = false;
    if (!FindCompletedInstallationForEndpoint(storageDirectory,
            endpointGuid, &installation, &alreadyRestored,
            &error, noInstallationFound)) {
        return {kExitBlocked, L"无法安全恢复所选端点。\n\n" + error};
    }
    if (*noInstallationFound) return {0, L""};
    if (alreadyRestored) {
        return {0, L"该端点的组件化 APO FxProperties 已恢复到迁移前状态。"};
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
            return {0, L"该端点的组件化 APO FxProperties 已恢复。"};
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
        L"将把以下播放端点的 FxProperties 恢复到组件化 APO 安装前记录的状态：\n\n" +
        installation.endpointId +
        L"\n\n此步骤只恢复该端点的效果链，软件组件和 Driver Store 包会暂时保留。继续吗？";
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

ManagerResult RunProductReferenceRemovalRequestForEndpoint(
    const std::wstring& endpointGuid) {
    std::wstring error;
    std::filesystem::path storageDirectory;
    if (!GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked,
            L"没有可安全写入的受保护 APO 事务目录。\n\n" + error};
    }

    ApoInstallJournal relatedInstallation;
    bool alreadyRestored = false;
    bool noInstallationFound = false;
    if (!FindCompletedInstallationForEndpoint(storageDirectory, endpointGuid,
            &relatedInstallation, &alreadyRestored, &error,
            &noInstallationFound) || noInstallationFound ||
        relatedInstallation.transactionId.empty()) {
        return {kExitBlocked,
            L"无法找到与所选端点关联的产品安装事务；没有修改设备。\n\n" +
                (error.empty() ? L"没有可用的安装日志。" : error)};
    }
    (void)alreadyRestored;

    std::vector<AudioEndpointInfo> endpoints;
    if (!EnumerateRequestedEndpoints(std::span<const std::wstring>(&endpointGuid, 1),
            &endpoints, &error) || endpoints.size() != 1) {
        return {kExitBlocked,
            L"无法唯一定位所选的活动播放端点；没有修改设备。\n\n" + error};
    }

    Win32ApoInstallJournalDeviceStore deviceStore(endpoints.front().id);
    ApoInstallJournalDeviceSnapshot current;
    if (!deviceStore.Capture(&current, &error)) {
        return {kExitBlocked,
            L"无法取得稳定的端点 FxProperties 快照；没有修改设备。\n\n" + error};
    }

    std::wstring transactionId;
    if (!CreateGuid(&transactionId)) {
        return {kExitBlocked, L"无法创建产品引用清理事务 GUID；没有修改设备。"};
    }
    ApoInstallJournal removalJournal;
    if (!BuildApoProductReferenceRemovalJournalForEndpoint(current,
            relatedInstallation.transactionId, transactionId,
            &removalJournal, &error)) {
        return {kExitBlocked,
            L"当前效果链无法通过产品引用清理预检；没有修改设备。\n\n" + error};
    }

    const std::wstring confirmation =
        L"将为以下播放端点创建新的受保护恢复日志，并从端点 EFX 槽位移除本产品已知 CLSID：\n\n" +
        endpoints.front().friendlyName + L"\n\n" +
        L"Realtek、Equalizer APO、第三方 APO 及其他 FxProperties 值会按当前内容和顺序保留。" +
        L"此步骤只清理端点引用；软件组件、Driver Store 包和测试证书会保留，供后续逐项核验。继续吗？";
    if (!Confirm(confirmation, L"Meeting Audio Normalizer APO 产品引用清理")) {
        return {kExitCancelled, L"用户取消了产品 APO 引用清理；没有修改设备。"};
    }

    const std::filesystem::path removalPath = storageDirectory /
        (L"restore-" + removalJournal.transactionId + L".apo-journal");
    std::error_code pathError;
    if (std::filesystem::exists(removalPath, pathError) || pathError) {
        return {kExitBlocked,
            L"产品引用清理日志路径已存在或无法检查；没有修改设备。"};
    }
    if (!SaveApoInstallJournal(removalPath.wstring(), removalJournal, &error)) {
        return {kExitBlocked,
            L"无法先行保存产品引用清理写前日志；没有修改设备。\n\n" + error};
    }

    const auto result = ExecuteRestoreJournal(removalPath, &removalJournal);
    return {result.exitCode,
        L"产品 APO 引用清理事务：" + transactionId + L"\n\n" + result.message,
        {}, result.recoveryTransactionIds};
}

ManagerResult RunProductReferenceRemovalRequest(
    const ApoInstallManagerRequest& request) {
    if (request.endpointGuids.size() != 1) {
        return {kExitUsage,
            L"产品 APO 引用清理请求必须包含一个播放端点 GUID。"};
    }
    return RunProductReferenceRemovalRequestForEndpoint(
        request.endpointGuids.front());
}

ManagerResult RunRestoreRequestForEndpoint(
    const std::wstring& endpointGuid) {
    std::wstring error;
    std::filesystem::path storageDirectory;
    if (!GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"没有可安全读取的受保护 APO 安装事务目录。\n\n" + error};
    }

    bool noComponentInstallationFound = false;
    const auto componentRestore = RunComponentRestoreRequestForEndpoint(
        storageDirectory, endpointGuid, &noComponentInstallationFound);
    if (componentRestore.exitCode != 0) return componentRestore;

    bool globalHandled = false;
    const auto globalRestore = RunGlobalRestoreRequestForEndpoint(storageDirectory,
        endpointGuid, &globalHandled);
    if (globalHandled || globalRestore.exitCode != 0) {
        if (!componentRestore.message.empty()) {
            return {globalRestore.exitCode,
                componentRestore.message + L"\n\n" + globalRestore.message,
                {}, globalRestore.recoveryTransactionIds};
        }
        return globalRestore;
    }
    if (!componentRestore.message.empty()) return componentRestore;
    if (noComponentInstallationFound) {
        return {kExitBlocked, L"该端点没有可恢复的产品 APO 安装记录。"};
    }
    return {kExitBlocked, L"端点恢复没有返回可核验的结果。"};
}

ManagerResult RunRestoreRequest(const ApoInstallManagerRequest& request) {
    if (request.endpointGuids.empty() || request.endpointGuids.size() > 128) {
        return {kExitUsage, L"恢复请求必须包含 1 到 128 个播放端点 GUID。"};
    }

    int exitCode = 0;
    std::wstring summary;
    std::vector<ApoInstallManagerEndpointResult> endpointResults;
    std::vector<std::wstring> recoveryTransactionIds;
    for (std::size_t index = 0; index < request.endpointGuids.size(); ++index) {
        const auto& endpointGuid = request.endpointGuids[index];
        const auto result = RunRestoreRequestForEndpoint(endpointGuid);
        if (!summary.empty()) summary += L"\n\n";
        summary += L"端点 " + endpointGuid + L"：\n" + result.message;
        endpointResults.push_back({endpointGuid,
            EndpointStateForExitCode(result.exitCode), result.exitCode,
            result.recoveryTransactionIds});
        for (const auto& transactionId : result.recoveryTransactionIds) {
            if (std::find(recoveryTransactionIds.begin(),
                    recoveryTransactionIds.end(), transactionId) ==
                recoveryTransactionIds.end()) {
                recoveryTransactionIds.push_back(transactionId);
            }
        }
        if (result.exitCode != 0 && exitCode == 0) {
            exitCode = result.exitCode;
        }
        if (result.exitCode == kExitCancelled) {
            for (std::size_t remaining = index + 1;
                remaining < request.endpointGuids.size(); ++remaining) {
                endpointResults.push_back({request.endpointGuids[remaining],
                    ApoInstallManagerEndpointState::NotStarted, 0, {}});
            }
            break;
        }
    }
    return {exitCode, std::move(summary), std::move(endpointResults),
        std::move(recoveryTransactionIds)};
}

ManagerResult RunResumeRestoreRequest(const ApoInstallManagerRequest& request) {
    std::filesystem::path storageDirectory;
    std::wstring error;
    if (!GetExistingProtectedStorageDirectory(&storageDirectory, &error)) {
        return {kExitBlocked, L"无法核验受保护恢复事务目录。\n\n" + error};
    }
    std::filesystem::path globalRestorePath;
    BuildGlobalJournalPath(storageDirectory, request.transactionId, true,
        &globalRestorePath);
    std::error_code globalPathError;
    const bool globalRestoreExists =
        std::filesystem::exists(globalRestorePath, globalPathError);
    if (globalPathError) {
        return {kExitBlocked, L"无法检查全局 APO 恢复日志路径。"};
    }
    if (globalRestoreExists) {
        return RunGlobalResumeRestoreRequest(request, storageDirectory,
            globalRestorePath);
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
        return {kExitCancelled, L"用户取消了 APO 恢复事务继续操作。", {},
            {request.transactionId}};
    }
    return ExecuteRestoreJournal(restorePath, &restoreJournal);
}

ManagerResult RunRequest(const ApoInstallManagerRequest& request) {
    std::wstring elevationError;
    if (!IsProcessElevated(&elevationError)) {
        return {kExitBlocked, elevationError};
    }
    if (request.action == ApoInstallManagerAction::InstallSelectedEndpoints) {
        std::uint32_t osBuild = 0;
        if (!GetWindowsBuildNumber(&osBuild)) {
            return {kExitBlocked, L"无法读取 Windows build；没有执行 APO 安装。"};
        }
        if (!IsSupportedApoComponentizedInstallBuild(osBuild)) {
            return {kExitBlocked,
                L"组件化 APO 安装要求 Windows 10 build 19041 或更高版本；没有修改设备。"};
        }
        return RunInstallRequest(request);
    }
    if (request.action == ApoInstallManagerAction::MigrateClassicGlobalEndpoint) {
        std::uint32_t osBuild = 0;
        if (!GetWindowsBuildNumber(&osBuild) ||
            !IsSupportedApoComponentizedInstallBuild(osBuild)) {
            return {kExitBlocked,
                L"ClassicGlobal 迁移要求 Windows 10 build 19041 或更高版本；没有修改设备。"};
        }
        return RunClassicGlobalMigrationRequest(request);
    }
    if (request.action == ApoInstallManagerAction::ReapplySelectedEndpoint) {
        return RunReapplyRequest(request);
    }
    if (request.action == ApoInstallManagerAction::InstallGlobalEndpoint) {
        return RunGlobalInstallRequest(request);
    }
    if (request.action == ApoInstallManagerAction::ResumeTransaction) {
        return RunResumeRequest(request);
    }
    if (request.action == ApoInstallManagerAction::RemoveProductReference) {
        return RunProductReferenceRemovalRequest(request);
    }
    if (request.action == ApoInstallManagerAction::RestoreSelectedEndpoints) {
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
    std::vector<std::wstring> ownedArguments;
    if (argumentCount > 1) {
        ownedArguments.reserve(static_cast<std::size_t>(argumentCount - 1));
        for (int index = 1; index < argumentCount; ++index) {
            ownedArguments.emplace_back(rawArguments[index]);
        }
    }
    LocalFree(rawArguments);

    std::vector<std::wstring_view> arguments;
    arguments.reserve(ownedArguments.size());
    for (const auto& argument : ownedArguments) {
        arguments.emplace_back(argument);
    }

    ApoInstallManagerRequest request;
    std::wstring error;
    if (!ParseApoInstallManagerRequest(arguments, &request, &error)) {
        MessageBoxW(nullptr,
            (error + L"\n\n支持的请求：--install {endpoint-guid} [...]、--migrate-global {endpoint-guid}、--reapply {endpoint-guid} [--confirm-reapply]、--install-global {endpoint-guid} [--allow-unprotected-audio]、--resume {transaction-guid} [--confirm-resume]、--remove-product-reference {endpoint-guid}、--restore {endpoint-guid} 或 --resume-restore {restore-guid}；GUI 可附加 --result-id {request-guid} --result-user-sid {user-sid}")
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
    ManagerResult result = RunRequest(request);
    if (!request.resultId.empty()) {
        if (result.endpoints.empty()) {
            for (const auto& endpointGuid : request.endpointGuids) {
                result.endpoints.push_back({endpointGuid,
                    EndpointStateForExitCode(result.exitCode),
                    result.exitCode, result.recoveryTransactionIds});
            }
        }
        if (request.transactionId.size() == 38 &&
            (result.exitCode == kExitPending ||
                result.exitCode == kExitCancelled) &&
            std::find(result.recoveryTransactionIds.begin(),
                result.recoveryTransactionIds.end(), request.transactionId) ==
                result.recoveryTransactionIds.end()) {
            result.recoveryTransactionIds.push_back(request.transactionId);
            if (result.message.find(request.transactionId) == std::wstring::npos) {
                result.message += L"\n\n可使用此事务 GUID 继续：" +
                    request.transactionId;
            }
        }
        ApoInstallManagerResult receipt;
        receipt.requestId = request.resultId;
        receipt.resultUserSid = request.resultUserSid;
        receipt.exitCode = result.exitCode;
        receipt.message = result.message;
        receipt.endpoints = result.endpoints;
        receipt.recoveryTransactionIds = result.recoveryTransactionIds;
        std::wstring writeError;
        if (!WriteApoInstallManagerResult(receipt, &writeError)) {
            result.message += L"\n\n无法向主窗口写入本次结果回执：\n" + writeError;
        }
    }
    MessageBoxW(nullptr, result.message.c_str(),
        L"Meeting Audio Normalizer APO 安装管理器",
        MB_OK | ResultDialogIcon(result.exitCode) | MB_SETFOREGROUND);
    return result.exitCode;
}
