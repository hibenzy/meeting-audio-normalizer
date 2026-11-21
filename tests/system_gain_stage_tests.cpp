#include "meeting_audio/system_gain_stage.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <limits>

#ifdef NDEBUG
#undef assert
#define assert(expression) \
    do { \
        if (!(expression)) std::abort(); \
    } while (false)
#endif

namespace {

using meeting_audio::SystemGainStage;
using meeting_audio::SystemGainStageResult;

bool Near(float actual, float expected, float tolerance = 0.001f) {
    return std::abs(actual - expected) <= tolerance;
}

void TestUnityPassesSamplesAboveLimiterCeilingUnchanged() {
    SystemGainStage stage;
    SystemGainStageResult result;
    std::array<float, 4> samples{0.999f, 1.2f, -1.04f, 0.0f};
    const auto original = samples;

    assert(stage.Process(samples.data(), 2, 2, 48000, 0.0f, 9.0f,
        0.98f, &result));
    assert(samples == original);
    assert(Near(result.inputPeak, 1.2f));
    assert(Near(result.outputPeak, 1.2f));
    assert(!result.peakLimited);
}

void TestBoostConvertsDecibelsToLinearGain() {
    SystemGainStage stage;
    SystemGainStageResult result;
    float sample = 0.1f;

    assert(stage.Process(&sample, 1, 1, 48000, 6.0f, 1000000.0f,
        0.98f, &result));
    assert(Near(sample, 0.1f * std::pow(10.0f, 6.0f / 20.0f)));
    assert(Near(result.appliedGainDb, 6.0f));
    assert(Near(stage.currentGainDb(), 6.0f));
}

void TestLimiterAppliesOneGainAcrossAllChannels() {
    SystemGainStage stage;
    SystemGainStageResult result;
    float seed = 0.0f;
    assert(stage.Process(&seed, 1, 1, 48000, 6.0f, 1000000.0f,
        0.98f, &result));

    std::array<float, 3> samples{0.2f, 0.5f, 0.9f};
    assert(stage.Process(samples.data(), 3, 1, 48000, 6.0f,
        1000000.0f, 0.98f, &result));
    assert(result.peakLimited);
    assert(Near(samples[2], 0.98f));
    assert(Near(samples[1] / samples[0], 0.5f / 0.2f));
    assert(Near(samples[2] / samples[0], 0.9f / 0.2f));
    assert(result.outputPeak <= 0.98001f);
}

void TestGainChangesAtConfiguredSlewRate() {
    SystemGainStage stage;
    SystemGainStageResult result;
    std::array<float, 480> samples;
    samples.fill(0.1f);
    assert(stage.Process(samples.data(), 480, 1, 48000, 6.0f, 6.0f,
        0.98f, &result));
    assert(Near(stage.currentGainDb(), 0.06f, 0.0001f));

    samples.fill(0.1f);
    assert(stage.Process(samples.data(), 480, 1, 48000, 0.0f, 6.0f,
        0.98f, &result));
    assert(Near(stage.currentGainDb(), 0.0f, 0.0001f));
}

void TestInvalidInputLeavesAudioAndGainUnchanged() {
    SystemGainStage stage;
    SystemGainStageResult result;
    float sample = 0.5f;
    const bool accepted = stage.Process(&sample, 1, 1, 48000,
        std::numeric_limits<float>::quiet_NaN(), 6.0f, 0.98f, &result);
    assert(!accepted);
    assert(Near(sample, 0.5f));
    assert(Near(stage.currentGainDb(), 0.0f));
}

}  // namespace

int main() {
    TestUnityPassesSamplesAboveLimiterCeilingUnchanged();
    TestBoostConvertsDecibelsToLinearGain();
    TestLimiterAppliesOneGainAcrossAllChannels();
    TestGainChangesAtConfiguredSlewRate();
    TestInvalidInputLeavesAudioAndGainUnchanged();
    return 0;
}
