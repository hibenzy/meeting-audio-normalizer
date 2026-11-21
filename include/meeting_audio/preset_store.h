#pragma once

#include <string>
#include <vector>

#include "meeting_audio/feedback_controller.h"
#include "meeting_audio/level_analyzer.h"

namespace meeting_audio {

struct Preset {
    int systemVolumePercent = 100;
    int sessionVolumePercent = 50;
    float targetDbfs = -20.0f;
    float targetLufs = -18.0f;
    float silenceGateDbfs = -72.0f;
    TargetMetric targetMetric = TargetMetric::RmsDbfs;
    int uiScalePercent = 100;
    float correctionSpeedDbPerSecond = 9.0f;
    float maxCorrectionMagnitudeDb = 36.0f;
    int controlIntervalMs = 200;
    bool apoCompensationEnabled = false;
    float maxApoGainDb = 6.0f;
    std::wstring outputEndpointId;
    std::vector<std::wstring> apoSelectedRenderEndpointIds;
    VoiceBandSettings voiceBand;
    std::wstring processPath;
    int windowX = 0;
    int windowY = 0;
    int windowWidth = 780;
    int windowHeight = 660;
    bool windowMaximized = false;
    bool hasWindowPlacement = false;
};

bool SavePreset(const std::wstring& path, const Preset& preset, std::wstring* errorMessage);
bool LoadPreset(const std::wstring& path, Preset* preset, std::wstring* errorMessage);

}  // namespace meeting_audio
