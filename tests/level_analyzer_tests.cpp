#include "meeting_audio/level_analyzer.h"

#include <audioclient.h>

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
    TestKWeightedLoudnessWindows();
    return 0;
}
