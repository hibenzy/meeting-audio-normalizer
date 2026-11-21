#include "meeting_audio/preset_store.h"

#include <Windows.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace meeting_audio {
namespace {

std::string ToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring FromUtf8(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), size);
    return result;
}

void SetError(std::wstring* errorMessage, const std::wstring& message) {
    if (errorMessage != nullptr) *errorMessage = message;
}

bool ParseInt(const std::wstring& value, int* result) {
    try {
        std::size_t end = 0;
        const int parsed = std::stoi(value, &end);
        if (end != value.size()) return false;
        *result = parsed;
        return true;
    } catch (...) { return false; }
}

bool ParseFloat(const std::wstring& value, float* result) {
    try {
        std::size_t end = 0;
        const float parsed = std::stof(value, &end);
        if (end != value.size() || !std::isfinite(parsed)) return false;
        *result = parsed;
        return true;
    } catch (...) { return false; }
}

}  // namespace

bool SavePreset(const std::wstring& path, const Preset& preset, std::wstring* errorMessage) {
    std::ofstream output(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!output) {
        SetError(errorMessage, L"无法写入设置文件");
        return false;
    }
    output << "version=11\n"
           << "system_volume_percent=" << preset.systemVolumePercent << "\n"
           << "session_volume_percent=" << preset.sessionVolumePercent << "\n"
           << "target_dbfs=" << preset.targetDbfs << "\n"
           << "target_lufs=" << preset.targetLufs << "\n"
           << "silence_gate_dbfs=" << preset.silenceGateDbfs << "\n"
           << "target_metric=" << (preset.targetMetric == TargetMetric::MomentaryLufs ? "momentary_lufs" : "rms_dbfs") << "\n"
           << "ui_scale_percent=" << preset.uiScalePercent << "\n"
           << "correction_speed_db_per_second=" << preset.correctionSpeedDbPerSecond << "\n"
           << "max_correction_magnitude_db=" << preset.maxCorrectionMagnitudeDb << "\n"
           << "control_interval_ms=" << preset.controlIntervalMs << "\n"
           << "apo_compensation_enabled=" << (preset.apoCompensationEnabled ? 1 : 0) << "\n"
           << "max_apo_gain_db=" << preset.maxApoGainDb << "\n"
           << "output_endpoint_id=" << ToUtf8(preset.outputEndpointId) << "\n"
           << "voice_band_enabled=" << (preset.voiceBand.enabled ? 1 : 0) << "\n"
           << "voice_band_low_hz=" << preset.voiceBand.lowHz << "\n"
           << "voice_band_high_hz=" << preset.voiceBand.highHz << "\n"
           << "process_path=" << ToUtf8(preset.processPath) << "\n"
           << "window_x=" << preset.windowX << "\n"
           << "window_y=" << preset.windowY << "\n"
           << "window_width=" << preset.windowWidth << "\n"
           << "window_height=" << preset.windowHeight << "\n"
           << "window_maximized=" << (preset.windowMaximized ? 1 : 0) << "\n";
    for (const auto& endpointId : preset.apoSelectedRenderEndpointIds) {
        if (!endpointId.empty()) {
            output << "apo_selected_render_endpoint_id=" << ToUtf8(endpointId) << "\n";
        }
    }
    if (!output) {
        SetError(errorMessage, L"写入设置文件失败");
        return false;
    }
    return true;
}

bool LoadPreset(const std::wstring& path, Preset* preset, std::wstring* errorMessage) {
    if (preset == nullptr) {
        SetError(errorMessage, L"设置输出不能为空");
        return false;
    }
    std::ifstream input(std::filesystem::path(path), std::ios::binary);
    if (!input) {
        SetError(errorMessage, L"无法读取设置文件");
        return false;
    }
    Preset loaded;
    bool windowXSet = false;
    bool windowYSet = false;
    bool windowWidthSet = false;
    bool windowHeightSet = false;
    bool windowMaximizedSet = false;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto separator = line.find('=');
        if (separator == std::string::npos) continue;
        const std::wstring key = FromUtf8(line.substr(0, separator));
        const std::wstring value = FromUtf8(line.substr(separator + 1));
        if (key == L"system_volume_percent") {
            if (!ParseInt(value, &loaded.systemVolumePercent)) { SetError(errorMessage, L"系统音量设置值无效"); return false; }
        } else if (key == L"session_volume_percent") {
            if (!ParseInt(value, &loaded.sessionVolumePercent)) { SetError(errorMessage, L"会话音量设置值无效"); return false; }
        } else if (key == L"target_dbfs") {
            if (!ParseFloat(value, &loaded.targetDbfs)) { SetError(errorMessage, L"目标控制音量设置值无效"); return false; }
        } else if (key == L"target_lufs") {
            if (!ParseFloat(value, &loaded.targetLufs)) { SetError(errorMessage, L"目标 LUFS 设置值无效"); return false; }
        } else if (key == L"silence_gate_dbfs") {
            if (!ParseFloat(value, &loaded.silenceGateDbfs)) { SetError(errorMessage, L"静音门限设置值无效"); return false; }
        } else if (key == L"target_metric") {
            if (value == L"momentary_lufs") loaded.targetMetric = TargetMetric::MomentaryLufs;
            else if (value == L"rms_dbfs") loaded.targetMetric = TargetMetric::RmsDbfs;
            else { SetError(errorMessage, L"控制模式设置值无效"); return false; }
        } else if (key == L"ui_scale_percent") {
            if (!ParseInt(value, &loaded.uiScalePercent)) { SetError(errorMessage, L"界面缩放设置值无效"); return false; }
        } else if (key == L"correction_speed_db_per_second") {
            if (!ParseFloat(value, &loaded.correctionSpeedDbPerSecond)) { SetError(errorMessage, L"调整速度设置值无效"); return false; }
        } else if (key == L"max_correction_magnitude_db") {
            if (!ParseFloat(value, &loaded.maxCorrectionMagnitudeDb)) { SetError(errorMessage, L"最大调整量设置值无效"); return false; }
        } else if (key == L"control_interval_ms") {
            if (!ParseInt(value, &loaded.controlIntervalMs)) { SetError(errorMessage, L"检测间隔设置值无效"); return false; }
        } else if (key == L"apo_compensation_enabled") {
            int enabled = 0;
            if (!ParseInt(value, &enabled) || (enabled != 0 && enabled != 1)) {
                SetError(errorMessage, L"APO 补偿开关设置值无效");
                return false;
            }
            loaded.apoCompensationEnabled = enabled != 0;
        } else if (key == L"max_apo_gain_db") {
            if (!ParseFloat(value, &loaded.maxApoGainDb)) {
                SetError(errorMessage, L"APO 增益上限设置值无效");
                return false;
            }
        } else if (key == L"output_endpoint_id") {
            loaded.outputEndpointId = value;
        } else if (key == L"apo_selected_render_endpoint_id") {
            if (!value.empty()) {
                loaded.apoSelectedRenderEndpointIds.push_back(value);
            }
        } else if (key == L"voice_band_enabled") {
            int enabled = 0;
            if (!ParseInt(value, &enabled) || (enabled != 0 && enabled != 1)) {
                SetError(errorMessage, L"人声频段检测设置值无效");
                return false;
            }
            loaded.voiceBand.enabled = enabled != 0;
        } else if (key == L"voice_band_low_hz") {
            int frequency = 0;
            if (!ParseInt(value, &frequency) || frequency < 0) {
                SetError(errorMessage, L"人声频段低频截止设置值无效");
                return false;
            }
            loaded.voiceBand.lowHz = static_cast<std::uint32_t>(frequency);
        } else if (key == L"voice_band_high_hz") {
            int frequency = 0;
            if (!ParseInt(value, &frequency) || frequency < 0) {
                SetError(errorMessage, L"人声频段高频截止设置值无效");
                return false;
            }
            loaded.voiceBand.highHz = static_cast<std::uint32_t>(frequency);
        } else if (key == L"process_path") {
            loaded.processPath = value;
        } else if (key == L"window_x") {
            if (!ParseInt(value, &loaded.windowX)) { SetError(errorMessage, L"窗口横坐标设置值无效"); return false; }
            windowXSet = true;
        } else if (key == L"window_y") {
            if (!ParseInt(value, &loaded.windowY)) { SetError(errorMessage, L"窗口纵坐标设置值无效"); return false; }
            windowYSet = true;
        } else if (key == L"window_width") {
            if (!ParseInt(value, &loaded.windowWidth)) { SetError(errorMessage, L"窗口宽度设置值无效"); return false; }
            windowWidthSet = true;
        } else if (key == L"window_height") {
            if (!ParseInt(value, &loaded.windowHeight)) { SetError(errorMessage, L"窗口高度设置值无效"); return false; }
            windowHeightSet = true;
        } else if (key == L"window_maximized") {
            int maximized = 0;
            if (!ParseInt(value, &maximized) || (maximized != 0 && maximized != 1)) {
                SetError(errorMessage, L"窗口最大化状态设置值无效");
                return false;
            }
            loaded.windowMaximized = maximized != 0;
            windowMaximizedSet = true;
        }
    }
    loaded.hasWindowPlacement = windowXSet && windowYSet && windowWidthSet &&
        windowHeightSet && windowMaximizedSet;
    if ((windowWidthSet && loaded.windowWidth <= 0) ||
        (windowHeightSet && loaded.windowHeight <= 0)) {
        SetError(errorMessage, L"窗口尺寸设置值无效");
        return false;
    }
    if (loaded.systemVolumePercent < 0 || loaded.systemVolumePercent > 100 ||
        loaded.sessionVolumePercent < 0 || loaded.sessionVolumePercent > 100 ||
        loaded.targetDbfs < -96.0f || loaded.targetDbfs > 0.0f ||
        loaded.targetLufs < -60.0f || loaded.targetLufs > 0.0f ||
        loaded.silenceGateDbfs < -96.0f || loaded.silenceGateDbfs > -24.0f) {
        SetError(errorMessage, L"设置文件中的音量、目标控制音量或静音门限超出允许范围");
        return false;
    }
    if (loaded.correctionSpeedDbPerSecond < 0.5f ||
        loaded.correctionSpeedDbPerSecond > 20.0f ||
        loaded.maxCorrectionMagnitudeDb < 1.0f ||
        loaded.maxCorrectionMagnitudeDb > 36.0f) {
        SetError(errorMessage, L"设置文件中的调整速度或最大调整量超出允许范围");
        return false;
    }
    if (loaded.controlIntervalMs < 50 || loaded.controlIntervalMs > 500) {
        SetError(errorMessage, L"设置文件中的检测间隔超出允许范围（50-500 ms）");
        return false;
    }
    if (loaded.maxApoGainDb < 1.0f || loaded.maxApoGainDb > 12.0f) {
        SetError(errorMessage, L"设置文件中的 APO 增益上限超出允许范围（1-12 dB）");
        return false;
    }
    if (loaded.voiceBand.lowHz < 50 || loaded.voiceBand.highHz > 20000 ||
        loaded.voiceBand.lowHz >= loaded.voiceBand.highHz) {
        SetError(errorMessage, L"设置文件中的人声频段必须满足 50 Hz ≤ 低频截止 < 高频截止 ≤ 20000 Hz");
        return false;
    }
    if (loaded.uiScalePercent < 80 || loaded.uiScalePercent > 150 ||
        loaded.uiScalePercent % 10 != 0) {
        SetError(errorMessage, L"设置文件中的界面缩放超出允许范围（80%-150%，步长10%）");
        return false;
    }
    *preset = std::move(loaded);
    return true;
}

}  // namespace meeting_audio
