#include "meeting_audio/feedback_controller.h"
#include "meeting_audio/loopback_capture.h"
#include "meeting_audio/normalization_engine.h"
#include "meeting_audio/session_manager.h"

#include <Windows.h>
#include <endpointvolume.h>
#include <roapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <csignal>
#include <format>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace {

using meeting_audio::AudioSessionInfo;
using meeting_audio::FeedbackController;
using meeting_audio::FeedbackControllerConfig;
using meeting_audio::LoopbackCapture;
using meeting_audio::NormalizationEngine;
using meeting_audio::SessionVolumeObservation;
using meeting_audio::SessionManager;

volatile std::sig_atomic_t g_stopRequested = 0;

BOOL WINAPI ConsoleControlHandler(DWORD controlType) {
    switch (controlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
        g_stopRequested = 1;
        return TRUE;
    default:
        return FALSE;
    }
}

void PrintUsage() {
    std::wcout
        << L"Meeting Audio Normalizer - Phase 1 prototype\n\n"
        << L"Commands:\n"
        << L"  sessions\n"
        << L"      List render audio sessions on the default device.\n"
        << L"  sessions-all\n"
        << L"      Show all active render devices and their session peak meters.\n"
        << L"  monitor [seconds]\n"
        << L"      Print RMS and peak levels from default-device loopback.\n"
        << L"  monitor-process <pid> [seconds]\n"
        << L"      Print RMS and peak levels from one process and its child processes.\n"
        << L"  set-session-volume <index> <percent>\n"
        << L"      Set one listed session to a scalar volume from 0 to 100.\n\n"
        << L"  set-process-volume <pid> <percent>\n"
        << L"      Set all current sessions for one process to a scalar volume.\n"
        << L"  normalize-process <pid> [seconds] [target-dbfs]\n"
        << L"      Gradually normalize one process session and restore its original volume.\n"
        << L"  self-test\n"
        << L"      Run deterministic controller checks without requiring an audio device.\n";
}

bool TryParseInteger(const wchar_t* value, long* result) {
    if (value == nullptr || result == nullptr || *value == L'\0') {
        return false;
    }

    wchar_t* end = nullptr;
    const long parsed = std::wcstol(value, &end, 10);
    if (end == value || *end != L'\0') {
        return false;
    }

    *result = parsed;
    return true;
}

bool TryParseFloat(const wchar_t* value, float* result) {
    if (value == nullptr || result == nullptr || *value == L'\0') {
        return false;
    }

    wchar_t* end = nullptr;
    const float parsed = std::wcstof(value, &end);
    if (end == value || *end != L'\0' || !std::isfinite(parsed)) {
        return false;
    }

    *result = parsed;
    return true;
}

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

    void Add(const meeting_audio::AudioStats& stats) {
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

    meeting_audio::AudioStats Finish() const {
        meeting_audio::AudioStats result;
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

meeting_audio::AudioStats MakeSelfTestStats(float rmsDbfs, bool silent = false) {
    meeting_audio::AudioStats stats;
    stats.rmsDbfs = rmsDbfs;
    stats.peakDbfs = rmsDbfs;
    stats.frames = 480;
    stats.silent = silent;
    return stats;
}

bool RunSelfTest() {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();

    FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 0.5f;
    config.maxAttenuationStepDbPerUpdate = 0.5f;
    config.externalHoldDuration = std::chrono::milliseconds(500);
    FeedbackController controller(config);
    controller.Reset(0.1f);

    float lastCorrection = controller.correctionDb();
    for (int index = 0; index < 20; ++index) {
        const auto update = controller.Update(
            MakeSelfTestStats(-40.0f),
            start + std::chrono::milliseconds(index * 100));
        if (update.correctionDb < lastCorrection ||
            update.correctionDb - lastCorrection > 0.5001f) {
            std::wcerr << L"self-test failed: slew limit\n";
            return false;
        }
        lastCorrection = update.correctionDb;
        controller.AcknowledgeVolumeSet(update.sessionScalar);
    }
    if (std::abs(controller.correctionDb() - 10.0f) > 0.001f) {
        std::wcerr << L"self-test failed: proportional convergence\n";
        return false;
    }

    const auto deadZone = controller.Update(
        MakeSelfTestStats(-20.5f),
        start + std::chrono::seconds(3));
    if (!deadZone.held || std::abs(deadZone.correctionDb - 10.0f) > 0.001f) {
        std::wcerr << L"self-test failed: dead zone\n";
        return false;
    }

    const auto silent = controller.Update(
        MakeSelfTestStats(-96.0f, true),
        start + std::chrono::seconds(4));
    if (!silent.held || std::abs(silent.correctionDb - 10.0f) > 0.001f) {
        std::wcerr << L"self-test failed: silence freeze\n";
        return false;
    }

    controller.NotifyExternalVolumeChange(
        0.25f,
        start + std::chrono::seconds(5));
    const auto held = controller.Update(
        MakeSelfTestStats(-40.0f),
        start + std::chrono::milliseconds(5400));
    if (!held.held || std::abs(held.correctionDb) > 0.001f) {
        std::wcerr << L"self-test failed: external hold\n";
        return false;
    }

    const auto resumed = controller.Update(
        MakeSelfTestStats(-40.0f),
        start + std::chrono::milliseconds(5600));
    if (resumed.held || std::abs(resumed.correctionDb - 0.5f) > 0.001f) {
        std::wcerr << L"self-test failed: external hold release\n";
        return false;
    }

    NormalizationEngine engine(config);
    std::vector<SessionVolumeObservation> sessions = {
        {L"self-test-a", 0.4f, true},
        {L"self-test-b", 0.8f, false},
    };
    std::wstring engineError;
    if (!engine.Start(sessions, &engineError)) {
        std::wcerr << L"self-test failed: engine start: " << engineError << L"\n";
        return false;
    }

    meeting_audio::NormalizationStep engineStep;
    const bool firstProcessResult = engine.Process(
            MakeSelfTestStats(-40.0f),
            sessions,
            start,
            &engineStep,
            &engineError);
    if (!firstProcessResult || engineStep.commands.size() != sessions.size()) {
        std::wcerr << std::format(
            L"self-test failed: multi-session commands (commands={}, expected={}, error={})\n",
            engineStep.commands.size(),
            sessions.size(),
            engineError);
        return false;
    }
    for (const auto& command : engineStep.commands) {
        for (auto& session : sessions) {
            if (session.instanceId == command.instanceId) {
                session.scalar = command.scalar;
            }
        }
    }

    sessions[1].scalar = 0.2f;
    if (!engine.Process(
            MakeSelfTestStats(-40.0f),
            sessions,
            start + std::chrono::milliseconds(100),
            &engineStep,
            &engineError) ||
        !engineStep.externalChangeDetected || !engineStep.feedback.held ||
        engine.restoreValues().size() != 2 ||
        std::abs(engine.restoreValues()[0].scalar - 0.4f) > 0.001f ||
        std::abs(engine.restoreValues()[1].scalar - 0.8f) > 0.001f) {
        std::wcerr << L"self-test failed: multi-session baseline and restore\n";
        return false;
    }

    std::wcout << L"self-test passed: controller and multi-session engine "
                  L"convergence, dead zone, silence freeze, slew limit, "
                  L"external hold, and restore snapshot.\n";
    return true;
}

void PrintSession(std::size_t index, const AudioSessionInfo& session) {
    std::wcout
        << std::format(
            L"[{}] pid={} state={} volume={:.1f}% muted={}\n"
            L"    name: {}\n"
            L"    path: {}\n",
            index,
            session.processId,
            meeting_audio::ToString(session.state),
            session.volumeScalar * 100.0f,
            session.muted ? L"yes" : L"no",
            session.displayName,
            session.processPath);
}

int ListSessions() {
    SessionManager manager;
    std::wstring error;
    if (!manager.Refresh(&error)) {
        std::wcerr << L"Unable to enumerate sessions: " << error << L"\n";
        return 1;
    }

    if (manager.sessions().empty()) {
        std::wcout << L"No audio sessions found on the default render device.\n";
        return 0;
    }

    for (const auto& session : manager.sessions()) {
        PrintSession(session.index, session);
    }
    return 0;
}

int ListAllSessions() {
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        std::wcerr << std::format(L"Device enumeration failed: 0x{:08X}\n", static_cast<unsigned long>(hr));
        return 1;
    }

    Microsoft::WRL::ComPtr<IMMDevice> defaultDevice;
    enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defaultDevice);
    LPWSTR defaultId = nullptr;
    if (defaultDevice != nullptr) {
        defaultDevice->GetId(&defaultId);
    }

    Microsoft::WRL::ComPtr<IMMDeviceCollection> devices;
    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices);
    if (FAILED(hr)) {
        if (defaultId != nullptr) {
            CoTaskMemFree(defaultId);
        }
        std::wcerr << std::format(L"Render device enumeration failed: 0x{:08X}\n", static_cast<unsigned long>(hr));
        return 1;
    }

    UINT deviceCount = 0;
    devices->GetCount(&deviceCount);
    for (UINT deviceIndex = 0; deviceIndex < deviceCount; ++deviceIndex) {
        Microsoft::WRL::ComPtr<IMMDevice> device;
        if (FAILED(devices->Item(deviceIndex, &device))) {
            continue;
        }
        LPWSTR deviceId = nullptr;
        device->GetId(&deviceId);
        std::wcout << std::format(
            L"Device {}: {}{}\n", deviceIndex,
            deviceId != nullptr ? deviceId : L"<unknown>",
            deviceId != nullptr && defaultId != nullptr &&
                wcscmp(deviceId, defaultId) == 0
                ? L" [default console]" : L"");

        Microsoft::WRL::ComPtr<IAudioSessionManager2> manager;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL,
                nullptr, reinterpret_cast<void**>(manager.GetAddressOf())))) {
            Microsoft::WRL::ComPtr<IAudioSessionEnumerator> sessions;
            if (SUCCEEDED(manager->GetSessionEnumerator(&sessions))) {
                int sessionCount = 0;
                sessions->GetCount(&sessionCount);
                for (int i = 0; i < sessionCount; ++i) {
                    Microsoft::WRL::ComPtr<IAudioSessionControl> control;
                    Microsoft::WRL::ComPtr<IAudioSessionControl2> control2;
                    if (FAILED(sessions->GetSession(i, &control)) ||
                        FAILED(control.As(&control2))) {
                        continue;
                    }
                    DWORD processId = 0;
                    AudioSessionState state = AudioSessionStateInactive;
                    control2->GetProcessId(&processId);
                    control2->GetState(&state);
                    Microsoft::WRL::ComPtr<IAudioMeterInformation> meter;
                    float peak = -1.0f;
                    if (SUCCEEDED(control.As(&meter))) {
                        meter->GetPeakValue(&peak);
                    }
                    std::wcout << std::format(
                        L"  pid={} state={} peak={:.4f}\n",
                        processId, meeting_audio::ToString(state), peak);
                }
            }
        }
        if (deviceId != nullptr) {
            CoTaskMemFree(deviceId);
        }
    }
    if (defaultId != nullptr) {
        CoTaskMemFree(defaultId);
    }
    return 0;
}

int RunMonitor(
    LoopbackCapture& capture,
    int durationSeconds,
    const std::wstring& sourceDescription) {
    if (durationSeconds <= 0 || durationSeconds > 3600) {
        std::wcerr << L"Duration must be between 1 and 3600 seconds.\n";
        return 1;
    }

    std::wstring error;
    if (!capture.Start(&error)) {
        std::wcerr << L"Unable to start loopback capture: " << error << L"\n";
        return 1;
    }

    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::seconds(durationSeconds);
    auto nextDisplay = std::chrono::steady_clock::now();
    meeting_audio::AudioStats latest;

    std::wcout << L"Monitoring " << sourceDescription << L" for "
               << durationSeconds << L" seconds...\n";

    while (g_stopRequested == 0 && std::chrono::steady_clock::now() < deadline) {
        bool hadPacket = false;
        if (!capture.ReadNext(&latest, &hadPacket, &error)) {
            std::wcerr << L"Loopback read failed: " << error << L"\n";
            capture.Stop();
            return 1;
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= nextDisplay) {
            std::wcout << std::format(
                L"rms={:7.2f} dBFS  peak={:7.2f} dBFS  momentary={:7.2f} LUFS  short={:7.2f} LUFS  frames={}  packet={}\n",
                latest.rmsDbfs,
                latest.peakDbfs,
                latest.momentaryLufsValid ? latest.momentaryLufs : -96.0f,
                latest.shortTermLufsValid ? latest.shortTermLufs : -96.0f,
                latest.frames,
                hadPacket ? L"yes" : L"no");
            nextDisplay = now + std::chrono::milliseconds(200);
        }

        if (!hadPacket) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    capture.Stop();
    return 0;
}

int Monitor(int durationSeconds) {
    LoopbackCapture capture;
    std::wstring error;
    if (!capture.Initialize(&error)) {
        std::wcerr << L"Unable to initialize loopback capture: " << error << L"\n";
        return 1;
    }
    return RunMonitor(capture, durationSeconds, L"default render-device loopback");
}

int MonitorProcess(DWORD processId, int durationSeconds) {
    LoopbackCapture capture;
    std::wstring error;
    if (!capture.InitializeForProcess(processId, &error)) {
        std::wcerr << L"Unable to initialize process loopback capture: " << error << L"\n";
        return 1;
    }
    return RunMonitor(
        capture,
        durationSeconds,
        std::format(L"process {} loopback", processId));
}

int NormalizeProcess(
    DWORD processId,
    int durationSeconds,
    float targetDbfs) {
    g_stopRequested = 0;
    if (durationSeconds <= 0 || durationSeconds > 3600) {
        std::wcerr << L"Duration must be between 1 and 3600 seconds.\n";
        return 1;
    }
    if (targetDbfs < -96.0f || targetDbfs > 0.0f) {
        std::wcerr << L"Target dBFS must be between -96 and 0.\n";
        return 1;
    }

    SessionManager manager;
    std::wstring error;
    if (!manager.Refresh(&error)) {
        std::wcerr << L"Unable to enumerate sessions: " << error << L"\n";
        return 1;
    }

    std::vector<AudioSessionInfo> originalSessions;
    if (!manager.GetSessionVolumesByProcessId(
            processId,
            &originalSessions,
            &error)) {
        std::wcerr << L"Unable to find target session: " << error << L"\n";
        return 1;
    }

    std::vector<SessionVolumeObservation> initialObservations;
    initialObservations.reserve(originalSessions.size());
    for (const auto& session : originalSessions) {
        initialObservations.push_back({
            session.sessionInstanceId,
            session.volumeScalar,
            session.state == AudioSessionStateActive});
    }

    LoopbackCapture capture;
    if (!capture.InitializeForProcess(processId, &error)) {
        std::wcerr << L"Unable to initialize process loopback capture: "
                   << error << L"\n";
        return 1;
    }
    if (!capture.Start(&error)) {
        std::wcerr << L"Unable to start process loopback capture: "
                   << error << L"\n";
        return 1;
    }

    FeedbackControllerConfig config;
    config.targetDbfs = targetDbfs;
    NormalizationEngine engine(config);
    if (!engine.Start(initialObservations, &error)) {
        std::wcerr << L"Unable to start normalization engine: " << error << L"\n";
        return 1;
    }

    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::seconds(durationSeconds);
    auto nextControl = std::chrono::steady_clock::now();
    auto nextDisplay = nextControl;
    AudioStatsAccumulator statsWindow;
    meeting_audio::NormalizationStep latestStep;
    int result = 0;

    std::wcout << std::format(
        L"Normalizing process {} for {} seconds, target={:.1f} dBFS...\n",
        processId,
        durationSeconds,
        targetDbfs);

    while (std::chrono::steady_clock::now() < deadline) {
        meeting_audio::AudioStats packetStats;
        bool hadPacket = false;
        if (!capture.ReadNext(&packetStats, &hadPacket, &error)) {
            std::wcerr << L"Process loopback read failed: " << error << L"\n";
            result = 1;
            break;
        }
        if (hadPacket) {
            statsWindow.Add(packetStats);
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= nextControl) {
            std::vector<AudioSessionInfo> currentSessions;
            if (!manager.GetSessionVolumesByProcessId(
                    processId,
                    &currentSessions,
                    &error)) {
                std::wcerr << L"Target session disappeared: " << error << L"\n";
                result = 1;
                break;
            }

            const auto measurement = statsWindow.Finish();
            statsWindow.Reset();
            std::vector<SessionVolumeObservation> observations;
            observations.reserve(currentSessions.size());
            for (const auto& session : currentSessions) {
                observations.push_back({
                    session.sessionInstanceId,
                    session.volumeScalar,
                    session.state == AudioSessionStateActive});
            }

            if (!engine.Process(
                    measurement,
                    observations,
                    now,
                    &latestStep,
                    &error)) {
                std::wcerr << L"Normalization engine failed: " << error << L"\n";
                result = 1;
                break;
            }

            for (const auto& command : latestStep.commands) {
                if (!manager.SetSessionVolumeByInstanceId(
                        command.instanceId,
                        command.scalar,
                        &error)) {
                    std::wcerr << L"Unable to set target session volume: "
                               << error << L"\n";
                    result = 1;
                    break;
                }
            }
            if (result != 0) {
                break;
            }

            if (now >= nextDisplay) {
                std::wcout << std::format(
                    L"rms={:7.2f} dBFS  momentary={:7.2f} LUFS  short={:7.2f} LUFS  target={:7.2f}  correction={:7.2f} dB  "
                    L"volume={:6.1f}%  state={}{}\n",
                    latestStep.feedback.measuredDbfs,
                    measurement.momentaryLufsValid ? measurement.momentaryLufs : -96.0f,
                    measurement.shortTermLufsValid ? measurement.shortTermLufs : -96.0f,
                    targetDbfs,
                    latestStep.feedback.correctionDb,
                    latestStep.feedback.sessionScalar * 100.0f,
                    latestStep.feedback.silent ? L"silent" :
                        (latestStep.feedback.held ? L"hold" : L"active"),
                    latestStep.externalChangeDetected
                        ? L" external-volume-change"
                        : L"");
                nextDisplay = now + std::chrono::milliseconds(200);
            }

            nextControl = now + std::chrono::milliseconds(100);
        }

        if (!hadPacket) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    capture.Stop();
    bool restored = true;
    for (const auto& session : engine.restoreValues()) {
        std::wstring restoreError;
        if (!manager.SetSessionVolumeByInstanceId(
                session.instanceId,
                session.scalar,
                &restoreError)) {
            std::wcerr << L"Unable to restore session "
                       << session.instanceId << L": "
                       << restoreError << L"\n";
            restored = false;
        }
    }
    if (g_stopRequested != 0) {
        std::wcout << L"Stop requested; original session volume restored.\n";
    } else if (restored) {
        std::wcout << L"Original session volume restored.\n";
    } else {
        result = 1;
    }
    return result;
}

int SetSessionVolume(int argc, wchar_t* argv[]) {
    if (argc != 4) {
        std::wcerr << L"Usage: set-session-volume <index> <percent>\n";
        return 1;
    }

    long index = 0;
    long percent = 0;
    if (!TryParseInteger(argv[2], &index) || !TryParseInteger(argv[3], &percent) ||
        index < 0 || percent < 0 || percent > 100) {
        std::wcerr << L"Index must be non-negative and percent must be between 0 and 100.\n";
        return 1;
    }

    SessionManager manager;
    std::wstring error;
    if (!manager.Refresh(&error)) {
        std::wcerr << L"Unable to enumerate sessions: " << error << L"\n";
        return 1;
    }

    if (!manager.SetSessionVolume(
            static_cast<std::size_t>(index),
            static_cast<float>(percent) / 100.0f,
            &error)) {
        std::wcerr << L"Unable to set session volume: " << error << L"\n";
        return 1;
    }

    std::wcout << L"Session volume updated.\n";
    return 0;
}

int SetProcessVolume(int argc, wchar_t* argv[]) {
    if (argc != 4) {
        std::wcerr << L"Usage: set-process-volume <pid> <percent>\n";
        return 1;
    }

    long processId = 0;
    long percent = 0;
    if (!TryParseInteger(argv[2], &processId) ||
        !TryParseInteger(argv[3], &percent) ||
        processId <= 0 || percent < 0 || percent > 100) {
        std::wcerr << L"PID must be positive and percent must be between 0 and 100.\n";
        return 1;
    }

    SessionManager manager;
    std::wstring error;
    if (!manager.Refresh(&error)) {
        std::wcerr << L"Unable to enumerate sessions: " << error << L"\n";
        return 1;
    }
    if (!manager.SetSessionVolumeByProcessId(
            static_cast<DWORD>(processId),
            static_cast<float>(percent) / 100.0f,
            &error)) {
        std::wcerr << L"Unable to set process volume: " << error << L"\n";
        return 1;
    }

    std::wcout << L"Process session volume updated.\n";
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (!SetConsoleCtrlHandler(ConsoleControlHandler, TRUE)) {
        std::wcerr << L"Unable to install console control handler.\n";
        return 1;
    }

    // The deterministic self-test only exercises pure controller/engine code.
    // Keep it independent from the Windows Runtime apartment so its result is
    // not affected by COM teardown on machines with unusual audio components.
    if (argc == 2 && _wcsicmp(argv[1], L"self-test") == 0) {
        return RunSelfTest() ? 0 : 1;
    }

    const HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(hr)) {
        std::wcerr << std::format(
            L"COM initialization failed: HRESULT 0x{:08X}\n",
            static_cast<unsigned long>(hr));
        return 1;
    }

    int result = 0;
    if (argc <= 1) {
        PrintUsage();
    } else if (_wcsicmp(argv[1], L"sessions") == 0) {
        result = ListSessions();
    } else if (_wcsicmp(argv[1], L"sessions-all") == 0) {
        result = ListAllSessions();
    } else if (_wcsicmp(argv[1], L"monitor") == 0) {
        long seconds = 10;
        if (argc == 3 && !TryParseInteger(argv[2], &seconds)) {
            std::wcerr << L"Duration must be an integer.\n";
            result = 1;
        } else if (argc > 3) {
            std::wcerr << L"Usage: monitor [seconds]\n";
            result = 1;
        } else if (result == 0) {
            result = Monitor(static_cast<int>(seconds));
        }
    } else if (_wcsicmp(argv[1], L"monitor-process") == 0) {
        if (argc < 3 || argc > 4) {
            std::wcerr << L"Usage: monitor-process <pid> [seconds]\n";
            result = 1;
        } else {
            long processId = 0;
            long seconds = 10;
            if (!TryParseInteger(argv[2], &processId) || processId <= 0 ||
                (argc == 4 && !TryParseInteger(argv[3], &seconds))) {
                std::wcerr << L"PID and duration must be positive integers.\n";
                result = 1;
            } else {
                result = MonitorProcess(
                    static_cast<DWORD>(processId),
                    static_cast<int>(seconds));
            }
        }
    } else if (_wcsicmp(argv[1], L"normalize-process") == 0) {
        if (argc < 3 || argc > 5) {
            std::wcerr << L"Usage: normalize-process <pid> [seconds] [target-dbfs]\n";
            result = 1;
        } else {
            long processId = 0;
            long seconds = 30;
            float targetDbfs = -20.0f;
            const bool validProcessId =
                TryParseInteger(argv[2], &processId) && processId > 0;
            const bool validSeconds =
                argc < 4 || (TryParseInteger(argv[3], &seconds) && seconds > 0);
            const bool validTarget =
                argc < 5 || (TryParseFloat(argv[4], &targetDbfs) &&
                    targetDbfs >= -96.0f && targetDbfs <= 0.0f);
            if (!validProcessId || !validSeconds || !validTarget) {
                std::wcerr << L"PID, duration, and target dBFS are invalid.\n";
                result = 1;
            } else {
                result = NormalizeProcess(
                    static_cast<DWORD>(processId),
                    static_cast<int>(seconds),
                    targetDbfs);
            }
        }
    } else if (_wcsicmp(argv[1], L"self-test") == 0) {
        std::wcerr << L"Usage: self-test\n";
        result = 1;
    } else if (_wcsicmp(argv[1], L"set-session-volume") == 0) {
        result = SetSessionVolume(argc, argv);
    } else if (_wcsicmp(argv[1], L"set-process-volume") == 0) {
        result = SetProcessVolume(argc, argv);
    } else {
        PrintUsage();
        result = 1;
    }

    RoUninitialize();
    return result;
}
