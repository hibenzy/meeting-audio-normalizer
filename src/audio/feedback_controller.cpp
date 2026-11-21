#include "meeting_audio/feedback_controller.h"

#include <algorithm>
#include <cmath>

namespace meeting_audio {
namespace {

constexpr float kSilenceDbfs = -96.0f;
constexpr float kMinimumSetChangeDb = 0.05f;

float MoveToward(float current, float target, float maximumStep) {
    if (maximumStep <= 0.0f) {
        return current;
    }
    if (target > current) {
        return std::min(target, current + maximumStep);
    }
    return std::max(target, current - maximumStep);
}

}  // namespace

FeedbackController::FeedbackController(FeedbackControllerConfig config) {
    SetConfig(config);
}

void FeedbackController::SetConfig(FeedbackControllerConfig config) {
    config_ = config;
    config_.targetDbfs = ClampFinite(config_.targetDbfs,
        config_.targetMetric == TargetMetric::MomentaryLufs ? -18.0f : -20.0f);
    config_.targetLufs = ClampFinite(config_.targetLufs, -18.0f);
    config_.targetDbfs = std::clamp(config_.targetDbfs, -96.0f, 0.0f);
    config_.targetLufs = std::clamp(config_.targetLufs, -60.0f, 0.0f);
    config_.silenceGateDbfs = std::clamp(
        ClampFinite(config_.silenceGateDbfs, -72.0f), -96.0f, -24.0f);
    config_.deadZoneDb = std::max(0.0f, ClampFinite(config_.deadZoneDb, 0.75f));
    config_.minCorrectionDb = ClampFinite(config_.minCorrectionDb, -36.0f);
    config_.maxCorrectionDb = ClampFinite(config_.maxCorrectionDb, 30.0f);
    config_.maxApoCompensationDb = std::clamp(
        ClampFinite(config_.maxApoCompensationDb, 6.0f), 0.0f, 12.0f);
    if (config_.minCorrectionDb > config_.maxCorrectionDb) {
        std::swap(config_.minCorrectionDb, config_.maxCorrectionDb);
    }
    config_.proportionalGain = std::max(
        0.0f,
        ClampFinite(config_.proportionalGain, 1.2f));
    config_.maxBoostStepDbPerUpdate = std::max(
        0.0f,
        ClampFinite(config_.maxBoostStepDbPerUpdate, 1.5f));
    config_.maxAttenuationStepDbPerUpdate = std::max(
        0.0f,
        ClampFinite(config_.maxAttenuationStepDbPerUpdate, 5.0f));
    config_.externalChangeToleranceDb = std::max(
        0.0f,
        ClampFinite(config_.externalChangeToleranceDb, 0.25f));
    if (config_.externalHoldDuration.count() < 0) {
        config_.externalHoldDuration = std::chrono::milliseconds{0};
    }
    correctionDb_ = std::clamp(
        correctionDb_, config_.minCorrectionDb, config_.maxCorrectionDb);
}

void FeedbackController::Reset(float baselineSessionScalar) {
    baselineSessionScalar_ = ClampScalar(baselineSessionScalar);
    correctionDb_ = 0.0f;
    lastCommandedScalar_ = baselineSessionScalar_;
    externalHoldUntil_ = {};
    initialized_ = true;
}

void FeedbackController::SetEnabled(bool enabled) {
    enabled_ = enabled;
}

float FeedbackController::desiredSessionScalar() const {
    return DbToScalar(ScalarToDb(baselineSessionScalar_) + correctionDb_);
}

void FeedbackController::NotifyExternalVolumeChange(float sessionScalar) {
    NotifyExternalVolumeChange(
        sessionScalar,
        std::chrono::steady_clock::now());
}

void FeedbackController::NotifyExternalVolumeChange(
    float sessionScalar,
    std::chrono::steady_clock::time_point now) {
    baselineSessionScalar_ = ClampScalar(sessionScalar);
    correctionDb_ = 0.0f;
    lastCommandedScalar_ = baselineSessionScalar_;
    externalHoldUntil_ = now + config_.externalHoldDuration;
    initialized_ = true;
}

bool FeedbackController::ObserveSessionVolume(float sessionScalar) {
    if (!initialized_) {
        return false;
    }

    const float observedScalar = ClampScalar(sessionScalar);
    const float differenceDb = std::abs(
        ScalarToDb(observedScalar) - ScalarToDb(lastCommandedScalar_));
    if (differenceDb <= config_.externalChangeToleranceDb) {
        return false;
    }

    NotifyExternalVolumeChange(observedScalar);
    return true;
}

void FeedbackController::AcknowledgeVolumeSet(float sessionScalar) {
    lastCommandedScalar_ = ClampScalar(sessionScalar);
}

FeedbackUpdate FeedbackController::Update(const AudioStats& stats) {
    return Update(stats, std::chrono::steady_clock::now());
}

FeedbackUpdate FeedbackController::Update(
    const AudioStats& stats,
    std::chrono::steady_clock::time_point now) {
    // Keep this optimization-sensitive control boundary out of aggressive inlining.
    FeedbackUpdate result;
    const bool useLufs = config_.targetMetric == TargetMetric::MomentaryLufs;
    result.measuredLufs = ClampFinite(
        stats.momentaryLufsValid ? stats.momentaryLufs : kSilenceDbfs,
        kSilenceDbfs);
    const float measured = useLufs
        ? result.measuredLufs
        : stats.rmsDbfs;
    result.measuredDbfs = ClampFinite(measured, kSilenceDbfs);
    const float measuredRmsDbfs = ClampFinite(stats.rmsDbfs, kSilenceDbfs);
    result.silent = stats.silent || stats.frames == 0 ||
        measuredRmsDbfs <= config_.silenceGateDbfs;
    result.metricUnavailable = useLufs && !result.silent && stats.frames != 0 &&
        !stats.momentaryLufsValid;
    // Session volume cannot exceed 100%. Do not accumulate a boost that the
    // mixer cannot apply, or a later loud passage would be attenuated too late.
    const float sessionHeadroomDb = -ScalarToDb(baselineSessionScalar_);
    const float maximumAttainableCorrectionDb = config_.apoCompensationEnabled
        ? std::min(config_.maxCorrectionDb,
            sessionHeadroomDb + config_.maxApoCompensationDb)
        : std::min(config_.maxCorrectionDb, sessionHeadroomDb);
    if (initialized_ && config_.minCorrectionDb <= maximumAttainableCorrectionDb) {
        correctionDb_ = std::min(correctionDb_, maximumAttainableCorrectionDb);
    }
    result.correctionDb = correctionDb_;
    result.sessionScalar = desiredSessionScalar();
    result.externalHold = now < externalHoldUntil_;

    if (!initialized_ || !enabled_ || result.silent ||
        result.metricUnavailable || result.externalHold) {
        return result;
    }

    const float targetLevel = useLufs ? config_.targetLufs : config_.targetDbfs;
    result.errorDb = targetLevel - result.measuredDbfs;
    if (std::abs(result.errorDb) <= config_.deadZoneDb) {
        result.inDeadZone = true;
        return result;
    }

    result.desiredCorrectionDb = std::clamp(
        correctionDb_ + config_.proportionalGain * result.errorDb,
        config_.minCorrectionDb,
        std::max(config_.minCorrectionDb, maximumAttainableCorrectionDb));
    const float maximumStep = result.desiredCorrectionDb < correctionDb_
        ? config_.maxAttenuationStepDbPerUpdate
        : config_.maxBoostStepDbPerUpdate;
    correctionDb_ = MoveToward(
        correctionDb_,
        result.desiredCorrectionDb,
        maximumStep);

    result.correctionDb = correctionDb_;
    result.sessionScalar = desiredSessionScalar();
    result.held = false;
    result.shouldSetVolume = std::abs(
        ScalarToDb(result.sessionScalar) - ScalarToDb(lastCommandedScalar_)) >
        kMinimumSetChangeDb;
    return result;
}

float FeedbackController::ScalarToDb(float scalar) {
    scalar = ClampScalar(scalar);
    if (scalar <= 0.0f) {
        return kSilenceDbfs;
    }
    return std::max(kSilenceDbfs, 20.0f * std::log10(scalar));
}

float FeedbackController::DbToScalar(float db) {
    if (!std::isfinite(db) || db <= kSilenceDbfs) {
        return 0.0f;
    }
    return ClampScalar(std::pow(10.0f, db / 20.0f));
}

float FeedbackController::ClampScalar(float scalar) {
    if (!std::isfinite(scalar)) {
        return 0.0f;
    }
    return std::clamp(scalar, 0.0f, 1.0f);
}

float FeedbackController::ClampFinite(float value, float fallback) {
    return std::isfinite(value) ? value : fallback;
}

}  // namespace meeting_audio
