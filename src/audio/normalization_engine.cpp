#include "meeting_audio/normalization_engine.h"

#include <algorithm>
#include <cmath>

namespace meeting_audio {
namespace {

constexpr float kMinimumCommandChangeDb = 0.05f;
constexpr float kApoEngagementErrorDb = 2.0f;
constexpr float kMaximumSessionScalar = 0.999f;
constexpr float kSessionMaximumSaturationToleranceDb = 0.05f;
constexpr std::uint32_t kRequiredApoAtLimitObservations = 2;
constexpr auto kRequiredApoAtLimitDuration = std::chrono::milliseconds(800);

bool IsValidInstanceId(const std::wstring& instanceId) {
    return !instanceId.empty();
}

}  // namespace

NormalizationEngine::NormalizationEngine(FeedbackControllerConfig config)
    : controller_(config) {}

void NormalizationEngine::UpdateConfig(FeedbackControllerConfig config) {
    controller_.SetConfig(config);
}

bool NormalizationEngine::Start(
    const std::vector<SessionVolumeObservation>& sessions,
    std::wstring* errorMessage) {
    states_.clear();
    restoreValues_.clear();
    started_ = false;
    lastCommandedApoGainDb_ = 0.0f;
    apoAtLimitSince_ = {};
    apoAtLimitObservationCount_ = 0;
    apoSilenceSince_ = {};

    if (sessions.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"At least one audio session is required";
        }
        return false;
    }

    for (const auto& session : sessions) {
        if (!IsValidInstanceId(session.instanceId)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Every audio session must have an instance ID";
            }
            states_.clear();
            return false;
        }
        if (FindState(session.instanceId) != nullptr) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Audio session instance IDs must be unique";
            }
            states_.clear();
            return false;
        }

        const float scalar = ClampScalar(session.scalar);
        states_.push_back({session.instanceId, scalar, scalar, scalar});
        restoreValues_.push_back({session.instanceId, scalar});
    }

    const auto reference = std::find_if(
        sessions.begin(),
        sessions.end(),
        [](const SessionVolumeObservation& session) {
            return session.active;
        });
    const auto& referenceSession = reference == sessions.end()
        ? sessions.front()
        : *reference;
    controller_.Reset(ClampScalar(referenceSession.scalar));
    started_ = true;
    return true;
}

bool NormalizationEngine::Process(
    const AudioStats& stats,
    const std::vector<SessionVolumeObservation>& sessions,
    std::chrono::steady_clock::time_point now,
    NormalizationStep* step,
    std::wstring* errorMessage) {
    if (step == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An output normalization step is required";
        }
        return false;
    }
    *step = NormalizationStep{};

    if (!started_) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Start the normalization engine before processing";
        }
        return false;
    }
    if (sessions.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The target process has no readable audio sessions";
        }
        return false;
    }

    for (std::size_t index = 0; index < sessions.size(); ++index) {
        const auto& session = sessions[index];
        if (!IsValidInstanceId(session.instanceId)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Every audio session must have an instance ID";
            }
            return false;
        }
        if (std::any_of(
                sessions.begin(),
                sessions.begin() + index,
                [&session](const SessionVolumeObservation& previous) {
                    return previous.instanceId == session.instanceId;
                })) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Audio session instance IDs must be unique";
            }
            return false;
        }
        if (FindState(session.instanceId) == nullptr) {
            const float scalar = ClampScalar(session.scalar);
            states_.push_back({session.instanceId, scalar, scalar, scalar});
            restoreValues_.push_back({session.instanceId, scalar});
        }
    }

    const auto reference = std::find_if(
        sessions.begin(),
        sessions.end(),
        [](const SessionVolumeObservation& session) {
            return session.active;
        });
    const auto& referenceSession = reference == sessions.end()
        ? sessions.front()
        : *reference;

    for (const auto& session : sessions) {
        auto* state = FindState(session.instanceId);
        if (state == nullptr) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Unable to track the target audio session";
            }
            return false;
        }

        const float observedScalar = ClampScalar(session.scalar);
        const float differenceDb = std::abs(
            FeedbackController::ScalarToDb(observedScalar) -
            FeedbackController::ScalarToDb(state->lastCommandedScalar));
        if (differenceDb > controller_.externalChangeToleranceDb()) {
            state->baselineScalar = observedScalar;
            state->lastCommandedScalar = observedScalar;
            step->externalChangeDetected = true;
        }
    }

    if (step->externalChangeDetected) {
        controller_.NotifyExternalVolumeChange(
            ClampScalar(referenceSession.scalar),
            now);
    }

    step->feedback = controller_.Update(stats, now);
    const float referenceSessionHeadroomDb = -FeedbackController::ScalarToDb(
        controller_.baselineSessionScalar());
    const float sessionCorrectionDb = std::min(
        step->feedback.correctionDb, referenceSessionHeadroomDb);
    step->feedback.sessionScalar = FeedbackController::DbToScalar(
        FeedbackController::ScalarToDb(controller_.baselineSessionScalar()) +
        sessionCorrectionDb);

    bool allActiveSessionsAtLimit = false;
    if (controller_.apoCompensationEnabled()) {
        std::size_t activeSessionCount = 0;
        allActiveSessionsAtLimit = true;
        for (const auto& session : sessions) {
            if (!session.active || session.muted) {
                continue;
            }
            ++activeSessionCount;
            if (ClampScalar(session.scalar) < kMaximumSessionScalar) {
                allActiveSessionsAtLimit = false;
                break;
            }
        }
        allActiveSessionsAtLimit =
            allActiveSessionsAtLimit && activeSessionCount > 0;
    }

    const bool apoEngagementCandidate =
        controller_.enabled() &&
        controller_.apoCompensationEnabled() &&
        allActiveSessionsAtLimit &&
        !step->feedback.silent &&
        !step->feedback.metricUnavailable &&
        !step->feedback.externalHold &&
        step->feedback.errorDb > kApoEngagementErrorDb;
    if (apoEngagementCandidate) {
        apoSilenceSince_ = {};
        if (apoAtLimitObservationCount_ == 0 ||
            now < apoAtLimitSince_) {
            apoAtLimitSince_ = now;
            apoAtLimitObservationCount_ = 1;
        } else if (apoAtLimitObservationCount_ <
            kRequiredApoAtLimitObservations) {
            ++apoAtLimitObservationCount_;
        }
    } else if (controller_.enabled() &&
        controller_.apoCompensationEnabled() &&
        allActiveSessionsAtLimit &&
        !step->feedback.externalHold &&
        step->feedback.silent && lastCommandedApoGainDb_ > 0.0f) {
        if (apoSilenceSince_ == std::chrono::steady_clock::time_point{}) {
            apoSilenceSince_ = now;
        }
        if (now - apoSilenceSince_ >= std::chrono::seconds(1)) {
            apoAtLimitSince_ = {};
            apoAtLimitObservationCount_ = 0;
        }
    } else {
        apoAtLimitSince_ = {};
        apoAtLimitObservationCount_ = 0;
        apoSilenceSince_ = {};
    }

    const bool apoAtLimitConfirmed =
        apoEngagementCandidate &&
        apoAtLimitObservationCount_ >= kRequiredApoAtLimitObservations &&
        now - apoAtLimitSince_ >= kRequiredApoAtLimitDuration;
    const float residualCorrectionDb = std::clamp(
        step->feedback.correctionDb - referenceSessionHeadroomDb,
        0.0f, controller_.maxApoCompensationDb());
    if (apoAtLimitConfirmed && residualCorrectionDb > 0.0f) {
        step->apoTargetGainDb = residualCorrectionDb;
        step->apoGainAuthorized = true;
        apoSilenceSince_ = {};
    } else if (step->feedback.silent &&
        apoSilenceSince_ != std::chrono::steady_clock::time_point{} &&
        now >= apoSilenceSince_ &&
        now - apoSilenceSince_ < std::chrono::seconds(1) &&
        lastCommandedApoGainDb_ > 0.0f) {
        step->apoTargetGainDb = lastCommandedApoGainDb_;
        step->apoGainAuthorized = true;
    }
    step->shouldSetApoGain = std::abs(
        step->apoTargetGainDb - lastCommandedApoGainDb_) >
        kMinimumCommandChangeDb;
    if (step->shouldSetApoGain) {
        lastCommandedApoGainDb_ = step->apoTargetGainDb;
    }

    const bool canCommandSessionVolume = controller_.enabled() &&
        !step->feedback.silent && !step->feedback.metricUnavailable &&
        !step->feedback.externalHold;
    if (canCommandSessionVolume) {
        step->commands.reserve(sessions.size());
        for (const auto& session : sessions) {
            auto* state = FindState(session.instanceId);
            if (state == nullptr) {
                continue;
            }

            const float stateHeadroomDb = -FeedbackController::ScalarToDb(
                state->baselineScalar);
            const float stateSessionCorrectionDb = std::min(
                step->feedback.correctionDb, stateHeadroomDb);
            const float remainingHeadroomDb = stateHeadroomDb -
                stateSessionCorrectionDb;
            const float desiredScalar = remainingHeadroomDb <=
                    kSessionMaximumSaturationToleranceDb
                ? 1.0f
                : FeedbackController::DbToScalar(
                    FeedbackController::ScalarToDb(state->baselineScalar) +
                    stateSessionCorrectionDb);
            const float changeDb = std::abs(
                FeedbackController::ScalarToDb(desiredScalar) -
                FeedbackController::ScalarToDb(state->lastCommandedScalar));
            if (changeDb <= kMinimumCommandChangeDb) {
                continue;
            }

            step->commands.push_back({session.instanceId, desiredScalar});
            state->lastCommandedScalar = desiredScalar;
        }
        if (!step->commands.empty()) {
            controller_.AcknowledgeVolumeSet(step->feedback.sessionScalar);
        }
    }
    return true;
}

float NormalizationEngine::ClampScalar(float scalar) {
    if (!std::isfinite(scalar)) {
        return 0.0f;
    }
    return std::clamp(scalar, 0.0f, 1.0f);
}

NormalizationEngine::SessionState* NormalizationEngine::FindState(
    const std::wstring& instanceId) {
    const auto found = std::find_if(
        states_.begin(),
        states_.end(),
        [&instanceId](const SessionState& state) {
            return state.instanceId == instanceId;
        });
    return found == states_.end() ? nullptr : &*found;
}

const NormalizationEngine::SessionState* NormalizationEngine::FindState(
    const std::wstring& instanceId) const {
    const auto found = std::find_if(
        states_.begin(),
        states_.end(),
        [&instanceId](const SessionState& state) {
            return state.instanceId == instanceId;
        });
    return found == states_.end() ? nullptr : &*found;
}

}  // namespace meeting_audio
