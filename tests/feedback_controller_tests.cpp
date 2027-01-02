#include "meeting_audio/feedback_controller.h"

#include <cassert>
#include <cmath>
#include <chrono>
#include <cstdlib>

#ifdef NDEBUG
#undef assert
#define assert(expression) \
    do { \
        if (!(expression)) std::abort(); \
    } while (false)
#endif

namespace {

using Clock = std::chrono::steady_clock;

meeting_audio::AudioStats MakeStats(float rmsDbfs, bool silent = false) {
    meeting_audio::AudioStats stats;
    stats.rmsDbfs = rmsDbfs;
    stats.peakDbfs = rmsDbfs;
    stats.frames = 480;
    stats.silent = silent;
    return stats;
}

meeting_audio::AudioStats MakeLufsStats(float momentaryLufs, bool valid) {
    meeting_audio::AudioStats stats;
    stats.rmsDbfs = -30.0f;
    stats.momentaryLufs = momentaryLufs;
    stats.momentaryLufsValid = valid;
    stats.frames = 480;
    stats.silent = false;
    return stats;
}

void TestScalarDbConversion() {
    const float halfDb = meeting_audio::FeedbackController::ScalarToDb(0.5f);
    assert(std::abs(halfDb - (-6.0206f)) < 0.01f);
    assert(std::abs(
               meeting_audio::FeedbackController::DbToScalar(halfDb) - 0.5f) <
        0.001f);
    assert(meeting_audio::FeedbackController::ScalarToDb(0.0f) == -96.0f);
    assert(meeting_audio::FeedbackController::DbToScalar(-96.0f) == 0.0f);
}

void TestSlewLimitAndDeadZone() {
    meeting_audio::FeedbackController controller;
    controller.Reset(0.5f);
    const auto start = Clock::now();

    const auto first = controller.Update(MakeStats(-40.0f), start);
    assert(!first.held);
    assert(first.shouldSetVolume);
    assert(std::abs(first.correctionDb - 1.5f) < 0.001f);

    controller.AcknowledgeVolumeSet(first.sessionScalar);
    const auto second = controller.Update(
        MakeStats(-40.0f),
        start + std::chrono::milliseconds(100));
    assert(std::abs(second.correctionDb - 3.0f) < 0.001f);

    controller.AcknowledgeVolumeSet(second.sessionScalar);
    const auto insideDeadZone = controller.Update(
        MakeStats(-20.5f),
        start + std::chrono::milliseconds(200));
    assert(insideDeadZone.held);
    assert(insideDeadZone.inDeadZone);
    assert(!insideDeadZone.externalHold);
    assert(std::abs(insideDeadZone.correctionDb - 3.0f) < 0.001f);
}

void TestCorrectionBounds() {
    meeting_audio::FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    meeting_audio::FeedbackController controller(config);
    controller.Reset(1.0f);
    const auto start = Clock::now();

    for (int index = 0; index < 20; ++index) {
        const auto quiet = controller.Update(
            MakeStats(-70.0f), start + std::chrono::milliseconds(index * 100));
        assert(std::abs(quiet.desiredCorrectionDb) < 0.001f);
        assert(std::abs(quiet.correctionDb) < 0.001f);
        assert(!quiet.shouldSetVolume);
    }

    const auto loud = controller.Update(
        MakeStats(-1.0f),
        start + std::chrono::seconds(2));
    assert(std::abs(loud.desiredCorrectionDb - (-22.8f)) < 0.001f);
    assert(std::abs(loud.correctionDb - (-22.8f)) < 0.001f);
    assert(loud.shouldSetVolume);

    controller.Reset(0.5f);
    const auto limitedBoost = controller.Update(MakeStats(-50.0f), start);
    assert(std::abs(limitedBoost.correctionDb - 6.0206f) < 0.01f);
    assert(std::abs(limitedBoost.sessionScalar - 1.0f) < 0.001f);
    const auto loudAfterLimitedBoost = controller.Update(
        MakeStats(-1.0f), start + std::chrono::milliseconds(100));
    assert(loudAfterLimitedBoost.correctionDb < 0.0f);
    assert(loudAfterLimitedBoost.sessionScalar < 0.5f);
}

void TestAsymmetricSuddenChangeResponse() {
    meeting_audio::FeedbackController controller;
    controller.Reset(0.25f);
    const auto start = Clock::now();

    const auto quiet = controller.Update(MakeStats(-32.0f), start);
    assert(std::abs(quiet.correctionDb - 1.5f) < 0.001f);

    const auto loud = controller.Update(
        MakeStats(-8.0f),
        start + std::chrono::milliseconds(100));
    assert(std::abs(loud.correctionDb - (-3.5f)) < 0.001f);
    assert(std::abs(loud.desiredCorrectionDb - (-12.9f)) < 0.001f);
}

void TestSilenceAndExternalChangeHold() {
    meeting_audio::FeedbackControllerConfig config;
    config.externalHoldDuration = std::chrono::milliseconds(500);
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    meeting_audio::FeedbackController controller(config);
    controller.Reset(0.5f);
    const auto start = Clock::now();

    const auto active = controller.Update(MakeStats(-40.0f), start);
    assert(std::abs(active.correctionDb - 6.0206f) < 0.01f);
    controller.AcknowledgeVolumeSet(active.sessionScalar);

    const auto silent = controller.Update(
        MakeStats(-96.0f, true),
        start + std::chrono::milliseconds(100));
    assert(silent.held);
    assert(std::abs(silent.correctionDb - 6.0206f) < 0.01f);

    controller.NotifyExternalVolumeChange(
        0.25f,
        start + std::chrono::milliseconds(200));
    const auto duringHold = controller.Update(
        MakeStats(-40.0f),
        start + std::chrono::milliseconds(600));
    assert(duringHold.held);
    assert(duringHold.externalHold);
    assert(std::abs(duringHold.correctionDb) < 0.001f);

    const auto afterHold = controller.Update(
        MakeStats(-40.0f),
        start + std::chrono::milliseconds(701));
    assert(!afterHold.held);
    assert(!afterHold.externalHold);
    assert(std::abs(afterHold.correctionDb - 12.0412f) < 0.01f);
}

void TestLowLevelNoiseFreezesAndResumes() {
    meeting_audio::FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 1.0f;
    config.maxAttenuationStepDbPerUpdate = 1.0f;
    meeting_audio::FeedbackController controller(config);
    controller.Reset(0.5f);
    const auto start = Clock::now();

    auto active = controller.Update(MakeStats(-40.0f), start);
    assert(active.shouldSetVolume);
    controller.AcknowledgeVolumeSet(active.sessionScalar);
    const float activeCorrection = active.correctionDb;
    const float activeSessionScalar = active.sessionScalar;

    auto lowLevel = MakeStats(-90.0f);
    lowLevel.momentaryLufs = -35.0f;
    lowLevel.momentaryLufsValid = true;
    for (int index = 1; index <= 30; ++index) {
        const auto held = controller.Update(
            lowLevel,
            start + std::chrono::milliseconds(index * 200));
        assert(held.silent);
        assert(held.held);
        assert(!held.shouldSetVolume);
        assert(std::abs(held.correctionDb - activeCorrection) < 0.001f);
        assert(std::abs(held.sessionScalar - activeSessionScalar) < 0.001f);
    }

    const auto resumed = controller.Update(
        MakeStats(-40.0f), start + std::chrono::seconds(7));
    assert(!resumed.silent);
    assert(!resumed.held);
    assert(resumed.correctionDb > activeCorrection);
}

void TestSilenceGateCanBeConfigured() {
    meeting_audio::FeedbackControllerConfig config;
    assert(config.silenceGateDbfs == -60.0f);
    meeting_audio::FeedbackController controller(config);
    controller.Reset(0.5f);
    const auto start = Clock::now();

    const auto belowGate = controller.Update(MakeStats(-65.0f), start);
    assert(belowGate.silent);
    assert(!belowGate.shouldSetVolume);

    const auto aboveGate = controller.Update(
        MakeStats(-55.0f), start + std::chrono::milliseconds(200));
    assert(!aboveGate.silent);
    assert(aboveGate.shouldSetVolume);
}

void TestExternalVolumeObservation() {
    meeting_audio::FeedbackController controller;
    controller.Reset(0.5f);
    const auto first = controller.Update(MakeStats(-40.0f));
    controller.AcknowledgeVolumeSet(first.sessionScalar);

    assert(!controller.ObserveSessionVolume(first.sessionScalar));
    assert(controller.ObserveSessionVolume(0.25f));
    assert(std::abs(controller.baselineSessionScalar() - 0.25f) < 0.001f);
    assert(std::abs(controller.correctionDb()) < 0.001f);
}

void TestMomentaryLufsControl() {
    meeting_audio::FeedbackControllerConfig config;
    config.targetMetric = meeting_audio::TargetMetric::MomentaryLufs;
    config.targetLufs = -18.0f;
    config.maxBoostStepDbPerUpdate = 100.0f;
    meeting_audio::FeedbackController controller(config);
    controller.Reset(0.5f);
    const auto start = Clock::now();

    const auto unavailable = controller.Update(MakeLufsStats(-30.0f, false), start);
    assert(unavailable.metricUnavailable);
    assert(unavailable.held);
    assert(!unavailable.shouldSetVolume);

    const auto active = controller.Update(MakeLufsStats(-30.0f, true), start);
    assert(!active.metricUnavailable);
    assert(active.errorDb > 0.0f);
    assert(active.shouldSetVolume);
    assert(active.correctionDb > 0.0f);
}

void TestLiveConfigUpdate() {
    meeting_audio::FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    meeting_audio::FeedbackController controller(config);
    controller.Reset(0.5f);
    const auto start = Clock::now();

    const auto initial = controller.Update(MakeStats(-40.0f), start);
    assert(std::abs(initial.correctionDb - 6.0206f) < 0.01f);

    config.targetDbfs = -5.0f;
    controller.SetConfig(config);
    const auto retargeted = controller.Update(
        MakeStats(-10.0f), start + std::chrono::milliseconds(100));
    assert(std::abs(retargeted.correctionDb - 6.0206f) < 0.01f);

    config.minCorrectionDb = -3.0f;
    config.maxCorrectionDb = 3.0f;
    controller.SetConfig(config);
    assert(std::abs(controller.correctionDb() - 3.0f) < 0.001f);
}

}  // namespace

int main() {
    TestScalarDbConversion();
    TestSlewLimitAndDeadZone();
    TestCorrectionBounds();
    TestAsymmetricSuddenChangeResponse();
    TestSilenceAndExternalChangeHold();
    TestLowLevelNoiseFreezesAndResumes();
    TestSilenceGateCanBeConfigured();
    TestExternalVolumeObservation();
    TestMomentaryLufsControl();
    TestLiveConfigUpdate();
    return 0;
}
