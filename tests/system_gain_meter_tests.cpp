#include "meeting_audio/system_gain_meter.h"

#include <cassert>
#include <cmath>
#include <cstdlib>
#include <vector>

#ifdef NDEBUG
#undef assert
#define assert(expression) \
    do { \
        if (!(expression)) std::abort(); \
    } while (false)
#endif

int main() {
    meeting_audio::SystemGainMeter meter;
    assert(meter.Initialize(48000, 1));

    std::vector<float> tone(480, 0.1f);
    meeting_audio::SystemGainMeasurement measurement;
    for (int block = 0; block < 39; ++block) {
        measurement = meter.Analyze(tone.data(),
            static_cast<std::uint32_t>(tone.size()));
        assert(!measurement.rmsWindowValid);
    }
    measurement = meter.Analyze(tone.data(),
        static_cast<std::uint32_t>(tone.size()));
    assert(measurement.rmsWindowValid);
    assert(std::abs(measurement.rmsDbfs - (-20.0f)) < 0.05f);
    assert(measurement.momentaryLufsValid);
    assert(!measurement.silent);

    std::vector<float> silence(480, 0.0f);
    for (int block = 0; block < 40; ++block) {
        measurement = meter.Analyze(silence.data(),
            static_cast<std::uint32_t>(silence.size()));
    }
    assert(measurement.rmsWindowValid);
    assert(measurement.rmsDbfs <= -96.0f);
    assert(measurement.silent);

    return 0;
}
