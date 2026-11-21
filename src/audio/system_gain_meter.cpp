#include "meeting_audio/system_gain_meter.h"

#include <Windows.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace meeting_audio {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kLufsOffset = -0.691;
constexpr std::uint32_t kMomentaryWindowMilliseconds = 400;

float LinearToDb(double value) noexcept {
    if (!std::isfinite(value) || value <= 1.0e-12) {
        return -96.0f;
    }
    return static_cast<float>((std::max)(-96.0, 20.0 * std::log10(value)));
}

double ChannelWeight(DWORD speaker) noexcept {
    if (speaker == SPEAKER_LOW_FREQUENCY) {
        return 0.0;
    }
    if (speaker == SPEAKER_BACK_LEFT || speaker == SPEAKER_BACK_RIGHT ||
        speaker == SPEAKER_SIDE_LEFT || speaker == SPEAKER_SIDE_RIGHT) {
        return 1.41;
    }
    return 1.0;
}

}  // namespace

SystemGainMeter::Biquad SystemGainMeter::MakeHighShelf(double sampleRate) {
    constexpr double gainDb = 3.999843853973347;
    constexpr double q = 0.7071752369554193;
    constexpr double frequency = 1681.974450955532;
    const double k = std::tan(kPi * frequency / sampleRate);
    const double vh = std::pow(10.0, gainDb / 20.0);
    const double vb = std::pow(vh, 0.499666774155);
    const double denominator = 1.0 + k / q + k * k;
    return {
        (vh + vb * k / q + k * k) / denominator,
        2.0 * (k * k - vh) / denominator,
        (vh - vb * k / q + k * k) / denominator,
        2.0 * (k * k - 1.0) / denominator,
        (1.0 - k / q + k * k) / denominator};
}

SystemGainMeter::Biquad SystemGainMeter::MakeHighPass(double sampleRate) {
    constexpr double q = 0.5003270373253953;
    constexpr double frequency = 38.13547087613982;
    const double k = std::tan(kPi * frequency / sampleRate);
    const double denominator = 1.0 + k / q + k * k;
    return {
        1.0,
        -2.0,
        1.0,
        2.0 * (k * k - 1.0) / denominator,
        (1.0 - k / q + k * k) / denominator};
}

double SystemGainMeter::Filter(Biquad& filter, double sample) noexcept {
    const double output = filter.b0 * sample + filter.z1;
    filter.z1 = filter.b1 * sample - filter.a1 * output + filter.z2;
    filter.z2 = filter.b2 * sample - filter.a2 * output;
    return output;
}

bool SystemGainMeter::Initialize(std::uint32_t sampleRate,
                                 std::uint32_t channelCount,
                                 std::uint32_t channelMask) {
    Reset();
    if (sampleRate <= 2u * 1682u || channelCount == 0 || channelCount > 32) {
        return false;
    }

    const std::uint64_t windowFrames =
        static_cast<std::uint64_t>(sampleRate) * kMomentaryWindowMilliseconds / 1000;
    if (windowFrames == 0 || windowFrames >
            (std::numeric_limits<std::size_t>::max)()) {
        return false;
    }

    try {
        preFilters_.resize(channelCount);
        highPassFilters_.resize(channelCount);
        channelWeights_.assign(channelCount, 1.0);
        momentaryEnergies_.assign(static_cast<std::size_t>(windowFrames), 0.0);
        rmsEnergies_.assign(static_cast<std::size_t>(windowFrames), 0.0);

        const auto shelf = MakeHighShelf(sampleRate);
        const auto highPass = MakeHighPass(sampleRate);
        for (std::uint32_t channel = 0; channel < channelCount; ++channel) {
            preFilters_[channel] = shelf;
            highPassFilters_[channel] = highPass;
        }

        if (channelMask != 0) {
            std::size_t channel = 0;
            for (DWORD speaker = 1; speaker != 0 && channel < channelCount;
                 speaker <<= 1) {
                if ((channelMask & speaker) != 0) {
                    channelWeights_[channel++] = ChannelWeight(speaker);
                }
            }
        }
    } catch (...) {
        Reset();
        return false;
    }

    sampleRate_ = sampleRate;
    channelCount_ = channelCount;
    initialized_ = true;
    return true;
}

void SystemGainMeter::Reset() noexcept {
    sampleRate_ = 0;
    channelCount_ = 0;
    preFilters_.clear();
    highPassFilters_.clear();
    channelWeights_.clear();
    momentaryEnergies_.clear();
    rmsEnergies_.clear();
    nextEnergyIndex_ = 0;
    energyCount_ = 0;
    energySum_ = 0.0;
    nextRmsEnergyIndex_ = 0;
    rmsEnergyCount_ = 0;
    rmsEnergySum_ = 0.0;
    initialized_ = false;
}

SystemGainMeasurement SystemGainMeter::Analyze(
    const float* interleavedSamples,
    std::uint32_t frameCount,
    bool silentBuffer) noexcept {
    SystemGainMeasurement result;
    if (!initialized_ || frameCount == 0 ||
        (!silentBuffer && interleavedSamples == nullptr)) {
        return result;
    }

    result.frames = frameCount;
    double sumSquares = 0.0;
    double peak = 0.0;
    for (std::uint32_t frame = 0; frame < frameCount; ++frame) {
        double frameLoudnessEnergy = 0.0;
        double frameRmsEnergy = 0.0;
        const std::size_t frameOffset =
            static_cast<std::size_t>(frame) * channelCount_;
        for (std::uint32_t channel = 0; channel < channelCount_; ++channel) {
            double sample = silentBuffer ? 0.0
                : interleavedSamples[frameOffset + channel];
            if (!std::isfinite(sample)) {
                sample = 0.0;
            }
            sumSquares += sample * sample;
            frameRmsEnergy += sample * sample;
            peak = (std::max)(peak, std::abs(sample));

            const double filtered = Filter(highPassFilters_[channel],
                Filter(preFilters_[channel], sample));
            frameLoudnessEnergy += channelWeights_[channel] * filtered * filtered;
        }

        if (energyCount_ == momentaryEnergies_.size()) {
            energySum_ -= momentaryEnergies_[nextEnergyIndex_];
        } else {
            ++energyCount_;
        }
        momentaryEnergies_[nextEnergyIndex_] = frameLoudnessEnergy;
        energySum_ += frameLoudnessEnergy;
        nextEnergyIndex_ = (nextEnergyIndex_ + 1) % momentaryEnergies_.size();

        if (rmsEnergyCount_ == rmsEnergies_.size()) {
            rmsEnergySum_ -= rmsEnergies_[nextRmsEnergyIndex_];
        } else {
            ++rmsEnergyCount_;
        }
        const double meanFrameEnergy = frameRmsEnergy / channelCount_;
        rmsEnergies_[nextRmsEnergyIndex_] = meanFrameEnergy;
        rmsEnergySum_ += meanFrameEnergy;
        nextRmsEnergyIndex_ = (nextRmsEnergyIndex_ + 1) % rmsEnergies_.size();
    }

    const double sampleCount = static_cast<double>(frameCount) * channelCount_;
    result.rmsDbfs = LinearToDb(std::sqrt(sumSquares / sampleCount));
    if (rmsEnergyCount_ == rmsEnergies_.size()) {
        const double meanRmsEnergy = (std::max)(0.0,
            rmsEnergySum_ / static_cast<double>(rmsEnergyCount_));
        result.rmsDbfs = LinearToDb(std::sqrt(meanRmsEnergy));
        result.rmsWindowValid = true;
    }
    result.peakDbfs = LinearToDb(peak);
    result.silent = result.rmsDbfs <= -96.0f && result.peakDbfs <= -96.0f;

    if (energyCount_ == momentaryEnergies_.size()) {
        const double meanEnergy = (std::max)(0.0,
            energySum_ / static_cast<double>(energyCount_));
        result.momentaryLufs = meanEnergy <= 1.0e-12
            ? -96.0f
            : static_cast<float>((std::max)(-96.0,
                kLufsOffset + 10.0 * std::log10(meanEnergy)));
        result.momentaryLufsValid = true;
    }
    return result;
}

}  // namespace meeting_audio
