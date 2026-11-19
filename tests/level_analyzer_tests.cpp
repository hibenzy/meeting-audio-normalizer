#ifdef NDEBUG
#undef NDEBUG
#endif

#include "meeting_audio/level_analyzer.h"

#include <audioclient.h>
#include <ksmedia.h>

#include <cassert>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace {

void TestFloatStereoRmsAndPeak() {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 2;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float) * format.nChannels;
    format.nSamplesPerSec = 48000;

    const std::vector<float> samples = {
        0.5f, -0.5f,
        0.5f, -0.5f,
    };

    const auto stats = meeting_audio::LevelAnalyzer::Analyze(
        reinterpret_cast<const BYTE*>(samples.data()),
        2,
        format,
        0);

    assert(std::abs(stats.rmsDbfs - (-6.0206f)) < 0.01f);
    assert(std::abs(stats.peakDbfs - (-6.0206f)) < 0.01f);
    assert(!stats.silent);
}

void TestSilentBuffer() {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float);
    format.nSamplesPerSec = 48000;

    const float sample = 1.0f;
    const auto stats = meeting_audio::LevelAnalyzer::Analyze(
        reinterpret_cast<const BYTE*>(&sample),
        1,
        format,
        AUDCLNT_BUFFERFLAGS_SILENT);

    assert(stats.silent);
    assert(stats.rmsDbfs == -96.0f);
    assert(stats.peakDbfs == -96.0f);
}

void TestAudibleMomentaryLufsSampleGate() {
    meeting_audio::AudioStats stats;
    stats.frames = 480;
    stats.momentaryLufsValid = true;
    stats.silent = true;
    assert(!stats.HasAudibleMomentaryLufsSample());

    stats.silent = false;
    assert(stats.HasAudibleMomentaryLufsSample());

    stats.frames = 0;
    assert(!stats.HasAudibleMomentaryLufsSample());
}

float MeasureChannelLoudness(
    DWORD channelMask,
    std::uint16_t channels,
    std::uint16_t activeChannel) {
    assert(activeChannel < channels);

    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = channels;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = sizeof(float) * channels;
    format.Format.nSamplesPerSec = 48000;
    format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    format.dwChannelMask = channelMask;
    format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    meeting_audio::LoudnessAnalyzer analyzer;
    assert(analyzer.Initialize(format.Format));

    constexpr std::uint32_t kFramesPerPacket = 480;
    constexpr int kPacketCount = 50;
    std::vector<float> samples(kFramesPerPacket * channels);
    double phase = 0.0;
    constexpr double phaseStep = 2.0 * std::numbers::pi * 1000.0 / 48000.0;
    meeting_audio::LoudnessStats latest;
    for (int packet = 0; packet < kPacketCount; ++packet) {
        for (std::uint32_t frame = 0; frame < kFramesPerPacket; ++frame) {
            samples[frame * channels + activeChannel] =
                0.25f * static_cast<float>(std::sin(phase));
            phase += phaseStep;
            if (phase >= 2.0 * std::numbers::pi) {
                phase -= 2.0 * std::numbers::pi;
            }
        }
        latest = analyzer.Analyze(
            reinterpret_cast<const BYTE*>(samples.data()),
            kFramesPerPacket,
            format.Format,
            0);
    }

    assert(latest.momentaryValid);
    return latest.momentaryLufs;
}

meeting_audio::LoudnessStats MeasureVoiceBandTone(
    float inBandAmplitude,
    float lowFrequencyAmplitude) {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float);
    format.nSamplesPerSec = 48000;

    meeting_audio::LoudnessAnalyzer analyzer;
    const meeting_audio::VoiceBandSettings voiceBand{true, 1000, 4000};
    assert(analyzer.Initialize(format, voiceBand));

    constexpr std::uint32_t kFramesPerPacket = 480;
    constexpr int kPacketCount = 100;
    std::vector<float> samples(kFramesPerPacket);
    double inBandPhase = 0.0;
    double lowPhase = 0.0;
    constexpr double inBandStep = 2.0 * std::numbers::pi * 2000.0 / 48000.0;
    constexpr double lowStep = 2.0 * std::numbers::pi * 100.0 / 48000.0;
    meeting_audio::LoudnessStats latest;
    for (int packet = 0; packet < kPacketCount; ++packet) {
        for (float& sample : samples) {
            sample = inBandAmplitude * static_cast<float>(std::sin(inBandPhase)) +
                lowFrequencyAmplitude * static_cast<float>(std::sin(lowPhase));
            inBandPhase += inBandStep;
            lowPhase += lowStep;
            if (inBandPhase >= 2.0 * std::numbers::pi) {
                inBandPhase -= 2.0 * std::numbers::pi;
            }
            if (lowPhase >= 2.0 * std::numbers::pi) {
                lowPhase -= 2.0 * std::numbers::pi;
            }
        }
        latest = analyzer.Analyze(
            reinterpret_cast<const BYTE*>(samples.data()),
            kFramesPerPacket,
            format,
            0);
    }
    return latest;
}

void TestVoiceBandAnalysisRejectsLowFrequencyNoise() {
    const auto inBandOnly = MeasureVoiceBandTone(0.1f, 0.0f);
    const auto withLowFrequencyNoise = MeasureVoiceBandTone(0.1f, 0.8f);
    const auto lowFrequencyOnly = MeasureVoiceBandTone(0.0f, 0.8f);

    assert(!inBandOnly.silent);
    assert(!withLowFrequencyNoise.silent);
    assert(std::abs(inBandOnly.rmsDbfs - withLowFrequencyNoise.rmsDbfs) < 0.1f);
    assert(std::abs(inBandOnly.momentaryLufs -
        withLowFrequencyNoise.momentaryLufs) < 0.1f);
    assert(lowFrequencyOnly.rmsDbfs < -75.0f);
    assert(lowFrequencyOnly.momentaryValid);
    assert(lowFrequencyOnly.momentaryLufs < -70.0f);

    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float);
    format.nSamplesPerSec = 48000;
    meeting_audio::LoudnessAnalyzer analyzer;
    assert(!analyzer.Initialize(format, {true, 1000, 24000}));
}

void TestMultichannelLoudnessWeights() {
    constexpr std::uint16_t kFivePointOneChannels = 6;
    const float front51 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_5POINT1, kFivePointOneChannels, 0);
    const float lfe51 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_5POINT1, kFivePointOneChannels, 3);
    const float backLeft51 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_5POINT1, kFivePointOneChannels, 4);
    const float backRight51 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_5POINT1, kFivePointOneChannels, 5);
    const float sideLeft51 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_5POINT1_SURROUND, kFivePointOneChannels, 4);
    const float sideRight51 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_5POINT1_SURROUND, kFivePointOneChannels, 5);

    assert(lfe51 == -96.0f);
    assert(std::abs((backLeft51 - front51) - 1.5f) < 0.08f);
    assert(std::abs((backRight51 - front51) - 1.5f) < 0.08f);
    assert(std::abs((sideLeft51 - front51) - 1.5f) < 0.08f);
    assert(std::abs((sideRight51 - front51) - 1.5f) < 0.08f);

    constexpr std::uint16_t kSevenPointOneChannels = 8;
    const float front71 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_7POINT1_SURROUND, kSevenPointOneChannels, 0);
    const float lfe71 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_7POINT1_SURROUND, kSevenPointOneChannels, 3);
    const float backLeft71 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_7POINT1_SURROUND, kSevenPointOneChannels, 4);
    const float backRight71 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_7POINT1_SURROUND, kSevenPointOneChannels, 5);
    const float sideLeft71 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_7POINT1_SURROUND, kSevenPointOneChannels, 6);
    const float sideRight71 = MeasureChannelLoudness(
        KSAUDIO_SPEAKER_7POINT1_SURROUND, kSevenPointOneChannels, 7);

    assert(lfe71 == -96.0f);
    assert(std::abs(backLeft71 - front71) < 0.08f);
    assert(std::abs(backRight71 - front71) < 0.08f);
    assert(std::abs((sideLeft71 - front71) - 1.5f) < 0.08f);
    assert(std::abs((sideRight71 - front71) - 1.5f) < 0.08f);

    const float unmappedChannel = MeasureChannelLoudness(0, 6, 3);
    assert(std::abs(unmappedChannel - front51) < 0.08f);
}

void TestKWeightedLoudnessWindows() {
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float);
    format.nSamplesPerSec = 48000;

    meeting_audio::LoudnessAnalyzer analyzer;
    assert(analyzer.Initialize(format));
    std::vector<float> samples(480);
    meeting_audio::LoudnessStats latest;
    double phase = 0.0;
    constexpr double phaseStep = 2.0 * std::numbers::pi * 1000.0 / 48000.0;
    for (int packet = 0; packet < 300; ++packet) {
        for (float& sample : samples) {
            sample = 0.25f * static_cast<float>(std::sin(phase));
            phase += phaseStep;
            if (phase >= 2.0 * std::numbers::pi) {
                phase -= 2.0 * std::numbers::pi;
            }
        }
        latest = analyzer.Analyze(
            reinterpret_cast<const BYTE*>(samples.data()),
            static_cast<std::uint32_t>(samples.size()),
            format,
            0);
    }
    assert(latest.momentaryValid);
    assert(latest.shortTermValid);
    assert(latest.momentaryLufs > -17.0f && latest.momentaryLufs < -13.0f);
    assert(latest.shortTermLufs > -17.0f && latest.shortTermLufs < -13.0f);
    assert(std::abs(latest.momentaryLufs - latest.shortTermLufs) < 0.05f);

    const auto silent = analyzer.Analyze(nullptr, 480, format,
        AUDCLNT_BUFFERFLAGS_SILENT);
    assert(silent.momentaryValid);
    assert(silent.shortTermValid);
    assert(silent.momentaryLufs < latest.momentaryLufs);

    analyzer.Reset();
    const auto afterReset = analyzer.Analyze(
        reinterpret_cast<const BYTE*>(samples.data()),
        static_cast<std::uint32_t>(samples.size()),
        format,
        0);
    assert(!afterReset.momentaryValid);
    assert(!afterReset.shortTermValid);

    WAVEFORMATEX format44100{};
    format44100.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format44100.nChannels = 2;
    format44100.wBitsPerSample = 32;
    format44100.nBlockAlign = sizeof(float) * format44100.nChannels;
    format44100.nSamplesPerSec = 44100;
    assert(analyzer.Initialize(format44100));
    std::vector<float> stereoSamples(441 * 2);
    phase = 0.0;
    const double phaseStep44100 = 2.0 * std::numbers::pi * 1000.0 / 44100.0;
    for (int packet = 0; packet < 300; ++packet) {
        for (int frame = 0; frame < 441; ++frame) {
            const float value = 0.25f * static_cast<float>(std::sin(phase));
            phase += phaseStep44100;
            if (phase >= 2.0 * std::numbers::pi) {
                phase -= 2.0 * std::numbers::pi;
            }
            stereoSamples[frame * 2] = value;
            stereoSamples[frame * 2 + 1] = value;
        }
        latest = analyzer.Analyze(
            reinterpret_cast<const BYTE*>(stereoSamples.data()),
            441,
            format44100,
            0);
    }
    assert(latest.momentaryValid);
    assert(latest.shortTermValid);
}

}  // namespace

int main() {
    TestFloatStereoRmsAndPeak();
    TestSilentBuffer();
    TestAudibleMomentaryLufsSampleGate();
    TestVoiceBandAnalysisRejectsLowFrequencyNoise();
    TestKWeightedLoudnessWindows();
    TestMultichannelLoudnessWeights();
    return 0;
}
