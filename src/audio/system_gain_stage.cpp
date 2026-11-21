#include "meeting_audio/system_gain_stage.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace meeting_audio {
namespace {

constexpr float kLimiterReleaseDbPerSecond = 6.0f;

}  // namespace

void SystemGainStage::Reset() noexcept {
    currentGainDb_ = 0.0f;
    limiterGainDb_ = 0.0f;
}

bool SystemGainStage::Process(
    float* interleavedSamples,
    std::uint32_t frameCount,
    std::uint32_t channelCount,
    std::uint32_t sampleRate,
    float targetGainDb,
    float slewRateDbPerSecond,
    float peakCeiling,
    SystemGainStageResult* result) noexcept {
    if (interleavedSamples == nullptr || result == nullptr ||
        frameCount == 0 || channelCount == 0 || sampleRate == 0 ||
        !std::isfinite(targetGainDb) ||
        !std::isfinite(slewRateDbPerSecond) ||
        slewRateDbPerSecond < 0.0f || !std::isfinite(peakCeiling) ||
        peakCeiling <= 0.0f || peakCeiling > 1.0f ||
        frameCount > std::numeric_limits<std::uint32_t>::max() /
            channelCount) {
        return false;
    }

    targetGainDb = std::clamp(
        targetGainDb, kMinimumGainDb, kMaximumGainDb);
    const float maximumStepDb = slewRateDbPerSecond *
        static_cast<float>(frameCount) / static_cast<float>(sampleRate);
    const float nextGainDb = std::clamp(
        targetGainDb,
        currentGainDb_ - maximumStepDb,
        currentGainDb_ + maximumStepDb);

    SystemGainStageResult nextResult{};
    const std::uint32_t sampleCount = frameCount * channelCount;
    for (std::uint32_t sampleIndex = 0; sampleIndex < sampleCount;
         ++sampleIndex) {
        const float sample = interleavedSamples[sampleIndex];
        if (std::isfinite(sample)) {
            nextResult.inputPeak = std::max(
                nextResult.inputPeak, std::abs(sample));
        }
    }

    if (targetGainDb == 0.0f && currentGainDb_ == 0.0f &&
        limiterGainDb_ == 0.0f) {
        for (std::uint32_t sampleIndex = 0; sampleIndex < sampleCount;
             ++sampleIndex) {
            float& sample = interleavedSamples[sampleIndex];
            if (!std::isfinite(sample)) {
                sample = 0.0f;
            }
            nextResult.outputPeak = std::max(
                nextResult.outputPeak, std::abs(sample));
        }
        *result = nextResult;
        return true;
    }

    const float maximumUserGainDb = std::max(currentGainDb_, nextGainDb);
    float requiredLimiterGainDb = 0.0f;
    if (nextResult.inputPeak > 0.0f) {
        const float maximumAllowedGainDb =
            20.0f * std::log10(peakCeiling) -
            20.0f * std::log10(nextResult.inputPeak);
        requiredLimiterGainDb = std::min(
            0.0f, maximumAllowedGainDb - maximumUserGainDb);
    }

    if (requiredLimiterGainDb < limiterGainDb_) {
        limiterGainDb_ = requiredLimiterGainDb;
    } else {
        const float limiterReleaseStep = kLimiterReleaseDbPerSecond *
            static_cast<float>(frameCount) / static_cast<float>(sampleRate);
        limiterGainDb_ = std::min(
            requiredLimiterGainDb, limiterGainDb_ + limiterReleaseStep);
    }

    const float initialGain = std::pow(10.0f, currentGainDb_ / 20.0f);
    const float finalGain = std::pow(10.0f, nextGainDb / 20.0f);
    const float limiterGain = std::pow(10.0f, limiterGainDb_ / 20.0f);
    nextResult.appliedGainDb = nextGainDb + limiterGainDb_;
    nextResult.peakLimited = limiterGainDb_ < 0.0f;

    for (std::uint32_t frame = 0; frame < frameCount; ++frame) {
        const float fraction = static_cast<float>(frame + 1) /
            static_cast<float>(frameCount);
        const float gain = initialGain + (finalGain - initialGain) * fraction;
        const std::uint32_t frameOffset = frame * channelCount;
        for (std::uint32_t channel = 0; channel < channelCount; ++channel) {
            const std::uint32_t sampleIndex = frameOffset + channel;
            float sample = interleavedSamples[sampleIndex];
            if (!std::isfinite(sample)) {
                sample = 0.0f;
            }

            const float amplified = sample * gain * limiterGain;
            const float outputSample = std::clamp(
                amplified, -peakCeiling, peakCeiling);
            interleavedSamples[sampleIndex] = outputSample;
            nextResult.outputPeak = std::max(
                nextResult.outputPeak, std::abs(outputSample));
        }
    }

    currentGainDb_ = nextGainDb;
    *result = nextResult;
    return true;
}

}  // namespace meeting_audio
