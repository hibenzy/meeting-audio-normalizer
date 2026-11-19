#pragma once

#include <Windows.h>
#include <mmreg.h>

#include <cstdint>
#include <deque>
#include <vector>

namespace meeting_audio {

struct AudioStats {
    float rmsDbfs = -96.0f;
    float peakDbfs = -96.0f;
    std::uint32_t frames = 0;
    bool silent = true;
    float momentaryLufs = -96.0f;
    float shortTermLufs = -96.0f;
    bool momentaryLufsValid = false;
    bool shortTermLufsValid = false;

    bool HasAudibleMomentaryLufsSample() const noexcept {
        return frames > 0 && !silent && momentaryLufsValid;
    }
};

struct LoudnessStats {
    float rmsDbfs = -96.0f;
    float peakDbfs = -96.0f;
    float momentaryLufs = -96.0f;
    float shortTermLufs = -96.0f;
    std::uint32_t frames = 0;
    bool silent = true;
    bool momentaryValid = false;
    bool shortTermValid = false;
};

struct VoiceBandSettings {
    bool enabled = false;
    std::uint32_t lowHz = 1000;
    std::uint32_t highHz = 4000;
};

// Stateful BS.1770-style K-weighted loudness meter. It is an analyzer only;
// the Phase 1 controller continues to use RMS for fast feedback.
class LoudnessAnalyzer {
public:
    bool Initialize(const WAVEFORMATEX& format,
                    VoiceBandSettings voiceBand = {});
    void Reset();
    LoudnessStats Analyze(const BYTE* data, std::uint32_t frames,
                          const WAVEFORMATEX& format, DWORD bufferFlags);

private:
    struct Biquad { double b0{}, b1{}, b2{}, a1{}, a2{}, z1{}, z2{}; };
    static double Filter(Biquad& filter, double sample);
    std::uint32_t sampleRate_ = 0;
    std::uint16_t channels_ = 0;
    VoiceBandSettings voiceBand_{};
    std::vector<Biquad> preFilters_;
    std::vector<Biquad> highPassFilters_;
    std::vector<Biquad> voiceHighPassFilters_;
    std::vector<Biquad> voiceLowPassFilters_;
    std::vector<double> channelWeights_;
    std::deque<double> energies_;
    double energySum_ = 0.0;
    bool initialized_ = false;
};

class LevelAnalyzer {
public:
    static AudioStats Analyze(
        const BYTE* data,
        std::uint32_t frames,
        const WAVEFORMATEX& format,
        DWORD bufferFlags);

    static float LinearToDb(float value);

    static float ReadSample(
        const BYTE* data,
        std::uint32_t channel,
        const WAVEFORMATEX& format);

private:
    static bool IsFloatFormat(const WAVEFORMATEX& format);
    static std::uint16_t ValidBitsPerSample(const WAVEFORMATEX& format);
};

}  // namespace meeting_audio
