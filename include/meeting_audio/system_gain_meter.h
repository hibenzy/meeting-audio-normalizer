#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

namespace meeting_audio {

struct SystemGainMeasurement {
    float rmsDbfs = -96.0f;
    float peakDbfs = -96.0f;
    float momentaryLufs = -96.0f;
    std::uint32_t frames = 0;
    bool silent = true;
    bool rmsWindowValid = false;
    bool momentaryLufsValid = false;
};

// Allocation-free after Initialize; intended to meter APO input samples before
// the gain stage changes them.
class SystemGainMeter {
public:
    bool Initialize(std::uint32_t sampleRate, std::uint32_t channelCount,
                    std::uint32_t channelMask = 0);
    void Reset() noexcept;
    SystemGainMeasurement Analyze(const float* interleavedSamples,
                                  std::uint32_t frameCount,
                                  bool silentBuffer = false) noexcept;

private:
    struct Biquad {
        double b0 = 0.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        double z1 = 0.0;
        double z2 = 0.0;
    };

    static double Filter(Biquad& filter, double sample) noexcept;
    static Biquad MakeHighShelf(double sampleRate);
    static Biquad MakeHighPass(double sampleRate);

    std::uint32_t sampleRate_ = 0;
    std::uint32_t channelCount_ = 0;
    std::vector<Biquad> preFilters_;
    std::vector<Biquad> highPassFilters_;
    std::vector<double> channelWeights_;
    std::vector<double> momentaryEnergies_;
    std::vector<double> rmsEnergies_;
    std::size_t nextEnergyIndex_ = 0;
    std::size_t energyCount_ = 0;
    double energySum_ = 0.0;
    std::size_t nextRmsEnergyIndex_ = 0;
    std::size_t rmsEnergyCount_ = 0;
    double rmsEnergySum_ = 0.0;
    bool initialized_ = false;
};

}  // namespace meeting_audio
