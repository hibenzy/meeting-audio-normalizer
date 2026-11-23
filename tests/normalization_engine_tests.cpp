#include "meeting_audio/normalization_engine.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef NDEBUG
#undef assert
#define assert(expression) \
    do { \
        if (!(expression)) std::abort(); \
    } while (false)
#endif

namespace {

using Clock = std::chrono::steady_clock;
using meeting_audio::AudioStats;
using meeting_audio::FeedbackControllerConfig;
using meeting_audio::NormalizationEngine;
using meeting_audio::NormalizationStep;
using meeting_audio::SessionVolumeObservation;

AudioStats MakeStats(float rmsDbfs, bool silent = false) {
    AudioStats stats;
    stats.rmsDbfs = rmsDbfs;
    stats.peakDbfs = rmsDbfs;
    stats.frames = 480;
    stats.silent = silent;
    return stats;
}

std::vector<SessionVolumeObservation> MakeSessions(
    float firstScalar,
    float secondScalar) {
    return {
        {L"session-a", firstScalar, true},
        {L"session-b", secondScalar, false},
    };
}

void ApplyCommands(
    std::vector<SessionVolumeObservation>* sessions,
    const NormalizationStep& step) {
    assert(sessions != nullptr);
    for (const auto& command : step.commands) {
        bool found = false;
        for (auto& session : *sessions) {
            if (session.instanceId == command.instanceId) {
                session.scalar = command.scalar;
                found = true;
                break;
            }
        }
        assert(found);
    }
}

void TestMultiSessionCommandsAndRestore() {
    FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 0.5f;
    config.maxAttenuationStepDbPerUpdate = 0.5f;
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = MakeSessions(0.4f, 0.8f);
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    assert(engine.Process(
        MakeStats(-40.0f),
        sessions,
        start,
        &step,
        &error));
    assert(step.commands.size() == 2);
    assert(step.commands[0].instanceId == L"session-a");
    assert(step.commands[1].instanceId == L"session-b");
    ApplyCommands(&sessions, step);

    float previousCorrection = step.feedback.correctionDb;
    for (int index = 1; index < 20; ++index) {
        assert(engine.Process(
            MakeStats(-40.0f),
            sessions,
            start + std::chrono::milliseconds(index * 100),
            &step,
            &error));
        assert(step.feedback.correctionDb >= previousCorrection);
        assert(step.feedback.correctionDb - previousCorrection <= 0.5001f);
        previousCorrection = step.feedback.correctionDb;
        ApplyCommands(&sessions, step);
    }
    assert(std::abs(previousCorrection - 7.9588f) < 0.01f);

    const auto& restoreValues = engine.restoreValues();
    assert(restoreValues.size() == 2);
    assert(std::abs(restoreValues[0].scalar - 0.4f) < 0.001f);
    assert(std::abs(restoreValues[1].scalar - 0.8f) < 0.001f);
}

void TestSilenceExternalChangeAndNewSession() {
    FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    config.externalHoldDuration = std::chrono::milliseconds(500);
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = MakeSessions(0.4f, 0.8f);
    assert(engine.Start(sessions, &error));
    const auto start = Clock::now();

    NormalizationStep step;
    assert(engine.Process(
        MakeStats(-40.0f),
        sessions,
        start,
        &step,
        &error));
    ApplyCommands(&sessions, step);
    const float correctionBeforeSilence = step.feedback.correctionDb;

    assert(engine.Process(
        MakeStats(-96.0f, true),
        sessions,
        start + std::chrono::milliseconds(100),
        &step,
        &error));
    assert(step.commands.empty());
    assert(std::abs(step.feedback.correctionDb - correctionBeforeSilence) < 0.001f);

    sessions[0].scalar = 0.2f;
    assert(engine.Process(
        MakeStats(-40.0f),
        sessions,
        start + std::chrono::milliseconds(200),
        &step,
        &error));
    assert(step.externalChangeDetected);
    assert(step.commands.empty());
    assert(step.feedback.held);

    sessions.push_back({L"session-c", 0.6f, false});
    assert(engine.Process(
        MakeStats(-40.0f),
        sessions,
        start + std::chrono::milliseconds(800),
        &step,
        &error));
    assert(!step.feedback.held);
    bool foundNewSessionCommand = false;
    for (const auto& command : step.commands) {
        if (command.instanceId == L"session-c") {
            foundNewSessionCommand = true;
        }
    }
    assert(foundNewSessionCommand);
    assert(engine.restoreValues().size() == 3);
    assert(std::abs(engine.restoreValues()[2].scalar - 0.6f) < 0.001f);
}

void TestLowLevelNoiseKeepsSessionVolumeUntilAudioReturns() {
    FeedbackControllerConfig config;
    config.maxBoostStepDbPerUpdate = 1.0f;
    config.maxAttenuationStepDbPerUpdate = 1.0f;
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = MakeSessions(0.5f, 0.5f);
    assert(engine.Start(sessions, &error));
    const auto start = Clock::now();

    NormalizationStep step;
    assert(engine.Process(
        MakeStats(-40.0f), sessions, start, &step, &error));
    assert(!step.commands.empty());
    ApplyCommands(&sessions, step);
    const float correctionDuringAudio = step.feedback.correctionDb;
    const float firstSessionVolume = sessions[0].scalar;
    const float secondSessionVolume = sessions[1].scalar;

    auto lowLevelNoise = MakeStats(-90.0f);
    lowLevelNoise.momentaryLufs = -35.0f;
    lowLevelNoise.momentaryLufsValid = true;
    for (int index = 1; index <= 30; ++index) {
        assert(engine.Process(
            lowLevelNoise,
            sessions,
            start + std::chrono::milliseconds(index * 200),
            &step,
            &error));
        assert(step.feedback.silent);
        assert(step.commands.empty());
        assert(std::abs(step.feedback.correctionDb - correctionDuringAudio) < 0.001f);
        assert(std::abs(sessions[0].scalar - firstSessionVolume) < 0.001f);
        assert(std::abs(sessions[1].scalar - secondSessionVolume) < 0.001f);
    }

    assert(engine.Process(
        MakeStats(-40.0f), sessions, start + std::chrono::seconds(7), &step, &error));
    assert(!step.feedback.silent);
    assert(step.feedback.correctionDb > correctionDuringAudio);
    assert(!step.commands.empty());
}

void TestInvalidSessionInput() {
    NormalizationEngine engine;
    std::wstring error;
    assert(!engine.Start({}, &error));
    assert(!error.empty());
    assert(!engine.Start({{L"", 0.5f, true}}, &error));
    assert(!engine.Start({
        {L"same", 0.5f, true},
        {L"same", 0.5f, false},
    }, &error));
}

void TestApoCompensationWaitsForSessionVolumeReadback() {
    FeedbackControllerConfig config;
    config.apoCompensationEnabled = true;
    config.maxApoCompensationDb = 6.0f;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = std::vector<SessionVolumeObservation>{
        {L"meeting", 0.5f, true},
    };
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    assert(engine.Process(MakeStats(-40.0f), sessions, start, &step, &error));
    assert(step.commands.size() == 1);
    assert(std::abs(step.commands.front().scalar - 1.0f) < 0.001f);
    assert(step.apoTargetGainDb == 0.0f);
    assert(!step.apoGainAuthorized);
    ApplyCommands(&sessions, step);

    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(200), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(400), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(999), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::seconds(1), &step, &error));
    assert(step.apoGainAuthorized);
    assert(std::abs(step.apoTargetGainDb - 6.0f) < 0.01f);
    assert(step.commands.empty());
}

void TestApoGainWaitsForEveryActiveSessionAtMaximum() {
    FeedbackControllerConfig config;
    config.apoCompensationEnabled = true;
    config.maxApoCompensationDb = 6.0f;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = std::vector<SessionVolumeObservation>{
        {L"meeting-main", 1.0f, true},
        {L"meeting-secondary", 0.5f, true},
    };
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    assert(engine.Process(MakeStats(-40.0f), sessions, start, &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(!step.apoGainAuthorized);
    assert(step.commands.size() == 1);
    assert(step.commands.front().instanceId == L"meeting-secondary");
    assert(std::abs(step.commands.front().scalar - 1.0f) < 0.001f);
    ApplyCommands(&sessions, step);

    for (const auto elapsed : {200, 400, 999}) {
        assert(engine.Process(MakeStats(-40.0f), sessions,
            start + std::chrono::milliseconds(elapsed), &step, &error));
        assert(step.apoTargetGainDb == 0.0f);
        assert(!step.apoGainAuthorized);
    }
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::seconds(1), &step, &error));
    assert(step.apoGainAuthorized);
    assert(std::abs(step.apoTargetGainDb - 6.0f) < 0.01f);
}

void TestApoCompensationWaitsWhenSessionWriteDoesNotTakeEffect() {
    FeedbackControllerConfig config;
    config.apoCompensationEnabled = true;
    config.maxApoCompensationDb = 12.0f;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    config.externalHoldDuration = std::chrono::milliseconds(500);
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = std::vector<SessionVolumeObservation>{
        {L"meeting", 0.5f, true},
    };
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    assert(engine.Process(MakeStats(-40.0f), sessions, start, &step, &error));
    sessions.front().scalar = 0.8f;
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(200), &step, &error));
    assert(step.externalChangeDetected);
    assert(step.apoTargetGainDb == 0.0f);

    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(800), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(!step.apoGainAuthorized);
}

void TestMutedSessionsDoNotAuthorizeApoGain() {
    FeedbackControllerConfig config;
    config.apoCompensationEnabled = true;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    NormalizationEngine engine(config);
    std::wstring error;
    const std::vector<SessionVolumeObservation> sessions{
        {L"meeting", 1.0f, true, true},
    };
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    for (int index = 0; index <= 8; ++index) {
        assert(engine.Process(MakeStats(-40.0f), sessions,
            start + std::chrono::milliseconds(index * 200), &step, &error));
        assert(step.apoTargetGainDb == 0.0f);
        assert(!step.apoGainAuthorized);
    }
}

void TestDisablingApoCommandsUnityTarget() {
    FeedbackControllerConfig config;
    config.apoCompensationEnabled = true;
    config.maxApoCompensationDb = 12.0f;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    NormalizationEngine engine(config);
    std::wstring error;
    auto sessions = std::vector<SessionVolumeObservation>{
        {L"meeting", 1.0f, true},
    };
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    for (int index = 0; index <= 4; ++index) {
        assert(engine.Process(MakeStats(-40.0f), sessions,
            start + std::chrono::milliseconds(index * 200), &step, &error));
    }
    assert(step.apoTargetGainDb > 0.0f);

    config.apoCompensationEnabled = false;
    engine.UpdateConfig(config);
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::seconds(2), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(step.shouldSetApoGain);
}

void TestApoGainHoldsBriefSilenceAndRequalifiesAfterLongSilence() {
    FeedbackControllerConfig config;
    config.apoCompensationEnabled = true;
    config.maxApoCompensationDb = 6.0f;
    config.maxBoostStepDbPerUpdate = 100.0f;
    config.maxAttenuationStepDbPerUpdate = 100.0f;
    NormalizationEngine engine(config);
    std::wstring error;
    const std::vector<SessionVolumeObservation> sessions{
        {L"meeting", 1.0f, true},
    };
    assert(engine.Start(sessions, &error));

    const auto start = Clock::now();
    NormalizationStep step;
    for (int index = 0; index <= 4; ++index) {
        assert(engine.Process(MakeStats(-40.0f), sessions,
            start + std::chrono::milliseconds(index * 200), &step, &error));
    }
    assert(std::abs(step.apoTargetGainDb - 6.0f) < 0.01f);

    const auto silentStats = MakeStats(-96.0f, true);
    assert(engine.Process(silentStats, sessions,
        start + std::chrono::milliseconds(900), &step, &error));
    assert(std::abs(step.apoTargetGainDb - 6.0f) < 0.01f);
    assert(engine.Process(silentStats, sessions,
        start + std::chrono::milliseconds(1800), &step, &error));
    assert(std::abs(step.apoTargetGainDb - 6.0f) < 0.01f);
    assert(engine.Process(silentStats, sessions,
        start + std::chrono::milliseconds(1900), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(step.shouldSetApoGain);

    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(2100), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(2300), &step, &error));
    assert(step.apoTargetGainDb == 0.0f);
    assert(engine.Process(MakeStats(-40.0f), sessions,
        start + std::chrono::milliseconds(2900), &step, &error));
    assert(std::abs(step.apoTargetGainDb - 6.0f) < 0.01f);
}

}  // namespace

int main() {
    TestMultiSessionCommandsAndRestore();
    TestSilenceExternalChangeAndNewSession();
    TestLowLevelNoiseKeepsSessionVolumeUntilAudioReturns();
    TestInvalidSessionInput();
    TestApoCompensationWaitsForSessionVolumeReadback();
    TestApoGainWaitsForEveryActiveSessionAtMaximum();
    TestApoCompensationWaitsWhenSessionWriteDoesNotTakeEffect();
    TestMutedSessionsDoNotAuthorizeApoGain();
    TestDisablingApoCommandsUnityTarget();
    TestApoGainHoldsBriefSilenceAndRequalifiesAfterLongSilence();
    return 0;
}
