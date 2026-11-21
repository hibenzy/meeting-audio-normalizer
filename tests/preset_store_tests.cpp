#include "meeting_audio/preset_store.h"

#include <Windows.h>

#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstdlib>

#ifdef NDEBUG
#undef assert
#define assert(expression) \
    do { \
        if (!(expression)) std::abort(); \
    } while (false)
#endif

int main() {
    wchar_t tempDirectory[MAX_PATH]{};
    assert(GetTempPathW(static_cast<DWORD>(std::size(tempDirectory)), tempDirectory) != 0);
    const auto path = std::filesystem::path(tempDirectory) / L"meeting_audio_normalizer_preset_test.manpreset";
    DeleteFileW(path.c_str());

    meeting_audio::Preset expected;
    expected.systemVolumePercent = 100;
    expected.sessionVolumePercent = 50;
    expected.targetDbfs = -21.5f;
    expected.targetLufs = -17.5f;
    expected.silenceGateDbfs = -65.0f;
    expected.targetMetric = meeting_audio::TargetMetric::MomentaryLufs;
    expected.uiScalePercent = 120;
    expected.correctionSpeedDbPerSecond = 3.5f;
    expected.maxCorrectionMagnitudeDb = 24.0f;
    expected.controlIntervalMs = 175;
    expected.apoCompensationEnabled = true;
    expected.maxApoGainDb = 8.0f;
    expected.outputEndpointId = L"{0.0.0.00000000}.{test-endpoint-id}";
    expected.apoSelectedRenderEndpointIds = {
        L"{0.0.0.00000000}.{playback-one}",
        L"{0.0.0.00000000}.{playback-two}"};
    expected.voiceBand = {true, 800, 5000};
    expected.processPath = L"C:\\Program Files\\Meeting App\\meeting.exe";
    expected.windowX = 120;
    expected.windowY = 80;
    expected.windowWidth = 1024;
    expected.windowHeight = 768;
    expected.windowMaximized = true;
    expected.hasWindowPlacement = true;

    std::wstring error;
    assert(meeting_audio::SavePreset(path.c_str(), expected, &error));
    meeting_audio::Preset actual;
    assert(meeting_audio::LoadPreset(path.c_str(), &actual, &error));
    assert(actual.systemVolumePercent == expected.systemVolumePercent);
    assert(actual.sessionVolumePercent == expected.sessionVolumePercent);
    assert(std::abs(actual.targetDbfs - expected.targetDbfs) < 0.001f);
    assert(std::abs(actual.targetLufs - expected.targetLufs) < 0.001f);
    assert(std::abs(actual.silenceGateDbfs - expected.silenceGateDbfs) < 0.001f);
    assert(actual.targetMetric == expected.targetMetric);
    assert(actual.uiScalePercent == expected.uiScalePercent);
    assert(std::abs(actual.correctionSpeedDbPerSecond - expected.correctionSpeedDbPerSecond) < 0.001f);
    assert(std::abs(actual.maxCorrectionMagnitudeDb - expected.maxCorrectionMagnitudeDb) < 0.001f);
    assert(actual.controlIntervalMs == expected.controlIntervalMs);
    assert(actual.apoCompensationEnabled == expected.apoCompensationEnabled);
    assert(std::abs(actual.maxApoGainDb - expected.maxApoGainDb) < 0.001f);
    assert(actual.outputEndpointId == expected.outputEndpointId);
    assert(actual.apoSelectedRenderEndpointIds == expected.apoSelectedRenderEndpointIds);
    assert(actual.voiceBand.enabled == expected.voiceBand.enabled);
    assert(actual.voiceBand.lowHz == expected.voiceBand.lowHz);
    assert(actual.voiceBand.highHz == expected.voiceBand.highHz);
    assert(actual.processPath == expected.processPath);
    assert(actual.windowX == expected.windowX);
    assert(actual.windowY == expected.windowY);
    assert(actual.windowWidth == expected.windowWidth);
    assert(actual.windowHeight == expected.windowHeight);
    assert(actual.windowMaximized == expected.windowMaximized);
    assert(actual.hasWindowPlacement);

    {
        std::ofstream legacy(path, std::ios::trunc);
        legacy << "version=3\n"
               << "system_volume_percent=80\n"
               << "session_volume_percent=40\n"
               << "target_dbfs=-20\n"
               << "target_lufs=-18\n"
               << "target_metric=rms_dbfs\n";
    }
    meeting_audio::Preset legacyPreset;
    assert(meeting_audio::LoadPreset(path.c_str(), &legacyPreset, &error));
    assert(std::abs(legacyPreset.correctionSpeedDbPerSecond - 9.0f) < 0.001f);
    assert(std::abs(legacyPreset.maxCorrectionMagnitudeDb - 36.0f) < 0.001f);
    assert(legacyPreset.controlIntervalMs == 200);
    assert(!legacyPreset.apoCompensationEnabled);
    assert(std::abs(legacyPreset.maxApoGainDb - 6.0f) < 0.001f);
    assert(legacyPreset.outputEndpointId.empty());
    assert(legacyPreset.apoSelectedRenderEndpointIds.empty());
    assert(std::abs(legacyPreset.silenceGateDbfs - (-72.0f)) < 0.001f);
    assert(legacyPreset.uiScalePercent == 100);
    assert(!legacyPreset.voiceBand.enabled);
    assert(legacyPreset.voiceBand.lowHz == 1000);
    assert(legacyPreset.voiceBand.highHz == 4000);
    assert(!legacyPreset.hasWindowPlacement);

    {
        std::ofstream invalid(path, std::ios::trunc);
        invalid << "silence_gate_dbfs=-20\n";
    }
    meeting_audio::Preset invalidPreset;
    assert(!meeting_audio::LoadPreset(path.c_str(), &invalidPreset, &error));

    {
        std::ofstream invalidApoGain(path, std::ios::trunc);
        invalidApoGain << "max_apo_gain_db=13\n";
    }
    assert(!meeting_audio::LoadPreset(path.c_str(), &invalidPreset, &error));

    {
        std::ofstream invalidApoFlag(path, std::ios::trunc);
        invalidApoFlag << "apo_compensation_enabled=2\n";
    }
    assert(!meeting_audio::LoadPreset(path.c_str(), &invalidPreset, &error));

    {
        std::ofstream invalidBand(path, std::ios::trunc);
        invalidBand << "voice_band_enabled=1\n"
                    << "voice_band_low_hz=4000\n"
                    << "voice_band_high_hz=1000\n";
    }
    assert(!meeting_audio::LoadPreset(path.c_str(), &invalidPreset, &error));

    {
        std::ofstream invalidScale(path, std::ios::trunc);
        invalidScale << "ui_scale_percent=77\n";
    }
    assert(!meeting_audio::LoadPreset(path.c_str(), &invalidPreset, &error));

    DeleteFileW(path.c_str());
    return 0;
}
