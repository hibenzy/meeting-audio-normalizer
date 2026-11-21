#pragma once

#include "meeting_audio/level_analyzer.h"

#include <chrono>

namespace meeting_audio {

enum class TargetMetric {
    RmsDbfs,
    MomentaryLufs,
};

#if defined(_MSC_VER)
#define MEETING_AUDIO_FEEDBACK_NOINLINE __declspec(noinline)
#else
#define MEETING_AUDIO_FEEDBACK_NOINLINE
#endif

struct FeedbackControllerConfig {
    TargetMetric targetMetric = TargetMetric::RmsDbfs;
    float targetDbfs = -20.0f;
    float targetLufs = -18.0f;
    float silenceGateDbfs = -72.0f;
    float deadZoneDb = 0.75f;
    float minCorrectionDb = -36.0f;
    float maxCorrectionDb = 30.0f;
    bool apoCompensationEnabled = false;
    float maxApoCompensationDb = 6.0f;
    float proportionalGain = 1.2f;
    float maxBoostStepDbPerUpdate = 1.5f;
    float maxAttenuationStepDbPerUpdate = 5.0f;
    std::chrono::milliseconds externalHoldDuration{1000};
    float externalChangeToleranceDb = 0.25f;
};

struct FeedbackUpdate {
    // The selected target metric value. The legacy field name is retained for
    // compatibility with existing callers and tests.
    float measuredDbfs = -96.0f;
    float measuredLufs = -96.0f;
    float errorDb = 0.0f;
    float desiredCorrectionDb = 0.0f;
    float correctionDb = 0.0f;
    float sessionScalar = 0.0f;
    bool silent = true;
    bool metricUnavailable = false;
    bool held = true;
    bool externalHold = false;
    bool inDeadZone = false;
    bool shouldSetVolume = false;
};

class FeedbackController {
public:
    explicit FeedbackController(FeedbackControllerConfig config = {});

    void SetConfig(FeedbackControllerConfig config);

    void Reset(float baselineSessionScalar);
    void SetEnabled(bool enabled);

    bool enabled() const { return enabled_; }
    bool apoCompensationEnabled() const {
        return config_.apoCompensationEnabled;
    }
    float maxApoCompensationDb() const {
        return config_.maxApoCompensationDb;
    }
    float baselineSessionScalar() const { return baselineSessionScalar_; }
    float correctionDb() const { return correctionDb_; }
    float desiredSessionScalar() const;
    float externalChangeToleranceDb() const {
        return config_.externalChangeToleranceDb;
    }

    void NotifyExternalVolumeChange(float sessionScalar);
    void NotifyExternalVolumeChange(
        float sessionScalar,
        std::chrono::steady_clock::time_point now);
    bool ObserveSessionVolume(float sessionScalar);
    void AcknowledgeVolumeSet(float sessionScalar);

    FeedbackUpdate Update(const AudioStats& stats);
    MEETING_AUDIO_FEEDBACK_NOINLINE FeedbackUpdate Update(
        const AudioStats& stats,
        std::chrono::steady_clock::time_point now);

    static float ScalarToDb(float scalar);
    static float DbToScalar(float db);

private:
    static float ClampScalar(float scalar);
    static float ClampFinite(float value, float fallback);

    FeedbackControllerConfig config_;
    bool enabled_ = true;
    bool initialized_ = false;
    float baselineSessionScalar_ = 1.0f;
    float correctionDb_ = 0.0f;
    float lastCommandedScalar_ = 1.0f;
    std::chrono::steady_clock::time_point externalHoldUntil_{};
};

}  // namespace meeting_audio

#undef MEETING_AUDIO_FEEDBACK_NOINLINE
