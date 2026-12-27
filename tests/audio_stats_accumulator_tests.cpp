#ifdef NDEBUG
#undef NDEBUG
#endif

#include "audio/audio_stats_accumulator.h"

#include <cassert>
#include <cmath>

namespace {

meeting_audio::AudioStats MakeStats(float rmsDbfs, std::uint32_t frames) {
    meeting_audio::AudioStats stats;
    stats.rmsDbfs = rmsDbfs;
    stats.peakDbfs = rmsDbfs;
    stats.frames = frames;
    stats.silent = false;
    return stats;
}

void TestRmsIsFrameWeightedAcrossAnInterval() {
    meeting_audio::AudioStatsAccumulator accumulator;
    accumulator.Add(MakeStats(-6.0205999f, 1));
    accumulator.Add(MakeStats(-12.0411998f, 3));

    const auto averaged = accumulator.Finish();
    const float expected = 20.0f * std::log10(std::sqrt(0.109375f));
    assert(std::abs(averaged.rmsDbfs - expected) < 0.01f);
    assert(averaged.frames == 4);
    assert(!averaged.silent);
}

void TestResetStartsANewDetectionInterval() {
    meeting_audio::AudioStatsAccumulator accumulator;
    accumulator.Add(MakeStats(-6.0205999f, 4));
    accumulator.Reset();
    accumulator.Add(MakeStats(-20.0f, 2));

    const auto averaged = accumulator.Finish();
    assert(std::abs(averaged.rmsDbfs - (-20.0f)) < 0.01f);
    assert(averaged.frames == 2);
}

}  // namespace

int main() {
    TestRmsIsFrameWeightedAcrossAnInterval();
    TestResetStartsANewDetectionInterval();
    return 0;
}
