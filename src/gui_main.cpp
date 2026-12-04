#include "meeting_audio/feedback_controller.h"
#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_manager_request.h"
#include "meeting_audio/apo_install_manager_result.h"
#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/apo_pnp_provision_journal.h"
#include "meeting_audio/win32_apo_pnp_provision_device_store.h"
#include "meeting_audio/loopback_capture.h"
#include "meeting_audio/normalization_engine.h"
#include "meeting_audio/process_tracker.h"
#include "meeting_audio/preset_store.h"
#include "meeting_audio/session_manager.h"
#include "meeting_audio/system_gain_control.h"
#include "meeting_audio/version.h"
#include "gui_resources.h"

#include <Windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <softpub.h>
#include <wintrust.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <format>
#include <iterator>
#include <memory>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_STATE = WM_APP + 2;
constexpr UINT TIMER_REFRESH = 1;
constexpr UINT TIMER_QUICK_GUIDE = 2;
constexpr wchar_t kWindowClassName[] = L"MeetingAudioNormalizerWindow";
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\MeetingAudioNormalizer.SingleInstance";
constexpr wchar_t kSettingsFileName[] = L"MeetingAudioNormalizer.settings";
constexpr wchar_t kQuickGuideFileName[] = L"使用说明.txt";
constexpr wchar_t kQuickGuidePromptText[] =
    L"快速开始：选择会议应用；播放声音时检测并设置目标，再开始均衡。完整步骤见程序目录的“使用说明.txt”。";
constexpr int kWindowWidth = 780;
constexpr int kWindowHeight = 660;
constexpr int kExpandedWindowHeight = 1020;
constexpr int kCompactWindowHeight = 680;
constexpr int kWindowMargin = 20;
constexpr int kValueLabelWidth = 65;
constexpr int kVisualizationLeft = 20;
constexpr int kVisualizationRight = 760;
constexpr UINT ID_REFRESH = 1001;
constexpr UINT ID_START = 1002;
constexpr UINT ID_STOP = 1003;
constexpr UINT ID_TARGET = 1004;
constexpr UINT ID_SESSION = 1005;
constexpr UINT ID_STATUS = 1006;
constexpr UINT ID_PROBE = 1009;
constexpr UINT ID_SELECTION_INFO = 1010;
constexpr UINT ID_SYSTEM_VOLUME = 1011;
constexpr UINT ID_SESSION_VOLUME = 1012;
constexpr UINT ID_APPLY_SETTINGS = 1013;
constexpr UINT ID_SAVE_SETTINGS = 1014;
constexpr UINT ID_RESTORE_SETTINGS = 1015;
constexpr UINT ID_METRIC = 1016;
constexpr UINT ID_CORRECTION_SPEED = 1017;
constexpr UINT ID_MAX_CORRECTION = 1018;
constexpr UINT ID_CONTROL_INTERVAL = 1019;
constexpr UINT ID_ADVANCED = 1020;
constexpr UINT ID_DIAGNOSTICS = 1021;
constexpr UINT ID_AUTOSTART = 1022;
constexpr UINT ID_UI_SCALE = 1023;
constexpr UINT ID_VOICE_BAND_SETTINGS = 1024;
constexpr UINT ID_OUTPUT_ENDPOINT = 1025;
constexpr UINT ID_APO_COMPENSATION = 1026;
constexpr UINT ID_APO_GAIN_LIMIT = 1027;
constexpr UINT ID_APO_DEVICE_SELECTOR = 1028;
constexpr UINT ID_TRAY_OPEN = 2001;
constexpr UINT ID_TRAY_START = 2002;
constexpr UINT ID_TRAY_STOP = 2003;
constexpr UINT ID_TRAY_EXIT = 2004;
constexpr UINT ID_TRAY_ABOUT = 2005;
constexpr UINT ID_TRAY_GUIDE = 2006;

bool NeedsSeparateOutputEndpointRow(int logicalClientWidth) {
    const int right = std::max(kWindowMargin + 1,
        logicalClientWidth - kWindowMargin);
    const int refreshX = std::max(100, right - 60);
    const int outputComboX = std::max(380, refreshX - 245);
    return refreshX - outputComboX - 10 < 80;
}

bool NeedsSeparateApoStatusRow(int logicalClientWidth) {
    const int right = std::max(kWindowMargin + 1,
        logicalClientWidth - kWindowMargin);
    return right - 400 < 340;
}

using meeting_audio::AudioSessionInfo;
using meeting_audio::AudioEndpointDirection;
using meeting_audio::AudioEndpointInfo;
using meeting_audio::AudioStats;
using meeting_audio::ApoComponentPreflightStatus;
using meeting_audio::ApoEndpointComponentSnapshot;
using meeting_audio::ApoEndpointFxSnapshot;
using meeting_audio::ApoGlobalRegistrationSnapshot;
using meeting_audio::ApoGlobalRegistrationStatus;
using meeting_audio::ApoInstallManagerResult;
using meeting_audio::ApoInstallPreflightResult;
using meeting_audio::ApoInstallPreflightStatus;
using meeting_audio::ApoPnpProvisionTarget;
using meeting_audio::ApoPnpProvisionTargetGroup;
using meeting_audio::CaptureApoEndpointFxSnapshot;
using meeting_audio::CaptureApoEndpointComponentSnapshot;
using meeting_audio::CaptureApoEndpointComponentSnapshots;
using meeting_audio::ClassifyApoEndpointComponentSnapshot;
using meeting_audio::ClassifyApoEndpointFxSnapshot;
using meeting_audio::CanSelectApoEndpointForGain;
using meeting_audio::CanAttemptApoGlobalRuntimeProbe;
using meeting_audio::ApoProductReferenceKind;
using meeting_audio::IsApoInstallParentHardwareIdSupported;
using meeting_audio::GroupApoPnpProvisionTargets;
using meeting_audio::FeedbackControllerConfig;
using meeting_audio::LoopbackCapture;
using meeting_audio::NormalizationEngine;
using meeting_audio::ProcessRecord;
using meeting_audio::ProcessTracker;
using meeting_audio::SessionManager;
using meeting_audio::SessionVolumeObservation;
using meeting_audio::SystemGainCallbackWatchdog;
using meeting_audio::SystemGainControl;
using meeting_audio::SystemGainEndpointMeasurement;
using meeting_audio::SystemGainSnapshot;
using meeting_audio::TargetMetric;
using meeting_audio::VoiceBandSettings;

struct ApoDeviceSelectorRow {
    AudioEndpointInfo endpoint;
    std::optional<ApoPnpProvisionTarget> provisioningTarget;
    ApoInstallPreflightStatus preflightStatus =
        ApoInstallPreflightStatus::InvalidFxProperties;
    ApoProductReferenceKind productReferenceKind =
        ApoProductReferenceKind::None;
    std::wstring status;
    bool selectable = false;
    bool migrationCandidate = false;
    bool productEffectLinked = false;
    bool missingEndpoint = false;
};

struct ApoDeviceSelectorContext {
    std::vector<ApoDeviceSelectorRow> rows;
    std::vector<std::wstring> selections;
    std::vector<std::wstring> initialSelections;
    bool initializing = true;
    bool revertingBlockedCheck = false;
};

INT_PTR CALLBACK ApoDeviceSelectorDialogProc(
    HWND dialog, UINT message, WPARAM wParam, LPARAM lParam);

struct Target {
    DWORD processId = 0;
    std::wstring processName;
    std::wstring displayName;
    std::wstring processPath;
    std::wstring label;
    std::size_t sessionCount = 0;
    std::size_t activeSessionCount = 0;
    float volumePercent = 0.0f;
    bool hasActiveVolume = false;
};

struct RuntimeNormalizationSettings {
    TargetMetric targetMetric = TargetMetric::RmsDbfs;
    float targetLevel = -20.0f;
    float silenceGateDbfs = -72.0f;
    float correctionSpeedDbPerSecond = 9.0f;
    float maxCorrectionMagnitudeDb = 36.0f;
    float maxApoGainDb = 6.0f;
    int controlIntervalMs = 200;
    bool apoCompensationEnabled = false;
    std::wstring outputEndpointId;
    VoiceBandSettings voiceBand;
};

struct UiSnapshot {
    bool running = false;
    bool stopping = false;
    float rmsDbfs = -96.0f;
    float volumePercent = 0.0f;
    float correctionDb = 0.0f;
    float momentaryLufs = -96.0f;
    float shortTermLufs = -96.0f;
    bool momentaryLufsValid = false;
    bool shortTermLufsValid = false;
    bool probeResultReady = false;
    TargetMetric probeMetric = TargetMetric::RmsDbfs;
    float probeRmsDbfs = -96.0f;
    float probeLufs = -96.0f;
    bool probeLufsValid = false;
    std::wstring state = L"等待选择会议应用";
    std::wstring apoStatus;
    std::wstring error;
};

struct PendingApoManagerOperation {
    HANDLE process = nullptr;
    std::wstring requestId;
    std::wstring userSid;
    std::vector<std::wstring> endpointGuids;
    bool isRestore = false;
    bool resultConsumed = false;
};

class AudioStatsAccumulator {
public:
    void Reset() {
        frames_ = 0;
        sumSquares_ = 0.0;
        peak_ = 0.0f;
        hasNonSilentAudio_ = false;
        momentaryLufs_ = -96.0f;
        shortTermLufs_ = -96.0f;
        momentaryLufsValid_ = false;
        shortTermLufsValid_ = false;
    }

    void Add(const AudioStats& stats) {
        if (stats.frames == 0) {
            return;
        }
        if (stats.momentaryLufsValid) {
            momentaryLufs_ = stats.momentaryLufs;
            momentaryLufsValid_ = true;
        }
        if (stats.shortTermLufsValid) {
            shortTermLufs_ = stats.shortTermLufs;
            shortTermLufsValid_ = true;
        }

        frames_ += stats.frames;
        if (!stats.silent) {
            const float rms = std::pow(10.0f, stats.rmsDbfs / 20.0f);
            sumSquares_ += static_cast<double>(rms) * rms * stats.frames;
            peak_ = std::max(peak_, std::pow(10.0f, stats.peakDbfs / 20.0f));
            hasNonSilentAudio_ = true;
        }
    }

    AudioStats Finish() const {
        AudioStats result;
        result.frames = frames_ > std::numeric_limits<std::uint32_t>::max()
            ? std::numeric_limits<std::uint32_t>::max()
            : static_cast<std::uint32_t>(frames_);
        result.momentaryLufs = momentaryLufs_;
        result.shortTermLufs = shortTermLufs_;
        result.momentaryLufsValid = momentaryLufsValid_;
        result.shortTermLufsValid = shortTermLufsValid_;
        if (frames_ == 0 || !hasNonSilentAudio_) {
            return result;
        }

        const float rms = static_cast<float>(std::sqrt(sumSquares_ / frames_));
        result.rmsDbfs = meeting_audio::LevelAnalyzer::LinearToDb(rms);
        result.peakDbfs = meeting_audio::LevelAnalyzer::LinearToDb(peak_);
        result.silent = false;
        return result;
    }

private:
    std::uint64_t frames_ = 0;
    double sumSquares_ = 0.0;
    float peak_ = 0.0f;
    bool hasNonSilentAudio_ = false;
    float momentaryLufs_ = -96.0f;
    float shortTermLufs_ = -96.0f;
    bool momentaryLufsValid_ = false;
    bool shortTermLufsValid_ = false;
};

class GuiApp {
public:
    explicit GuiApp(HINSTANCE instance, bool startHidden)
        : instance_(instance), startHidden_(startHidden) {}
    ~GuiApp() {
        StopNormalization();
        StopProbe();
        if (pendingApoManagerOperation_.process != nullptr) {
            CloseHandle(pendingApoManagerOperation_.process);
        }
    }

    bool Create();
    int Run();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void CreateControls();
    void LayoutControls();
    int Scale(int value) const;
    int Logical(int value) const;
    void UpdateDpi();
    bool GetWindowWorkArea(RECT* workArea) const;
    void ConstrainWindowPosition(WINDOWPOS* position) const;
    void RecreateFonts();
    void ApplyFontsToControls();
    int MaximumUiScalePercent(bool advanced) const;
    void SetUiScale(int percent);
    void RefreshTargets(bool announce = true);
    void RefreshOutputEndpoints(bool preserveSelection = true);
    void RefreshApoPreflightStatus(bool force = false);
    bool ApoPreflightAllowsCompensation() const;
    void UpdateSelectedTargetInfo();
    void UpdateDiagnostics();
    void UpdateUi();
    void SetStatus(const std::wstring& status);
    void SetApoManagerResultStatus(const std::wstring& status);
    void RenderStatus(const std::wstring& status);
    void AddTrayIcon();
    void UpdateTrayStatus(const UiSnapshot& snapshot);
    void RemoveTrayIcon();
    void ShowWindowFromTray();
    void ShowTrayMenu();
    void ShowQuickGuide();
    void ShowQuickGuidePrompt();
    bool LoadOrCreateQuickGuide();
    bool IsAutoStartEnabled() const;
    bool SetAutoStartEnabled(bool enabled) const;
    void EnsureAdvancedLayoutSpace();
    void StartNormalization();
    void StopNormalization();
    void ProbeSelectedTarget();
    void StopProbe();
    void ShowApoDeviceSelector();
    bool LaunchApoManager(
        const std::filesystem::path& managerPath,
        const std::filesystem::path& executableDirectory,
        std::wstring parameters,
        const std::vector<std::wstring>& endpointGuids,
        bool isRestore);
    void PollApoManagerResult();
    void WorkerMain(DWORD processId, std::wstring imagePath,
                    RuntimeNormalizationSettings settings);
    void ProbeMain(Target target, RuntimeNormalizationSettings settings);
    void ShowVoiceBandSettingsDialog();
    static INT_PTR CALLBACK VoiceBandSettingsDialogProc(
        HWND dialog, UINT message, WPARAM wParam, LPARAM lParam);
    void ApplySettings();
    void ApplyVolumeSliderChanges(HWND changedSlider);
    void ApplyRuntimeSliderChanges();
    void SaveSettingsFile();
    void RestoreSettingsFile();
    void SaveSettingsSnapshot();
    void CaptureWindowPlacement(meeting_audio::Preset* settings);
    void RestoreWindowPlacement(const meeting_audio::Preset& settings);
    void ShowAbout();
    bool LoadOrCreateSettings();
    bool ReadSettingsFromControls(meeting_audio::Preset* settings);
    void ApplySettingsToControls(const meeting_audio::Preset& settings);
    bool ReadTargetDbfs(float* targetDbfs);
    bool ReadCorrectionSettings(
        float* correctionSpeedDbPerSecond,
        float* maxCorrectionMagnitudeDb,
        int* controlIntervalMs);
    TargetMetric ReadTargetMetric() const;
    bool ReadRuntimeNormalizationSettings(RuntimeNormalizationSettings* settings);
    RuntimeNormalizationSettings GetRuntimeNormalizationSettings();
    void UpdateTargetMetricControls();
    bool ReadPercent(HWND slider, const wchar_t* name, int* percent);
    void UpdateSliderLabels();
    void DrawVisualization(HDC hdc);
    void UpdateSettingFields();
    void SetControlState(bool running);
    void SetAdvancedVisibility(bool visible);
    void ApplyProbeResult(UiSnapshot* snapshot);

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HWND sessionCombo_ = nullptr;
    HWND outputEndpointCombo_ = nullptr;
    HWND titleLabel_ = nullptr;
    HWND targetAppNameLabel_ = nullptr;
    HWND outputEndpointNameLabel_ = nullptr;
    HWND apoDeviceStatusLabel_ = nullptr;
    HWND apoDeviceSelectorButton_ = nullptr;
    HWND apoCompensationCheck_ = nullptr;
    HWND controlModeLabel_ = nullptr;
    HWND targetSlider_ = nullptr;
    HWND targetMetricCombo_ = nullptr;
    HWND targetLevelNameLabel_ = nullptr;
    HWND targetValueLabel_ = nullptr;
    HWND refreshButton_ = nullptr;
    HWND correctionSpeedSlider_ = nullptr;
    HWND correctionSpeedValueLabel_ = nullptr;
    HWND maxCorrectionSlider_ = nullptr;
    HWND maxCorrectionValueLabel_ = nullptr;
    HWND controlIntervalSlider_ = nullptr;
    HWND controlIntervalValueLabel_ = nullptr;
    HWND apoGainLimitSlider_ = nullptr;
    HWND apoGainLimitValueLabel_ = nullptr;
    HWND systemVolumeNameLabel_ = nullptr;
    HWND sessionVolumeNameLabel_ = nullptr;
    HWND correctionSpeedNameLabel_ = nullptr;
    HWND maxCorrectionNameLabel_ = nullptr;
    HWND controlIntervalNameLabel_ = nullptr;
    HWND apoGainLimitNameLabel_ = nullptr;
    HWND explanationLabel1_ = nullptr;
    HWND explanationLabel2_ = nullptr;
    HWND explanationLabel3_ = nullptr;
    HWND explanationLabel4_ = nullptr;
    HWND advancedButton_ = nullptr;
    HWND voiceBandSettingsButton_ = nullptr;
    HWND systemVolumeSlider_ = nullptr;
    HWND systemVolumeValueLabel_ = nullptr;
    HWND sessionVolumeSlider_ = nullptr;
    HWND sessionVolumeValueLabel_ = nullptr;
    HWND startButton_ = nullptr;
    HWND stopButton_ = nullptr;
    HWND probeButton_ = nullptr;
    HWND selectionInfoLabel_ = nullptr;
    HWND statusLabel_ = nullptr;
    std::wstring apoManagerResultStatus_;
    HWND diagnosticsButton_ = nullptr;
    HWND diagnosticsLabel_ = nullptr;
    HWND autoStartCheck_ = nullptr;
    HWND uiScaleNameLabel_ = nullptr;
    HWND uiScaleCombo_ = nullptr;
    HWND applySettingsButton_ = nullptr;
    HWND saveSettingsButton_ = nullptr;
    HWND restoreSettingsButton_ = nullptr;
    HFONT font_ = nullptr;
    HFONT compactFont_ = nullptr;
    UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
    int uiScalePercent_ = 100;
    VoiceBandSettings voiceBandSettings_{};
    TargetMetric activeTargetMetric_ = TargetMetric::RmsDbfs;
    int rmsTargetSliderPosition_ = -200;
    int lufsTargetSliderPosition_ = -180;
    bool targetMetricControlsReady_ = false;
    bool advancedVisible_ = false;
    bool diagnosticsVisible_ = false;
    bool startHidden_ = false;
    bool refreshingEndpoints_ = false;
    std::wstring preferredProcessPath_;
    int visualizationLeft_ = kVisualizationLeft;
    int visualizationRight_ = kVisualizationRight;
    int visualizationTop_ = 350;
    int visualizationBottom_ = 650;
    NOTIFYICONDATAW trayIcon_{};
    std::vector<Target> targets_;
    std::vector<AudioEndpointInfo> outputEndpoints_;
    std::vector<std::wstring> apoSelectedRenderEndpointIds_;
    PendingApoManagerOperation pendingApoManagerOperation_;
    ApoEndpointComponentSnapshot apoComponentPreflight_{};
    ApoInstallPreflightResult apoPreflight_{};
    ApoGlobalRegistrationSnapshot globalApoRegistration_{};
    std::wstring apoPreflightEndpointId_;
    std::wstring apoPreflightReadError_;
    std::wstring apoComponentPreflightReadError_;
    std::wstring globalApoRegistrationReadError_;
    bool apoPreflightCaptured_ = false;
    bool apoComponentPreflightCaptured_ = false;
    bool globalApoRegistrationCaptured_ = false;
    std::thread worker_;
    std::thread probeWorker_;
    std::atomic_bool stopRequested_{false};
    std::atomic_bool running_{false};
    std::atomic_bool probeRunning_{false};
    std::atomic_bool stopProbeRequested_{false};
    std::mutex snapshotMutex_;
    std::mutex runtimeSettingsMutex_;
    RuntimeNormalizationSettings runtimeSettings_;
    UiSnapshot snapshot_;
    std::wstring startupSettingsStatus_;
    std::wstring quickGuideText_;
    bool quickGuideVisible_ = false;
};

INT_PTR CALLBACK ApoDeviceSelectorDialogProc(
    HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<ApoDeviceSelectorContext*>(
        GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        context = reinterpret_cast<ApoDeviceSelectorContext*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER,
            reinterpret_cast<LONG_PTR>(context));
        HWND list = GetDlgItem(dialog, IDC_APO_DEVICE_LIST);
        if (context == nullptr || list == nullptr) {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }

        ListView_SetExtendedListViewStyle(list,
            LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);

        const wchar_t* headers[] = {L"连接器", L"设备", L"状态"};
        RECT listRect{};
        GetClientRect(list, &listRect);
        const int tableWidth = std::max(300,
            static_cast<int>(listRect.right - listRect.left) -
                GetSystemMetrics(SM_CXVSCROLL) - 8);
        const int widths[] = {
            std::min(132, tableWidth / 4),
            tableWidth * 2 / 5,
            tableWidth - std::min(132, tableWidth / 4) - tableWidth * 2 / 5};
        for (int index = 0; index < 3; ++index) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            column.fmt = LVCFMT_LEFT;
            column.pszText = const_cast<LPWSTR>(headers[index]);
            column.cx = widths[index];
            ListView_InsertColumn(list, index, &column);
        }

        auto addHeader = [&](const std::wstring& title,
                             const std::wstring& details) {
            LVITEMW item{};
            item.mask = LVIF_TEXT | LVIF_PARAM;
            item.iItem = ListView_GetItemCount(list);
            item.lParam = static_cast<LPARAM>(-1);
            item.pszText = const_cast<LPWSTR>(title.c_str());
            const int itemIndex = ListView_InsertItem(list, &item);
            if (itemIndex >= 0) {
                ListView_SetItemText(list, itemIndex, 2,
                    const_cast<LPWSTR>(details.c_str()));
                ListView_SetItemState(list, itemIndex,
                    INDEXTOSTATEIMAGEMASK(0), LVIS_STATEIMAGEMASK);
            }
        };
        auto addRows = [&](AudioEndpointDirection direction, bool missing) {
            for (std::size_t rowIndex = 0; rowIndex < context->rows.size(); ++rowIndex) {
                const auto& row = context->rows[rowIndex];
                if (row.endpoint.direction != direction ||
                    row.missingEndpoint != missing) {
                    continue;
                }
                std::wstring connector = row.endpoint.formFactor;
                if (connector.empty()) {
                    connector = row.endpoint.direction == AudioEndpointDirection::Capture
                        ? L"未知输入" : L"未知输出";
                }
                LVITEMW item{};
                item.mask = LVIF_TEXT | LVIF_PARAM;
                item.iItem = ListView_GetItemCount(list);
                item.lParam = static_cast<LPARAM>(rowIndex);
                item.pszText = connector.data();
                const int itemIndex = ListView_InsertItem(list, &item);
                if (itemIndex < 0) {
                    continue;
                }
                std::wstring deviceName = row.endpoint.friendlyName;
                if (row.endpoint.defaultConsole) {
                    deviceName += row.endpoint.direction == AudioEndpointDirection::Capture
                        ? L"（默认录音）" : L"（默认）";
                }
                if (row.endpoint.defaultCommunications) {
                    deviceName += row.endpoint.direction == AudioEndpointDirection::Capture
                        ? L"（默认通信输入）" : L"（默认通信）";
                }
                ListView_SetItemText(list, itemIndex, 1, deviceName.data());
                ListView_SetItemText(list, itemIndex, 2,
                    const_cast<LPWSTR>(row.status.c_str()));

                const bool selected = std::find(context->selections.begin(),
                    context->selections.end(), row.endpoint.id) !=
                    context->selections.end();
                if (row.endpoint.direction == AudioEndpointDirection::Capture) {
                    ListView_SetItemState(list, itemIndex,
                        INDEXTOSTATEIMAGEMASK(0), LVIS_STATEIMAGEMASK);
                } else {
                    ListView_SetCheckState(list, itemIndex, selected);
                }
            }
        };
        const auto countRows = [&](AudioEndpointDirection direction, bool missing) {
            return std::count_if(context->rows.begin(), context->rows.end(),
                [&](const ApoDeviceSelectorRow& row) {
                    return row.endpoint.direction == direction &&
                        row.missingEndpoint == missing;
                });
        };
        const auto playbackCount = countRows(
            AudioEndpointDirection::Playback, false);
        addHeader(L"播放设备", std::format(L"{} 个", playbackCount));
        addRows(AudioEndpointDirection::Playback, false);
        const auto captureCount = countRows(
            AudioEndpointDirection::Capture, false);
        addHeader(L"捕获设备", std::format(L"只读 · {} 个", captureCount));
        addRows(AudioEndpointDirection::Capture, false);
        const auto missingCount = countRows(AudioEndpointDirection::Playback, true);
        if (missingCount > 0) {
            addHeader(L"未枚举设备",
                std::format(L"已保存选择：{} 个", missingCount));
            addRows(AudioEndpointDirection::Playback, true);
        }
        context->initializing = false;
        return TRUE;
    }

    if (context == nullptr) {
        return FALSE;
    }
    if (message == WM_NOTIFY) {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header != nullptr && header->idFrom == IDC_APO_DEVICE_LIST) {
            if (header->code == LVN_ITEMCHANGING && !context->initializing) {
                const auto* change = reinterpret_cast<const NMLISTVIEW*>(lParam);
                if ((change->uChanged & LVIF_STATE) != 0 &&
                    ((change->uOldState ^ change->uNewState) &
                        LVIS_STATEIMAGEMASK) != 0) {
                    LVITEMW item{};
                    item.mask = LVIF_PARAM;
                    item.iItem = change->iItem;
                    if (!ListView_GetItem(header->hwndFrom, &item) ||
                        item.lParam < 0 || static_cast<std::size_t>(item.lParam) >=
                            context->rows.size()) {
                        return TRUE;
                    }
                    const auto& row = context->rows[
                        static_cast<std::size_t>(item.lParam)];
                    const UINT oldStateImage =
                        (change->uOldState & LVIS_STATEIMAGEMASK) >> 12;
                    const UINT newStateImage =
                        (change->uNewState & LVIS_STATEIMAGEMASK) >> 12;
                    if (row.endpoint.direction == AudioEndpointDirection::Capture ||
                        !meeting_audio::IsApoEndpointSelectionChangeAllowed(
                            row.selectable, oldStateImage == 2,
                            newStateImage == 2)) {
                        return TRUE;
                    }
                }
            } else if (header->code == LVN_ITEMCHANGED &&
                !context->initializing && !context->revertingBlockedCheck) {
                const auto* change = reinterpret_cast<const NMLISTVIEW*>(lParam);
                if ((change->uChanged & LVIF_STATE) != 0 &&
                    ((change->uOldState ^ change->uNewState) &
                        LVIS_STATEIMAGEMASK) != 0) {
                    LVITEMW item{};
                    item.mask = LVIF_PARAM;
                    item.iItem = change->iItem;
                    if (ListView_GetItem(header->hwndFrom, &item) &&
                        item.lParam >= 0 && static_cast<std::size_t>(item.lParam) <
                            context->rows.size()) {
                        const auto& row = context->rows[
                            static_cast<std::size_t>(item.lParam)];
                        const UINT oldStateImage =
                            (change->uOldState & LVIS_STATEIMAGEMASK) >> 12;
                        const UINT newStateImage =
                            (change->uNewState & LVIS_STATEIMAGEMASK) >> 12;
                        if (row.endpoint.direction == AudioEndpointDirection::Capture ||
                            !meeting_audio::IsApoEndpointSelectionChangeAllowed(
                                row.selectable, oldStateImage == 2,
                                newStateImage == 2)) {
                            context->revertingBlockedCheck = true;
                            ListView_SetCheckState(header->hwndFrom, change->iItem,
                                oldStateImage == 2);
                            context->revertingBlockedCheck = false;
                        }
                    }
                }
            } else if (header->code == NM_CUSTOMDRAW) {
                auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
                    return CDRF_NOTIFYITEMDRAW;
                }
                if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    if (draw->nmcd.lItemlParam < 0) {
                        draw->clrTextBk = GetSysColor(COLOR_3DFACE);
                        return CDRF_NEWFONT;
                    }
                    const auto rowIndex = static_cast<std::size_t>(
                        draw->nmcd.lItemlParam);
                    if (rowIndex < context->rows.size() &&
                        !context->rows[rowIndex].selectable) {
                        draw->clrText = GetSysColor(COLOR_GRAYTEXT);
                        return CDRF_NEWFONT;
                    }
                }
            }
        }
        return FALSE;
    }
    if (message == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDOK:
        case IDC_APO_RESTORE_SELECTED:
        case IDC_APO_MIGRATE_SELECTED:
        case IDC_APO_INSTALL_SELECTED: {
            HWND list = GetDlgItem(dialog, IDC_APO_DEVICE_LIST);
            const auto initialSelections = context->initialSelections;
            context->selections.clear();
            for (int itemIndex = 0;
                 itemIndex < ListView_GetItemCount(list);
                 ++itemIndex) {
                LVITEMW item{};
                item.mask = LVIF_PARAM;
                item.iItem = itemIndex;
                if (!ListView_GetItem(list, &item) || item.lParam < 0 ||
                    static_cast<std::size_t>(item.lParam) >= context->rows.size()) {
                    continue;
                }
                const auto& row = context->rows[static_cast<std::size_t>(item.lParam)];
                if (row.endpoint.direction == AudioEndpointDirection::Playback &&
                    ListView_GetCheckState(list, itemIndex) &&
                    (row.selectable || std::find(initialSelections.begin(),
                        initialSelections.end(), row.endpoint.id) !=
                            initialSelections.end())) {
                    context->selections.push_back(row.endpoint.id);
                }
            }
            std::sort(context->selections.begin(), context->selections.end());
            context->selections.erase(std::unique(context->selections.begin(),
                context->selections.end()), context->selections.end());
            EndDialog(dialog, LOWORD(wParam));
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        default:
            break;
        }
    } else if (message == WM_CLOSE) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

std::wstring FileName(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::filesystem::path SettingsFilePath() {
    std::wstring modulePath(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        return std::filesystem::current_path() / kSettingsFileName;
    }
    return std::filesystem::path(modulePath.substr(0, length)).parent_path() /
        kSettingsFileName;
}

std::filesystem::path QuickGuideFilePath() {
    std::wstring modulePath(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        return std::filesystem::current_path() / kQuickGuideFileName;
    }
    return std::filesystem::path(modulePath.substr(0, length)).parent_path() /
        kQuickGuideFileName;
}

std::optional<std::filesystem::path> ApplicationDirectory() {
    std::wstring modulePath(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) return std::nullopt;
    return std::filesystem::path(modulePath.substr(0, length)).parent_path();
}

bool IsTrustedAuthenticodeFile(const std::filesystem::path& path) {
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
    const LONG verification = WinVerifyTrust(nullptr, &action, &trustData);
    trustData.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &trustData);
    return verification == ERROR_SUCCESS;
}

std::wstring DefaultQuickGuideText() {
    return L"在应用工作状态下（有声音时），将系统音量调整合适。\r\n"
           L"依次点“刷新”、“检测3秒并设置目标”、“开始均衡”。\r\n"
           L"之后也可以更改“目标控制音量”调整。\r\n"
           L"“播放设备”选择应用实际输出。“APO 设备”可查看并安装到受支持的播放设备；安装需要 Windows 信任的签名包和管理员确认。未检测到 APO 回调时补偿保持 0 dB，且会影响该设备的所有声音。\r\n"
           L"停止均衡后，可以重新执行上述操作。";
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string result(size, '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            result.data(), size, nullptr, nullptr) <= 0) {
        return {};
    }
    return result;
}

std::wstring Utf8ToWide(std::string value) {
    if (value.size() >= 3 &&
        static_cast<unsigned char>(value[0]) == 0xEF &&
        static_cast<unsigned char>(value[1]) == 0xBB &&
        static_cast<unsigned char>(value[2]) == 0xBF) {
        value.erase(0, 3);
    }
    if (value.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring result(size, L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            result.data(), size) <= 0) {
        return {};
    }
    return result;
}

bool LooksLikeMeetingApp(const std::wstring& path) {
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), towlower);
    return lower.find(L"zoom") != std::wstring::npos ||
        lower.find(L"teams") != std::wstring::npos ||
        lower.find(L"webex") != std::wstring::npos ||
        lower.find(L"tmobile") != std::wstring::npos ||
        lower.find(L"feishu") != std::wstring::npos ||
        lower.find(L"lark") != std::wstring::npos;
}

std::wstring FriendlyProcessName(const std::wstring& path) {
    std::wstring name = FileName(path);
    const auto extension = name.find_last_of(L'.');
    if (extension != std::wstring::npos) {
        name.erase(extension);
    }
    std::wstring lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), towlower);
    if (lower.find(L"zoom") != std::wstring::npos) return L"Zoom";
    if (lower.find(L"teams") != std::wstring::npos) return L"Teams";
    if (lower.find(L"webex") != std::wstring::npos) return L"Webex";
    if (lower.find(L"chrome") != std::wstring::npos) return L"Chrome";
    if (lower.find(L"msedge") != std::wstring::npos || lower == L"edge") return L"Edge";
    if (lower.find(L"vlc") != std::wstring::npos) return L"VLC";
    return name.empty() ? L"未知应用" : name;
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    if (left.empty() || right.empty()) {
        return false;
    }
    if (left.size() != right.size()) {
        return false;
    }
    return std::equal(left.begin(), left.end(), right.begin(),
        [](wchar_t a, wchar_t b) {
            return towlower(a) == towlower(b);
        });
}

bool GuiApp::Create() {
    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX),
        ICC_PROGRESS_CLASS | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&controls);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.hInstance = instance_;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.hIcon = LoadIconW(
        instance_,
        MAKEINTRESOURCEW(IDI_MEETING_AUDIO_NORMALIZER));
    windowClass.hIconSm = windowClass.hIcon;
    if (windowClass.hIcon == nullptr) {
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hIconSm = windowClass.hIcon;
    }
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    const UINT systemDpi = GetDpiForSystem();
    if (systemDpi != 0) {
        dpi_ = systemDpi;
    }
    const auto windowTitle = std::format(L"Meeting Audio Normalizer v{}", meeting_audio::kVersionWide);
    window_ = CreateWindowExW(
        0, windowClass.lpszClassName, windowTitle.c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN |
            WS_MAXIMIZEBOX | WS_THICKFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, Scale(kWindowWidth), Scale(kWindowHeight),
        nullptr, nullptr, instance_, this);
    if (window_ == nullptr) {
        return false;
    }

    UpdateDpi();
    CreateControls();
    RefreshOutputEndpoints(false);
    LoadOrCreateSettings();
    RefreshApoPreflightStatus();
    ApplyRuntimeSliderChanges();
    AddTrayIcon();
    RefreshTargets();
    if (!startupSettingsStatus_.empty()) {
        SetStatus(startupSettingsStatus_);
    }
    UpdateTargetMetricControls();
    UpdateSliderLabels();
    SetTimer(window_, TIMER_REFRESH, 1000, nullptr);
    ShowQuickGuidePrompt();
    ShowWindow(window_, startHidden_ ? SW_HIDE : SW_SHOW);
    if (!startHidden_) {
        UpdateWindow(window_);
    }
    return true;
}

int GuiApp::Scale(int value) const {
    return MulDiv(value, static_cast<int>(dpi_) * uiScalePercent_,
        USER_DEFAULT_SCREEN_DPI * 100);
}

int GuiApp::Logical(int value) const {
    return MulDiv(value, USER_DEFAULT_SCREEN_DPI * 100,
        static_cast<int>(dpi_) * uiScalePercent_);
}

int GuiApp::MaximumUiScalePercent(bool advanced) const {
    RECT workArea{};
    RECT windowRect{};
    RECT client{};
    if (!GetWindowWorkArea(&workArea) || !GetWindowRect(window_, &windowRect) ||
        !GetClientRect(window_, &client)) {
        return 100;
    }
    const int nonClientHeight = std::max(0,
        static_cast<int>(windowRect.bottom - windowRect.top) -
        static_cast<int>(client.bottom - client.top));
    const int availableClientHeight = std::max(1,
        static_cast<int>(workArea.bottom - workArea.top) - nonClientHeight);
    const int clientWidth = static_cast<int>(client.right - client.left);
    for (int percent = 150; percent >= 80; percent -= 10) {
        const int logicalWidth = MulDiv(clientWidth, USER_DEFAULT_SCREEN_DPI * 100,
            static_cast<int>(dpi_) * percent);
        const bool narrowLayout = logicalWidth < 762;
        const int extraLayoutHeight = (narrowLayout ? 38 : 0) +
            (NeedsSeparateOutputEndpointRow(logicalWidth) ? 38 : 0) +
            (NeedsSeparateApoStatusRow(logicalWidth) ? 38 : 0);
        const int requiredHeight = !advanced ? 360
            : (narrowLayout
                ? (diagnosticsVisible_ ? 648 : 600)
                : (diagnosticsVisible_ ? 616 : 568)) +
                extraLayoutHeight +
                (quickGuideVisible_ ? 24 : 0);
        const int logicalHeight = MulDiv(availableClientHeight,
            USER_DEFAULT_SCREEN_DPI * 100, static_cast<int>(dpi_) * percent);
        if (logicalHeight >= requiredHeight) {
            return percent;
        }
    }
    return 80;
}

void GuiApp::SetUiScale(int percent) {
    const int validatedPercent = std::min(
        std::clamp(percent, 80, 150), MaximumUiScalePercent(advancedVisible_));
    if (uiScalePercent_ == validatedPercent) {
        return;
    }
    uiScalePercent_ = validatedPercent;
    RecreateFonts();
    ApplyFontsToControls();
    LayoutControls();
    InvalidateRect(window_, nullptr, TRUE);
}

bool GuiApp::GetWindowWorkArea(RECT* workArea) const {
    if (window_ == nullptr || workArea == nullptr) {
        return false;
    }
    const HMONITOR monitor = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(MONITORINFO)};
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &monitorInfo)) {
        return false;
    }
    *workArea = monitorInfo.rcWork;
    return true;
}

void GuiApp::ConstrainWindowPosition(WINDOWPOS* position) const {
    if (window_ == nullptr || position == nullptr || IsZoomed(window_) || IsIconic(window_)) {
        return;
    }

    RECT current{};
    if (!GetWindowRect(window_, &current)) {
        return;
    }
    const bool moving = (position->flags & SWP_NOMOVE) == 0;
    const bool sizing = (position->flags & SWP_NOSIZE) == 0;
    int x = moving ? position->x : current.left;
    int y = moving ? position->y : current.top;
    int width = sizing ? position->cx : current.right - current.left;
    int height = sizing ? position->cy : current.bottom - current.top;
    RECT proposed{x, y, x + width, y + height};
    const HMONITOR monitor = MonitorFromRect(&proposed, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(MONITORINFO)};
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &monitorInfo)) {
        return;
    }

    const RECT& workArea = monitorInfo.rcWork;
    const int workWidth = workArea.right - workArea.left;
    const int workHeight = workArea.bottom - workArea.top;
    width = std::min(width, workWidth);
    height = std::min(height, workHeight);
    x = std::clamp(x, static_cast<int>(workArea.left),
        std::max(static_cast<int>(workArea.left), static_cast<int>(workArea.right) - width));
    y = std::clamp(y, static_cast<int>(workArea.top),
        std::max(static_cast<int>(workArea.top), static_cast<int>(workArea.bottom) - height));

    if (position->x != x || position->y != y) {
        position->x = x;
        position->y = y;
        position->flags &= ~SWP_NOMOVE;
    }
    if (position->cx != width || position->cy != height) {
        position->cx = width;
        position->cy = height;
        position->flags &= ~SWP_NOSIZE;
    }
}

void GuiApp::UpdateDpi() {
    if (window_ == nullptr) {
        return;
    }
    const UINT dpi = GetDpiForWindow(window_);
    if (dpi != 0) {
        dpi_ = dpi;
    }
}

void GuiApp::CreateControls() {
    RecreateFonts();
    auto label = [&](const wchar_t* text, int x, int y, int width, int height) {
        HWND control = CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE,
            Scale(x), Scale(y), Scale(width), Scale(height), window_, nullptr, instance_, nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
        return control;
    };
    titleLabel_ = label(L"会议音量均衡", 20, 14, 280, 26);
    targetAppNameLabel_ = label(L"目标应用", 20, 52, 70, 22);
    sessionCombo_ = CreateWindowW(L"COMBOBOX", nullptr,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
        Scale(100), Scale(48), Scale(585), Scale(160), window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_SESSION)), instance_, nullptr);
    outputEndpointNameLabel_ = label(L"播放设备", 390, 52, 60, 22);
    outputEndpointCombo_ = CreateWindowW(L"COMBOBOX", nullptr,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
        Scale(455), Scale(48), Scale(235), Scale(160), window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_OUTPUT_ENDPOINT)), instance_, nullptr);

    auto slider = [&](int id, int minimum, int maximum, int position,
                      int x, int y, int width) {
        HWND control = CreateWindowW(
            TRACKBAR_CLASSW, nullptr,
            WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS,
            Scale(x), Scale(y), Scale(width), Scale(32), window_,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), instance_, nullptr);
        SendMessageW(control, TBM_SETRANGE, TRUE, MAKELONG(minimum, maximum));
        SendMessageW(control, TBM_SETPOS, TRUE, position);
        SendMessageW(control, TBM_SETTICFREQ, 10, 0);
        return control;
    };

    controlModeLabel_ = label(L"控制模式", 20, 86, 70, 22);
    targetMetricCombo_ = CreateWindowW(L"COMBOBOX", nullptr,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
        Scale(100), Scale(82), Scale(175), Scale(120), window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_METRIC)), instance_, nullptr);
    SendMessageW(targetMetricCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"RMS dBFS（快速）"));
    SendMessageW(targetMetricCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Momentary LUFS（听感）"));
    SendMessageW(targetMetricCombo_, CB_SETCURSEL, 0, 0);
    targetLevelNameLabel_ = label(L"目标控制音量", 285, 86, 110, 22);
    targetSlider_ = slider(ID_TARGET, -960, 0, -200, 400, 78, 300);
    SendMessageW(targetSlider_, TBM_SETTICFREQ, 100, 0);
    targetValueLabel_ = label(L"-20.0 dBFS", 710, 86, 65, 22);

    advancedButton_ = CreateWindowW(L"BUTTON", L"显示高级设置",
        WS_CHILD | WS_VISIBLE, Scale(652), Scale(12), Scale(108), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_ADVANCED)), instance_, nullptr);
    apoDeviceSelectorButton_ = CreateWindowW(L"BUTTON", L"APO 设备...",
        WS_CHILD | WS_VISIBLE, Scale(282), Scale(116), Scale(108), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_APO_DEVICE_SELECTOR)),
        instance_, nullptr);
    apoCompensationCheck_ = CreateWindowW(L"BUTTON",
        L"会话到顶后补偿（该设备的所有声音）",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        Scale(20), Scale(118), Scale(255), Scale(24), window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_APO_COMPENSATION)),
        instance_, nullptr);
    apoDeviceStatusLabel_ = label(L"APO 预检：读取播放设备状态中。", 400, 118, 360, 36);

    systemVolumeNameLabel_ = label(L"系统音量", 20, 154, 110, 22);
    systemVolumeSlider_ = slider(ID_SYSTEM_VOLUME, 0, 100, 100, 140, 146, 560);
    systemVolumeValueLabel_ = label(L"100%", 710, 154, 65, 22);

    sessionVolumeNameLabel_ = label(L"目标会话音量", 20, 192, 110, 22);
    sessionVolumeSlider_ = slider(ID_SESSION_VOLUME, 0, 100, 50, 140, 184, 560);
    sessionVolumeValueLabel_ = label(L"50%", 710, 192, 65, 22);

    correctionSpeedNameLabel_ = label(L"调整速度", 20, 230, 110, 22);
    correctionSpeedSlider_ = slider(ID_CORRECTION_SPEED, 5, 200, 90, 140, 222, 560);
    correctionSpeedValueLabel_ = label(L"9.0 dB/s", 710, 230, 65, 22);
    maxCorrectionNameLabel_ = label(L"最大调整量", 20, 268, 110, 22);
    maxCorrectionSlider_ = slider(ID_MAX_CORRECTION, 1, 36, 36, 140, 260, 560);
    maxCorrectionValueLabel_ = label(L"±36 dB", 710, 268, 65, 22);
    controlIntervalNameLabel_ = label(L"检测间隔", 20, 306, 110, 22);
    controlIntervalSlider_ = slider(ID_CONTROL_INTERVAL, 50, 500, 200, 140, 298, 560);
    controlIntervalValueLabel_ = label(L"200 ms", 710, 306, 65, 22);
    apoGainLimitNameLabel_ = label(L"APO 增益上限", 20, 344, 110, 22);
    apoGainLimitSlider_ = slider(ID_APO_GAIN_LIMIT, 1, 12, 6, 140, 336, 560);
    apoGainLimitValueLabel_ = label(L"+6 dB", 710, 344, 65, 22);
    explanationLabel1_ = label(L"RMS dBFS 反应快；Momentary LUFS 更接近听感，约需 400 ms。目标控制音量是要达到的音量标准。", 20, 342, 740, 22);
    explanationLabel2_ = label(L"系统音量影响所有程序；目标会话音量只设置选定程序及其子进程，并作为均衡基线。", 20, 364, 740, 22);
    explanationLabel3_ = label(L"调整速度 = 每秒最大 dB 变化；最大调整量 = 相对基线的累计上下限。", 20, 386, 740, 22);
    explanationLabel4_ = label(L"检测间隔 = 两次测量/调整的间隔；每次最大变化 = 速度 × 间隔 ÷ 1000。", 20, 408, 740, 22);

    applySettingsButton_ = CreateWindowW(L"BUTTON", L"应用设置",
        WS_CHILD | WS_VISIBLE, Scale(145), Scale(116), Scale(82), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_APPLY_SETTINGS)), instance_, nullptr);
    saveSettingsButton_ = CreateWindowW(L"BUTTON", L"保存设置",
        WS_CHILD | WS_VISIBLE, Scale(232), Scale(116), Scale(82), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_SAVE_SETTINGS)), instance_, nullptr);
    restoreSettingsButton_ = CreateWindowW(L"BUTTON", L"恢复设置",
        WS_CHILD | WS_VISIBLE, Scale(319), Scale(116), Scale(82), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_RESTORE_SETTINGS)), instance_, nullptr);
    voiceBandSettingsButton_ = CreateWindowW(L"BUTTON", L"检测频段...",
        WS_CHILD | WS_VISIBLE, Scale(282), Scale(116), Scale(108), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_VOICE_BAND_SETTINGS)), instance_, nullptr);
    startButton_ = CreateWindowW(L"BUTTON", L"开始均衡",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, Scale(561), Scale(116), Scale(82), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_START)), instance_, nullptr);
    probeButton_ = CreateWindowW(L"BUTTON", L"检测3秒并设置目标",
        WS_CHILD | WS_VISIBLE, Scale(406), Scale(116), Scale(150), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_PROBE)), instance_, nullptr);
    stopButton_ = CreateWindowW(L"BUTTON", L"停止并恢复",
        WS_CHILD | WS_VISIBLE, Scale(648), Scale(116), Scale(110), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_STOP)), instance_, nullptr);
    refreshButton_ = CreateWindowW(L"BUTTON", L"刷新",
        WS_CHILD | WS_VISIBLE, Scale(695), Scale(48), Scale(60), Scale(26),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_REFRESH)), instance_, nullptr);
    selectionInfoLabel_ = label(L"", 20, 470, 740, 42);
    statusLabel_ = label(L"正在扫描音频会话...", 20, 530, 740, 72);
    diagnosticsButton_ = CreateWindowW(L"BUTTON", L"显示诊断",
        WS_CHILD | WS_VISIBLE, Scale(640), Scale(470), Scale(120), Scale(28),
        window_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_DIAGNOSTICS)), instance_, nullptr);
    diagnosticsLabel_ = label(L"", 20, 516, 740, 62);
    autoStartCheck_ = CreateWindowW(L"BUTTON", L"Windows 启动时运行并隐藏到托盘",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        Scale(20), Scale(436), Scale(280), Scale(28), window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_AUTOSTART)), instance_, nullptr);
    SendMessageW(autoStartCheck_, BM_SETCHECK,
        IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    uiScaleNameLabel_ = label(L"界面缩放", 20, 342, 65, 22);
    uiScaleCombo_ = CreateWindowW(L"COMBOBOX", nullptr,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
        Scale(100), Scale(338), Scale(90), Scale(120), window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(ID_UI_SCALE)), instance_, nullptr);
    for (int percent = 80; percent <= 150; percent += 10) {
        SendMessageW(uiScaleCombo_, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(std::format(L"{}%", percent).c_str()));
    }
    SendMessageW(uiScaleCombo_, CB_SETCURSEL, 2, 0);
    ApplyFontsToControls();
    LayoutControls();
    SetAdvancedVisibility(false);
    SetControlState(false);
}

void GuiApp::RecreateFonts() {
    if (font_ != nullptr) DeleteObject(font_);
    if (compactFont_ != nullptr) DeleteObject(compactFont_);
    font_ = CreateFontW(-Scale(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    compactFont_ = CreateFontW(-Scale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

void GuiApp::ApplyFontsToControls() {
    for (HWND control : {sessionCombo_, outputEndpointCombo_, targetMetricCombo_, targetSlider_, systemVolumeSlider_, sessionVolumeSlider_,
                         correctionSpeedSlider_, maxCorrectionSlider_, controlIntervalSlider_, apoGainLimitSlider_,
                         startButton_, probeButton_, stopButton_, applySettingsButton_, advancedButton_,
                         voiceBandSettingsButton_, apoCompensationCheck_,
                         apoDeviceSelectorButton_,
                         saveSettingsButton_, restoreSettingsButton_, refreshButton_,
                         diagnosticsButton_,
                         autoStartCheck_, titleLabel_, targetAppNameLabel_, outputEndpointNameLabel_,
                         uiScaleNameLabel_, uiScaleCombo_,
                         controlModeLabel_,
                         targetLevelNameLabel_, targetValueLabel_,
                         systemVolumeValueLabel_, sessionVolumeValueLabel_,
                         correctionSpeedValueLabel_, maxCorrectionValueLabel_, controlIntervalValueLabel_,
                         apoGainLimitNameLabel_, apoGainLimitValueLabel_}) {
        if (control != nullptr) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
        }
    }
    for (HWND control : {selectionInfoLabel_, statusLabel_, diagnosticsLabel_, apoDeviceStatusLabel_}) {
        if (control != nullptr) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(compactFont_), TRUE);
        }
    }
}

void GuiApp::LayoutControls() {
    if (window_ == nullptr || sessionCombo_ == nullptr) {
        return;
    }

    const RECT previousVisualization{
        visualizationLeft_, visualizationTop_, visualizationRight_, visualizationBottom_};
    RECT client{};
    GetClientRect(window_, &client);
    const int clientWidth = std::max(1, Logical(static_cast<int>(client.right - client.left)));
    const int clientHeight = std::max(1, Logical(static_cast<int>(client.bottom - client.top)));
    const int right = std::max(kWindowMargin + 1, clientWidth - kWindowMargin);
    const int valueX = std::max(0, right - kValueLabelWidth);
    const bool narrowLayout = clientWidth < 762;
    const bool separateOutputEndpointRow =
        NeedsSeparateOutputEndpointRow(clientWidth);
    const bool apoStatusBelowToggle = NeedsSeparateApoStatusRow(clientWidth);
    const int outputRowOffset = separateOutputEndpointRow ? 38 : 0;
    const int apoStatusRowOffset = apoStatusBelowToggle ? 38 : 12;
    const int advancedRowOffset = outputRowOffset + (narrowLayout ? 38 : 0) +
        apoStatusRowOffset;
    const int sliderX = 140;
    const int sliderWidth = std::max(1, valueX - sliderX - 10);
    const int refreshWidth = 60;
    const int refreshX = std::max(100, right - refreshWidth);
    const int outputComboX = separateOutputEndpointRow
        ? 100 : std::max(380, refreshX - 245);
    const int outputLabelX = separateOutputEndpointRow
        ? kWindowMargin : outputComboX - 75;
    const int outputComboWidth = separateOutputEndpointRow
        ? std::max(80, right - outputComboX)
        : std::max(80, refreshX - outputComboX - 10);
    const int appComboWidth = separateOutputEndpointRow
        ? std::max(100, refreshX - 10 - 100)
        : std::max(100, outputLabelX - 10 - 100);
    const int targetSliderX = narrowLayout ? 140 : 400;
    const int targetSliderWidth = narrowLayout
        ? std::max(1, std::min(130, valueX - targetSliderX - 10))
        : std::max(1, valueX - targetSliderX - 10);
    const int explanationWidth = right - kWindowMargin;
    const UINT moveFlags = SWP_NOZORDER | SWP_NOACTIVATE;

    auto place = [&](HWND control, int x, int y, int width, int height, bool show) {
        if (control == nullptr) {
            return;
        }
        SetWindowPos(control, nullptr, Scale(x), Scale(y),
            std::max(1, Scale(width)), std::max(1, Scale(height)), moveFlags);
        ShowWindow(control, show ? SW_SHOW : SW_HIDE);
    };

    visualizationLeft_ = Scale(kWindowMargin);
    visualizationRight_ = Scale(right);

    place(titleLabel_, 20, 14, 280, 26, true);
    place(targetAppNameLabel_, 20, 52, 70, 22, true);
    place(sessionCombo_, 100, 48, appComboWidth, 160, true);
    place(outputEndpointNameLabel_, outputLabelX,
        separateOutputEndpointRow ? 86 : 52, 70, 22, true);
    place(outputEndpointCombo_, outputComboX,
        separateOutputEndpointRow ? 82 : 48, outputComboWidth, 160, true);
    place(controlModeLabel_, kWindowMargin, 86 + outputRowOffset, 70, 22, true);
    place(targetMetricCombo_, 100, 82 + outputRowOffset,
        narrowLayout ? 160 : 175, 120, true);
    place(targetLevelNameLabel_, narrowLayout ? kWindowMargin : 285,
        (narrowLayout ? 116 : 86) + outputRowOffset, 110, 22, true);
    place(targetSlider_, targetSliderX,
        (narrowLayout ? 108 : 78) + outputRowOffset,
        targetSliderWidth, 32, true);
    place(targetValueLabel_, valueX,
        (narrowLayout ? 116 : 86) + outputRowOffset, kValueLabelWidth, 22, true);
    place(apoCompensationCheck_, kWindowMargin,
        (narrowLayout ? 150 : 118) + outputRowOffset, 255, 24, true);
    place(apoDeviceStatusLabel_, apoStatusBelowToggle ? kWindowMargin : 400,
        (narrowLayout ? 150 : 118) + outputRowOffset +
            (apoStatusBelowToggle ? 32 : 0),
        apoStatusBelowToggle ? explanationWidth : right - 400,
        36, true);
    place(advancedButton_, right - 108, 12, 108, 28, true);
    place(apoDeviceSelectorButton_, 282,
        (narrowLayout ? 150 : 118) + outputRowOffset, 108, 28, true);

    const bool showAdvanced = advancedVisible_;
    const bool compactAdvanced = showAdvanced && clientHeight < 900;
    place(systemVolumeNameLabel_, kWindowMargin, 154 + advancedRowOffset, 110, 22, showAdvanced);
    place(systemVolumeSlider_, sliderX, 146 + advancedRowOffset, sliderWidth, 32, showAdvanced);
    place(systemVolumeValueLabel_, valueX, 154 + advancedRowOffset, kValueLabelWidth, 22, showAdvanced);
    place(sessionVolumeNameLabel_, kWindowMargin, 192 + advancedRowOffset, 110, 22, showAdvanced);
    place(sessionVolumeSlider_, sliderX, 184 + advancedRowOffset, sliderWidth, 32, showAdvanced);
    place(sessionVolumeValueLabel_, valueX, 192 + advancedRowOffset, kValueLabelWidth, 22, showAdvanced);
    place(correctionSpeedNameLabel_, kWindowMargin, 230 + advancedRowOffset, 110, 22, showAdvanced);
    place(correctionSpeedSlider_, sliderX, 222 + advancedRowOffset, sliderWidth, 32, showAdvanced);
    place(correctionSpeedValueLabel_, valueX, 230 + advancedRowOffset, kValueLabelWidth, 22, showAdvanced);
    place(maxCorrectionNameLabel_, kWindowMargin, 268 + advancedRowOffset, 110, 22, showAdvanced);
    place(maxCorrectionSlider_, sliderX, 260 + advancedRowOffset, sliderWidth, 32, showAdvanced);
    place(maxCorrectionValueLabel_, valueX, 268 + advancedRowOffset, kValueLabelWidth, 22, showAdvanced);
    place(controlIntervalNameLabel_, kWindowMargin, 306 + advancedRowOffset, 110, 22, showAdvanced);
    place(controlIntervalSlider_, sliderX, 298 + advancedRowOffset, sliderWidth, 32, showAdvanced);
    place(controlIntervalValueLabel_, valueX, 306 + advancedRowOffset, kValueLabelWidth, 22, showAdvanced);
    place(apoGainLimitNameLabel_, kWindowMargin, 344 + advancedRowOffset, 110, 22, showAdvanced);
    place(apoGainLimitSlider_, sliderX, 336 + advancedRowOffset, sliderWidth, 32, showAdvanced);
    place(apoGainLimitValueLabel_, valueX, 344 + advancedRowOffset, kValueLabelWidth, 22, showAdvanced);

    const bool showAdvancedExplanation = showAdvanced && !compactAdvanced;
    place(explanationLabel1_, kWindowMargin, 380 + advancedRowOffset, explanationWidth, 22, showAdvancedExplanation);
    place(explanationLabel2_, kWindowMargin, 404 + advancedRowOffset, explanationWidth, 22, showAdvancedExplanation);
    place(explanationLabel3_, kWindowMargin, 428 + advancedRowOffset, explanationWidth, 22, showAdvancedExplanation);
    place(explanationLabel4_, kWindowMargin, 452 + advancedRowOffset, explanationWidth, 22, showAdvancedExplanation);
    const int minimumAdvancedClientHeight = (narrowLayout ? 648 : 616) + advancedRowOffset;
    const bool showAutoStart = showAdvanced &&
        clientHeight >= (diagnosticsVisible_ ? minimumAdvancedClientHeight : minimumAdvancedClientHeight - 48);
    const int preferenceRowY = (compactAdvanced ? 380 : 478) + advancedRowOffset;
    const int uiScaleComboWidth = 90;
    const int uiScaleComboX = std::max(kWindowMargin + 65, right - uiScaleComboWidth);
    const int uiScaleLabelX = uiScaleComboX - 68;
    const int autoStartWidth = std::min(280,
        std::max(0, uiScaleLabelX - kWindowMargin - 10));
    place(autoStartCheck_, kWindowMargin, preferenceRowY,
        autoStartWidth, 28, showAutoStart && autoStartWidth >= 250);
    place(uiScaleNameLabel_, uiScaleLabelX, preferenceRowY, 65, 22, showAdvanced);
    place(uiScaleCombo_, uiScaleComboX, preferenceRowY - 4,
        uiScaleComboWidth, 120, showAdvanced);

    const int primaryY = showAdvanced
        ? (compactAdvanced ? 416 : 510) + advancedRowOffset
        : (narrowLayout ? 192 : 154) + outputRowOffset + apoStatusRowOffset;
    place(applySettingsButton_, kWindowMargin, primaryY, 82, 28, true);
    place(saveSettingsButton_, kWindowMargin + 87, primaryY, 82, 28, true);
    place(restoreSettingsButton_, kWindowMargin + 174, primaryY, 82, 28, true);
    place(voiceBandSettingsButton_, kWindowMargin + 261, primaryY, 108, 28, showAdvanced);

    const int stopX = right - 110;
    const int startX = stopX - 5 - 82;
    const int probeX = startX - 5 - 150;
    const int actionY = narrowLayout ? primaryY + (showAdvanced ? 34 : 32) : primaryY;
    place(probeButton_, narrowLayout ? kWindowMargin : probeX, actionY, 150, 28, true);
    place(startButton_, narrowLayout ? 175 : startX, actionY, 82, 28, true);
    place(stopButton_, narrowLayout ? 262 : stopX, actionY, 110, 28, true);
    place(refreshButton_, refreshX, 48, refreshWidth, 26, true);

    const int minimumVisualizationTop = actionY + 28 + 12;
    const int visualizationBase = showAdvanced
        ? (compactAdvanced ? (narrowLayout ? 488 : 456) : (narrowLayout ? 586 : 550)) +
            advancedRowOffset
        : (narrowLayout ? 262 : 194) + outputRowOffset + apoStatusRowOffset;
    const int visualizationTopLogical = std::max(minimumVisualizationTop, visualizationBase);
    visualizationTop_ = Scale(visualizationTopLogical);
    const int statusHeight = compactAdvanced && !quickGuideVisible_ ? 48 : 72;
    const int selectionHeight = compactAdvanced ? 32 : 42;
    const int statusY = clientHeight - kWindowMargin - statusHeight;
    const int diagnosticsHeight = diagnosticsVisible_ ? (compactAdvanced ? 48 : 62) : 0;
    const int diagnosticsGap = compactAdvanced ? 4 : 8;
    const int selectionGap = compactAdvanced ? 8 : 18;
    const int selectionY = statusY - selectionGap - selectionHeight -
        (diagnosticsVisible_ ? diagnosticsHeight + diagnosticsGap : 0);
    visualizationBottom_ = Scale(std::max(visualizationTopLogical,
        selectionY - (compactAdvanced ? 12 : 20)));
    const int diagnosticsButtonWidth = 120;
    place(selectionInfoLabel_, kWindowMargin, selectionY,
        explanationWidth - diagnosticsButtonWidth - 10,
        selectionHeight, true);
    place(diagnosticsButton_, right - diagnosticsButtonWidth, selectionY,
        diagnosticsButtonWidth, 28, true);

    // Keep static labels clear of adjacent controls using the actual pixel
    // rectangles. DPI rounding and constrained work areas can otherwise turn
    // logical-coordinate gaps into visible overlaps.
    auto constrainLabelBefore = [&](HWND labelControl, HWND followingControl) {
        if (labelControl == nullptr || followingControl == nullptr) {
            return;
        }
        RECT labelRect{};
        RECT followingRect{};
        POINT clientOrigin{};
        if (!GetWindowRect(labelControl, &labelRect) ||
            !GetWindowRect(followingControl, &followingRect) ||
            !ClientToScreen(window_, &clientOrigin)) {
            return;
        }
        const int labelX = labelRect.left - clientOrigin.x;
        const int labelY = labelRect.top - clientOrigin.y;
        const int availableWidth = followingRect.left - clientOrigin.x -
            labelX - Scale(8);
        if (availableWidth > 0 && labelRect.right > followingRect.left - Scale(8)) {
            SetWindowPos(labelControl, nullptr, labelX, labelY, availableWidth,
                labelRect.bottom - labelRect.top, moveFlags);
        }
    };
    constrainLabelBefore(controlModeLabel_, targetMetricCombo_);
    constrainLabelBefore(selectionInfoLabel_, diagnosticsButton_);

    place(diagnosticsLabel_, kWindowMargin, selectionY + selectionHeight + diagnosticsGap,
        explanationWidth, diagnosticsHeight, diagnosticsVisible_);
    place(statusLabel_, kWindowMargin, statusY, explanationWidth, statusHeight, true);

    const RECT visualizationRect{
        visualizationLeft_, visualizationTop_, visualizationRight_, visualizationBottom_};
    // Layout changes can shrink the visualization after a maximize/restore.
    // Repaint the union so pixels in the old bounds are erased too.
    const RECT dirtyArea{
        std::min(previousVisualization.left, visualizationRect.left),
        std::min(previousVisualization.top, visualizationRect.top),
        std::max(previousVisualization.right, visualizationRect.right),
        std::max(previousVisualization.bottom, visualizationRect.bottom)};
    RedrawWindow(window_, &dirtyArea, nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void GuiApp::SetAdvancedVisibility(bool visible) {
    if (visible) {
        const int maximumScale = MaximumUiScalePercent(true);
        if (uiScalePercent_ > maximumScale) {
            SetUiScale(maximumScale);
            SendMessageW(uiScaleCombo_, CB_SETCURSEL, (maximumScale - 80) / 10, 0);
            SetStatus(std::format(
                L"当前显示器的可用高度有限，界面缩放已自动调整为 {}% 以完整显示高级设置和三条指示条。",
                maximumScale));
        }
        RECT workArea{};
        if (GetWindowWorkArea(&workArea)) {
            const int workWidth = Logical(workArea.right - workArea.left);
            const int workHeight = Logical(workArea.bottom - workArea.top);
            const bool narrow = workWidth < 800;
            const int requiredHeight = (narrow
                ? (diagnosticsVisible_ ? 688 : 638)
                : (diagnosticsVisible_ ? 658 : 608)) +
                (narrow ? 38 : 0) +
                (NeedsSeparateOutputEndpointRow(workWidth) ? 38 : 0) +
                (NeedsSeparateApoStatusRow(workWidth) ? 38 : 0) +
                (quickGuideVisible_ ? 24 : 0);
            if (workHeight < requiredHeight) {
                SetStatus(L"当前显示器可用空间不足，无法展开高级设置；请提高分辨率或缩小显示缩放。");
                return;
            }
        }
    }

    advancedVisible_ = visible;
    SetWindowTextW(advancedButton_, visible ? L"隐藏高级设置" : L"显示高级设置");

    if (visible) {
        RECT client{};
        GetClientRect(window_, &client);
        EnsureAdvancedLayoutSpace();
    }

    LayoutControls();
    InvalidateRect(window_, nullptr, TRUE);
}

void GuiApp::EnsureAdvancedLayoutSpace() {
    RECT client{};
    GetClientRect(window_, &client);
    RECT windowRect{};
    GetWindowRect(window_, &windowRect);
    int targetWidth = windowRect.right - windowRect.left;
    int targetHeight = windowRect.bottom - windowRect.top;
    if (Logical(static_cast<int>(client.bottom - client.top)) < 920) {
        targetWidth = std::max(targetWidth, Scale(kWindowWidth));
        targetHeight = std::max(targetHeight, Scale(kExpandedWindowHeight));
    }

    const HMONITOR monitor = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(MONITORINFO)};
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &monitorInfo)) return;

    const int workWidth = monitorInfo.rcWork.right - monitorInfo.rcWork.left;
    const int workHeight = monitorInfo.rcWork.bottom - monitorInfo.rcWork.top;
    targetWidth = std::min(targetWidth, workWidth);
    targetHeight = std::min(targetHeight, workHeight);
    const int targetX = std::clamp(windowRect.left, monitorInfo.rcWork.left,
        std::max(monitorInfo.rcWork.left, monitorInfo.rcWork.right - targetWidth));
    const int targetY = std::clamp(windowRect.top, monitorInfo.rcWork.top,
        std::max(monitorInfo.rcWork.top, monitorInfo.rcWork.bottom - targetHeight));

    if (targetX != windowRect.left || targetY != windowRect.top ||
        targetWidth != windowRect.right - windowRect.left ||
        targetHeight != windowRect.bottom - windowRect.top) {
        SetWindowPos(window_, nullptr, targetX, targetY, targetWidth, targetHeight,
            SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

bool GuiApp::IsAutoStartEnabled() const {
    PWSTR startupFolder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Startup, KF_FLAG_DEFAULT, nullptr, &startupFolder))) {
        return false;
    }
    const auto shortcut = std::filesystem::path(startupFolder) / L"Meeting Audio Normalizer.lnk";
    CoTaskMemFree(startupFolder);
    const DWORD attributes = GetFileAttributesW(shortcut.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool GuiApp::SetAutoStartEnabled(bool enabled) const {
    PWSTR startupFolder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Startup, KF_FLAG_DEFAULT, nullptr, &startupFolder))) {
        return false;
    }
    const auto shortcut = std::filesystem::path(startupFolder) / L"Meeting Audio Normalizer.lnk";
    CoTaskMemFree(startupFolder);
    if (!enabled) {
        if (DeleteFileW(shortcut.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) return true;
        return false;
    }

    IShellLinkW* shellLink = nullptr;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&shellLink));
    if (FAILED(result)) {
        return false;
    }
    std::wstring modulePath(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, modulePath.data(),
        static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        shellLink->Release();
        return false;
    }
    modulePath.resize(length);
    result = shellLink->SetPath(modulePath.c_str());
    if (SUCCEEDED(result)) result = shellLink->SetArguments(L"--startup");
    if (SUCCEEDED(result)) {
        const std::filesystem::path workingDirectory =
            std::filesystem::path(modulePath).parent_path();
        result = shellLink->SetWorkingDirectory(workingDirectory.c_str());
    }
    IPersistFile* persistFile = nullptr;
    if (SUCCEEDED(result)) result = shellLink->QueryInterface(IID_PPV_ARGS(&persistFile));
    if (SUCCEEDED(result)) {
        result = persistFile->Save(shortcut.c_str(), TRUE);
        persistFile->Release();
    }
    shellLink->Release();
    return SUCCEEDED(result);
}

void GuiApp::RefreshOutputEndpoints(bool preserveSelection) {
    if (outputEndpointCombo_ == nullptr || refreshingEndpoints_) {
        return;
    }
    refreshingEndpoints_ = true;

    std::wstring previousId;
    const int previousSelection = static_cast<int>(SendMessageW(
        outputEndpointCombo_, CB_GETCURSEL, 0, 0));
    if (preserveSelection && previousSelection >= 0) {
        const LRESULT endpointIndex = SendMessageW(
            outputEndpointCombo_, CB_GETITEMDATA, previousSelection, 0);
        if (endpointIndex >= 0 &&
            endpointIndex < static_cast<LRESULT>(outputEndpoints_.size())) {
            previousId = outputEndpoints_[static_cast<std::size_t>(endpointIndex)].id;
        }
    }

    std::vector<AudioEndpointInfo> endpoints;
    std::wstring error;
    if (!meeting_audio::EnumerateRenderEndpoints(&endpoints, &error)) {
        outputEndpoints_.clear();
        SendMessageW(outputEndpointCombo_, CB_RESETCONTENT, 0, 0);
        refreshingEndpoints_ = false;
        RefreshApoPreflightStatus(true);
        if (!error.empty()) {
            SetStatus(L"读取播放设备失败：" + error);
        }
        return;
    }

    outputEndpoints_ = std::move(endpoints);
    SendMessageW(outputEndpointCombo_, CB_RESETCONTENT, 0, 0);
    SendMessageW(outputEndpointCombo_, CB_SETDROPPEDWIDTH, 360, 0);
    int preferredSelection = -1;
    int defaultSelection = -1;
    int firstActiveSelection = -1;
    for (std::size_t index = 0; index < outputEndpoints_.size(); ++index) {
        const auto& endpoint = outputEndpoints_[index];
        if ((endpoint.state & DEVICE_STATE_ACTIVE) == 0) {
            continue;
        }
        std::wstring label = endpoint.friendlyName;
        if (endpoint.defaultConsole) {
            label += L"（默认）";
        } else if (endpoint.defaultCommunications) {
            label += L"（默认通信）";
        }
        const LRESULT item = SendMessageW(outputEndpointCombo_, CB_ADDSTRING,
            0, reinterpret_cast<LPARAM>(label.c_str()));
        if (item == CB_ERR || item == CB_ERRSPACE) {
            continue;
        }
        SendMessageW(outputEndpointCombo_, CB_SETITEMDATA, item,
            static_cast<LPARAM>(index));
        if (firstActiveSelection < 0) {
            firstActiveSelection = static_cast<int>(item);
        }
        if (endpoint.id == previousId) {
            preferredSelection = static_cast<int>(item);
        }
        if (endpoint.defaultConsole) {
            defaultSelection = static_cast<int>(item);
        }
    }

    const int selected = preferredSelection >= 0 ? preferredSelection
        : defaultSelection >= 0 ? defaultSelection : firstActiveSelection;
    if (selected >= 0) {
        SendMessageW(outputEndpointCombo_, CB_SETCURSEL, selected, 0);
    }
    refreshingEndpoints_ = false;
    RefreshApoPreflightStatus();
    if (selected < 0) {
        SetStatus(L"没有可用的播放设备；APO 补偿保持关闭。");
    }
}

bool GuiApp::ApoPreflightAllowsCompensation() const {
    const bool componentPathReady = apoComponentPreflightCaptured_ &&
        apoComponentPreflightReadError_.empty() &&
        ClassifyApoEndpointComponentSnapshot(apoComponentPreflight_).status ==
            ApoComponentPreflightStatus::Ready;
    const bool legacyGlobalRuntimeProbeReady = globalApoRegistrationCaptured_ &&
        globalApoRegistrationReadError_.empty() &&
        CanAttemptApoGlobalRuntimeProbe(globalApoRegistration_);
    if (!apoPreflightCaptured_ || !apoPreflightReadError_.empty() ||
        (!componentPathReady && !legacyGlobalRuntimeProbeReady)) {
        return false;
    }
    if (std::find(apoSelectedRenderEndpointIds_.begin(),
            apoSelectedRenderEndpointIds_.end(), apoPreflightEndpointId_) ==
        apoSelectedRenderEndpointIds_.end()) {
        return false;
    }
    return apoPreflight_.status ==
        ApoInstallPreflightStatus::ProductApoReferenceFound;
}

void GuiApp::RefreshApoPreflightStatus(bool force) {
    if (force || !globalApoRegistrationCaptured_) {
        globalApoRegistrationReadError_.clear();
        globalApoRegistrationCaptured_ = true;
        if (!CaptureApoGlobalRegistrationSnapshot(
                &globalApoRegistration_, &globalApoRegistrationReadError_)) {
            globalApoRegistration_ = {};
        }
    }

    std::wstring endpointId;
    const int selection = static_cast<int>(SendMessageW(
        outputEndpointCombo_, CB_GETCURSEL, 0, 0));
    if (selection >= 0) {
        const LRESULT endpointIndex = SendMessageW(
            outputEndpointCombo_, CB_GETITEMDATA, selection, 0);
        if (endpointIndex >= 0 &&
            endpointIndex < static_cast<LRESULT>(outputEndpoints_.size())) {
            endpointId = outputEndpoints_[static_cast<std::size_t>(endpointIndex)].id;
        }
    }
    const bool needsCapture = force || !apoPreflightCaptured_ ||
        endpointId != apoPreflightEndpointId_;
    if (needsCapture) {
        apoPreflightEndpointId_ = endpointId;
        apoPreflightReadError_.clear();
        apoPreflightCaptured_ = true;
        apoComponentPreflightReadError_.clear();
        apoComponentPreflightCaptured_ = true;
        if (endpointId.empty()) {
            apoPreflight_ = {};
            apoPreflight_.status = ApoInstallPreflightStatus::FxPropertiesMissing;
            apoPreflight_.reason = L"No active render endpoint is selected.";
            apoComponentPreflight_ = {};
        } else {
            ApoEndpointFxSnapshot snapshot;
            if (!CaptureApoEndpointFxSnapshot(endpointId, &snapshot, &apoPreflightReadError_)) {
                apoPreflight_ = {};
                apoPreflight_.status = ApoInstallPreflightStatus::InvalidFxProperties;
                apoPreflight_.reason = L"The selected endpoint's FxProperties could not be read.";
            } else {
                apoPreflight_ = ClassifyApoEndpointFxSnapshot(snapshot);
            }
            if (!CaptureApoEndpointComponentSnapshot(endpointId,
                    &apoComponentPreflight_, &apoComponentPreflightReadError_)) {
                apoComponentPreflight_ = {};
            }
        }
    }

    const bool allowed = ApoPreflightAllowsCompensation();
    bool disabledSavedSetting = false;
    if (apoCompensationCheck_ != nullptr) {
        EnableWindow(apoCompensationCheck_, allowed && !running_ && !probeRunning_);
        if (!allowed && SendMessageW(
            apoCompensationCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED) {
            SendMessageW(apoCompensationCheck_, BM_SETCHECK, BST_UNCHECKED, 0);
            disabledSavedSetting = true;
        }
    }
    if (disabledSavedSetting) {
        ApplyRuntimeSliderChanges();
    }
    if (apoDeviceStatusLabel_ == nullptr) {
        return;
    }

    std::wstring endpointStatus;
    if (!apoPreflightReadError_.empty()) {
        endpointStatus = L"端点：无法读取效果链；补偿锁定。";
    } else {
        switch (apoPreflight_.status) {
            case ApoInstallPreflightStatus::ReadyForPackage:
                endpointStatus = L"端点：播放效果链无已知 APO；本产品尚未安装。";
                break;
            case ApoInstallPreflightStatus::ProductApoReferenceFound:
                endpointStatus = L"端点：本产品 APO 已在效果链中。";
                break;
            case ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery:
                endpointStatus = L"端点：旧版 R6 引用待恢复；补偿锁定。";
                break;
            case ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation:
                endpointStatus = L"端点：现有效果链待验证；补偿锁定。";
                break;
            case ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended:
                endpointStatus = L"端点：现有 EFX 可保留并追加 APO；组合运行时仍属实验性。";
                break;
            case ApoInstallPreflightStatus::FxPropertiesMissing:
                endpointStatus = L"端点：FxProperties 缺失；补偿锁定。";
                break;
            case ApoInstallPreflightStatus::InvalidFxProperties:
                endpointStatus = L"端点：效果链数据无效；补偿锁定。";
                break;
        }
    }

    std::wstring componentStatus;
    if (!apoComponentPreflightReadError_.empty()) {
        componentStatus = L"设备组件：PnP 预检读取失败。";
    } else {
        const auto componentPreflight =
            ClassifyApoEndpointComponentSnapshot(apoComponentPreflight_);
        switch (componentPreflight.status) {
            case ApoComponentPreflightStatus::Ready:
                componentStatus = L"设备组件：已匹配并启动；仍需效果链和回调验证。";
                break;
            case ApoComponentPreflightStatus::MicrosoftInboxFallbackReady:
                componentStatus = L"设备组件：Windows 10 Microsoft 通用占位驱动；安装时只更新此设备的 APO 子组件。";
                break;
            case ApoComponentPreflightStatus::InvalidEndpoint:
                componentStatus = L"设备组件：播放端点 ID 无效。";
                break;
            case ApoComponentPreflightStatus::EndpointNotFound:
                componentStatus = L"设备组件：PnP 中未找到该播放端点。";
                break;
            case ApoComponentPreflightStatus::UnsupportedWindowsVersion:
                componentStatus = L"设备组件：当前 Windows 版本不在包支持范围。";
                break;
            case ApoComponentPreflightStatus::UnsupportedAudioFamily:
                componentStatus = L"设备组件：当前音频设备系列不在包支持范围。";
                break;
            case ApoComponentPreflightStatus::NotInstalled:
                componentStatus = L"设备组件：尚未安装；只读预检未修改设备。";
                break;
            case ApoComponentPreflightStatus::Ambiguous:
                componentStatus = L"设备组件：发现多个匹配项；补偿锁定。";
                break;
            case ApoComponentPreflightStatus::ParentMismatch:
                componentStatus = L"设备组件：与所选设备父链不匹配；补偿锁定。";
                break;
            case ApoComponentPreflightStatus::ComponentNotStarted:
                componentStatus = L"设备组件：已安装但未启动；补偿锁定。";
                break;
            case ApoComponentPreflightStatus::ComponentClassMismatch:
                componentStatus = L"设备组件：组件类与 Windows 版本不匹配。";
                break;
            case ApoComponentPreflightStatus::PackageMismatch:
                componentStatus = L"设备组件：包版本或硬件 ID 不匹配。";
                break;
            case ApoComponentPreflightStatus::PriorPackageUpdateCandidate:
                componentStatus = L"设备组件：检测到上一版产品包；安装器仍须核验签名和 INF 兼容性后才能更新。";
                break;
        }
    }
    const bool legacyGlobalRuntimeProbeReady = globalApoRegistrationCaptured_ &&
        globalApoRegistrationReadError_.empty() &&
        CanAttemptApoGlobalRuntimeProbe(globalApoRegistration_);
    if (!legacyGlobalRuntimeProbeReady &&
        ClassifyApoEndpointComponentSnapshot(apoComponentPreflight_).status !=
            ApoComponentPreflightStatus::Ready) {
        componentStatus += L" 补偿锁定。";
    } else if (legacyGlobalRuntimeProbeReady &&
        apoPreflight_.status == ApoInstallPreflightStatus::ProductApoReferenceFound &&
        apoPreflight_.productReferenceKind == ApoProductReferenceKind::ClassicGlobal) {
        componentStatus = globalApoRegistration_.inprocServerFileAccessDenied
            ? L"ClassicGlobal 注册完整；DLL 位于受保护目录，正增益等待实时 APO 回调和测量确认。"
            : L"当前端点复用已注册的 ClassicGlobal APO；实时回调和测量有效前保持 0 dB。";
    } else if (legacyGlobalRuntimeProbeReady &&
        ClassifyApoEndpointComponentSnapshot(apoComponentPreflight_).status !=
            ApoComponentPreflightStatus::Ready) {
        componentStatus += L"全局 APO 注册完整；仍需端点引用与运行时回调验证。";
    }
    if (std::find(apoSelectedRenderEndpointIds_.begin(),
            apoSelectedRenderEndpointIds_.end(), apoPreflightEndpointId_) ==
        apoSelectedRenderEndpointIds_.end()) {
        endpointStatus += L"（设备未选择）";
    } else {
        endpointStatus += L"（设备已选择）";
    }
    const std::wstring status = endpointStatus + L"\r\n" + componentStatus;
    SetWindowTextW(apoDeviceStatusLabel_, status.c_str());
}

bool GuiApp::LaunchApoManager(
    const std::filesystem::path& managerPath,
    const std::filesystem::path& executableDirectory,
    std::wstring parameters,
    const std::vector<std::wstring>& endpointGuids,
    bool isRestore) {
    auto& pending = pendingApoManagerOperation_;
    if (!pending.requestId.empty()) {
        SetStatus(L"上一次 APO 管理器操作尚未完成；请先核对其结果。");
        return false;
    }
    GUID requestGuid{};
    std::array<wchar_t, 40> requestId{};
    std::wstring userSid;
    if (FAILED(CoCreateGuid(&requestGuid)) ||
        StringFromGUID2(requestGuid, requestId.data(),
            static_cast<int>(requestId.size())) == 0 ||
        !meeting_audio::GetCurrentApoInstallManagerResultUserSid(&userSid)) {
        SetStatus(L"无法为 APO 管理器请求生成唯一标识；未请求管理员权限。");
        return false;
    }
    parameters += L" --result-id ";
    parameters += requestId.data();
    parameters += L" --result-user-sid ";
    parameters += userSid;

    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS;
    launch.hwnd = window_;
    launch.lpVerb = L"runas";
    launch.lpFile = managerPath.c_str();
    launch.lpParameters = parameters.c_str();
    launch.lpDirectory = executableDirectory.c_str();
    launch.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&launch)) {
        const DWORD errorCode = GetLastError();
        SetStatus(errorCode == ERROR_CANCELLED
            ? L"已取消管理员授权；设备状态与已保存选择未更改。"
            : std::format(L"无法启动 APO 安装管理器（Windows 错误 {}）。",
                errorCode));
        return false;
    }

    pending.process = launch.hProcess;
    pending.requestId = requestId.data();
    pending.userSid = std::move(userSid);
    pending.endpointGuids = endpointGuids;
    pending.isRestore = isRestore;
    pending.resultConsumed = false;
    SetStatus(L"管理员 APO 管理器正在处理请求；主窗口会核对事务回执和端点效果链。");
    return true;
}

void GuiApp::PollApoManagerResult() {
    auto& pending = pendingApoManagerOperation_;
    if (pending.requestId.empty()) return;

    ApoInstallManagerResult result;
    std::wstring readError;
    bool resultReady = false;
    if (!pending.resultConsumed &&
        meeting_audio::ReadApoInstallManagerResult(
            pending.requestId, pending.userSid, &result, &readError)) {
        bool matchesRequest = result.endpoints.size() == pending.endpointGuids.size();
        for (std::size_t index = 0;
            matchesRequest && index < pending.endpointGuids.size(); ++index) {
            matchesRequest = CompareStringOrdinal(
                result.endpoints[index].endpointGuid.c_str(), -1,
                pending.endpointGuids[index].c_str(), -1, TRUE) == CSTR_EQUAL;
        }
        resultReady = matchesRequest;
        if (resultReady) pending.resultConsumed = true;
        else readError = L"回执中的端点列表与本次请求不一致。";
    }

    DWORD processExitCode = STILL_ACTIVE;
    bool processComplete = pending.process == nullptr && resultReady;
    if (pending.process != nullptr &&
        GetExitCodeProcess(pending.process, &processExitCode) &&
        processExitCode != STILL_ACTIVE) {
        processComplete = true;
    }
    if (pending.resultConsumed && !resultReady) {
        if (processComplete) {
            CloseHandle(pending.process);
            pending = {};
        }
        return;
    }
    if (!processComplete && !resultReady) return;

    std::vector<AudioEndpointInfo> endpoints;
    std::wstring enumerationError;
    const bool endpointsEnumerated =
        meeting_audio::EnumerateAudioEndpoints(&endpoints, &enumerationError);
    std::wstring endpointSummary;
    for (const auto& endpointGuid : pending.endpointGuids) {
        const auto endpoint = std::find_if(endpoints.begin(), endpoints.end(),
            [&endpointGuid](const AudioEndpointInfo& candidate) {
                if (candidate.direction != AudioEndpointDirection::Playback) {
                    return false;
                }
                const std::size_t marker = candidate.id.rfind(L".{");
                return marker != std::wstring::npos &&
                    CompareStringOrdinal(candidate.id.c_str() + marker + 1, -1,
                        endpointGuid.c_str(), -1, TRUE) == CSTR_EQUAL;
            });
        if (!endpointSummary.empty()) endpointSummary += L"\n";
        if (!endpointsEnumerated) {
            endpointSummary += endpointGuid + L"：无法枚举设备，保留当前保存选择。";
            continue;
        }
        if (endpoint == endpoints.end()) {
            endpointSummary += endpointGuid + L"：当前未枚举，保留当前保存选择。";
            continue;
        }
        ApoEndpointFxSnapshot snapshot;
        std::wstring snapshotError;
        if (!meeting_audio::CaptureApoEndpointFxSnapshot(
                endpoint->id, &snapshot, &snapshotError)) {
            endpointSummary += endpoint->friendlyName +
                L"：无法读取效果链，保留当前保存选择。";
            continue;
        }
        const auto preflight =
            meeting_audio::ClassifyApoEndpointFxSnapshot(snapshot);
        const bool productLinked =
            preflight.status ==
                ApoInstallPreflightStatus::ProductApoReferenceFound;
        const bool productReferenceDefinitelyAbsent =
            meeting_audio::IsApoProductReferenceDefinitelyAbsent(
                preflight.status);
        endpointSummary += endpoint->friendlyName;
        if (productLinked) {
            endpointSummary += L"：仍关联本产品 APO。";
        } else if (productReferenceDefinitelyAbsent) {
            endpointSummary += L"：未发现本产品 APO 引用。";
        } else {
            endpointSummary +=
                L"：无法确认本产品 APO 是否仍关联，保留当前设备选择。原因：" +
                preflight.reason;
        }

        if (pending.isRestore) {
            const auto selected = std::find_if(
                apoSelectedRenderEndpointIds_.begin(),
                apoSelectedRenderEndpointIds_.end(),
                [&endpointGuid](const std::wstring& selectedId) {
                    const std::size_t marker = selectedId.rfind(L".{");
                    return marker != std::wstring::npos &&
                        CompareStringOrdinal(selectedId.c_str() + marker + 1,
                            -1, endpointGuid.c_str(), -1, TRUE) == CSTR_EQUAL;
                });
            if (productLinked && selected == apoSelectedRenderEndpointIds_.end()) {
                apoSelectedRenderEndpointIds_.push_back(endpoint->id);
            } else if (productReferenceDefinitelyAbsent &&
                selected != apoSelectedRenderEndpointIds_.end()) {
                apoSelectedRenderEndpointIds_.erase(selected);
            }
        }
    }

    std::wstring status;
    if (resultReady) {
        status = std::format(L"管理员操作返回，退出码 {}。\n{}",
            result.exitCode, result.message);
        if (!result.recoveryTransactionIds.empty()) {
            status += L"\n\n可恢复事务：";
            for (const auto& transactionId : result.recoveryTransactionIds) {
                status += L"\n" + transactionId;
            }
        }
    } else {
        status = L"管理员管理器已退出，但没有收到匹配的操作回执。\n" +
            readError;
    }
    if (!endpointSummary.empty()) {
        status += L"\n\n端点核验：\n" + endpointSummary;
    } else if (!endpointsEnumerated) {
        status += L"\n\n无法枚举音频设备：\n" + enumerationError;
    }

    if (pending.isRestore) {
        meeting_audio::Preset settings;
        std::wstring settingsError;
        if (ReadSettingsFromControls(&settings)) {
            settings.apoCompensationEnabled = false;
            settings.apoSelectedRenderEndpointIds = apoSelectedRenderEndpointIds_;
            if (!meeting_audio::SavePreset(SettingsFilePath().c_str(),
                    settings, &settingsError)) {
                status += L"\n\n无法保存已核验的设备选择：\n" + settingsError;
            }
        } else {
            status += L"\n\n无法读取当前设置来保存设备核验结果。";
        }
    }

    RefreshOutputEndpoints(true);
    RefreshApoPreflightStatus(true);
    SetApoManagerResultStatus(status);
    if (processComplete) {
        if (pending.process != nullptr) CloseHandle(pending.process);
        pending = {};
    }
}

void GuiApp::ShowApoDeviceSelector() {
    if (running_ || probeRunning_ ||
        !pendingApoManagerOperation_.requestId.empty()) {
        SetStatus(L"请先停止均衡或检测，再更改 APO 设备选择。");
        return;
    }

    std::vector<AudioEndpointInfo> endpoints;
    std::wstring error;
    if (!meeting_audio::EnumerateAudioEndpoints(&endpoints, &error)) {
        SetStatus(L"读取音频设备失败：" + error);
        return;
    }

    ApoDeviceSelectorContext context;
    context.selections = apoSelectedRenderEndpointIds_;
    std::unordered_set<std::wstring> enumeratedEndpointIds;
    context.rows.reserve(endpoints.size() + context.selections.size());

    std::vector<std::wstring> activePlaybackEndpointIds;
    for (const auto& endpoint : endpoints) {
        if (endpoint.direction == AudioEndpointDirection::Playback &&
            (endpoint.state & DEVICE_STATE_ACTIVE) != 0) {
            activePlaybackEndpointIds.push_back(endpoint.id);
        }
    }
    std::vector<ApoEndpointComponentSnapshot> componentSnapshots;
    std::wstring componentCaptureError;
    const bool componentSnapshotsCaptured =
        CaptureApoEndpointComponentSnapshots(activePlaybackEndpointIds,
            &componentSnapshots, &componentCaptureError) &&
        componentSnapshots.size() == activePlaybackEndpointIds.size();
    std::unordered_map<std::wstring, std::size_t> componentSnapshotIndex;
    if (componentSnapshotsCaptured) {
        componentSnapshotIndex.reserve(activePlaybackEndpointIds.size());
        for (std::size_t index = 0; index < activePlaybackEndpointIds.size(); ++index) {
            componentSnapshotIndex.emplace(activePlaybackEndpointIds[index], index);
        }
    }
    const bool legacyGlobalRuntimeProbeReady = globalApoRegistrationCaptured_ &&
        globalApoRegistrationReadError_.empty() &&
        CanAttemptApoGlobalRuntimeProbe(globalApoRegistration_);

    for (auto& endpoint : endpoints) {
        enumeratedEndpointIds.insert(endpoint.id);
        ApoDeviceSelectorRow row;
        row.endpoint = std::move(endpoint);
        if (row.endpoint.direction == AudioEndpointDirection::Capture) {
            row.status = L"录音端点只读；当前功能仅处理播放设备";
        } else if ((row.endpoint.state & DEVICE_STATE_ACTIVE) == 0) {
            if ((row.endpoint.state & DEVICE_STATE_DISABLED) != 0) {
                row.status = L"设备已禁用";
            } else if ((row.endpoint.state & DEVICE_STATE_NOTPRESENT) != 0) {
                row.status = L"设备未检测到";
            } else if ((row.endpoint.state & DEVICE_STATE_UNPLUGGED) != 0) {
                row.status = L"设备未连接";
            } else {
                row.status = L"设备当前不可用";
            }
        } else {
            ApoEndpointFxSnapshot snapshot;
            std::wstring preflightError;
            if (!CaptureApoEndpointFxSnapshot(
                    row.endpoint.id, &snapshot, &preflightError)) {
                row.status = L"无法读取效果链；选择受限";
            } else {
                const auto preflight = ClassifyApoEndpointFxSnapshot(snapshot);
                row.preflightStatus = preflight.status;
                row.productReferenceKind = preflight.productReferenceKind;
                row.productEffectLinked =
                    preflight.status == ApoInstallPreflightStatus::ProductApoReferenceFound;
                if (row.productEffectLinked) {
                    context.selections.push_back(row.endpoint.id);
                }
                if (!CanAppendApoToEndpointEfxChain(preflight.status) &&
                    preflight.status != ApoInstallPreflightStatus::ProductApoReferenceFound) {
                    switch (preflight.status) {
                    case ApoInstallPreflightStatus::ReadyForPackage:
                    case ApoInstallPreflightStatus::ProductApoReferenceFound:
                        break;
                    case ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery:
                        row.status = L"发现旧版 R6 APO；恢复核验前不可选择";
                        break;
                    case ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation:
                        row.status = L"已有其他 APO；效果链核验前不可选择";
                        break;
                    case ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended:
                        row.status = L"现有 EFX 可保留并追加 APO；实验性";
                        break;
                    case ApoInstallPreflightStatus::FxPropertiesMissing:
                        row.status = L"效果链属性缺失；不可选择";
                        break;
                    case ApoInstallPreflightStatus::InvalidFxProperties:
                        row.status = L"效果链数据无效；不可选择";
                        break;
                    }
                } else if (!componentSnapshotsCaptured) {
                    row.status = L"无法确认 PnP 安装影响范围；选择受限";
                } else {
                    const auto componentIndex = componentSnapshotIndex.find(row.endpoint.id);
                    if (componentIndex == componentSnapshotIndex.end()) {
                        row.status = L"PnP 快照缺少此端点；选择受限";
                    } else {
                        const auto& endpointSnapshot =
                            componentSnapshots[componentIndex->second];
                        const auto componentPreflight =
                            ClassifyApoEndpointComponentSnapshot(
                                endpointSnapshot);
                        const bool endpointCanAppend =
                            CanAppendApoToEndpointEfxChain(preflight.status);
                        const bool supportedAudioParent =
                            IsApoInstallParentHardwareIdSupported(
                                endpointSnapshot.audioParentMatchingIds);
                        const bool installCandidate = CanInstallApoEndpoint(
                            preflight.status, preflight.productReferenceKind,
                            componentPreflight.status,
                            supportedAudioParent);
                        row.migrationCandidate =
                            meeting_audio::CanMigrateClassicGlobalApoEndpoint(
                                preflight.status, preflight.productReferenceKind,
                                componentPreflight.status, supportedAudioParent);
                        const bool gainCandidate = CanSelectApoEndpointForGain(
                            preflight.status, preflight.productReferenceKind,
                            componentPreflight.status,
                            legacyGlobalRuntimeProbeReady);
                        if (endpointCanAppend && !supportedAudioParent &&
                            (componentPreflight.status ==
                                    ApoComponentPreflightStatus::NotInstalled ||
                                componentPreflight.status ==
                                    ApoComponentPreflightStatus::Ready ||
                                componentPreflight.status ==
                                    ApoComponentPreflightStatus::PriorPackageUpdateCandidate ||
                                componentPreflight.status ==
                                    ApoComponentPreflightStatus::MicrosoftInboxFallbackReady)) {
                            row.status = L"当前测试包不匹配此设备硬件 ID";
                        } else if (!installCandidate && !gainCandidate &&
                            !row.migrationCandidate) {
                            switch (componentPreflight.status) {
                            case ApoComponentPreflightStatus::InvalidEndpoint:
                            case ApoComponentPreflightStatus::EndpointNotFound:
                                row.status = L"PnP 中未找到对应播放端点";
                                break;
                            case ApoComponentPreflightStatus::UnsupportedWindowsVersion:
                                row.status = L"当前 Windows 版本不在组件包支持范围";
                                break;
                            case ApoComponentPreflightStatus::UnsupportedAudioFamily:
                                row.status = L"当前设备系列无匹配组件包";
                                break;
                            case ApoComponentPreflightStatus::NotInstalled:
                                if (preflight.productReferenceKind ==
                                    ApoProductReferenceKind::ClassicGlobal) {
                                    row.status = L"发现 ClassicGlobal EFX 引用，但全局 APO 注册未就绪；请先修复或恢复";
                                } else if (preflight.productReferenceKind ==
                                    ApoProductReferenceKind::Componentized) {
                                    row.status = L"组件化 EFX 引用存在，但对应 APO 组件未安装";
                                } else {
                                    row.status = L"效果链引用了本产品 APO，但组件未安装";
                                }
                                break;
                            case ApoComponentPreflightStatus::Ambiguous:
                                row.status = L"发现多个本产品 APO 组件";
                                break;
                            case ApoComponentPreflightStatus::ParentMismatch:
                                row.status = L"APO 组件与音频父设备不匹配";
                                break;
                            case ApoComponentPreflightStatus::ComponentNotStarted:
                                row.status = L"APO 组件未启动";
                                break;
                            case ApoComponentPreflightStatus::ComponentClassMismatch:
                                row.status = L"APO 组件类与 Windows 版本不匹配";
                                break;
                            case ApoComponentPreflightStatus::PackageMismatch:
                                row.status = L"已安装 APO 组件包版本不匹配";
                                break;
                            case ApoComponentPreflightStatus::PriorPackageUpdateCandidate:
                                row.status = L"检测到上一版本产品 APO；安装器将核验签名后仅更新此设备子组件";
                                break;
                            case ApoComponentPreflightStatus::MicrosoftInboxFallbackReady:
                                row.status = L"检测到 Windows 通用占位组件，但设备系列不在安装支持范围";
                                break;
                            case ApoComponentPreflightStatus::Ready:
                                row.status =
                                    preflight.productReferenceKind ==
                                            ApoProductReferenceKind::ClassicGlobal
                                        ? L"组件包已安装，但端点仍关联 ClassicGlobal APO；未执行迁移"
                                        : L"组件已安装，但端点效果链状态不匹配";
                                break;
                            }
                        } else {
                            row.selectable = true;
                            if (preflight.productReferenceKind ==
                                ApoProductReferenceKind::ClassicGlobal) {
                                row.status = row.migrationCandidate
                                    ? L"ClassicGlobal APO 已关联；可用“迁移”切换到已核验的组件化包"
                                    : componentPreflight.status ==
                                            ApoComponentPreflightStatus::Ready
                                        ? L"ClassicGlobal APO 已关联；复用当前链并等待运行时回调验证"
                                        : L"ClassicGlobal 注册已找到；复用当前链，不重复安装";
                            } else if (installCandidate && endpointCanAppend) {
                                if (endpointSnapshot.endpointPresent &&
                                    endpointSnapshot.supportedAudioParentFound &&
                                    !endpointSnapshot.endpointInstanceId.empty() &&
                                    !endpointSnapshot.audioParentInstanceId.empty()) {
                                    ApoPnpProvisionTarget target;
                                    target.endpointId = row.endpoint.id;
                                    target.endpointGuid = endpointSnapshot.endpointGuid;
                                    target.endpointInstanceId =
                                        endpointSnapshot.endpointInstanceId;
                                    target.parentInstanceId =
                                        endpointSnapshot.audioParentInstanceId;
                                    target.renderEndpoint = true;
                                    row.provisioningTarget = std::move(target);
                                }
                                if (componentPreflight.status ==
                                        ApoComponentPreflightStatus::Ready) {
                                    row.status = preflight.status ==
                                            ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended
                                        ? L"组件已就绪；将保留现有 EFX 并追加 APO（实验性），不重装父驱动"
                                        : L"组件已就绪；将只把 APO 接入此端点 EFX，不重装父驱动";
                                } else if (componentPreflight.status ==
                                    ApoComponentPreflightStatus::MicrosoftInboxFallbackReady) {
                                    row.status = L"检测到 Microsoft 通用占位组件；将只更新此设备的 APO 子组件";
                                } else if (componentPreflight.status ==
                                    ApoComponentPreflightStatus::PriorPackageUpdateCandidate) {
                                    row.status = L"将先核验旧版签名包身份，再只更新此设备的 APO 子组件";
                                } else {
                                    row.status = preflight.status ==
                                            ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended
                                        ? L"现有 EFX 追加路径为实验性；设备包匹配但仍待签名与实机验证"
                                        : L"设备包配置匹配；仍待签名与实机验证";
                                }
                            } else if (componentPreflight.status ==
                                    ApoComponentPreflightStatus::Ready) {
                                row.status = L"本产品 APO 已关联；仍需运行时回调验证";
                            } else {
                                row.status = L"旧版全局 APO 路径可用；仍需运行时回调验证";
                            }
                        }
                    }
                }
            }
        }
        context.rows.push_back(std::move(row));
    }

    for (const auto& selectedId : context.selections) {
        if (enumeratedEndpointIds.contains(selectedId)) {
            continue;
        }
        ApoDeviceSelectorRow row;
        row.endpoint.id = selectedId;
        row.endpoint.friendlyName = L"以前保存的播放设备";
        row.endpoint.formFactor = L"未知类型";
        row.endpoint.direction = AudioEndpointDirection::Playback;
        row.status = L"当前未枚举；取消勾选可清除保存的选择";
        row.missingEndpoint = true;
        context.rows.push_back(std::move(row));
    }

    std::sort(context.selections.begin(), context.selections.end());
    context.selections.erase(std::unique(context.selections.begin(),
        context.selections.end()), context.selections.end());
    context.initialSelections = context.selections;

    const INT_PTR result = DialogBoxParamW(
        instance_,
        MAKEINTRESOURCEW(IDD_APO_DEVICE_SELECTOR),
        window_,
        ApoDeviceSelectorDialogProc,
        reinterpret_cast<LPARAM>(&context));
    if (result == -1) {
        SetStatus(L"无法打开 APO 设备选择器。");
        return;
    }
    if (result != IDOK && result != IDC_APO_INSTALL_SELECTED &&
        result != IDC_APO_MIGRATE_SELECTED &&
        result != IDC_APO_RESTORE_SELECTED) {
        return;
    }
    const bool installRequested = result == IDC_APO_INSTALL_SELECTED;
    const bool migrationRequested = result == IDC_APO_MIGRATE_SELECTED;
    bool restoreRequested = result == IDC_APO_RESTORE_SELECTED;
    std::vector<std::wstring> installedEndpointIds;
    for (const auto& row : context.rows) {
        if (row.endpoint.direction == AudioEndpointDirection::Playback &&
            row.productEffectLinked && !row.missingEndpoint) {
            installedEndpointIds.push_back(row.endpoint.id);
        }
    }
    const auto selectionChanges = meeting_audio::PlanApoEndpointSelectionChanges(
        installedEndpointIds, context.selections);
    std::vector<std::wstring> restoreEndpointIds;
    if (restoreRequested) {
        for (const auto& selectedId : context.selections) {
            const auto row = std::find_if(context.rows.begin(), context.rows.end(),
                [&selectedId](const ApoDeviceSelectorRow& candidate) {
                    return candidate.endpoint.id == selectedId &&
                        candidate.productEffectLinked &&
                        candidate.endpoint.direction == AudioEndpointDirection::Playback &&
                        !candidate.missingEndpoint;
                });
            if (row != context.rows.end()) {
                restoreEndpointIds.push_back(selectedId);
            }
        }
        if (restoreEndpointIds.empty()) {
            SetStatus(L"没有勾选且已关联本产品 APO 的播放设备可恢复；未申请管理员权限。");
            return;
        }
    } else if (result == IDOK &&
        !selectionChanges.restoreEndpointIds.empty()) {
        restoreRequested = true;
        restoreEndpointIds = selectionChanges.restoreEndpointIds;
    }
    if ((installRequested || migrationRequested) &&
        !selectionChanges.restoreEndpointIds.empty()) {
        SetStatus(L"请先保存选择以恢复已取消勾选设备，再单独安装新设备；本次没有保存选择或请求管理员权限。");
        return;
    }

    if (restoreRequested) {
        if (restoreEndpointIds.empty() || restoreEndpointIds.size() > 128) {
            SetStatus(L"恢复请求必须包含 1 到 128 个已安装播放设备；未申请管理员权限。");
            return;
        }
        std::vector<std::wstring> endpointGuids;
        endpointGuids.reserve(restoreEndpointIds.size());
        for (const auto& endpointId : restoreEndpointIds) {
            const auto row = std::find_if(context.rows.begin(), context.rows.end(),
                [&endpointId](const ApoDeviceSelectorRow& candidate) {
                    return candidate.endpoint.id == endpointId &&
                        candidate.productEffectLinked &&
                        candidate.endpoint.direction == AudioEndpointDirection::Playback &&
                        !candidate.missingEndpoint &&
                        (candidate.endpoint.state & DEVICE_STATE_ACTIVE) != 0;
                });
            if (row == context.rows.end()) {
                SetStatus(L"所选恢复设备当前不可用或未关联本产品 APO；未申请管理员权限。");
                return;
            }
            const std::size_t guidMarker = row->endpoint.id.rfind(L".{");
            if (guidMarker == std::wstring::npos ||
                row->endpoint.id.back() != L'}') {
                SetStatus(L"无法从所选恢复端点取得 GUID；未申请管理员权限。");
                return;
            }
            endpointGuids.emplace_back(
                row->endpoint.id.data() + guidMarker + 1,
                row->endpoint.id.size() - guidMarker - 1);
        }
        context.selections.erase(
            std::remove_if(context.selections.begin(), context.selections.end(),
                [&restoreEndpointIds](const std::wstring& selectedId) {
                    return std::find(restoreEndpointIds.begin(),
                        restoreEndpointIds.end(), selectedId) !=
                        restoreEndpointIds.end();
                }),
            context.selections.end());

        const auto executableDirectory = ApplicationDirectory();
        if (!executableDirectory.has_value()) {
            SetStatus(L"无法定位程序目录；未申请管理员权限。");
            return;
        }
        const auto managerPath = *executableDirectory /
            L"meeting_normalizer_apo_manager.exe";
        std::error_code fileError;
        if (!std::filesystem::is_regular_file(managerPath, fileError) || fileError) {
            SetStatus(L"找不到 APO 安装管理器；未申请管理员权限。");
            return;
        }
        if (!IsTrustedAuthenticodeFile(managerPath)) {
            SetStatus(L"APO 安装管理器没有 Windows 信任的 Authenticode 签名；未申请管理员权限。");
            return;
        }
        const auto settingsPath = SettingsFilePath();
        meeting_audio::Preset settings;
        std::wstring settingsError;
        if (!ReadSettingsFromControls(&settings)) {
            SetStatus(L"无法读取当前 APO 补偿设置；未申请管理员权限。");
            return;
        }
        settings.apoCompensationEnabled = false;
        settings.apoSelectedRenderEndpointIds = apoSelectedRenderEndpointIds_;
        if (!meeting_audio::SavePreset(
                settingsPath.c_str(), settings, &settingsError)) {
            SetStatus(L"无法保存 APO 补偿关闭状态与设备选择；未申请管理员权限。\r\n" +
                settingsError);
            return;
        }
        SendMessageW(apoCompensationCheck_, BM_SETCHECK, BST_UNCHECKED, 0);
        ApplyRuntimeSliderChanges();

        std::vector<std::wstring_view> requestArguments{L"--restore"};
        requestArguments.reserve(endpointGuids.size() + 1);
        for (const auto& endpointGuid : endpointGuids) {
            requestArguments.push_back(endpointGuid);
        }
        meeting_audio::ApoInstallManagerRequest request;
        std::wstring requestError;
        if (!meeting_audio::ParseApoInstallManagerRequest(
                requestArguments, &request, &requestError)) {
            SetStatus(L"无法构造受限恢复请求；未申请管理员权限。\r\n" +
                requestError);
            return;
        }
        std::wstring parameters = L"--restore";
        for (const auto& endpointGuid : request.endpointGuids) {
            parameters += L" " + endpointGuid;
        }
        if (LaunchApoManager(managerPath, *executableDirectory,
                std::move(parameters), request.endpointGuids, true)) {
            SetStatus(std::format(
                L"已启动管理员恢复管理器，等待核验 {} 个端点；共享组件和驱动包仍会保留。",
                request.endpointGuids.size()));
        }
        return;
    }

    std::vector<ApoPnpProvisionTarget> provisioningTargets;
    for (const auto& row : context.rows) {
        if (row.provisioningTarget != std::nullopt &&
            std::find(context.selections.begin(), context.selections.end(),
                row.endpoint.id) != context.selections.end()) {
            provisioningTargets.push_back(*row.provisioningTarget);
        }
    }
    std::vector<ApoPnpProvisionTargetGroup> provisioningGroups;
    if (!provisioningTargets.empty() &&
        !GroupApoPnpProvisionTargets(
            provisioningTargets, &provisioningGroups, &error)) {
        SetStatus(L"无法构造所选 APO 设备的事务分组：" + error);
        return;
    }

    const auto path = SettingsFilePath();
    meeting_audio::Preset settings;
    if (std::filesystem::exists(path)) {
        if (!meeting_audio::LoadPreset(path.c_str(), &settings, &error)) {
            SetStatus(L"保存 APO 设备选择失败：" + error);
            return;
        }
    } else if (!ReadSettingsFromControls(&settings)) {
        return;
    }
    settings.apoSelectedRenderEndpointIds = context.selections;
    if (!meeting_audio::SavePreset(path.c_str(), settings, &error)) {
        SetStatus(L"保存 APO 设备选择失败：" + error);
        return;
    }

    apoSelectedRenderEndpointIds_ = context.selections;
    RefreshApoPreflightStatus(true);
    ApplyRuntimeSliderChanges();
    if (migrationRequested) {
        if (context.selections.empty() || context.selections.size() > 128) {
            SetStatus(L"迁移请求必须包含 1 到 128 个播放端点。未申请管理员权限。");
            return;
        }
        std::vector<std::wstring> endpointGuids;
        endpointGuids.reserve(context.selections.size());
        for (const auto& selectedId : context.selections) {
            const auto selected = std::find_if(context.rows.begin(), context.rows.end(),
                [&selectedId](const ApoDeviceSelectorRow& row) {
                    return row.endpoint.direction == AudioEndpointDirection::Playback &&
                        !row.missingEndpoint && row.endpoint.id == selectedId;
                });
            if (selected == context.rows.end() || !selected->migrationCandidate ||
                selected->productReferenceKind != ApoProductReferenceKind::ClassicGlobal) {
                SetStatus(L"迁移只接受 ClassicGlobal 引用、受支持设备父链及可安装组件状态；请只保留符合条件的设备选择。未申请管理员权限。");
                return;
            }
            const std::size_t guidMarker = selected->endpoint.id.rfind(L".{");
            if (guidMarker == std::wstring::npos || selected->endpoint.id.back() != L'}') {
                SetStatus(L"无法从所选迁移端点取得 GUID；未申请管理员权限。");
                return;
            }
            endpointGuids.push_back(selected->endpoint.id.substr(guidMarker + 1));
        }
        const auto executableDirectory = ApplicationDirectory();
        if (!executableDirectory.has_value()) {
            SetStatus(L"无法定位程序目录；未申请管理员权限。");
            return;
        }
        const auto managerPath = *executableDirectory /
            L"meeting_normalizer_apo_manager.exe";
        std::error_code fileError;
        if (!std::filesystem::is_regular_file(managerPath, fileError) || fileError) {
            SetStatus(L"找不到 APO 安装管理器；未申请管理员权限。");
            return;
        }
        if (!IsTrustedAuthenticodeFile(managerPath)) {
            SetStatus(L"APO 安装管理器没有 Windows 信任的 Authenticode 签名；未申请管理员权限。");
            return;
        }
        std::vector<std::wstring_view> requestArguments{L"--migrate-global"};
        requestArguments.reserve(endpointGuids.size() + 1);
        for (const auto& endpointGuid : endpointGuids) {
            requestArguments.push_back(endpointGuid);
        }
        meeting_audio::ApoInstallManagerRequest request;
        std::wstring requestError;
        if (!meeting_audio::ParseApoInstallManagerRequest(
                requestArguments, &request, &requestError)) {
            SetStatus(L"无法构造受限迁移请求；未申请管理员权限。\r\n" + requestError);
            return;
        }
        std::wstring parameters = L"--migrate-global";
        for (const auto& endpointGuid : request.endpointGuids) {
            parameters += L" " + endpointGuid;
        }
        LaunchApoManager(managerPath, *executableDirectory,
            std::move(parameters), request.endpointGuids, false);
        return;
    }
    if (!installRequested) {
        SetStatus(std::format(
            L"已保存 {} 个播放设备选择；{} 个可预检安装目标分为 {} 个父设备事务。",
            apoSelectedRenderEndpointIds_.size(), provisioningTargets.size(),
            provisioningGroups.size()));
        return;
    }

    if (provisioningTargets.empty() || provisioningGroups.empty()) {
        const auto selectedExistingProduct = std::find_if(
            context.rows.begin(), context.rows.end(),
            [&context](const ApoDeviceSelectorRow& row) {
                return row.productEffectLinked &&
                    std::find(context.selections.begin(), context.selections.end(),
                        row.endpoint.id) != context.selections.end();
            });
        if (selectedExistingProduct != context.rows.end() &&
            selectedExistingProduct->productReferenceKind ==
                ApoProductReferenceKind::ClassicGlobal) {
            SetStatus(L"所选设备已安装 ClassicGlobal APO；未重复安装，当前安装保持不变。组件化迁移需单独处理。");
            return;
        }
        if (selectedExistingProduct != context.rows.end() &&
            selectedExistingProduct->productReferenceKind ==
                ApoProductReferenceKind::Componentized) {
            SetStatus(L"所选设备已关联组件化 APO；未重复安装，当前安装保持不变。");
            return;
        }
        SetStatus(L"没有已选择且通过安装预检的播放设备；未申请管理员权限。");
        return;
    }
    if (provisioningTargets.size() > 128) {
        SetStatus(L"单次最多安装 128 个播放设备；未申请管理员权限。");
        return;
    }

    const auto executableDirectory = ApplicationDirectory();
    if (!executableDirectory.has_value()) {
        SetStatus(L"无法定位程序目录；未申请管理员权限。");
        return;
    }
    const auto packageDirectory = *executableDirectory / L"apo-packages";
    for (const auto& group : provisioningGroups) {
        std::uint32_t osBuild = 0;
        for (const auto& target : group.targets) {
            const auto snapshot = std::find_if(componentSnapshots.begin(),
                componentSnapshots.end(), [&target](const auto& candidate) {
                    return candidate.endpointId == target.endpointId;
                });
            if (snapshot == componentSnapshots.end() || snapshot->osBuild == 0 ||
                (osBuild != 0 && osBuild != snapshot->osBuild)) {
                SetStatus(L"无法确认所选设备的 Windows build；未申请管理员权限。");
                return;
            }
            osBuild = snapshot->osBuild;
        }
        meeting_audio::ApoPnpProvisionPreflightResult packagePreflight;
        std::wstring preflightError;
        if (!meeting_audio::CaptureApoPnpProvisionPreflight(
                group.parentInstanceId, osBuild, group.targets,
                packageDirectory, &packagePreflight, &preflightError)) {
            SetStatus(L"安装包或设备预检未通过；未申请管理员权限。\r\n" +
                preflightError);
            return;
        }
    }

    const auto managerPath = *executableDirectory /
        L"meeting_normalizer_apo_manager.exe";
    std::error_code fileError;
    if (!std::filesystem::is_regular_file(managerPath, fileError) || fileError) {
        SetStatus(L"找不到 APO 安装管理器；未申请管理员权限。");
        return;
    }
    if (!IsTrustedAuthenticodeFile(managerPath)) {
        SetStatus(L"APO 安装管理器没有 Windows 信任的 Authenticode 签名；未申请管理员权限。");
        return;
    }

    std::vector<std::wstring_view> requestArguments{L"--install"};
    requestArguments.reserve(provisioningTargets.size() + 1);
    for (const auto& target : provisioningTargets) {
        requestArguments.push_back(target.endpointGuid);
    }
    meeting_audio::ApoInstallManagerRequest request;
    std::wstring requestError;
    if (!meeting_audio::ParseApoInstallManagerRequest(
            requestArguments, &request, &requestError)) {
        SetStatus(L"无法构造受限安装请求；未申请管理员权限。\r\n" +
            requestError);
        return;
    }
    std::wstring parameters = L"--install";
    for (const auto& endpointGuid : request.endpointGuids) {
        parameters += L" " + endpointGuid;
    }
    LaunchApoManager(managerPath, *executableDirectory,
        std::move(parameters), request.endpointGuids, false);
}

void GuiApp::RefreshTargets(bool announce) {
    RefreshOutputEndpoints(true);
    if (running_ || probeRunning_) {
        return;
    }
    const auto previousTargets = targets_;
    SessionManager manager;
    std::wstring error;
    const auto outputSettings = GetRuntimeNormalizationSettings();
    if (!manager.RefreshForEndpoint(outputSettings.outputEndpointId, &error)) {
        SetStatus(L"无法读取音频会话: " + error);
        return;
    }

    targets_.clear();
    for (const auto& session : manager.sessions()) {
        if (session.processId == 0 || session.processPath.empty()) {
            continue;
        }
        auto found = std::find_if(targets_.begin(), targets_.end(),
            [&](const Target& target) { return target.processId == session.processId; });
        if (found == targets_.end()) {
            Target target;
            target.processId = session.processId;
            target.processPath = session.processPath;
            target.processName = FileName(session.processPath);
            target.displayName = FriendlyProcessName(session.processPath);
            targets_.push_back(std::move(target));
            found = std::prev(targets_.end());
        }
        ++found->sessionCount;
        if (session.state == AudioSessionStateActive) {
            ++found->activeSessionCount;
            found->volumePercent = session.volumeScalar * 100.0f;
            found->hasActiveVolume = true;
        } else if (!found->hasActiveVolume) {
            found->volumePercent = session.volumeScalar * 100.0f;
        }
    }
    std::unordered_map<std::wstring, int> displayNameCounts;
    for (const auto& target : targets_) {
        ++displayNameCounts[target.displayName];
    }
    for (auto& target : targets_) {
        const bool ambiguous = displayNameCounts[target.displayName] > 1;
        target.label = ambiguous
            ? std::format(L"{} · PID {} · {}会话 · 会话数:{} · 音量:{:.1f}%",
                target.displayName,
                target.processId,
                target.activeSessionCount > 0 ? L"活动" : L"非活动",
                target.sessionCount,
                target.volumePercent)
            : std::format(L"{} · {}会话 · 会话数:{} · 音量:{:.1f}%",
                target.displayName,
                target.activeSessionCount > 0 ? L"活动" : L"非活动",
                target.sessionCount,
                target.volumePercent);
    }
    const auto sameTarget = [](const Target& left, const Target& right) {
        return left.processId == right.processId &&
            SamePath(left.processPath, right.processPath) &&
            left.sessionCount == right.sessionCount &&
            left.activeSessionCount == right.activeSessionCount;
    };
    const bool targetSetChanged = previousTargets.size() != targets_.size() ||
        std::any_of(previousTargets.begin(), previousTargets.end(), [&](const Target& previous) {
            const auto current = std::find_if(targets_.begin(), targets_.end(),
                [&](const Target& candidate) { return candidate.processId == previous.processId; });
            return current == targets_.end() || !sameTarget(previous, *current);
        });
    if (!announce && !targetSetChanged) {
        return;
    }
    std::sort(targets_.begin(), targets_.end(), [](const Target& left, const Target& right) {
        const bool leftMeeting = LooksLikeMeetingApp(left.processPath);
        const bool rightMeeting = LooksLikeMeetingApp(right.processPath);
        if (leftMeeting != rightMeeting) {
            return leftMeeting > rightMeeting;
        }
        if (left.activeSessionCount != right.activeSessionCount) {
            return left.activeSessionCount > right.activeSessionCount;
        }
        return left.label < right.label;
    });
    SendMessageW(sessionCombo_, CB_RESETCONTENT, 0, 0);
    for (const auto& target : targets_) {
        SendMessageW(sessionCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(target.label.c_str()));
    }
    if (!targets_.empty()) {
        const auto selectedPreferred = std::find_if(
            targets_.begin(), targets_.end(), [&](const Target& target) {
                return SamePath(target.processPath, preferredProcessPath_);
            });
        const auto selectedTarget = std::find_if(
            targets_.begin(), targets_.end(), [](const Target& target) {
                return target.activeSessionCount > 0 &&
                    LooksLikeMeetingApp(target.processPath);
            });
        const auto selectedActive = std::find_if(
            targets_.begin(), targets_.end(), [](const Target& target) {
                return target.activeSessionCount > 0;
            });
        const auto selectedMeeting = std::find_if(
            targets_.begin(), targets_.end(), [](const Target& target) {
                return LooksLikeMeetingApp(target.processPath);
            });
        const auto selected = selectedPreferred != targets_.end() ? selectedPreferred :
            selectedTarget != targets_.end() ? selectedTarget :
            selectedActive != targets_.end() ? selectedActive :
            selectedMeeting != targets_.end() ? selectedMeeting : targets_.begin();
        const int selectedIndex = static_cast<int>(std::distance(targets_.begin(), selected));
        SendMessageW(sessionCombo_, CB_SETCURSEL, selectedIndex, 0);
        UpdateSelectedTargetInfo();
        if (announce || targetSetChanged) {
            SetStatus(std::format(
            L"已自动选择 {}（PID {}）。播放正常声音后点击“检测3秒并设置目标”，检测平均值会自动写入目标控制音量。",
            selected->displayName,
            selected->processId));
        }
    } else {
        SetWindowTextW(selectionInfoLabel_, L"");
        if (announce || targetSetChanged) {
            SetStatus(L"暂未找到可控制的音频会话");
        }
    }
}

void GuiApp::UpdateSelectedTargetInfo() {
    if (selectionInfoLabel_ == nullptr) {
        return;
    }
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected >= static_cast<int>(targets_.size())) {
        SetWindowTextW(selectionInfoLabel_, L"请选择一个进程。两个 Zoom 进程可能分别负责界面和会议音频，请用“检测3秒并设置目标”确认。");
        return;
    }
    const auto& target = targets_[selected];
    const auto activity = target.activeSessionCount > 0
        ? L"当前有活动音频会话"
        : L"当前没有活动音频会话";
    SetWindowTextW(selectionInfoLabel_, std::format(
        L"{}（PID {}）\n路径: {}；{}。请在会议播放声音或讲话时点击“检测3秒并设置目标”确认目标。",
        target.displayName,
        target.processId,
        target.processPath,
        activity).c_str());
    UpdateSettingFields();
    UpdateDiagnostics();
}

void GuiApp::UpdateDiagnostics() {
    if (diagnosticsLabel_ == nullptr) {
        return;
    }
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected >= static_cast<int>(targets_.size())) {
        SetWindowTextW(diagnosticsLabel_, L"暂无目标应用诊断信息。");
        return;
    }
    UiSnapshot snapshot;
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot = snapshot_;
    }
    const auto& target = targets_[selected];
    const std::wstring diagnosticError = snapshot.error.empty()
        ? L"" : L"；错误: " + snapshot.error;
    SetWindowTextW(diagnosticsLabel_, std::format(
        L"PID: {}  |  音频会话: {}（活动 {}）  |  捕获: {}\n"
        L"RMS: {:.1f} dBFS  |  Momentary LUFS: {}  |  Short-term LUFS: {}\n"
        L"当前状态: {}{}",
        target.processId,
        target.sessionCount,
        target.activeSessionCount,
        snapshot.running ? L"运行中" : L"未运行",
        snapshot.rmsDbfs,
        snapshot.momentaryLufsValid ? std::format(L"{:.1f}", snapshot.momentaryLufs) : L"--",
        snapshot.shortTermLufsValid ? std::format(L"{:.1f}", snapshot.shortTermLufs) : L"--",
        snapshot.state,
        diagnosticError).c_str());
}

void GuiApp::UpdateSettingFields() {
    // The setting sliders represent the values loaded from the settings file
    // or selected by the user. Refreshing the session list must not replace
    // them with the currently observed Windows volume values.
    UpdateSliderLabels();
}

void GuiApp::SetStatus(const std::wstring& status) {
    apoManagerResultStatus_.clear();
    quickGuideVisible_ = false;
    RenderStatus(status);
}

void GuiApp::SetApoManagerResultStatus(const std::wstring& status) {
    apoManagerResultStatus_ = status;
    quickGuideVisible_ = false;
    RenderStatus(status);
}

void GuiApp::RenderStatus(const std::wstring& status) {
    if (statusLabel_ != nullptr) {
        SetWindowTextW(statusLabel_, status.c_str());
    }
}

void GuiApp::UpdateUi() {
    UiSnapshot snapshot;
    bool hasProbeResult = false;
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot = snapshot_;
        if (snapshot_.probeResultReady) {
            snapshot_.probeResultReady = false;
            hasProbeResult = true;
        }
    }
    if (hasProbeResult) {
        ApplyProbeResult(&snapshot);
    }
    UpdateDiagnostics();
    SetControlState(snapshot.running);
    if (quickGuideVisible_) {
        SetWindowTextW(statusLabel_, kQuickGuidePromptText);
    } else {
        std::wstring status = snapshot.error.empty() ? snapshot.state : snapshot.error;
        if (snapshot.running && !snapshot.apoStatus.empty()) {
            status += L"\n" + snapshot.apoStatus;
        }
        RenderStatus(apoManagerResultStatus_.empty()
            ? status : apoManagerResultStatus_);
    }
    UpdateTrayStatus(snapshot);
    RECT visualizationRect{
        visualizationLeft_, visualizationTop_,
        visualizationRight_, visualizationBottom_};
    InvalidateRect(window_, &visualizationRect, FALSE);
}

void GuiApp::ApplyProbeResult(UiSnapshot* snapshot) {
    if (snapshot == nullptr || !snapshot->probeResultReady) {
        return;
    }
    const TargetMetric metric = snapshot->probeMetric;
    const bool valid = metric == TargetMetric::MomentaryLufs
        ? snapshot->probeLufsValid
        : snapshot->probeRmsDbfs > -95.5f;
    if (!valid) {
        return;
    }

    const float level = metric == TargetMetric::MomentaryLufs
        ? std::clamp(snapshot->probeLufs, -60.0f, 0.0f)
        : std::clamp(snapshot->probeRmsDbfs, -96.0f, 0.0f);
    const int metricIndex = metric == TargetMetric::MomentaryLufs ? 1 : 0;
    SendMessageW(targetMetricCombo_, CB_SETCURSEL, metricIndex, 0);
    UpdateTargetMetricControls();
    const int position = static_cast<int>(std::lround(level * 10.0f));
    if (metric == TargetMetric::MomentaryLufs) {
        lufsTargetSliderPosition_ = position;
    } else {
        rmsTargetSliderPosition_ = position;
    }
    SendMessageW(targetSlider_, TBM_SETPOS, TRUE, position);
    UpdateSliderLabels();
    SetStatus(std::format(
        L"检测完成：3 秒平均 {} {:.1f}，已自动设为目标控制音量。",
        metric == TargetMetric::MomentaryLufs ? L"Momentary LUFS" : L"RMS dBFS",
        level));
    snapshot->state = std::format(
        L"检测完成：3 秒平均 {} {:.1f}，已自动设为目标控制音量。",
        metric == TargetMetric::MomentaryLufs ? L"Momentary LUFS" : L"RMS dBFS",
        level);
    snapshot->error.clear();
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.state = snapshot->state;
        snapshot_.error.clear();
    }
}

void GuiApp::SetControlState(bool running) {
    const bool busy = running || probeRunning_;
    if (startButton_ != nullptr) EnableWindow(startButton_,
        !busy && !targets_.empty() && !outputEndpoints_.empty());
    if (probeButton_ != nullptr) EnableWindow(probeButton_, !busy && !targets_.empty());
    if (advancedButton_ != nullptr) EnableWindow(advancedButton_, true);
    if (apoDeviceSelectorButton_ != nullptr) {
        EnableWindow(apoDeviceSelectorButton_, !busy);
    }
    if (stopButton_ != nullptr) EnableWindow(stopButton_, running);
    if (sessionCombo_ != nullptr) EnableWindow(sessionCombo_, !busy);
    if (outputEndpointCombo_ != nullptr) EnableWindow(outputEndpointCombo_, !busy);
    if (apoCompensationCheck_ != nullptr) {
        EnableWindow(apoCompensationCheck_, !busy && ApoPreflightAllowsCompensation());
    }
    if (targetSlider_ != nullptr) EnableWindow(targetSlider_, true);
    if (targetMetricCombo_ != nullptr) EnableWindow(targetMetricCombo_, !probeRunning_);
    if (systemVolumeSlider_ != nullptr) EnableWindow(systemVolumeSlider_, true);
    if (sessionVolumeSlider_ != nullptr) EnableWindow(sessionVolumeSlider_, true);
    if (correctionSpeedSlider_ != nullptr) EnableWindow(correctionSpeedSlider_, true);
    if (maxCorrectionSlider_ != nullptr) EnableWindow(maxCorrectionSlider_, true);
    if (controlIntervalSlider_ != nullptr) EnableWindow(controlIntervalSlider_, true);
    if (applySettingsButton_ != nullptr) EnableWindow(applySettingsButton_, !busy && !targets_.empty());
    if (saveSettingsButton_ != nullptr) EnableWindow(saveSettingsButton_, !busy);
    if (restoreSettingsButton_ != nullptr) EnableWindow(restoreSettingsButton_, !busy);
    if (voiceBandSettingsButton_ != nullptr) EnableWindow(voiceBandSettingsButton_, !busy);
}

void GuiApp::ShowVoiceBandSettingsDialog() {
    const INT_PTR result = DialogBoxParamW(
        instance_,
        MAKEINTRESOURCEW(IDD_VOICE_BAND_SETTINGS),
        window_,
        VoiceBandSettingsDialogProc,
        reinterpret_cast<LPARAM>(this));
    if (result == -1) {
        SetStatus(L"无法打开人声频段设置窗口。");
    }
}

INT_PTR CALLBACK GuiApp::VoiceBandSettingsDialogProc(
    HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<GuiApp*>(
        GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        app = reinterpret_cast<GuiApp*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(app));
        if (app != nullptr) {
            CheckDlgButton(dialog, IDC_VOICE_BAND_ENABLED,
                app->voiceBandSettings_.enabled ? BST_CHECKED : BST_UNCHECKED);
            SetDlgItemInt(dialog, IDC_VOICE_BAND_LOW_HZ,
                app->voiceBandSettings_.lowHz, FALSE);
            SetDlgItemInt(dialog, IDC_VOICE_BAND_HIGH_HZ,
                app->voiceBandSettings_.highHz, FALSE);
            const BOOL enabled = app->voiceBandSettings_.enabled ? TRUE : FALSE;
            EnableWindow(GetDlgItem(dialog, IDC_VOICE_BAND_LOW_HZ), enabled);
            EnableWindow(GetDlgItem(dialog, IDC_VOICE_BAND_HIGH_HZ), enabled);
        }
        return TRUE;
    }
    if (message != WM_COMMAND || app == nullptr) {
        return FALSE;
    }
    switch (LOWORD(wParam)) {
    case IDC_VOICE_BAND_ENABLED: {
        const BOOL enabled = IsDlgButtonChecked(
            dialog, IDC_VOICE_BAND_ENABLED) == BST_CHECKED ? TRUE : FALSE;
        EnableWindow(GetDlgItem(dialog, IDC_VOICE_BAND_LOW_HZ), enabled);
        EnableWindow(GetDlgItem(dialog, IDC_VOICE_BAND_HIGH_HZ), enabled);
        return TRUE;
    }
    case IDOK: {
        BOOL lowTranslated = FALSE;
        BOOL highTranslated = FALSE;
        const UINT lowHz = GetDlgItemInt(
            dialog, IDC_VOICE_BAND_LOW_HZ, &lowTranslated, FALSE);
        const UINT highHz = GetDlgItemInt(
            dialog, IDC_VOICE_BAND_HIGH_HZ, &highTranslated, FALSE);
        if (!lowTranslated || !highTranslated || lowHz < 50 ||
            highHz > 20000 || lowHz >= highHz) {
            MessageBoxW(dialog,
                L"请输入有效频段：50 Hz ≤ 低频截止 < 高频截止 ≤ 20000 Hz。",
                L"频段设置无效", MB_OK | MB_ICONWARNING);
            return TRUE;
        }
        app->voiceBandSettings_ = {
            IsDlgButtonChecked(dialog, IDC_VOICE_BAND_ENABLED) == BST_CHECKED,
            lowHz,
            highHz};
        app->ApplyRuntimeSliderChanges();
        app->SetStatus(app->voiceBandSettings_.enabled
            ? std::format(L"人声频段检测已启用：{}–{} Hz；仅影响 RMS/LUFS 分析，不改变播放音频。",
                lowHz, highHz)
            : L"人声频段检测已关闭；恢复全频段 RMS/LUFS 分析。");
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    case IDCANCEL:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    default:
        return FALSE;
    }
}

bool GuiApp::ReadPercent(HWND edit, const wchar_t* name, int* percent) {
    if (edit == nullptr || percent == nullptr) {
        return false;
    }
    const LRESULT value = SendMessageW(edit, TBM_GETPOS, 0, 0);
    if (value < 0 || value > 100) {
        MessageBoxW(window_, std::format(L"{}滑块值无效。", name).c_str(),
            L"设置错误", MB_OK | MB_ICONWARNING);
        return false;
    }
    *percent = static_cast<int>(value);
    return true;
}

void GuiApp::ApplySettings() {
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected >= static_cast<int>(targets_.size())) {
        SetStatus(L"请先选择会议应用");
        return;
    }
    RuntimeNormalizationSettings runtimeSettings;
    if (!ReadRuntimeNormalizationSettings(&runtimeSettings)) {
        return;
    }

    int systemPercent = 0;
    int sessionPercent = 0;
    float targetLevel = 0.0f;
    float correctionSpeed = 0.0f;
    float maxCorrection = 0.0f;
    int controlInterval = 0;
    if (!ReadPercent(systemVolumeSlider_, L"系统音量", &systemPercent) ||
        !ReadPercent(sessionVolumeSlider_, L"目标会话音量", &sessionPercent) ||
        !ReadTargetDbfs(&targetLevel) ||
        !ReadCorrectionSettings(&correctionSpeed, &maxCorrection, &controlInterval)) {
        return;
    }

    SessionManager manager;
    ProcessTracker tracker;
    std::wstring error;
    if (!manager.RefreshForEndpoint(runtimeSettings.outputEndpointId, &error)) {
        SetStatus(L"应用设置失败：" + error);
        return;
    }
    std::vector<DWORD> processIds;
    if (!tracker.GetProcessTree(targets_[selected].processId, &processIds, &error) ||
        !manager.SetEndpointVolume(systemPercent / 100.0f, &error) ||
        !manager.SetSessionVolumeByProcessIds(processIds, sessionPercent / 100.0f, &error)) {
        SetStatus(L"应用设置失败：" + error);
        return;
    }
    const wchar_t* unit = ReadTargetMetric() == TargetMetric::MomentaryLufs
        ? L"LUFS" : L"dBFS";
    SetStatus(std::format(
        L"已应用：系统音量 {}%，目标会话音量 {}%，目标控制音量 {:.1f} {}；调整速度 {:.1f} dB/s，最大调整量 ±{:.0f} dB，检测间隔 {} ms。",
        systemPercent,
        sessionPercent,
        targetLevel,
        unit,
        correctionSpeed,
        maxCorrection,
        controlInterval));
    RefreshTargets();
}

void GuiApp::ApplyVolumeSliderChanges(HWND changedSlider) {
    SessionManager manager;
    std::wstring error;
    const auto runtimeSettings = GetRuntimeNormalizationSettings();
    if (!manager.RefreshForEndpoint(runtimeSettings.outputEndpointId, &error)) {
        SetStatus(L"设置音量失败：" + error);
        return;
    }

    if (changedSlider == systemVolumeSlider_) {
        int systemPercent = 0;
        if (!ReadPercent(systemVolumeSlider_, L"系统音量", &systemPercent) ||
            !manager.SetEndpointVolume(systemPercent / 100.0f, &error)) {
            SetStatus(L"设置系统音量失败：" + error);
            return;
        }
        SetStatus(std::format(L"已即时设置系统音量：{}%。", systemPercent));
        return;
    }

    if (changedSlider != sessionVolumeSlider_) {
        return;
    }
    int sessionPercent = 0;
    if (!ReadPercent(sessionVolumeSlider_, L"目标会话音量", &sessionPercent)) {
        return;
    }
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected >= static_cast<int>(targets_.size())) {
        SetStatus(L"请选择目标程序后再调节目标会话音量。");
        return;
    }

    ProcessTracker tracker;
    std::vector<DWORD> processIds;
    if (!tracker.GetProcessTree(targets_[selected].processId, &processIds, &error) ||
        !manager.SetSessionVolumeByProcessIds(processIds, sessionPercent / 100.0f, &error)) {
        SetStatus(L"设置目标会话音量失败：" + error);
        return;
    }
    SetStatus(std::format(L"已即时设置目标会话音量：{}%。", sessionPercent));
}

bool GuiApp::ReadSettingsFromControls(meeting_audio::Preset* settings) {
    if (settings == nullptr) {
        return false;
    }
    int systemPercent = 0;
    int sessionPercent = 0;
    float targetLevel = 0.0f;
    float correctionSpeed = 0.0f;
    float maxCorrection = 0.0f;
    int controlInterval = 0;
    if (!ReadPercent(systemVolumeSlider_, L"系统音量", &systemPercent) ||
        !ReadPercent(sessionVolumeSlider_, L"目标会话音量", &sessionPercent) ||
        !ReadTargetDbfs(&targetLevel) ||
        !ReadCorrectionSettings(&correctionSpeed, &maxCorrection, &controlInterval)) {
        return false;
    }
    settings->systemVolumePercent = systemPercent;
    settings->sessionVolumePercent = sessionPercent;
    settings->correctionSpeedDbPerSecond = correctionSpeed;
    settings->maxCorrectionMagnitudeDb = maxCorrection;
    settings->controlIntervalMs = controlInterval;
    settings->maxApoGainDb = static_cast<float>(SendMessageW(
        apoGainLimitSlider_, TBM_GETPOS, 0, 0));
    settings->apoCompensationEnabled = ApoPreflightAllowsCompensation() &&
        SendMessageW(apoCompensationCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    settings->apoSelectedRenderEndpointIds = apoSelectedRenderEndpointIds_;
    const int outputSelection = static_cast<int>(SendMessageW(
        outputEndpointCombo_, CB_GETCURSEL, 0, 0));
    if (outputSelection >= 0) {
        const LRESULT endpointIndex = SendMessageW(
            outputEndpointCombo_, CB_GETITEMDATA, outputSelection, 0);
        if (endpointIndex >= 0 &&
            endpointIndex < static_cast<LRESULT>(outputEndpoints_.size())) {
            settings->outputEndpointId = outputEndpoints_[
                static_cast<std::size_t>(endpointIndex)].id;
        }
    }
    settings->targetMetric = ReadTargetMetric();
    settings->voiceBand = voiceBandSettings_;
    settings->uiScalePercent = uiScalePercent_;
    settings->targetDbfs = rmsTargetSliderPosition_ / 10.0f;
    settings->targetLufs = lufsTargetSliderPosition_ / 10.0f;
    if (settings->targetMetric == TargetMetric::MomentaryLufs) {
        settings->targetLufs = targetLevel;
    } else {
        settings->targetDbfs = targetLevel;
    }
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected >= 0 && selected < static_cast<int>(targets_.size())) {
        settings->processPath = targets_[selected].processPath;
    }
    {
        std::lock_guard lock(runtimeSettingsMutex_);
        settings->silenceGateDbfs = runtimeSettings_.silenceGateDbfs;
    }
    CaptureWindowPlacement(settings);
    return true;
}

void GuiApp::CaptureWindowPlacement(meeting_audio::Preset* settings) {
    if (settings == nullptr || window_ == nullptr) {
        return;
    }
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    if (!GetWindowPlacement(window_, &placement)) {
        return;
    }
    const RECT& normal = placement.rcNormalPosition;
    settings->windowX = normal.left;
    settings->windowY = normal.top;
    settings->windowWidth = std::max(Scale(kWindowWidth), static_cast<int>(normal.right - normal.left));
    settings->windowHeight = std::max(Scale(kWindowHeight), static_cast<int>(normal.bottom - normal.top));
    settings->windowMaximized = placement.showCmd == SW_SHOWMAXIMIZED;
    settings->hasWindowPlacement = true;
}

void GuiApp::RestoreWindowPlacement(const meeting_audio::Preset& settings) {
    if (window_ == nullptr || !settings.hasWindowPlacement) {
        return;
    }
    RECT saved{
        settings.windowX,
        settings.windowY,
        settings.windowX + std::max(Scale(kWindowWidth), settings.windowWidth),
        settings.windowY + std::max(Scale(kWindowHeight), settings.windowHeight)};
    HMONITOR monitor = MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(MONITORINFO)};
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &monitorInfo)) {
        return;
    }
    RECT visibleIntersection{};
    if (!IntersectRect(&visibleIntersection, &saved, &monitorInfo.rcWork) ||
        visibleIntersection.right - visibleIntersection.left < 64 ||
        visibleIntersection.bottom - visibleIntersection.top < 64) {
        return;
    }

    SetWindowPos(window_, nullptr, saved.left, saved.top,
        saved.right - saved.left, saved.bottom - saved.top,
        SWP_NOZORDER | SWP_NOACTIVATE);
    if (settings.windowMaximized) {
        ShowWindow(window_, SW_MAXIMIZE);
    }
}

void GuiApp::SaveSettingsSnapshot() {
    meeting_audio::Preset settings;
    if (!ReadSettingsFromControls(&settings)) {
        return;
    }
    preferredProcessPath_ = settings.processPath;
    std::wstring error;
    meeting_audio::SavePreset(SettingsFilePath().c_str(), settings, &error);
}

void GuiApp::ApplySettingsToControls(const meeting_audio::Preset& settings) {
    voiceBandSettings_ = settings.voiceBand;
    apoSelectedRenderEndpointIds_ = settings.apoSelectedRenderEndpointIds;
    const int uiScaleIndex = std::clamp((settings.uiScalePercent - 80) / 10, 0, 7);
    SendMessageW(uiScaleCombo_, CB_SETCURSEL, uiScaleIndex, 0);
    SetUiScale(settings.uiScalePercent);
    SendMessageW(systemVolumeSlider_, TBM_SETPOS, TRUE, settings.systemVolumePercent);
    SendMessageW(sessionVolumeSlider_, TBM_SETPOS, TRUE, settings.sessionVolumePercent);
    SendMessageW(correctionSpeedSlider_, TBM_SETPOS, TRUE,
        static_cast<int>(std::lround(settings.correctionSpeedDbPerSecond * 10.0f)));
    SendMessageW(maxCorrectionSlider_, TBM_SETPOS, TRUE,
        static_cast<int>(std::lround(settings.maxCorrectionMagnitudeDb)));
    SendMessageW(controlIntervalSlider_, TBM_SETPOS, TRUE, settings.controlIntervalMs);
    SendMessageW(apoGainLimitSlider_, TBM_SETPOS, TRUE,
        static_cast<int>(std::lround(settings.maxApoGainDb)));
    SendMessageW(apoCompensationCheck_, BM_SETCHECK,
        settings.apoCompensationEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    if (!settings.outputEndpointId.empty()) {
        const int count = static_cast<int>(SendMessageW(
            outputEndpointCombo_, CB_GETCOUNT, 0, 0));
        for (int item = 0; item < count; ++item) {
            const LRESULT endpointIndex = SendMessageW(
                outputEndpointCombo_, CB_GETITEMDATA, item, 0);
            if (endpointIndex >= 0 &&
                endpointIndex < static_cast<LRESULT>(outputEndpoints_.size()) &&
                outputEndpoints_[static_cast<std::size_t>(endpointIndex)].id ==
                    settings.outputEndpointId) {
                SendMessageW(outputEndpointCombo_, CB_SETCURSEL, item, 0);
                break;
            }
        }
    }
    rmsTargetSliderPosition_ = static_cast<int>(std::lround(settings.targetDbfs * 10.0f));
    lufsTargetSliderPosition_ = static_cast<int>(std::lround(settings.targetLufs * 10.0f));
    SendMessageW(targetMetricCombo_, CB_SETCURSEL,
        settings.targetMetric == TargetMetric::MomentaryLufs ? 1 : 0, 0);
    targetMetricControlsReady_ = false;
    UpdateTargetMetricControls();
    UpdateSliderLabels();
    preferredProcessPath_ = settings.processPath;
    {
        std::lock_guard lock(runtimeSettingsMutex_);
        runtimeSettings_.silenceGateDbfs = settings.silenceGateDbfs;
    }
}

bool GuiApp::LoadOrCreateSettings() {
    const std::filesystem::path path = SettingsFilePath();
    meeting_audio::Preset settings;
    std::wstring error;
    if (std::filesystem::exists(path)) {
        if (!meeting_audio::LoadPreset(path.c_str(), &settings, &error)) {
            startupSettingsStatus_ = L"读取设置文件失败：" + error + L"；已使用内置默认值。";
            ApplySettingsToControls(settings);
            return false;
        }
        ApplySettingsToControls(settings);
        RestoreWindowPlacement(settings);
        startupSettingsStatus_ = L"已从程序目录读取设置文件。";
        return true;
    }

    settings.controlIntervalMs = 200;
    ApplySettingsToControls(settings);
    CaptureWindowPlacement(&settings);
    if (!meeting_audio::SavePreset(path.c_str(), settings, &error)) {
        startupSettingsStatus_ = L"设置文件不存在，使用默认设置；默认文件创建失败：" + error;
        return false;
    }
    startupSettingsStatus_ = L"设置文件不存在，已创建默认设置文件。";
    return true;
}

void GuiApp::SaveSettingsFile() {
    meeting_audio::Preset settings;
    if (!ReadSettingsFromControls(&settings)) {
        return;
    }
    preferredProcessPath_ = settings.processPath;
    std::wstring error;
    const auto path = SettingsFilePath();
    SetStatus(meeting_audio::SavePreset(path.c_str(), settings, &error)
        ? L"设置已保存到程序目录。"
        : L"保存设置失败：" + error);
}

void GuiApp::RestoreSettingsFile() {
    const auto path = SettingsFilePath();
    if (!std::filesystem::exists(path)) {
        SetStatus(L"设置文件不存在，请先点击“保存设置”。");
        return;
    }
    meeting_audio::Preset settings;
    std::wstring error;
    if (!meeting_audio::LoadPreset(path.c_str(), &settings, &error)) {
        SetStatus(L"恢复设置失败：" + error);
        return;
    }
    ApplySettingsToControls(settings);
    RefreshTargets();
    RefreshApoPreflightStatus(true);
    ApplyRuntimeSliderChanges();
    SetStatus(L"设置已恢复到界面；如需写入 Windows 音量，请点击“应用设置”。");
}

void GuiApp::ShowAbout() {
    const std::wstring developer = meeting_audio::kDeveloperWide[0] == L'\0'
        ? L"（暂未设置）" : meeting_audio::kDeveloperWide;
    const std::wstring message = std::format(
        L"Meeting Audio Normalizer\n版本：{}\n开发者：{}\n\n设置文件：{}\n\n设置文件与程序位于同一文件夹。修改版本号或开发者信息后重新编译并发布新的 EXE。",
        meeting_audio::kVersionWide, developer, kSettingsFileName);
    MessageBoxW(window_, message.c_str(), L"关于 Meeting Audio Normalizer",
        MB_OK | MB_ICONINFORMATION);
}

bool GuiApp::LoadOrCreateQuickGuide() {
    const std::filesystem::path path = QuickGuideFilePath();
    const std::wstring defaultText = DefaultQuickGuideText();
    quickGuideText_ = defaultText;

    if (!std::filesystem::exists(path)) {
        const std::string utf8 = WideToUtf8(defaultText);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output || utf8.empty()) {
            return false;
        }
        output.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        return output.good();
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    const std::string bytes{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    const std::wstring loaded = Utf8ToWide(bytes);
    if (loaded.empty() && !bytes.empty()) {
        return false;
    }
    if (!loaded.empty()) {
        quickGuideText_ = loaded;
    }
    return true;
}

void GuiApp::ShowQuickGuidePrompt() {
    LoadOrCreateQuickGuide();
    quickGuideVisible_ = true;
    if (statusLabel_ != nullptr) {
        SetWindowTextW(statusLabel_, kQuickGuidePromptText);
    }
}

void GuiApp::ShowQuickGuide() {
    LoadOrCreateQuickGuide();
    MessageBoxW(window_, quickGuideText_.c_str(), L"使用说明",
        MB_OK | MB_ICONINFORMATION);
}

bool GuiApp::ReadTargetDbfs(float* targetDbfs) {
    if (targetSlider_ == nullptr || targetDbfs == nullptr) {
        return false;
    }
    *targetDbfs = static_cast<float>(SendMessageW(targetSlider_, TBM_GETPOS, 0, 0)) / 10.0f;
    return true;
}

bool GuiApp::ReadCorrectionSettings(
    float* correctionSpeedDbPerSecond,
    float* maxCorrectionMagnitudeDb,
    int* controlIntervalMs) {
    if (correctionSpeedDbPerSecond == nullptr || maxCorrectionMagnitudeDb == nullptr ||
        controlIntervalMs == nullptr || correctionSpeedSlider_ == nullptr ||
        maxCorrectionSlider_ == nullptr || controlIntervalSlider_ == nullptr) {
        return false;
    }
    const int speedTenths = static_cast<int>(SendMessageW(correctionSpeedSlider_, TBM_GETPOS, 0, 0));
    const int magnitude = static_cast<int>(SendMessageW(maxCorrectionSlider_, TBM_GETPOS, 0, 0));
    const int interval = static_cast<int>(SendMessageW(controlIntervalSlider_, TBM_GETPOS, 0, 0));
    if (speedTenths < 5 || speedTenths > 200 || magnitude < 1 || magnitude > 36 ||
        interval < 50 || interval > 500) {
        SetStatus(L"调整参数无效：速度 0.5-20.0 dB/s，最大调整量 ±1-36 dB，检测间隔 50-500 ms");
        return false;
    }
    *correctionSpeedDbPerSecond = speedTenths / 10.0f;
    *maxCorrectionMagnitudeDb = static_cast<float>(magnitude);
    *controlIntervalMs = interval;
    return true;
}

bool GuiApp::ReadRuntimeNormalizationSettings(
    RuntimeNormalizationSettings* settings) {
    if (settings == nullptr) {
        return false;
    }
    float targetLevel = 0.0f;
    float correctionSpeed = 0.0f;
    float maxCorrection = 0.0f;
    int controlInterval = 0;
    if (!ReadTargetDbfs(&targetLevel) ||
        !ReadCorrectionSettings(
            &correctionSpeed, &maxCorrection, &controlInterval)) {
        return false;
    }
    settings->targetMetric = ReadTargetMetric();
    settings->targetLevel = targetLevel;
    settings->correctionSpeedDbPerSecond = correctionSpeed;
    settings->maxCorrectionMagnitudeDb = maxCorrection;
    settings->controlIntervalMs = controlInterval;
    settings->maxApoGainDb = static_cast<float>(SendMessageW(
        apoGainLimitSlider_, TBM_GETPOS, 0, 0));
    settings->apoCompensationEnabled = ApoPreflightAllowsCompensation() &&
        SendMessageW(apoCompensationCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const int outputSelection = static_cast<int>(SendMessageW(
        outputEndpointCombo_, CB_GETCURSEL, 0, 0));
    if (outputSelection < 0) {
        SetStatus(L"请选择一个可用的播放设备。");
        return false;
    }
    const LRESULT endpointIndex = SendMessageW(
        outputEndpointCombo_, CB_GETITEMDATA, outputSelection, 0);
    if (endpointIndex < 0 ||
        endpointIndex >= static_cast<LRESULT>(outputEndpoints_.size())) {
        SetStatus(L"当前播放设备已不可用，请刷新设备列表后重试。");
        return false;
    }
    settings->outputEndpointId = outputEndpoints_[
        static_cast<std::size_t>(endpointIndex)].id;
    {
        std::lock_guard lock(runtimeSettingsMutex_);
        settings->silenceGateDbfs = runtimeSettings_.silenceGateDbfs;
    }
    settings->voiceBand = voiceBandSettings_;
    return true;
}

RuntimeNormalizationSettings GuiApp::GetRuntimeNormalizationSettings() {
    std::lock_guard lock(runtimeSettingsMutex_);
    return runtimeSettings_;
}

void GuiApp::ApplyRuntimeSliderChanges() {
    RuntimeNormalizationSettings settings;
    if (!ReadRuntimeNormalizationSettings(&settings)) {
        return;
    }
    {
        std::lock_guard lock(runtimeSettingsMutex_);
        runtimeSettings_ = settings;
    }
    const wchar_t* unit = settings.targetMetric == TargetMetric::MomentaryLufs
        ? L"LUFS" : L"dBFS";
    SetStatus(std::format(
        L"已即时应用设置：目标 {:.1f} {}，速度 {:.1f} dB/s，会话最大调整 ±{:.0f} dB，APO {}（上限 +{:.0f} dB），检测间隔 {} ms。",
        settings.targetLevel,
        unit,
        settings.correctionSpeedDbPerSecond,
        settings.maxCorrectionMagnitudeDb,
        settings.apoCompensationEnabled ? L"补偿已启用" : L"补偿已关闭",
        settings.maxApoGainDb,
        settings.controlIntervalMs));
}

TargetMetric GuiApp::ReadTargetMetric() const {
    return targetMetricCombo_ != nullptr &&
        SendMessageW(targetMetricCombo_, CB_GETCURSEL, 0, 0) == 1
        ? TargetMetric::MomentaryLufs : TargetMetric::RmsDbfs;
}

void GuiApp::UpdateTargetMetricControls() {
    if (targetSlider_ == nullptr || targetMetricCombo_ == nullptr) return;
    const TargetMetric metric = ReadTargetMetric();
    if (targetMetricControlsReady_) {
        if (activeTargetMetric_ == TargetMetric::MomentaryLufs) {
            lufsTargetSliderPosition_ = static_cast<int>(SendMessageW(targetSlider_, TBM_GETPOS, 0, 0));
        } else {
            rmsTargetSliderPosition_ = static_cast<int>(SendMessageW(targetSlider_, TBM_GETPOS, 0, 0));
        }
    }
    activeTargetMetric_ = metric;
    const int minimum = metric == TargetMetric::MomentaryLufs ? -600 : -960;
    const int position = metric == TargetMetric::MomentaryLufs
        ? lufsTargetSliderPosition_ : rmsTargetSliderPosition_;
    SendMessageW(targetSlider_, TBM_SETRANGE, TRUE, MAKELONG(minimum, 0));
    SendMessageW(targetSlider_, TBM_SETTICFREQ, 100, 0);
    SendMessageW(targetSlider_, TBM_SETPOS, TRUE, std::clamp(position, minimum, 0));
    targetMetricControlsReady_ = true;
    UpdateSliderLabels();
    RECT visualizationRect{visualizationLeft_, visualizationTop_,
        visualizationRight_, visualizationBottom_};
    InvalidateRect(window_, &visualizationRect, FALSE);
}

void GuiApp::UpdateSliderLabels() {
    if (targetSlider_ != nullptr) {
        const int target = static_cast<int>(SendMessageW(targetSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(targetValueLabel_, std::format(L"{:.1f} {}", target / 10.0f,
            activeTargetMetric_ == TargetMetric::MomentaryLufs ? L"LUFS" : L"dBFS").c_str());
    }
    if (systemVolumeSlider_ != nullptr) {
        const int system = static_cast<int>(SendMessageW(systemVolumeSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(systemVolumeValueLabel_, std::format(L"{}%", system).c_str());
    }
    if (sessionVolumeSlider_ != nullptr) {
        const int session = static_cast<int>(SendMessageW(sessionVolumeSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(sessionVolumeValueLabel_, std::format(L"{}%", session).c_str());
    }
    if (correctionSpeedSlider_ != nullptr) {
        const int speedTenths = static_cast<int>(SendMessageW(correctionSpeedSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(correctionSpeedValueLabel_, std::format(L"{:.1f} dB/s", speedTenths / 10.0f).c_str());
    }
    if (maxCorrectionSlider_ != nullptr) {
        const int magnitude = static_cast<int>(SendMessageW(maxCorrectionSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(maxCorrectionValueLabel_, std::format(L"±{} dB", magnitude).c_str());
    }
    if (controlIntervalSlider_ != nullptr) {
        const int interval = static_cast<int>(SendMessageW(controlIntervalSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(controlIntervalValueLabel_, std::format(L"{} ms", interval).c_str());
    }
    if (apoGainLimitSlider_ != nullptr) {
        const int gainLimit = static_cast<int>(SendMessageW(apoGainLimitSlider_, TBM_GETPOS, 0, 0));
        SetWindowTextW(apoGainLimitValueLabel_, std::format(L"+{} dB", gainLimit).c_str());
    }
}

void GuiApp::DrawVisualization(HDC hdc) {
    const int savedDc = SaveDC(hdc);
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, USER_DEFAULT_SCREEN_DPI, USER_DEFAULT_SCREEN_DPI, nullptr);
    const int effectiveDpi = MulDiv(static_cast<int>(dpi_), uiScalePercent_, 100);
    SetViewportExtEx(hdc, effectiveDpi, effectiveDpi, nullptr);
    SetViewportOrgEx(hdc, visualizationLeft_, visualizationTop_, nullptr);
    RECT area{
        0,
        0,
        Logical(visualizationRight_ - visualizationLeft_),
        Logical(visualizationBottom_ - visualizationTop_)};
    IntersectClipRect(hdc, area.left, area.top, area.right, area.bottom);
    HBRUSH background = CreateSolidBrush(RGB(248, 250, 253));
    FillRect(hdc, &area, background);
    DeleteObject(background);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(35, 43, 52));
    HFONT visualizationFont = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT previousFont = static_cast<HFONT>(SelectObject(hdc, visualizationFont));

    auto drawText = [&](const std::wstring& value, RECT rectangle, UINT format) {
        DrawTextW(hdc, value.c_str(), -1, &rectangle, format | DT_NOPREFIX);
    };
    auto fill = [&](RECT rectangle, COLORREF color) {
        HBRUSH brush = CreateSolidBrush(color);
        FillRect(hdc, &rectangle, brush);
        DeleteObject(brush);
    };
    auto frame = [&](RECT rectangle, COLORREF color) {
        HBRUSH brush = CreateSolidBrush(color);
        FrameRect(hdc, &rectangle, brush);
        DeleteObject(brush);
    };

    UiSnapshot snapshot;
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot = snapshot_;
    }
    const TargetMetric targetMetric = ReadTargetMetric();
    const float targetLevel = targetSlider_ == nullptr
        ? (targetMetric == TargetMetric::MomentaryLufs ? -18.0f : -20.0f)
        : static_cast<float>(SendMessageW(targetSlider_, TBM_GETPOS, 0, 0)) / 10.0f;
    const bool useLufs = targetMetric == TargetMetric::MomentaryLufs;
    const bool hasMeasurement = useLufs
        ? snapshot.momentaryLufsValid
        : (snapshot.running || probeRunning_ || snapshot.rmsDbfs > -95.5f);
    const float measuredLevel = useLufs ? snapshot.momentaryLufs : snapshot.rmsDbfs;

    const COLORREF blue = RGB(45, 116, 191);
    const COLORREF green = RGB(47, 158, 91);
    const COLORREF orange = RGB(224, 137, 41);
    const COLORREF red = RGB(210, 72, 67);
    const COLORREF gray = RGB(130, 139, 148);
    const int areaWidth = static_cast<int>(area.right);
    const int areaHeight = static_cast<int>(area.bottom);
    const int cardTop = 40;
    const int cardHeight = 48;
    const int cardGap = 12;
    const int cardColumns = areaWidth < 820 ? 3 : 6;
    const int cardRows = (6 + cardColumns - 1) / cardColumns;
    const int cardWidth = std::clamp(
        (areaWidth - 32 - (cardColumns - 1) * cardGap) / cardColumns,
        100,
        320);
    const int graphStart = cardTop + cardRows * (cardHeight + 5) + 8;
    const int nominalGraphHeight = 195;
    const int availableGraphHeight = areaHeight - graphStart - 16;
    const int visualizationHeight = Logical(visualizationBottom_ - visualizationTop_);
    const bool compactVisualization = visualizationHeight < 160 || availableGraphHeight < 190;
    int selectedSessionPercent = 0;
    bool hasSelectedSessionVolume = false;
    const int selectedTarget = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (snapshot.running) {
        selectedSessionPercent = static_cast<int>(std::lround(snapshot.volumePercent));
        hasSelectedSessionVolume = true;
    } else if (selectedTarget >= 0 && selectedTarget < static_cast<int>(targets_.size()) &&
        targets_[selectedTarget].sessionCount > 0) {
        selectedSessionPercent = static_cast<int>(std::lround(
            targets_[selectedTarget].volumePercent));
        hasSelectedSessionVolume = true;
    }
    selectedSessionPercent = std::clamp(selectedSessionPercent, 0, 100);
    if (!compactVisualization || areaHeight >= 110) {
        drawText(L"均衡效果", RECT{16, 8, 180, 32}, DT_LEFT | DT_VCENTER);
    }
    if (!compactVisualization) {
        drawText(
            useLufs
                ? L"当前按 Momentary LUFS 控制（约 400 ms）；Short-term LUFS 仅供观察；颜色表示偏小、接近或偏大。"
                : L"当前按 RMS dBFS 快速控制；LUFS 仅供观察；颜色表示偏小、接近或偏大。",
            RECT{190, 8, areaWidth - 16, 32}, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    if (compactVisualization) {
        const int labelRight = std::min(144, areaWidth / 3);
        const int barLeft = std::max(labelRight + 6, 150);
        const int barRight = std::max(barLeft + 1, areaWidth - 16);
        const int firstRowTop = areaHeight >= 110
            ? 34 : std::min(4, areaHeight / 10);
        const int rowHeight = std::max(1, (areaHeight - firstRowTop) / 3);
        const int barHeight = std::clamp(rowHeight - 3, 1, 12);
        auto drawCompactRow = [&](int row, const std::wstring& labelText,
                                  const std::wstring& valueText, auto drawTrack) {
            const int rowTop = firstRowTop + row * rowHeight;
            if (rowTop >= areaHeight) {
                return;
            }
            const int rowBottom = std::min(areaHeight, rowTop + rowHeight);
            const int barTop = rowTop + std::max(0, (rowHeight - barHeight) / 2);
            drawText(labelText, RECT{12, rowTop, labelRight, rowBottom},
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (barTop - rowTop >= 22) {
                drawText(valueText, RECT{barLeft, rowTop + 2, barRight, barTop - 3},
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            RECT track{barLeft, barTop, barRight, std::min(rowBottom, barTop + barHeight)};
            fill(track, RGB(232, 235, 239));
            drawTrack(track);
            frame(track, RGB(184, 191, 198));
        };
        const int barWidth = barRight - barLeft;
        auto levelToCompactX = [&](float level) {
            const float normalized = std::clamp((level + 60.0f) / 60.0f, 0.0f, 1.0f);
            return barLeft + static_cast<int>(std::lround(normalized * barWidth));
        };
        drawCompactRow(0, useLufs ? L"1. LUFS / 目标" : L"1. RMS / 目标",
            hasMeasurement
                ? std::format(L"当前 {:.1f} / 目标 {:.1f} {}",
                    measuredLevel, targetLevel, useLufs ? L"LUFS" : L"dBFS")
                : std::format(L"当前 -- / 目标 {:.1f} {}",
                    targetLevel, useLufs ? L"LUFS" : L"dBFS"),
            [&](RECT track) {
                const int lowerBoundary = levelToCompactX(targetLevel - 1.0f);
                const int upperBoundary = levelToCompactX(targetLevel + 1.0f);
                fill(RECT{barLeft, track.top, lowerBoundary, track.bottom}, blue);
                fill(RECT{lowerBoundary, track.top, upperBoundary, track.bottom}, green);
                fill(RECT{upperBoundary, track.top, barRight, track.bottom}, red);
                const int targetX = levelToCompactX(targetLevel);
                fill(RECT{targetX - 1, track.top - 2, targetX + 2, track.bottom + 2}, RGB(25, 70, 130));
                if (hasMeasurement) {
                    const int measuredX = levelToCompactX(measuredLevel);
                    fill(RECT{measuredX - 2, track.top - 2, measuredX + 3, track.bottom + 2},
                        measuredLevel < targetLevel - 1.0f ? blue
                            : measuredLevel > targetLevel + 1.0f ? red : green);
                }
            });
        drawCompactRow(1, L"2. 当前调整",
            snapshot.running
                ? std::format(L"相对开始 {:+.1f} dB", snapshot.correctionDb)
                : L"相对开始 --",
            [&](RECT track) {
                const float magnitude = maxCorrectionSlider_ == nullptr ? 18.0f
                    : static_cast<float>(SendMessageW(maxCorrectionSlider_, TBM_GETPOS, 0, 0));
                const float correction = snapshot.running ? snapshot.correctionDb : 0.0f;
                const int zeroX = barLeft + barWidth / 2;
                const int correctionX = barLeft + static_cast<int>(std::lround(
                    std::clamp((correction + magnitude) / (2.0f * magnitude), 0.0f, 1.0f) * barWidth));
                fill(RECT{zeroX, track.top, zeroX + 1, track.bottom}, RGB(75, 82, 91));
                if (correctionX > zeroX) {
                    fill(RECT{zeroX, track.top, correctionX, track.bottom}, blue);
                } else {
                    fill(RECT{correctionX, track.top, zeroX, track.bottom}, red);
                }
            });
        drawCompactRow(2, L"3. 会话音量",
            hasSelectedSessionVolume
                ? std::format(L"当前 {}%", selectedSessionPercent)
                : L"当前 --",
            [&](RECT track) {
                if (hasSelectedSessionVolume) {
                    const int volumeX = barLeft + static_cast<int>(std::lround(
                        selectedSessionPercent / 100.0f * barWidth));
                    fill(RECT{barLeft, track.top, volumeX, track.bottom}, orange);
                }
            });

        SelectObject(hdc, previousFont);
        DeleteObject(visualizationFont);
        RestoreDC(hdc, savedDc);
        return;
    }
    const int cardLeft = 16;
    auto drawCard = [&](int index,
                        const std::wstring& caption,
                        const std::wstring& value,
                        COLORREF valueColor) {
        const int column = index % cardColumns;
        const int row = index / cardColumns;
        const int left = cardLeft + column * (cardWidth + cardGap);
        const int top = cardTop + row * (cardHeight + 5);
        RECT card{left, top, left + cardWidth, top + cardHeight};
        fill(card, RGB(255, 255, 255));
        frame(card, RGB(218, 224, 231));
        drawText(caption, RECT{left + 8, top + 4, left + cardWidth - 8, top + 22},
            DT_LEFT | DT_VCENTER);
        SetTextColor(hdc, valueColor);
        drawText(value, RECT{left + 8, top + 22, left + cardWidth - 8, top + 45},
            DT_LEFT | DT_VCENTER);
        SetTextColor(hdc, RGB(35, 43, 52));
    };

    drawCard(0, useLufs ? L"当前控制值" : L"实时 RMS",
        hasMeasurement ? std::format(L"{:.1f} {}", measuredLevel, useLufs ? L"LUFS" : L"dBFS") : L"--",
        hasMeasurement ? blue : gray);
    drawCard(1, L"Momentary LUFS", snapshot.momentaryLufsValid ? std::format(L"{:.1f}", snapshot.momentaryLufs) : L"--", snapshot.momentaryLufsValid ? blue : gray);
    drawCard(2, L"Short-term LUFS", snapshot.shortTermLufsValid ? std::format(L"{:.1f}", snapshot.shortTermLufs) : L"--", snapshot.shortTermLufsValid ? blue : gray);
    drawCard(3, L"目标控制音量",
        std::format(L"{:.1f} {}", targetLevel, useLufs ? L"LUFS" : L"dBFS"), blue);
    drawCard(4, L"会话音量",
        hasSelectedSessionVolume ? std::format(L"{}%", selectedSessionPercent) : L"--",
        hasSelectedSessionVolume ? orange : gray);
    drawCard(5, L"当前调整", snapshot.running ? std::format(L"{:+.1f} dB", snapshot.correctionDb) : L"--", !snapshot.running ? gray : snapshot.correctionDb >= 0.0f ? blue : red);

    const int barLeft = 150;
    const int barRight = std::max(barLeft + 1, areaWidth - 24);
    const int barWidth = barRight - barLeft;
    const float graphScale = std::clamp(
        static_cast<float>(availableGraphHeight) / nominalGraphHeight, 1.0f, 1.75f);
    const auto graphY = [graphStart, graphScale](int nominalY) {
        return graphStart + static_cast<int>(std::lround((nominalY - 96) * graphScale));
    };
    auto levelToX = [&](float level) {
        const float normalized = std::clamp((level + 60.0f) / 60.0f, 0.0f, 1.0f);
        return barLeft + static_cast<int>(std::lround(normalized * barWidth));
    };

    drawText(
        useLufs ? L"1. Momentary LUFS 与目标（蓝：偏小会提高；绿：接近目标；红：偏大会降低）"
                : L"1. 实时 RMS 与目标（蓝：偏小会提高；绿：接近目标；红：偏大会降低）",
        RECT{16, graphY(96), areaWidth - 16, graphY(114)}, DT_LEFT | DT_VCENTER);
    RECT rmsBar{barLeft, graphY(116), barRight, graphY(136)};
    fill(rmsBar, RGB(232, 235, 239));
    const int lowerBoundary = levelToX(targetLevel - 1.0f);
    const int upperBoundary = levelToX(targetLevel + 1.0f);
    fill(RECT{barLeft, rmsBar.top, lowerBoundary, rmsBar.bottom}, blue);
    fill(RECT{lowerBoundary, rmsBar.top, upperBoundary, rmsBar.bottom}, green);
    fill(RECT{upperBoundary, rmsBar.top, barRight, rmsBar.bottom}, red);
    frame(rmsBar, RGB(184, 191, 198));
    const int targetX = levelToX(targetLevel);
    HPEN targetPen = CreatePen(PS_SOLID, 2, RGB(25, 70, 130));
    HPEN previousPen = static_cast<HPEN>(SelectObject(hdc, targetPen));
    MoveToEx(hdc, targetX, rmsBar.top - 5, nullptr);
    LineTo(hdc, targetX, rmsBar.bottom + 5);
    SelectObject(hdc, previousPen);
    DeleteObject(targetPen);
    if (hasMeasurement) {
        const COLORREF markerColor = measuredLevel < targetLevel - 1.0f
            ? blue : measuredLevel > targetLevel + 1.0f ? red : green;
        const int currentX = levelToX(measuredLevel);
        fill(RECT{currentX - 4, rmsBar.top - 7, currentX + 5, rmsBar.bottom + 7}, markerColor);
    }
    drawText(L"-60",
        RECT{barLeft - 18, graphY(139), barLeft + 20, graphY(157)},
        DT_LEFT | DT_VCENTER);
    drawText(useLufs ? L"0 LUFS" : L"0 dBFS",
        RECT{barRight - 45, graphY(139), barRight + 4, graphY(157)},
        DT_RIGHT | DT_VCENTER);
    drawText(
        std::format(L"目标 {:.0f}", targetLevel),
        RECT{targetX - 28, graphY(139), targetX + 36, graphY(157)}, DT_CENTER | DT_VCENTER);

    drawText(
        L"2. 当前调整：向右为提高会话音量，向左为降低会话音量（相对开始均衡时的音量）",
        RECT{16, graphY(163), areaWidth - 16, graphY(181)}, DT_LEFT | DT_VCENTER);
    RECT correctionBar{barLeft, graphY(183), barRight, graphY(203)};
    fill(correctionBar, RGB(232, 235, 239));
    const float correction = snapshot.running ? snapshot.correctionDb : 0.0f;
    const float correctionMagnitude = maxCorrectionSlider_ == nullptr
        ? 18.0f
        : static_cast<float>(SendMessageW(maxCorrectionSlider_, TBM_GETPOS, 0, 0));
    const float minimumCorrection = -correctionMagnitude;
    const float maximumCorrection = correctionMagnitude;
    const int correctionZero = barLeft + barWidth / 2;
    const int correctionX = barLeft + static_cast<int>(std::lround(
        std::clamp(
            (correction - minimumCorrection) /
                (maximumCorrection - minimumCorrection),
            0.0f,
            1.0f) * barWidth));
    if (correctionX >= correctionZero) {
        fill(RECT{correctionZero, correctionBar.top, correctionX, correctionBar.bottom}, blue);
    } else {
        fill(RECT{correctionX, correctionBar.top, correctionZero, correctionBar.bottom}, red);
    }
    frame(correctionBar, RGB(184, 191, 198));
    HPEN centerPen = CreatePen(PS_SOLID, 1, RGB(75, 82, 91));
    previousPen = static_cast<HPEN>(SelectObject(hdc, centerPen));
    MoveToEx(hdc, correctionZero, correctionBar.top - 4, nullptr);
    LineTo(hdc, correctionZero, correctionBar.bottom + 4);
    SelectObject(hdc, previousPen);
    DeleteObject(centerPen);
    drawText(std::format(L"降低 -{} dB", static_cast<int>(correctionMagnitude)),
        RECT{barLeft - 4, graphY(206), barLeft + 76, graphY(224)},
        DT_LEFT | DT_VCENTER);
    drawText(L"0",
        RECT{correctionZero - 12, graphY(206), correctionZero + 12, graphY(224)},
        DT_CENTER | DT_VCENTER);
    drawText(std::format(L"提高 +{} dB", static_cast<int>(correctionMagnitude)),
        RECT{barRight - 76, graphY(206), barRight + 4, graphY(224)},
        DT_RIGHT | DT_VCENTER);

    drawText(
        L"3. 当前会话音量：Windows 音量混合器中目标程序的实际滑块位置",
        RECT{16, graphY(230), areaWidth - 16, graphY(248)}, DT_LEFT | DT_VCENTER);
    RECT sessionBar{barLeft, graphY(250), barRight, graphY(270)};
    fill(sessionBar, RGB(232, 235, 239));
    const int sessionX = barLeft + static_cast<int>(std::lround(
        selectedSessionPercent / 100.0f * barWidth));
    if (hasSelectedSessionVolume) {
        fill(RECT{barLeft, sessionBar.top, sessionX, sessionBar.bottom}, orange);
    }
    frame(sessionBar, RGB(184, 191, 198));
    drawText(L"0%",
        RECT{barLeft - 14, graphY(273), barLeft + 18, graphY(291)},
        DT_LEFT | DT_VCENTER);
    const int sessionCenter = (barLeft + barRight) / 2;
    drawText(L"50%",
        RECT{sessionCenter - 18, graphY(273), sessionCenter + 18, graphY(291)},
        DT_CENTER | DT_VCENTER);
    drawText(L"100%",
        RECT{barRight - 20, graphY(273), barRight + 8, graphY(291)},
        DT_RIGHT | DT_VCENTER);

    SelectObject(hdc, previousFont);
    DeleteObject(visualizationFont);
    RestoreDC(hdc, savedDc);
}

void GuiApp::StartNormalization() {
    if (window_ != nullptr) {
        KillTimer(window_, TIMER_QUICK_GUIDE);
    }
    quickGuideVisible_ = false;
    if (probeWorker_.joinable()) {
        if (probeRunning_) {
            return;
        }
        probeWorker_.join();
    }
    if (worker_.joinable()) {
        if (running_) {
            return;
        }
        worker_.join();
    }
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected >= static_cast<int>(targets_.size())) {
        SetStatus(L"请先选择会议应用");
        return;
    }
    RuntimeNormalizationSettings settings;
    if (!ReadRuntimeNormalizationSettings(&settings)) {
        return;
    }
    {
        std::lock_guard lock(runtimeSettingsMutex_);
        runtimeSettings_ = settings;
    }
    stopRequested_ = false;
    running_ = true;
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot_ = {};
        snapshot_.running = true;
        snapshot_.state = L"正在启动音频捕获...";
    }
    const DWORD processId = targets_[selected].processId;
    worker_ = std::thread(
        &GuiApp::WorkerMain,
         this,
         processId,
         targets_[selected].processPath,
          settings);
    UpdateUi();
}

void GuiApp::StopNormalization() {
    const bool wasRunning = running_ || worker_.joinable();
    stopRequested_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    running_ = false;
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.running = false;
        snapshot_.stopping = false;
    }
    if (window_ != nullptr) {
        quickGuideVisible_ = false;
        UpdateUi();
        if (wasRunning) {
            SetTimer(window_, TIMER_QUICK_GUIDE, 30000, nullptr);
        }
    }
}

void GuiApp::ProbeSelectedTarget() {
    if (running_ || probeRunning_) {
        return;
    }
    quickGuideVisible_ = false;
    if (probeWorker_.joinable()) {
        probeWorker_.join();
    }
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected < 0 || selected >= static_cast<int>(targets_.size())) {
        SetStatus(L"请先选择一个进程");
        return;
    }
    RuntimeNormalizationSettings settings;
    if (!ReadRuntimeNormalizationSettings(&settings)) {
        return;
    }
    {
        std::lock_guard lock(runtimeSettingsMutex_);
        runtimeSettings_ = settings;
    }
    const TargetMetric targetMetric = settings.targetMetric;
    stopProbeRequested_ = false;
    probeRunning_ = true;
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.error.clear();
        snapshot_.rmsDbfs = -96.0f;
        snapshot_.momentaryLufs = -96.0f;
        snapshot_.shortTermLufs = -96.0f;
        snapshot_.momentaryLufsValid = false;
        snapshot_.shortTermLufsValid = false;
        snapshot_.probeResultReady = false;
        snapshot_.probeMetric = targetMetric;
        snapshot_.probeRmsDbfs = -96.0f;
        snapshot_.probeLufs = -96.0f;
        snapshot_.probeLufsValid = false;
        snapshot_.state = L"正在检测所选进程的音频电平，请播放会议声音...";
    }
    probeWorker_ = std::thread(
        &GuiApp::ProbeMain,
        this,
        targets_[selected],
        settings);
    UpdateUi();
}

void GuiApp::StopProbe() {
    stopProbeRequested_ = true;
    if (probeWorker_.joinable()) {
        probeWorker_.join();
    }
    probeRunning_ = false;
}

void GuiApp::ProbeMain(
    Target target,
    RuntimeNormalizationSettings settings) {
    const HRESULT comResult = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(comResult)) {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.error = L"检测失败：无法初始化 Windows 音频组件";
        snapshot_.state = L"检测结束";
        probeRunning_ = false;
        PostMessageW(window_, WM_APP_STATE, 0, 0);
        return;
    }

    const TargetMetric targetMetric = settings.targetMetric;
    LoopbackCapture capture;
    std::wstring error;
    capture.SetVoiceBandSettings(settings.voiceBand);
    bool processScopedCapture = true;
    bool mixedCaptureInvalid = false;
    SessionManager endpointManager;
    ProcessTracker processTracker;
    std::vector<DWORD> targetProcessIds;
    std::uint64_t targetCreationTime = 0;
    auto FailProbe = [&](const std::wstring& message) {
        {
            std::lock_guard lock(snapshotMutex_);
            snapshot_.error = L"检测失败：" + message;
            snapshot_.state = L"检测结束";
        }
        probeRunning_ = false;
        RoUninitialize();
        PostMessageW(window_, WM_APP_STATE, 0, 0);
    };
    auto RefreshMixedCaptureGate = [&]() {
        if (!processTracker.GetProcessTreeForIdentity(
                target.processId, target.processPath, targetCreationTime,
                &targetProcessIds, &error)) {
            return false;
        }
        if (!endpointManager.RefreshForEndpoint(
                settings.outputEndpointId, &error)) {
            return false;
        }
        std::vector<AudioSessionInfo> targetSessions;
        if (!endpointManager.GetSessionVolumesByProcessIds(
                targetProcessIds, &targetSessions, &error)) {
            return false;
        }
        const bool targetSessionActive = std::any_of(
            targetSessions.begin(), targetSessions.end(),
            [](const AudioSessionInfo& session) {
                return session.state == AudioSessionStateActive &&
                    !session.muted && session.volumeScalar > 0.001f;
            });
        if (!targetSessionActive) {
            error = L"所选端点上没有可确认的目标进程活动会话";
            return false;
        }
        if (HasPotentiallyAudibleSessionOutsideProcessTree(
                endpointManager.sessions(), targetProcessIds,
                GetCurrentProcessId())) {
            error = L"所选端点存在目标进程树之外的活动声音";
            return false;
        }
        return true;
    };

    std::wstring processCaptureError;
    if (!capture.InitializeForProcess(target.processId, &processCaptureError) ||
        !capture.Start(&processCaptureError)) {
        if (target.processPath.empty()) {
            FailProbe(L"进程回环不可用，且无法确认目标进程路径");
            return;
        }
        std::vector<ProcessRecord> matchingProcesses;
        if (!processTracker.FindRecordsByImagePath(
                target.processPath, &matchingProcesses, &error)) {
            FailProbe(L"进程回环失败: " + processCaptureError +
                L"；无法建立兼容模式进程清单: " + error);
            return;
        }
        const auto root = std::find_if(
            matchingProcesses.begin(), matchingProcesses.end(),
            [&](const ProcessRecord& process) {
                return process.processId == target.processId;
            });
        if (root == matchingProcesses.end() || root->creationTime == 0) {
            FailProbe(L"进程回环不可用，且无法验证目标进程实例");
            return;
        }
        targetCreationTime = root->creationTime;
        if (!RefreshMixedCaptureGate()) {
            FailProbe(L"进程回环失败: " + processCaptureError +
                L"；旧版兼容模式未通过端点会话门禁: " + error);
            return;
        }
        std::wstring endpointCaptureError;
        if (!capture.InitializeForEndpoint(
                settings.outputEndpointId, &endpointCaptureError) ||
            !capture.Start(&endpointCaptureError)) {
            FailProbe(L"进程回环失败: " + processCaptureError +
                L"；所选端点混音捕获失败: " + endpointCaptureError);
            return;
        }
        processScopedCapture = false;
    }

    auto nextMixedCaptureCheck = std::chrono::steady_clock::now();
    if (!processScopedCapture) {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.state = L"旧版兼容模式：检测期间请保持其他播放应用静音或关闭";
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    AudioStatsAccumulator accumulator;
    double lufsPowerSum = 0.0;
    std::uint32_t lufsSampleCount = 0;
    float latestRmsDbfs = -96.0f;
    bool sawAudio = false;
    while (!stopProbeRequested_ && std::chrono::steady_clock::now() < deadline) {
        if (!processScopedCapture &&
            std::chrono::steady_clock::now() >= nextMixedCaptureCheck) {
            if (!RefreshMixedCaptureGate()) {
                mixedCaptureInvalid = true;
                break;
            }
            nextMixedCaptureCheck = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(100);
        }
        AudioStats stats;
        bool hadPacket = false;
        if (!capture.ReadNext(&stats, &hadPacket, &error)) {
            break;
        }
        if (hadPacket) {
            AudioStats probeStats = stats;
            if (settings.voiceBand.enabled &&
                probeStats.rmsDbfs <= settings.silenceGateDbfs) {
                probeStats.silent = true;
            }
            accumulator.Add(probeStats);
            if (!probeStats.silent) latestRmsDbfs = probeStats.rmsDbfs;
            if (probeStats.HasAudibleMomentaryLufsSample()) {
                lufsPowerSum += std::pow(10.0, stats.momentaryLufs / 10.0);
                ++lufsSampleCount;
            }
            if (!probeStats.silent && stats.shortTermLufsValid) {
                std::lock_guard lock(snapshotMutex_);
                snapshot_.shortTermLufs = stats.shortTermLufs;
                snapshot_.shortTermLufsValid = true;
            }
            sawAudio = sawAudio || !probeStats.silent;
        }
        if (!hadPacket) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    capture.Stop();
    {
        std::lock_guard lock(snapshotMutex_);
        const AudioStats averaged = accumulator.Finish();
        const bool averagedLufsValid = lufsSampleCount > 0;
        const float averagedLufs = averagedLufsValid
            ? static_cast<float>(10.0 * std::log10(lufsPowerSum / lufsSampleCount))
            : -96.0f;
        snapshot_.rmsDbfs = averaged.rmsDbfs > -95.5f ? averaged.rmsDbfs : latestRmsDbfs;
        snapshot_.momentaryLufs = averagedLufs;
        snapshot_.momentaryLufsValid = averagedLufsValid;
        snapshot_.volumePercent = 0.0f;
        snapshot_.probeMetric = targetMetric;
        snapshot_.probeRmsDbfs = snapshot_.rmsDbfs;
        snapshot_.probeLufs = averagedLufs;
        snapshot_.probeLufsValid = averagedLufsValid;
        const bool resultReady = !mixedCaptureInvalid &&
            (targetMetric == TargetMetric::MomentaryLufs
                ? averagedLufsValid
                : snapshot_.rmsDbfs > -95.5f);
        snapshot_.probeResultReady = resultReady;
        snapshot_.state = mixedCaptureInvalid
            ? L"检测已停止：所选端点出现其他活动声音或会话信息不可用。"
            : (resultReady
                ? std::format(L"检测完成，已计算 3 秒平均 {}{}。",
                    targetMetric == TargetMetric::MomentaryLufs
                        ? L"Momentary LUFS" : L"RMS dBFS",
                    processScopedCapture ? L"" : L"（旧版端点混音兼容模式）")
                : (sawAudio && targetMetric == TargetMetric::MomentaryLufs
                    ? L"3 秒内未形成有效 Momentary LUFS，请保持会议声音连续后重试。"
                    : L"3 秒内未检测到明显音频，请在会议播放声音后重试。"));
        snapshot_.error = mixedCaptureInvalid
            ? L"检测期间目标进程树外的端点会话变为活动，或目标会话/进程信息失效。"
            : ((!error.empty() && !resultReady) ? L"检测失败：" + error : L"");
    }
    probeRunning_ = false;
    RoUninitialize();
    PostMessageW(window_, WM_APP_STATE, 0, 0);
}

void GuiApp::WorkerMain(
    DWORD processId,
    std::wstring imagePath,
    RuntimeNormalizationSettings initialSettings) {
    const HRESULT comResult = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(comResult)) {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.error = std::format(L"COM 初始化失败: 0x{:08X}", static_cast<unsigned long>(comResult));
        snapshot_.running = false;
        running_ = false;
        PostMessageW(window_, WM_APP_STATE, 0, 0);
        return;
    }

    SessionManager manager;
    ProcessTracker tracker;
    std::wstring error;
    if (!manager.RefreshForEndpoint(initialSettings.outputEndpointId, &error)) {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.error = L"无法读取音频会话: " + error;
        snapshot_.running = false;
        running_ = false;
        RoUninitialize();
        PostMessageW(window_, WM_APP_STATE, 0, 0);
        return;
    }
    const std::wstring endpointId = manager.endpointId();
    SystemGainControl apoControl;
    bool apoControlReady = false;
    std::wstring apoControlError;
    DWORD apoControlErrorCode = initialSettings.apoCompensationEnabled
        ? ERROR_FILE_NOT_FOUND : ERROR_SUCCESS;
    SystemGainCallbackWatchdog apoCallbackWatchdog;
    SystemGainCallbackWatchdog apoMeasurementWatchdog;

    auto BuildFeedbackConfig = [](const RuntimeNormalizationSettings& settings) {
        FeedbackControllerConfig config;
        config.apoCompensationEnabled = settings.apoCompensationEnabled;
        config.maxApoCompensationDb = settings.maxApoGainDb;
        config.targetMetric = settings.targetMetric;
        config.silenceGateDbfs = settings.silenceGateDbfs;
        if (settings.targetMetric == TargetMetric::MomentaryLufs) {
            config.targetLufs = settings.targetLevel;
        } else {
            config.targetDbfs = settings.targetLevel;
        }
        const float maximumStep = settings.correctionSpeedDbPerSecond *
            settings.controlIntervalMs / 1000.0f;
        config.maxBoostStepDbPerUpdate = maximumStep;
        config.maxAttenuationStepDbPerUpdate = maximumStep;
        config.minCorrectionDb = -settings.maxCorrectionMagnitudeDb;
        config.maxCorrectionDb = settings.maxCorrectionMagnitudeDb;
        if (settings.targetMetric == TargetMetric::MomentaryLufs) {
            config.deadZoneDb = 1.5f;
            config.proportionalGain = 0.4f;
        }
        return config;
    };
    FeedbackControllerConfig config = BuildFeedbackConfig(initialSettings);
    NormalizationEngine engine(config);
    std::unique_ptr<LoopbackCapture> capture;
    DWORD trackedRootId = processId;
    std::uint64_t trackedCreationTime = 0;
    std::vector<DWORD> trackedProcessIds;
    std::vector<AudioSessionInfo> currentSessions;
    std::vector<std::pair<DWORD, std::uint64_t>> knownProcessInstances;

    std::vector<ProcessRecord> initialImagePathProcesses;
    std::wstring imagePathError;
    if (tracker.FindRecordsByImagePath(
            imagePath,
            &initialImagePathProcesses,
            &imagePathError)) {
        for (const auto& process : initialImagePathProcesses) {
            knownProcessInstances.emplace_back(
                process.processId,
                process.creationTime);
            if (process.processId == processId) {
                trackedCreationTime = process.creationTime;
            }
        }
    }

    auto IsKnownProcessInstance = [&](const ProcessRecord& process) {
        return std::find(
            knownProcessInstances.begin(),
            knownProcessInstances.end(),
            std::pair{process.processId, process.creationTime}) !=
            knownProcessInstances.end();
    };

    auto SetWorkerState = [&](const std::wstring& state, const std::wstring& workerError = L"") {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.state = state;
        snapshot_.error = workerError;
        PostMessageW(window_, WM_APP_STATE, 0, 0);
    };

    auto HoldApoAtZero = [&](const std::wstring& status) {
        if (apoControlReady) {
            apoControl.SetTargetGainDb(0.0f);
            apoControl.ReleaseEndpointControl();
            apoControl.Close();
            apoControlReady = false;
            apoControlError = L"等待目标音频流重新建立 APO 控制";
            apoControlErrorCode = ERROR_IO_PENDING;
        }
        std::lock_guard lock(snapshotMutex_);
        snapshot_.apoStatus = status;
    };

    auto GetTreeAndSessions = [&](DWORD rootId,
                                  std::uint64_t creationTime,
                                  std::vector<DWORD>* processIds,
                                  std::vector<AudioSessionInfo>* sessions,
                                  std::wstring* localError) {
        if (!tracker.GetProcessTreeForIdentity(
                rootId,
                imagePath,
                creationTime,
                processIds,
                localError)) {
            return false;
        }
        return manager.GetSessionVolumesByProcessIds(*processIds, sessions, localError);
    };

    bool processScopedCapture = true;
    std::chrono::steady_clock::time_point nextEndpointScan{};

    auto BindProcess = [&](DWORD rootId,
                           std::uint64_t creationTime,
                           const std::vector<DWORD>& processIds,
                           const std::vector<AudioSessionInfo>& sessions,
                           std::wstring* localError) {
        if (sessions.empty()) {
            if (localError != nullptr) {
                *localError = L"The target process has no readable audio sessions";
            }
            return false;
        }

        std::vector<SessionVolumeObservation> initial;
        initial.reserve(sessions.size());
        for (const auto& session : sessions) {
            initial.push_back({session.sessionInstanceId, session.volumeScalar,
                session.state == AudioSessionStateActive});
        }

        auto nextCapture = std::make_unique<LoopbackCapture>();
        nextCapture->SetVoiceBandSettings(
            GetRuntimeNormalizationSettings().voiceBand);
        std::wstring processCaptureError;
        if (!nextCapture->InitializeForProcess(rootId, &processCaptureError) ||
            !nextCapture->Start(&processCaptureError)) {
            std::wstring endpointCaptureError;
            if (!nextCapture->InitializeForEndpoint(
                    endpointId, &endpointCaptureError) ||
                !nextCapture->Start(&endpointCaptureError)) {
                if (localError != nullptr) {
                    *localError = L"Process-scoped capture failed: " +
                        processCaptureError +
                        L"; selected-endpoint mixed capture failed: " +
                        endpointCaptureError;
                }
                return false;
            }
        }

        NormalizationEngine nextEngine(config);
        if (!nextEngine.Start(initial, localError)) {
            nextCapture->Stop();
            return false;
        }

        capture = std::move(nextCapture);
        processScopedCapture = capture->isProcessScoped();
        nextEndpointScan = std::chrono::steady_clock::now() +
            (processScopedCapture ? std::chrono::milliseconds(500)
                                  : std::chrono::milliseconds(100));
        engine = std::move(nextEngine);
        trackedRootId = rootId;
        trackedCreationTime = creationTime;
        trackedProcessIds = processIds;
        currentSessions = sessions;
        return true;
    };

    std::wstring initialError;
    if (trackedCreationTime == 0) {
        initialError = imagePathError.empty()
            ? L"Unable to verify the selected process identity"
            : imagePathError;
    }
    if (trackedCreationTime == 0 ||
        !GetTreeAndSessions(
            processId,
            trackedCreationTime,
            &trackedProcessIds,
            &currentSessions,
            &initialError) ||
        !BindProcess(
            processId,
            trackedCreationTime,
            trackedProcessIds,
            currentSessions,
            &initialError)) {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.error = L"无法启动目标进程跟踪: " + initialError;
        snapshot_.running = false;
        running_ = false;
        RoUninitialize();
        PostMessageW(window_, WM_APP_STATE, 0, 0);
        return;
    }

    auto RestoreCurrentEngine = [&]() {
        bool restored = true;
        for (const auto& session : engine.restoreValues()) {
            std::wstring restoreError;
            if (!manager.SetSessionVolumeByInstanceId(
                    session.instanceId,
                    session.scalar,
                    &restoreError)) {
                restored = false;
                error = restoreError;
            }
        }
        return restored;
    };

    auto FindReplacement = [&](DWORD* replacementRootId,
                               std::uint64_t* replacementCreationTime,
                               std::vector<DWORD>* replacementProcessIds,
                               std::vector<AudioSessionInfo>* replacementSessions) {
        std::vector<ProcessRecord> candidates;
        std::wstring candidateError;
        if (!tracker.FindRecordsByImagePath(imagePath, &candidates, &candidateError)) {
            return false;
        }

        int bestScore = -1;
        DWORD bestRootId = 0;
        std::uint64_t bestCreationTime = 0;
        std::vector<DWORD> bestProcessIds;
        std::vector<AudioSessionInfo> bestSessions;
        for (const auto& candidate : candidates) {
            if (IsKnownProcessInstance(candidate)) {
                continue;
            }
            std::vector<DWORD> candidateProcessIds;
            std::vector<AudioSessionInfo> candidateSessions;
            std::wstring candidateSessionError;
            if (!tracker.GetProcessTreeForIdentity(
                    candidate.processId,
                    imagePath,
                    candidate.creationTime,
                    &candidateProcessIds,
                    &candidateSessionError) ||
                !manager.GetSessionVolumesByProcessIds(
                    candidateProcessIds,
                    &candidateSessions,
                    &candidateSessionError)) {
                continue;
            }

            const int activeCount = static_cast<int>(std::count_if(
                candidateSessions.begin(),
                candidateSessions.end(),
                [](const AudioSessionInfo& session) {
                    return session.state == AudioSessionStateActive;
                }));
            const int score = activeCount * 1000 +
                static_cast<int>(candidateSessions.size());
            if (score > bestScore) {
                bestScore = score;
                bestRootId = candidate.processId;
                bestCreationTime = candidate.creationTime;
                bestProcessIds = std::move(candidateProcessIds);
                bestSessions = std::move(candidateSessions);
            }
        }

        if (bestScore < 0 || replacementRootId == nullptr ||
            replacementCreationTime == nullptr ||
            replacementProcessIds == nullptr || replacementSessions == nullptr) {
            return false;
        }
        *replacementRootId = bestRootId;
        *replacementCreationTime = bestCreationTime;
        *replacementProcessIds = std::move(bestProcessIds);
        *replacementSessions = std::move(bestSessions);
        return true;
    };

    auto TryBindExistingRoot = [&]() {
        std::vector<DWORD> existingProcessIds;
        std::vector<AudioSessionInfo> existingSessions;
        std::wstring existingError;
        if (!tracker.GetProcessTreeForIdentity(
                trackedRootId,
                imagePath,
                trackedCreationTime,
                &existingProcessIds,
                &existingError) ||
            !manager.GetSessionVolumesByProcessIds(
                existingProcessIds,
                &existingSessions,
                &existingError)) {
            return false;
        }
        return BindProcess(
            trackedRootId,
            trackedCreationTime,
            existingProcessIds,
            existingSessions,
            &existingError);
    };

    auto nextApoControlRetry = std::chrono::steady_clock::now();
    auto TryOpenApoControl = [&](std::chrono::steady_clock::time_point now) {
        std::wstring connectError;
        DWORD connectErrorCode = ERROR_SUCCESS;
        if (!apoControl.Open(SystemGainControl::kDefaultMappingName, false,
                &connectError, &connectErrorCode)) {
            apoControlError = std::move(connectError);
            apoControlErrorCode = connectErrorCode;
            nextApoControlRetry = now + std::chrono::seconds(1);
            return false;
        }
        if (!apoControl.AcquireEndpointControl(
                endpointId, &connectError, &connectErrorCode)) {
            apoControlError = std::move(connectError);
            apoControlErrorCode = connectErrorCode;
            apoControl.Close();
            nextApoControlRetry = now + std::chrono::seconds(1);
            return false;
        }
        if (!apoControl.SetTargetGainDb(0.0f) ||
            !apoControl.SetEnabled(true)) {
            apoControlError = L"APO 控制通道初始化失败";
            apoControlErrorCode = ERROR_INVALID_FUNCTION;
            apoControl.Close();
            nextApoControlRetry = now + std::chrono::seconds(1);
            return false;
        }

        apoControlReady = true;
        apoControlError.clear();
        apoControlErrorCode = ERROR_SUCCESS;
        std::uint64_t processCount = 0;
        if (apoControl.ReadEndpointProcessCount(endpointId, &processCount)) {
            apoCallbackWatchdog.Reset(processCount);
        }
        SystemGainEndpointMeasurement baselineMeasurement;
        if (apoControl.ReadEndpointMeasurement(endpointId, &baselineMeasurement)) {
            apoMeasurementWatchdog.Reset(baselineMeasurement.sequence);
        }
        nextApoControlRetry = now + std::chrono::seconds(1);
        return true;
    };

    auto nextControl = std::chrono::steady_clock::now();
    auto nextProcessCheck = nextControl;
    auto nextReplacementAttempt = nextControl;
    bool endpointInventoryReady = true;
    AudioStats latest{};
    AudioStatsAccumulator statsWindow;
    while (!stopRequested_) {
        const auto now = std::chrono::steady_clock::now();
        const RuntimeNormalizationSettings liveSettings =
            GetRuntimeNormalizationSettings();
        config = BuildFeedbackConfig(liveSettings);
        engine.UpdateConfig(config);
        const bool apoEndpointMatches =
            liveSettings.outputEndpointId == endpointId;
        if (!apoEndpointMatches && apoControlReady) {
            apoControl.SetTargetGainDb(0.0f);
            apoControl.ReleaseEndpointControl();
            apoControl.Close();
            apoControlReady = false;
            apoControlError = L"播放设备已切换；APO 已归零，请停止后重新开始";
            apoControlErrorCode = ERROR_INVALID_HANDLE;
        } else if (!liveSettings.apoCompensationEnabled && apoControlReady) {
            apoControl.SetTargetGainDb(0.0f);
            apoControl.ReleaseEndpointControl();
            apoControl.Close();
            apoControlReady = false;
            apoControlError.clear();
            apoControlErrorCode = ERROR_SUCCESS;
        }
        const bool targetSessionActive = capture != nullptr &&
            std::any_of(currentSessions.begin(), currentSessions.end(),
                [](const AudioSessionInfo& session) {
                    return session.state == AudioSessionStateActive;
                });
        if (liveSettings.apoCompensationEnabled && apoEndpointMatches &&
            targetSessionActive && !apoControlReady && now >= nextApoControlRetry) {
            TryOpenApoControl(now);
        }
        const auto liveControlInterval =
            std::chrono::milliseconds(liveSettings.controlIntervalMs);
        if (nextControl > now + liveControlInterval) {
            nextControl = now + liveControlInterval;
        }
        if (now >= nextEndpointScan) {
            std::wstring endpointError;
            endpointInventoryReady = manager.RefreshForEndpoint(
                endpointId, &endpointError);
            if (!endpointInventoryReady) {
                error = endpointError;
            }
            nextEndpointScan = now +
                (processScopedCapture ? std::chrono::milliseconds(500)
                                      : std::chrono::milliseconds(100));
            if (!processScopedCapture &&
                (!endpointInventoryReady ||
                 HasPotentiallyAudibleSessionOutsideProcessTree(
                     manager.sessions(), trackedProcessIds,
                     GetCurrentProcessId()))) {
                statsWindow.Reset();
                HoldApoAtZero(endpointInventoryReady
                    ? L"旧版兼容捕获检测到其他活动声音，APO 保持 0 dB"
                    : L"旧版兼容捕获无法读取端点会话，APO 保持 0 dB");
                PostMessageW(window_, WM_APP_STATE, 0, 0);
            }
        }
        if (capture == nullptr) {
            HoldApoAtZero(L"音频捕获暂停，APO 已请求退回 0 dB");
            if (now >= nextReplacementAttempt) {
                if (TryBindExistingRoot()) {
                    SetWorkerState(L"音频捕获已在当前进程 PID 上恢复，继续均衡");
                } else {
                    DWORD replacementRootId = 0;
                    std::uint64_t replacementCreationTime = 0;
                    std::vector<DWORD> replacementProcessIds;
                    std::vector<AudioSessionInfo> replacementSessions;
                    if (FindReplacement(
                            &replacementRootId,
                            &replacementCreationTime,
                            &replacementProcessIds,
                            &replacementSessions)) {
                        std::wstring bindError;
                        if (BindProcess(
                                replacementRootId,
                                replacementCreationTime,
                                replacementProcessIds,
                                replacementSessions,
                                &bindError)) {
                            knownProcessInstances.emplace_back(
                                replacementRootId,
                                replacementCreationTime);
                            SetWorkerState(std::format(
                                L"已自动跟踪新的进程 PID {}，继续均衡",
                                replacementRootId));
                        } else {
                            SetWorkerState(
                                L"正在等待会议应用重新启动",
                                L"重新绑定失败: " + bindError);
                        }
                    } else {
                        SetWorkerState(std::format(
                            L"正在等待 {} 重新启动，音量控制已暂停",
                            FileName(imagePath)));
                    }
                }
                nextReplacementAttempt = now + std::chrono::milliseconds(500);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        bool hadPacket = false;
        if (!capture->ReadNext(&latest, &hadPacket, &error)) {
            capture->Stop();
            capture.reset();
            const bool restored = RestoreCurrentEngine();
            engine = NormalizationEngine(config);
            currentSessions.clear();
            SetWorkerState(
                L"正在等待会议应用重新启动，音量控制已暂停",
                restored ? L"音频捕获已断开，正在等待新的进程实例" :
                    L"音频捕获已断开，旧会话音量恢复失败: " + error);
            nextReplacementAttempt = now;
            continue;
        }
        if (hadPacket) {
            statsWindow.Add(latest);
        }

        if (now >= nextProcessCheck) {
            std::vector<DWORD> updatedProcessIds;
            std::wstring processError;
            if (!tracker.GetProcessTreeForIdentity(
                    trackedRootId,
                    imagePath,
                    trackedCreationTime,
                    &updatedProcessIds,
                    &processError)) {
                capture->Stop();
                capture.reset();
                const bool restored = RestoreCurrentEngine();
                engine = NormalizationEngine(config);
                currentSessions.clear();
                SetWorkerState(
                    L"正在等待会议应用重新启动，音量控制已暂停",
                    restored ? L"会议进程已退出，正在等待新的进程实例" :
                        L"会议进程已退出，旧会话音量恢复失败: " + error);
                nextReplacementAttempt = now;
                continue;
            }
            trackedProcessIds = std::move(updatedProcessIds);
            nextProcessCheck = now + std::chrono::milliseconds(500);
        }

        if (now >= nextControl) {
            std::vector<AudioSessionInfo> current;
            std::wstring sessionError;
            if (!manager.GetSessionVolumesByProcessIds(
                    trackedProcessIds,
                    &current,
                    &sessionError)) {
                if (!processScopedCapture) {
                    statsWindow.Reset();
                }
                HoldApoAtZero(L"会话读数不可用，APO 已请求退回 0 dB");
                SetWorkerState(L"已跟踪会议进程，等待其产生音频会话");
                nextControl = now + std::chrono::milliseconds(250);
                if (!hadPacket) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                continue;
            }
            if (current.empty()) {
                if (!processScopedCapture) {
                    statsWindow.Reset();
                }
                HoldApoAtZero(processScopedCapture
                    ? L"所选播放设备没有会议会话，APO 已请求退回 0 dB"
                    : L"旧版端点混音兼容模式没有目标会话，APO 保持 0 dB");
                SetWorkerState(L"所选播放设备上没有会议会话，APO 保持 0 dB");
                nextControl = now + liveControlInterval;
                continue;
            }
            const bool otherActiveOutputSession =
                endpointInventoryReady && HasPotentiallyAudibleSessionOutsideProcessTree(
                    manager.sessions(), trackedProcessIds,
                    GetCurrentProcessId());
            if (!processScopedCapture &&
                (!endpointInventoryReady || otherActiveOutputSession)) {
                statsWindow.Reset();
                HoldApoAtZero(endpointInventoryReady
                    ? L"旧版端点混音兼容模式检测到其他活动声音，APO 保持 0 dB"
                    : L"旧版端点混音兼容模式无法读取会话清单，APO 保持 0 dB");
                SetWorkerState(endpointInventoryReady
                    ? L"端点上有其他活动声音；旧版兼容模式已暂停会话控制和 APO 增益"
                    : L"无法确认端点会话；旧版兼容模式已暂停会话控制和 APO 增益",
                    endpointInventoryReady ? L"" : error);
                nextControl = now + liveControlInterval;
                continue;
            }
            currentSessions = current;
            const AudioStats measurement = statsWindow.Finish();
            statsWindow.Reset();
            std::vector<SessionVolumeObservation> observations;
            observations.reserve(current.size());
            for (const auto& session : current) {
                observations.push_back({session.sessionInstanceId, session.volumeScalar,
                    session.state == AudioSessionStateActive, session.muted});
            }
            meeting_audio::NormalizationStep step;
            if (!engine.Process(measurement, observations, now, &step, &error)) {
                std::lock_guard lock(snapshotMutex_);
                snapshot_.error = L"均衡引擎失败: " + error;
                break;
            }
            bool commandFailed = false;
            for (const auto& command : step.commands) {
                if (!manager.SetSessionVolumeByInstanceId(
                        command.instanceId,
                        command.scalar,
                        &error)) {
                    commandFailed = true;
                    break;
                }
            }
            SystemGainEndpointMeasurement endpointMeasurement;
            SystemGainSnapshot apoSnapshot;
            bool apoTelemetryFresh = false;
            bool apoMeasurementAdvanced = false;
            bool apoSnapshotReady = false;
            if (apoControlReady) {
                if (!apoControl.Heartbeat()) {
                    apoControlError = L"APO 控制租约已失效";
                    apoControlErrorCode = ERROR_BUSY;
                    apoControl.SetTargetGainDb(0.0f);
                    apoControl.ReleaseEndpointControl();
                    apoControl.Close();
                    apoControlReady = false;
                    nextApoControlRetry = now + std::chrono::seconds(1);
                } else {
                    std::uint64_t processCount = 0;
                    if (apoControl.ReadEndpointProcessCount(endpointId, &processCount)) {
                        apoCallbackWatchdog.Observe(processCount, now);
                    }
                    if (apoControl.ReadEndpointMeasurement(
                            endpointId, &endpointMeasurement)) {
                        apoMeasurementAdvanced = apoMeasurementWatchdog.Observe(
                            endpointMeasurement.sequence, now);
                    }
                    const bool metricValid = liveSettings.targetMetric ==
                            TargetMetric::MomentaryLufs
                        ? endpointMeasurement.momentaryLufsValid
                        : endpointMeasurement.rmsWindowValid;
                    apoTelemetryFresh = endpointMeasurement.hasSample &&
                        !endpointMeasurement.silent && metricValid &&
                        apoCallbackWatchdog.IsFresh(now) &&
                        apoMeasurementWatchdog.IsFresh(now);
                }
            }

            float apoTargetGainDb = 0.0f;
            if (apoControlReady && liveSettings.apoCompensationEnabled &&
                endpointInventoryReady && !otherActiveOutputSession &&
                !commandFailed && !liveSettings.voiceBand.enabled &&
                step.apoGainAuthorized && apoTelemetryFresh &&
                apoMeasurementAdvanced) {
                const float endpointLevel = liveSettings.targetMetric ==
                        TargetMetric::MomentaryLufs
                    ? endpointMeasurement.momentaryLufs
                    : endpointMeasurement.rmsDbfs;
                const float measuredGapDb = liveSettings.targetLevel - endpointLevel;
                apoTargetGainDb = std::clamp(std::min(
                    step.apoTargetGainDb, measuredGapDb), 0.0f,
                    liveSettings.maxApoGainDb);
            }
            if (apoControlReady) {
                if (!apoControl.SetTargetGainDb(apoTargetGainDb)) {
                    apoTargetGainDb = 0.0f;
                    apoControl.SetTargetGainDb(0.0f);
                    apoControl.SetEnabled(false);
                    apoControl.ReleaseEndpointControl();
                    apoControl.Close();
                    apoControlReady = false;
                    apoControlError = L"APO 目标写入失败，已撤销控制租约";
                    apoControlErrorCode = ERROR_INVALID_FUNCTION;
                    nextApoControlRetry = now + std::chrono::seconds(1);
                }
                if (apoControlReady) {
                    if (!apoControl.Read(&apoSnapshot)) {
                        apoControl.SetTargetGainDb(0.0f);
                        apoControl.ReleaseEndpointControl();
                        apoControl.Close();
                        apoControlReady = false;
                        apoControlError = L"无法读取 APO 实际增益，已撤销控制租约";
                        apoControlErrorCode = ERROR_INVALID_FUNCTION;
                        nextApoControlRetry = now + std::chrono::seconds(1);
                    } else {
                        apoSnapshotReady = true;
                    }
                }
            }

            std::wstring apoStatus;
            if (liveSettings.apoCompensationEnabled) {
                if (!apoEndpointMatches) {
                    apoStatus = L"播放设备已切换，APO 保持 0 dB；请停止后重新开始";
                } else if (!targetSessionActive) {
                    apoStatus = L"等待目标音频流，APO 保持 0 dB";
                } else if (!apoControlReady) {
                    switch (apoControlErrorCode) {
                    case ERROR_FILE_NOT_FOUND:
                    case ERROR_PATH_NOT_FOUND:
                    case ERROR_IO_PENDING:
                        apoStatus = L"等待音频引擎建立 APO 控制通道";
                        break;
                    case ERROR_ACCESS_DENIED:
                        apoStatus = L"访问被拒绝：无法打开 APO 控制通道";
                        break;
                    case ERROR_REVISION_MISMATCH:
                        apoStatus = L"APO 控制通道版本不匹配";
                        break;
                    case ERROR_BUSY:
                        apoStatus = L"设备已有其他 APO 控制者";
                        break;
                    default:
                        apoStatus = L"APO 控制通道连接失败";
                        break;
                    }
                    if (!apoControlError.empty()) {
                        apoStatus += L"（" + apoControlError + L"）";
                    }
                } else if (!apoTelemetryFresh) {
                    apoStatus = L"未检测到该设备的新 APO 回调/测量，保持 0 dB";
                } else if (!apoMeasurementAdvanced) {
                    apoStatus = L"设备测量尚未更新，保持 0 dB";
                } else if (liveSettings.voiceBand.enabled) {
                    apoStatus = L"人声频段测量与设备全频段读数不一致，保持 0 dB";
                } else if (otherActiveOutputSession) {
                    apoStatus = L"检测到设备上还有其他活动声音，保持 0 dB";
                } else if (!apoSnapshotReady) {
                    apoStatus = L"APO 实际增益读数不可用，保持 0 dB";
                } else {
                    apoStatus = std::format(L"APO 实际增益 {:+.1f} dB{}",
                        apoSnapshot.appliedGainDb,
                        apoSnapshot.peakLimited ? L"（限幅）" : L"");
                }
            }
            if (!processScopedCapture) {
                apoStatus = apoStatus.empty()
                    ? L"旧版 Windows 端点混音兼容模式；其他应用活动时自动暂停"
                    : L"端点混音兼容模式；" + apoStatus;
            }
            {
                std::lock_guard lock(snapshotMutex_);
                snapshot_.rmsDbfs = measurement.rmsDbfs;
                snapshot_.momentaryLufs = measurement.momentaryLufs;
                snapshot_.shortTermLufs = measurement.shortTermLufs;
                snapshot_.momentaryLufsValid = measurement.momentaryLufsValid;
                snapshot_.shortTermLufsValid = measurement.shortTermLufsValid;
                snapshot_.volumePercent = step.feedback.sessionScalar * 100.0f;
                snapshot_.correctionDb = step.feedback.correctionDb;
                snapshot_.apoStatus = std::move(apoStatus);
                if (step.feedback.metricUnavailable) {
                    snapshot_.state = L"正在等待 LUFS 窗口填满，保持当前音量";
                } else if (step.feedback.silent) {
                    snapshot_.state = L"静音，保持当前音量";
                } else if (step.feedback.externalHold) {
                    snapshot_.state = L"等待手动音量操作结束";
                } else if (step.feedback.inDeadZone) {
                    snapshot_.state = L"已接近目标，保持音量";
                } else if (step.feedback.errorDb > 0.0f &&
                           step.feedback.sessionScalar >= 0.999f) {
                    snapshot_.state = L"会话音量已达到100%，当前声音仍低于目标";
                } else if (step.feedback.errorDb < 0.0f &&
                           step.feedback.sessionScalar <= 0.001f) {
                    snapshot_.state = L"会话音量已达到0%，当前声音仍高于目标";
                } else if (step.feedback.errorDb > 0.0f) {
                    snapshot_.state = step.commands.empty()
                        ? L"已应用提高修正，保持当前音量"
                        : L"自动均衡中：正在提高音量";
                } else {
                    snapshot_.state = step.commands.empty()
                        ? L"已应用降低修正，保持当前音量"
                        : L"自动均衡中：正在降低音量";
                }
                if (commandFailed) {
                    snapshot_.error = L"设置会话音量失败: " + error;
                }
            }
            if (commandFailed) {
                break;
            }
            PostMessageW(window_, WM_APP_STATE, 0, 0);
            nextControl = now + liveControlInterval;
        }
        if (!hadPacket) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    if (capture != nullptr) {
        capture->Stop();
        capture.reset();
    }
    apoControl.ReleaseEndpointControl();
    apoControl.Close();
    const bool restored = RestoreCurrentEngine();
    {
        std::lock_guard lock(snapshotMutex_);
        snapshot_.apoStatus.clear();
        snapshot_.running = false;
        snapshot_.stopping = false;
        if (stopRequested_ && restored) {
            snapshot_.state = L"已停止，原始音量已恢复";
            snapshot_.error.clear();
        } else if (!restored) {
            snapshot_.error = L"原始音量恢复失败: " + error;
        }
    }
    running_ = false;
    RoUninitialize();
    PostMessageW(window_, WM_APP_STATE, 0, 0);
}

void GuiApp::AddTrayIcon() {
    trayIcon_.cbSize = sizeof(trayIcon_);
    trayIcon_.hWnd = window_;
    trayIcon_.uID = 1;
    trayIcon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    trayIcon_.uCallbackMessage = WM_APP_TRAY;
    trayIcon_.hIcon = LoadIconW(
        instance_,
        MAKEINTRESOURCEW(IDI_MEETING_AUDIO_NORMALIZER));
    if (trayIcon_.hIcon == nullptr) {
        trayIcon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    wcscpy_s(trayIcon_.szTip, L"Meeting Audio Normalizer");
    Shell_NotifyIconW(NIM_ADD, &trayIcon_);
}

void GuiApp::UpdateTrayStatus(const UiSnapshot& snapshot) {
    if (trayIcon_.hWnd == nullptr) {
        return;
    }
    std::wstring targetName;
    const int selected = static_cast<int>(SendMessageW(sessionCombo_, CB_GETCURSEL, 0, 0));
    if (selected >= 0 && selected < static_cast<int>(targets_.size())) {
        targetName = targets_[selected].displayName;
    }
    std::wstring tip = L"Meeting Audio Normalizer";
    if (!targetName.empty()) {
        tip += L"\n" + targetName;
    }
    tip += L"\n";
    tip += snapshot.running ? snapshot.state : std::wstring(L"已停止");
    if (tip.size() >= std::size(trayIcon_.szTip)) {
        tip.resize(std::size(trayIcon_.szTip) - 1);
    }
    wcscpy_s(trayIcon_.szTip, tip.c_str());
    trayIcon_.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &trayIcon_);
}

void GuiApp::RemoveTrayIcon() {
    Shell_NotifyIconW(NIM_DELETE, &trayIcon_);
    if (font_ != nullptr) {
        DeleteObject(font_);
        font_ = nullptr;
    }
    if (compactFont_ != nullptr) {
        DeleteObject(compactFont_);
        compactFont_ = nullptr;
    }
}

void GuiApp::ShowWindowFromTray() {
    ShowWindow(window_, SW_RESTORE);
    SetWindowPos(window_, HWND_TOP, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    BringWindowToTop(window_);
    SetForegroundWindow(window_);
}

void GuiApp::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"打开控制面板");
    AppendMenuW(menu, MF_STRING | (running_ ? MF_GRAYED : 0), ID_TRAY_START, L"开始均衡");
    AppendMenuW(menu, MF_STRING | (running_ ? 0 : MF_GRAYED), ID_TRAY_STOP, L"停止并恢复");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_GUIDE, L"使用说明");
    AppendMenuW(menu, MF_STRING, ID_TRAY_ABOUT, L"关于");
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出");
    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(window_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
}

LRESULT CALLBACK GuiApp::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    GuiApp* app = reinterpret_cast<GuiApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<GuiApp*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->window_ = hwnd;
    }
    return app != nullptr ? app->HandleMessage(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT GuiApp::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case ID_UI_SCALE:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                const int selectedScale = static_cast<int>(SendMessageW(uiScaleCombo_, CB_GETCURSEL, 0, 0));
                if (selectedScale >= 0) {
                    const int percent = 80 + selectedScale * 10;
                    SetUiScale(percent);
                    SendMessageW(uiScaleCombo_, CB_SETCURSEL,
                        (uiScalePercent_ - 80) / 10, 0);
                    SetStatus(uiScalePercent_ == percent
                        ? std::format(L"界面缩放已调整为 {}%；点击“保存设置”可在下次启动时保留。", percent)
                        : std::format(L"受当前显示器可用空间限制，界面缩放已调整为 {}%；点击“保存设置”可保留。",
                            uiScalePercent_));
                }
            }
            break;
        case ID_REFRESH:
            RefreshTargets();
            RefreshApoPreflightStatus(true);
            ApplyRuntimeSliderChanges();
            break;
        case ID_START: StartNormalization(); break;
        case ID_STOP: StopNormalization(); break;
        case ID_PROBE: ProbeSelectedTarget(); break;
        case ID_APPLY_SETTINGS: ApplySettings(); break;
        case ID_SAVE_SETTINGS: SaveSettingsFile(); break;
        case ID_RESTORE_SETTINGS: RestoreSettingsFile(); break;
        case ID_ADVANCED: SetAdvancedVisibility(!advancedVisible_); break;
        case ID_APO_DEVICE_SELECTOR: ShowApoDeviceSelector(); break;
        case ID_VOICE_BAND_SETTINGS: ShowVoiceBandSettingsDialog(); break;
        case ID_DIAGNOSTICS:
            diagnosticsVisible_ = !diagnosticsVisible_;
            SetWindowTextW(diagnosticsButton_, diagnosticsVisible_ ? L"隐藏诊断" : L"显示诊断");
            if (advancedVisible_) EnsureAdvancedLayoutSpace();
            LayoutControls();
            InvalidateRect(window_, nullptr, TRUE);
            break;
        case ID_AUTOSTART: {
            const bool enabled = SendMessageW(autoStartCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (SetAutoStartEnabled(enabled)) {
                SetStatus(enabled
                    ? L"已设置为 Windows 登录时启动并隐藏到托盘。"
                    : L"已取消 Windows 自动启动。");
            } else {
                SendMessageW(autoStartCheck_, BM_SETCHECK,
                    enabled ? BST_UNCHECKED : BST_CHECKED, 0);
                SetStatus(L"无法更新 Windows 自动启动设置。");
            }
            break;
        }
        case ID_SESSION:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                UpdateSelectedTargetInfo();
            }
            break;
        case ID_OUTPUT_ENDPOINT:
            if (HIWORD(wParam) == CBN_SELCHANGE && !refreshingEndpoints_) {
                RefreshApoPreflightStatus(true);
                ApplyRuntimeSliderChanges();
                RefreshTargets(false);
                UpdateSelectedTargetInfo();
            }
            break;
        case ID_APO_COMPENSATION:
            if (HIWORD(wParam) == BN_CLICKED) {
                if (SendMessageW(apoCompensationCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED &&
                    !ApoPreflightAllowsCompensation()) {
                    SendMessageW(apoCompensationCheck_, BM_SETCHECK, BST_UNCHECKED, 0);
                    ApplyRuntimeSliderChanges();
                    SetStatus(L"当前设备的 APO 效果链未通过只读预检，补偿保持关闭。");
                    break;
                }
                ApplyRuntimeSliderChanges();
                if (SendMessageW(apoCompensationCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    SetStatus(L"该功能需要所选设备已安装并加载本程序 APO，且会增大该设备上的所有声音；安装须有 Windows 信任的签名包和签名管理器。未检测到有效回调时保持 0 dB。");
                }
            }
            break;
        case ID_METRIC:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                UpdateTargetMetricControls();
                const int defaultInterval = ReadTargetMetric() == TargetMetric::MomentaryLufs
                    ? 400 : 200;
                SendMessageW(controlIntervalSlider_, TBM_SETPOS, TRUE, defaultInterval);
                UpdateSliderLabels();
                ApplyRuntimeSliderChanges();
            }
            break;
        case ID_TRAY_OPEN: ShowWindowFromTray(); break;
        case ID_TRAY_START: StartNormalization(); break;
        case ID_TRAY_STOP: StopNormalization(); break;
        case ID_TRAY_GUIDE: ShowQuickGuide(); break;
        case ID_TRAY_ABOUT: ShowAbout(); break;
        case ID_TRAY_EXIT: DestroyWindow(window_); break;
        default: break;
        }
        return 0;
    case WM_TIMER:
        if (wParam == TIMER_REFRESH) {
            UpdateUi();
            if (!running_ && !probeRunning_) RefreshTargets(false);
            PollApoManagerResult();
        } else if (wParam == TIMER_QUICK_GUIDE) {
            KillTimer(window_, TIMER_QUICK_GUIDE);
            ShowQuickGuidePrompt();
        }
        return 0;
    case WM_APP_STATE:
        UpdateUi();
        return 0;
    case WM_APP_TRAY:
        if (lParam == WM_LBUTTONDBLCLK) ShowWindowFromTray();
        if (lParam == WM_RBUTTONUP) ShowTrayMenu();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* minMaxInfo = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT workArea{};
        const int workWidth = GetWindowWorkArea(&workArea)
            ? workArea.right - workArea.left : Scale(kWindowWidth);
        const int workHeight = GetWindowWorkArea(&workArea)
            ? workArea.bottom - workArea.top : Scale(kWindowHeight);
        const int requestedWidth = Scale(440);
        const int logicalWorkWidth = Logical(workWidth);
        const int extraLayoutHeight = (logicalWorkWidth < 762 ? 38 : 0) +
            (NeedsSeparateOutputEndpointRow(logicalWorkWidth) ? 38 : 0) +
            (NeedsSeparateApoStatusRow(logicalWorkWidth) ? 38 : 0);
        const int requestedHeight = advancedVisible_
            ? Scale((diagnosticsVisible_ ? 688 : 638) + extraLayoutHeight +
                (quickGuideVisible_ ? 24 : 0))
            : Scale(kWindowHeight);
        minMaxInfo->ptMinTrackSize.x = std::min(requestedWidth, workWidth);
        minMaxInfo->ptMinTrackSize.y = std::min(requestedHeight, workHeight);
        return 0;
    }
    case WM_WINDOWPOSCHANGING:
        ConstrainWindowPosition(reinterpret_cast<WINDOWPOS*>(lParam));
        return DefWindowProcW(window_, message, wParam, lParam);
    case WM_DPICHANGED: {
        dpi_ = LOWORD(wParam);
        RecreateFonts();
        ApplyFontsToControls();
        const auto* suggestedRect = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window_, nullptr,
            suggestedRect->left, suggestedRect->top,
            suggestedRect->right - suggestedRect->left,
            suggestedRect->bottom - suggestedRect->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutControls();
        return 0;
    }
    case WM_HSCROLL:
        if (reinterpret_cast<HWND>(lParam) == systemVolumeSlider_ ||
            reinterpret_cast<HWND>(lParam) == sessionVolumeSlider_) {
            ApplyVolumeSliderChanges(reinterpret_cast<HWND>(lParam));
        }
        if (reinterpret_cast<HWND>(lParam) == targetSlider_ ||
            reinterpret_cast<HWND>(lParam) == correctionSpeedSlider_ ||
            reinterpret_cast<HWND>(lParam) == maxCorrectionSlider_ ||
            reinterpret_cast<HWND>(lParam) == controlIntervalSlider_ ||
            reinterpret_cast<HWND>(lParam) == apoGainLimitSlider_) {
            ApplyRuntimeSliderChanges();
        }
        if (reinterpret_cast<HWND>(lParam) == targetSlider_ ||
            reinterpret_cast<HWND>(lParam) == systemVolumeSlider_ ||
            reinterpret_cast<HWND>(lParam) == sessionVolumeSlider_ ||
            reinterpret_cast<HWND>(lParam) == correctionSpeedSlider_ ||
            reinterpret_cast<HWND>(lParam) == maxCorrectionSlider_ ||
            reinterpret_cast<HWND>(lParam) == controlIntervalSlider_ ||
            reinterpret_cast<HWND>(lParam) == apoGainLimitSlider_) {
            UpdateSliderLabels();
            RECT visualizationRect{
                visualizationLeft_, visualizationTop_,
                visualizationRight_, visualizationBottom_};
            InvalidateRect(window_, &visualizationRect, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC hdc = BeginPaint(window_, &paint);
        DrawVisualization(hdc);
        EndPaint(window_, &paint);
        return 0;
    }
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            ShowWindow(window_, SW_HIDE);
        } else {
            RECT visibleWorkArea{};
            RECT visibleWindowRect{};
            if (!IsZoomed(window_) && GetWindowWorkArea(&visibleWorkArea) &&
                GetWindowRect(window_, &visibleWindowRect)) {
                const int workWidth = visibleWorkArea.right - visibleWorkArea.left;
                const int workHeight = visibleWorkArea.bottom - visibleWorkArea.top;
                const int width = std::min(static_cast<int>(visibleWindowRect.right - visibleWindowRect.left),
                    workWidth);
                const int height = std::min(static_cast<int>(visibleWindowRect.bottom - visibleWindowRect.top),
                    workHeight);
                const int x = std::clamp(static_cast<int>(visibleWindowRect.left),
                    static_cast<int>(visibleWorkArea.left),
                    static_cast<int>(visibleWorkArea.right) - width);
                const int y = std::clamp(static_cast<int>(visibleWindowRect.top),
                    static_cast<int>(visibleWorkArea.top),
                    static_cast<int>(visibleWorkArea.bottom) - height);
                if (x != visibleWindowRect.left || y != visibleWindowRect.top ||
                    width != visibleWindowRect.right - visibleWindowRect.left ||
                    height != visibleWindowRect.bottom - visibleWindowRect.top) {
                    SetWindowPos(window_, nullptr, x, y, width, height,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                    return 0;
                }
            }
            if (advancedVisible_) {
                RECT client{};
                GetClientRect(window_, &client);
                const int clientWidth = Logical(client.right - client.left);
                const int clientHeight = Logical(client.bottom - client.top);
                const int extraLayoutHeight = (clientWidth < 762 ? 38 : 0) +
                    (NeedsSeparateOutputEndpointRow(clientWidth) ? 38 : 0) +
                    (NeedsSeparateApoStatusRow(clientWidth) ? 38 : 0);
                const int requiredHeight = (clientWidth < 762
                    ? (diagnosticsVisible_ ? 648 : 600)
                    : (diagnosticsVisible_ ? 616 : 568)) + extraLayoutHeight +
                    (quickGuideVisible_ ? 24 : 0);
                if (clientHeight < requiredHeight) {
                    RECT workArea{};
                    RECT windowRect{};
                    if (GetWindowWorkArea(&workArea) && GetWindowRect(window_, &windowRect)) {
                        const int minimumOuterHeight = Scale((clientWidth < 762
                            ? (diagnosticsVisible_ ? 688 : 638)
                            : (diagnosticsVisible_ ? 658 : 608)) +
                            extraLayoutHeight +
                            (quickGuideVisible_ ? 24 : 0));
                        const int workHeight = workArea.bottom - workArea.top;
                        const int currentHeight = windowRect.bottom - windowRect.top;
                        if (workHeight >= minimumOuterHeight && currentHeight < minimumOuterHeight) {
                            const int targetY = std::clamp(static_cast<int>(windowRect.top),
                                static_cast<int>(workArea.top),
                                static_cast<int>(workArea.bottom) - minimumOuterHeight);
                            SetWindowPos(window_, nullptr, windowRect.left, targetY,
                                windowRect.right - windowRect.left, minimumOuterHeight,
                                SWP_NOZORDER | SWP_NOACTIVATE);
                            return 0;
                        }
                    }
                    SetAdvancedVisibility(false);
                    SetStatus(L"可用空间不足，已自动收起高级设置以避免控件遮挡。");
                    return 0;
                }
            }
            LayoutControls();
        }
        return 0;
    case WM_WINDOWPOSCHANGED: {
        const LRESULT result = DefWindowProcW(window_, message, wParam, lParam);
        RECT workArea{};
        RECT windowRect{};
        if (!IsIconic(window_) && !IsZoomed(window_) &&
            GetWindowWorkArea(&workArea) && GetWindowRect(window_, &windowRect)) {
            const int workWidth = workArea.right - workArea.left;
            const int workHeight = workArea.bottom - workArea.top;
            const int width = std::min(static_cast<int>(windowRect.right - windowRect.left), workWidth);
            const int height = std::min(static_cast<int>(windowRect.bottom - windowRect.top), workHeight);
            const int x = std::clamp(static_cast<int>(windowRect.left),
                static_cast<int>(workArea.left), static_cast<int>(workArea.right) - width);
            const int y = std::clamp(static_cast<int>(windowRect.top),
                static_cast<int>(workArea.top), static_cast<int>(workArea.bottom) - height);
            if (x != windowRect.left || y != windowRect.top ||
                width != windowRect.right - windowRect.left ||
                height != windowRect.bottom - windowRect.top) {
                SetWindowPos(window_, nullptr, x, y, width, height,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                return result;
            }
        }
        if (!IsIconic(window_)) {
            if (advancedVisible_) {
                RECT client{};
                GetClientRect(window_, &client);
                const int clientWidth = Logical(client.right - client.left);
                const int clientHeight = Logical(client.bottom - client.top);
                const int extraLayoutHeight = (clientWidth < 762 ? 38 : 0) +
                    (NeedsSeparateOutputEndpointRow(clientWidth) ? 38 : 0) +
                    (NeedsSeparateApoStatusRow(clientWidth) ? 38 : 0);
                const int requiredClientHeight = (clientWidth < 762
                    ? (diagnosticsVisible_ ? 648 : 600)
                    : (diagnosticsVisible_ ? 616 : 568)) + extraLayoutHeight +
                    (quickGuideVisible_ ? 24 : 0);
                if (clientHeight < requiredClientHeight) {
                    RECT availableArea{};
                    RECT currentRect{};
                    const int desiredOuterHeight = Scale((clientWidth < 762
                        ? (diagnosticsVisible_ ? 688 : 638)
                        : (diagnosticsVisible_ ? 658 : 608)) + extraLayoutHeight +
                        (quickGuideVisible_ ? 24 : 0));
                    if (GetWindowWorkArea(&availableArea) && GetWindowRect(window_, &currentRect) &&
                        availableArea.bottom - availableArea.top >= desiredOuterHeight) {
                        const int top = std::clamp(static_cast<int>(currentRect.top),
                            static_cast<int>(availableArea.top),
                            static_cast<int>(availableArea.bottom) - desiredOuterHeight);
                        if (currentRect.bottom - currentRect.top < desiredOuterHeight ||
                            currentRect.top != top) {
                            SetWindowPos(window_, nullptr, currentRect.left, top,
                                currentRect.right - currentRect.left, desiredOuterHeight,
                                SWP_NOZORDER | SWP_NOACTIVATE);
                            return result;
                        }
                    }
                    SetAdvancedVisibility(false);
                    SetStatus(L"可用空间不足，已自动收起高级设置以避免控件遮挡。");
                    return result;
                }
            }
            LayoutControls();
        }
        return result;
    }
    case WM_CLOSE:
        ShowWindow(window_, SW_HIDE);
        return 0;
    case WM_DESTROY:
        SaveSettingsSnapshot();
        KillTimer(window_, TIMER_REFRESH);
        StopNormalization();
        KillTimer(window_, TIMER_QUICK_GUIDE);
        StopProbe();
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window_, message, wParam, lParam);
    }
}

int GuiApp::Run() {
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

}  // namespace

int WINAPI wWinMain(
    _In_ HINSTANCE instance,
    _In_opt_ HINSTANCE,
    _In_ PWSTR commandLine,
    _In_ int) {
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDPIAware();
    }
    HANDLE singleInstanceMutex = CreateMutexW(
        nullptr, TRUE, kSingleInstanceMutexName);
    if (singleInstanceMutex == nullptr) {
        MessageBoxW(nullptr, L"无法创建单实例锁。", L"Meeting Audio Normalizer",
            MB_OK | MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existingWindow = FindWindowW(kWindowClassName, nullptr);
        if (existingWindow != nullptr) {
            ShowWindow(existingWindow, SW_RESTORE);
            SetForegroundWindow(existingWindow);
        }
        CloseHandle(singleInstanceMutex);
        return 0;
    }

    const HRESULT comResult = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(comResult)) {
        MessageBoxW(nullptr, L"无法初始化 Windows 音频组件。", L"Meeting Audio Normalizer", MB_OK | MB_ICONERROR);
        CloseHandle(singleInstanceMutex);
        return 1;
    }
    const bool startHidden = commandLine != nullptr &&
        std::wstring_view(commandLine) == L"--startup";
    GuiApp app(instance, startHidden);
    const bool created = app.Create();
    const int result = created ? app.Run() : 1;
    RoUninitialize();
    CloseHandle(singleInstanceMutex);
    return result;
}
