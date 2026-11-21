#include "meeting_audio/level_analyzer.h"

#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace meeting_audio {
namespace {

constexpr float kSilenceDbfs = -96.0f;
constexpr float kEpsilon = 1.0e-12f;
constexpr double kLufsOffset = -0.691;
constexpr double kLoudnessEpsilon = 1.0e-12;

struct Coefficients {
    double b0{}, b1{}, b2{}, a1{}, a2{};
};

Coefficients MakeDeManHighShelf(double sampleRate) {
    constexpr double gainDb = 3.999843853973347;
    constexpr double q = 0.7071752369554193;
    constexpr double frequency = 1681.974450955532;
    const double k = std::tan(3.14159265358979323846 * frequency / sampleRate);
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

Coefficients MakeDeManHighPass(double sampleRate) {
    constexpr double q = 0.5003270373253953;
    constexpr double frequency = 38.13547087613982;
    const double k = std::tan(3.14159265358979323846 * frequency / sampleRate);
    const double denominator = 1.0 + k / q + k * k;
    return {
        1.0,
        -2.0,
        1.0,
        2.0 * (k * k - 1.0) / denominator,
        (1.0 - k / q + k * k) / denominator};
}

Coefficients MakeButterworthHighPass(
    double sampleRate, double frequency, double q) {
    const double omega = 2.0 * 3.14159265358979323846 * frequency / sampleRate;
    const double cosine = std::cos(omega);
    const double alpha = std::sin(omega) / (2.0 * q);
    const double denominator = 1.0 + alpha;
    return {
        (1.0 + cosine) * 0.5 / denominator,
        -(1.0 + cosine) / denominator,
        (1.0 + cosine) * 0.5 / denominator,
        -2.0 * cosine / denominator,
        (1.0 - alpha) / denominator};
}

Coefficients MakeButterworthLowPass(
    double sampleRate, double frequency, double q) {
    const double omega = 2.0 * 3.14159265358979323846 * frequency / sampleRate;
    const double cosine = std::cos(omega);
    const double alpha = std::sin(omega) / (2.0 * q);
    const double denominator = 1.0 + alpha;
    return {
        (1.0 - cosine) * 0.5 / denominator,
        (1.0 - cosine) / denominator,
        (1.0 - cosine) * 0.5 / denominator,
        -2.0 * cosine / denominator,
        (1.0 - alpha) / denominator};
}

std::vector<double> MakeChannelWeights(const WAVEFORMATEX& format) {
    std::vector<double> weights(format.nChannels, 1.0);
    if (format.wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
        format.cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        return weights;
    }

    const auto& extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
    const DWORD channelMask = extensible.dwChannelMask;
    if (channelMask == 0) {
        return weights;
    }

    constexpr DWORD kBackPair = SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
    constexpr DWORD kSidePair = SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT;
    constexpr DWORD kFrontThree =
        SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER;
    const bool hasSidePair = (channelMask & kSidePair) == kSidePair;
    const bool backPairIsFivePointOneSurround = !hasSidePair &&
        (channelMask == (kFrontThree | SPEAKER_LOW_FREQUENCY | kBackPair) ||
         channelMask == (kFrontThree | kBackPair));

    std::size_t channel = 0;
    for (DWORD speaker = 1; speaker != 0 && channel < weights.size(); speaker <<= 1) {
        if ((channelMask & speaker) == 0) {
            continue;
        }

        if (speaker == SPEAKER_LOW_FREQUENCY) {
            weights[channel] = 0.0;
        } else if (speaker == SPEAKER_SIDE_LEFT || speaker == SPEAKER_SIDE_RIGHT ||
            (backPairIsFivePointOneSurround &&
                (speaker == SPEAKER_BACK_LEFT || speaker == SPEAKER_BACK_RIGHT))) {
            weights[channel] = 1.41;
        }
        ++channel;
    }
    return weights;
}

template <typename T>
T ReadUnaligned(const BYTE* data) {
    T value{};
    std::memcpy(&value, data, sizeof(T));
    return value;
}

}  // namespace

double LoudnessAnalyzer::Filter(Biquad& filter, double sample) {
    const double output = filter.b0 * sample + filter.z1;
    filter.z1 = filter.b1 * sample - filter.a1 * output + filter.z2;
    filter.z2 = filter.b2 * sample - filter.a2 * output;
    return output;
}

bool LoudnessAnalyzer::Initialize(
    const WAVEFORMATEX& format,
    VoiceBandSettings voiceBand) {
    if (format.nSamplesPerSec == 0 || format.nChannels == 0) {
        return false;
    }
    if (voiceBand.enabled &&
        (voiceBand.lowHz < 50 || voiceBand.highHz > 20000 ||
            voiceBand.lowHz >= voiceBand.highHz ||
            voiceBand.highHz >= format.nSamplesPerSec / 2)) {
        return false;
    }
    Reset();
    sampleRate_ = format.nSamplesPerSec;
    channels_ = format.nChannels;
    voiceBand_ = voiceBand;
    channelWeights_ = MakeChannelWeights(format);
    const auto shelf = MakeDeManHighShelf(sampleRate_);
    const auto highPass = MakeDeManHighPass(sampleRate_);
    constexpr double kButterworthLowQ = 0.541196100146197;
    constexpr double kButterworthHighQ = 1.306562964876377;
    const auto voiceHighPassLowQ = MakeButterworthHighPass(
        sampleRate_, voiceBand_.lowHz, kButterworthLowQ);
    const auto voiceHighPassHighQ = MakeButterworthHighPass(
        sampleRate_, voiceBand_.lowHz, kButterworthHighQ);
    const auto voiceLowPassLowQ = MakeButterworthLowPass(
        sampleRate_, voiceBand_.highHz, kButterworthLowQ);
    const auto voiceLowPassHighQ = MakeButterworthLowPass(
        sampleRate_, voiceBand_.highHz, kButterworthHighQ);
    preFilters_.resize(channels_);
    highPassFilters_.resize(channels_);
    voiceHighPassFilters_.resize(channels_ * 2);
    voiceLowPassFilters_.resize(channels_ * 2);
    for (std::uint16_t channel = 0; channel < channels_; ++channel) {
        preFilters_[channel] = {shelf.b0, shelf.b1, shelf.b2, shelf.a1, shelf.a2};
        highPassFilters_[channel] = {
            highPass.b0, highPass.b1, highPass.b2, highPass.a1, highPass.a2};
        const std::size_t firstSection = channel * 2;
        voiceHighPassFilters_[firstSection] = {
            voiceHighPassLowQ.b0, voiceHighPassLowQ.b1, voiceHighPassLowQ.b2,
            voiceHighPassLowQ.a1, voiceHighPassLowQ.a2};
        voiceHighPassFilters_[firstSection + 1] = {
            voiceHighPassHighQ.b0, voiceHighPassHighQ.b1,
            voiceHighPassHighQ.b2, voiceHighPassHighQ.a1,
            voiceHighPassHighQ.a2};
        voiceLowPassFilters_[firstSection] = {
            voiceLowPassLowQ.b0, voiceLowPassLowQ.b1, voiceLowPassLowQ.b2,
            voiceLowPassLowQ.a1, voiceLowPassLowQ.a2};
        voiceLowPassFilters_[firstSection + 1] = {
            voiceLowPassHighQ.b0, voiceLowPassHighQ.b1,
            voiceLowPassHighQ.b2, voiceLowPassHighQ.a1,
            voiceLowPassHighQ.a2};
    }
    initialized_ = true;
    return true;
}

void LoudnessAnalyzer::Reset() {
    sampleRate_ = 0;
    channels_ = 0;
    voiceBand_ = {};
    preFilters_.clear();
    highPassFilters_.clear();
    voiceHighPassFilters_.clear();
    voiceLowPassFilters_.clear();
    channelWeights_.clear();
    energies_.clear();
    energySum_ = 0.0;
    initialized_ = false;
}

LoudnessStats LoudnessAnalyzer::Analyze(
    const BYTE* data,
    std::uint32_t frames,
    const WAVEFORMATEX& format,
    DWORD bufferFlags) {
    LoudnessStats result;
    const bool silent = (bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
    if (!initialized_ || (data == nullptr && !silent) || frames == 0 ||
        format.nChannels != channels_ || format.nSamplesPerSec != sampleRate_) {
        return result;
    }

    result.frames = frames;
    double rmsSumSquares = 0.0;
    double rmsPeak = 0.0;
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const BYTE* frameData = silent
            ? nullptr
            : data + frame * format.nBlockAlign;
        double energy = 0.0;
        for (std::uint16_t channel = 0; channel < channels_; ++channel) {
            const double sample = silent ? 0.0 : LevelAnalyzer::ReadSample(
                frameData, channel, format);
            double measured = sample;
            if (voiceBand_.enabled) {
                const std::size_t firstSection = channel * 2;
                const double highPassed = Filter(
                    voiceHighPassFilters_[firstSection + 1],
                    Filter(voiceHighPassFilters_[firstSection], sample));
                measured = Filter(voiceLowPassFilters_[firstSection + 1],
                    Filter(voiceLowPassFilters_[firstSection], highPassed));
            }
            rmsSumSquares += measured * measured;
            rmsPeak = std::max(rmsPeak, std::abs(measured));
            const double filtered = Filter(highPassFilters_[channel],
                Filter(preFilters_[channel], measured));
            energy += channelWeights_[channel] * filtered * filtered;
        }
        energies_.push_back(energy);
        energySum_ += energy;
    }

    const double sampleCount = static_cast<double>(frames) * channels_;
    const float rms = sampleCount > 0.0
        ? static_cast<float>(std::sqrt(rmsSumSquares / sampleCount))
        : 0.0f;
    result.rmsDbfs = LevelAnalyzer::LinearToDb(rms);
    result.peakDbfs = LevelAnalyzer::LinearToDb(static_cast<float>(rmsPeak));
    result.silent = result.rmsDbfs <= kSilenceDbfs &&
        result.peakDbfs <= kSilenceDbfs;

    const std::size_t shortWindow = static_cast<std::size_t>(sampleRate_) * 3;
    while (energies_.size() > shortWindow) {
        energySum_ -= energies_.front();
        energies_.pop_front();
    }

    const std::size_t momentaryWindow = static_cast<std::size_t>(sampleRate_) * 2 / 5;
    if (energies_.size() >= momentaryWindow) {
        double momentarySum = 0.0;
        auto it = energies_.rbegin();
        for (std::size_t index = 0; index < momentaryWindow; ++index, ++it) {
            momentarySum += *it;
        }
        const double momentaryEnergy = momentarySum / momentaryWindow;
        result.momentaryLufs = momentaryEnergy <= kLoudnessEpsilon
            ? -96.0f
            : static_cast<float>(std::max(
                -96.0,
                kLufsOffset + 10.0 * std::log10(momentaryEnergy)));
        result.momentaryValid = true;
    }
    if (energies_.size() >= shortWindow) {
        const double shortTermEnergy = energySum_ / energies_.size();
        result.shortTermLufs = shortTermEnergy <= kLoudnessEpsilon
            ? -96.0f
            : static_cast<float>(std::max(
                -96.0,
                kLufsOffset + 10.0 * std::log10(shortTermEnergy)));
        result.shortTermValid = true;
    }
    return result;
}

float LevelAnalyzer::LinearToDb(float value) {
    if (!std::isfinite(value) || value <= kEpsilon) {
        return kSilenceDbfs;
    }

    return std::max(kSilenceDbfs, 20.0f * std::log10(value));
}

bool LevelAnalyzer::IsFloatFormat(const WAVEFORMATEX& format) {
    if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        return true;
    }

    if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        format.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto& extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
        return IsEqualGUID(extensible.SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
    }

    return false;
}

std::uint16_t LevelAnalyzer::ValidBitsPerSample(const WAVEFORMATEX& format) {
    if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        format.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto& extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
        if (extensible.Samples.wValidBitsPerSample != 0) {
            return extensible.Samples.wValidBitsPerSample;
        }
    }

    return format.wBitsPerSample;
}

float LevelAnalyzer::ReadSample(
    const BYTE* data,
    std::uint32_t channel,
    const WAVEFORMATEX& format) {
    if (data == nullptr || format.nChannels == 0) {
        return 0.0f;
    }

    const std::uint32_t bytesPerSample = format.nBlockAlign / format.nChannels;
    const std::uint16_t validBits = ValidBitsPerSample(format);
    const BYTE* sample = data + channel * bytesPerSample;

    if (IsFloatFormat(format) && validBits == 32 && bytesPerSample >= sizeof(float)) {
        const float value = ReadUnaligned<float>(sample);
        return std::isfinite(value) ? value : 0.0f;
    }

    switch (validBits) {
    case 8: {
        if (bytesPerSample < 1) {
            return 0.0f;
        }
        const auto value = ReadUnaligned<std::uint8_t>(sample);
        return (static_cast<float>(value) - 128.0f) / 128.0f;
    }
    case 16: {
        if (bytesPerSample < sizeof(std::int16_t)) {
            return 0.0f;
        }
        const auto value = ReadUnaligned<std::int16_t>(sample);
        return static_cast<float>(value) / 32768.0f;
    }
    case 24: {
        if (bytesPerSample >= 4) {
            const auto value = ReadUnaligned<std::int32_t>(sample);
            return static_cast<float>(value) / 2147483648.0f;
        }
        if (bytesPerSample < 3) {
            return 0.0f;
        }

        std::int32_t value = static_cast<std::int32_t>(sample[0]) |
            (static_cast<std::int32_t>(sample[1]) << 8) |
            (static_cast<std::int32_t>(sample[2]) << 16);
        if ((value & 0x00800000) != 0) {
            value |= static_cast<std::int32_t>(0xFF000000);
        }
        return static_cast<float>(value) / 8388608.0f;
    }
    case 32: {
        if (bytesPerSample < sizeof(std::int32_t)) {
            return 0.0f;
        }
        const auto value = ReadUnaligned<std::int32_t>(sample);
        return static_cast<float>(value) / 2147483648.0f;
    }
    default:
        return 0.0f;
    }
}

AudioStats LevelAnalyzer::Analyze(
    const BYTE* data,
    std::uint32_t frames,
    const WAVEFORMATEX& format,
    DWORD bufferFlags) {
    AudioStats result;
    result.frames = frames;

    if (frames == 0 || format.nChannels == 0 ||
        (bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr) {
        return result;
    }

    double sumSquares = 0.0;
    float peak = 0.0f;
    const std::uint32_t channels = format.nChannels;
    const std::uint64_t sampleCount = static_cast<std::uint64_t>(frames) * channels;

    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const BYTE* frameData = data + frame * format.nBlockAlign;
        for (std::uint32_t channel = 0; channel < channels; ++channel) {
            const float sample = ReadSample(frameData, channel, format);
            const float magnitude = std::abs(sample);
            peak = std::max(peak, magnitude);
            sumSquares += static_cast<double>(sample) * sample;
        }
    }

    if (sampleCount == 0) {
        return result;
    }

    const float rms = static_cast<float>(std::sqrt(sumSquares / sampleCount));
    result.rmsDbfs = LinearToDb(rms);
    result.peakDbfs = LinearToDb(peak);
    result.silent = result.rmsDbfs <= kSilenceDbfs && result.peakDbfs <= kSilenceDbfs;
    return result;
}

}  // namespace meeting_audio
