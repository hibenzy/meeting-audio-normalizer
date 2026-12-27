#pragma once

#include "meeting_audio/level_analyzer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace meeting_audio {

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
        result.rmsDbfs = LevelAnalyzer::LinearToDb(rms);
        result.peakDbfs = LevelAnalyzer::LinearToDb(peak_);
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

}  // namespace meeting_audio
