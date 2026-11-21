#pragma once

#include <cstdint>

namespace meeting_audio {

struct SystemGainStageResult {
    float inputPeak = 0.0f;
    float outputPeak = 0.0f;
    float appliedGainDb = 0.0f;
    bool peakLimited = false;
};

class SystemGainStage {
public:
    static constexpr float kMinimumGainDb = -60.0f;
    static constexpr float kMaximumGainDb = 36.0f;

    void Reset() noexcept;

    bool Process(
        float* interleavedSamples,
        std::uint32_t frameCount,
        std::uint32_t channelCount,
        std::uint32_t sampleRate,
        float targetGainDb,
        float slewRateDbPerSecond,
        float peakCeiling,
        SystemGainStageResult* result) noexcept;

    float currentGainDb() const noexcept { return currentGainDb_; }

private:
    float currentGainDb_ = 0.0f;
    float limiterGainDb_ = 0.0f;
};

}  // namespace meeting_audio
