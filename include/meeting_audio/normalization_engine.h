#pragma once

#include "meeting_audio/feedback_controller.h"

#include <chrono>
#include <string>
#include <vector>

namespace meeting_audio {

#if defined(_MSC_VER)
#define MEETING_AUDIO_NOINLINE __declspec(noinline)
#else
#define MEETING_AUDIO_NOINLINE
#endif

struct SessionVolumeObservation {
    std::wstring instanceId;
    float scalar = 0.0f;
    bool active = false;
};

struct SessionVolumeCommand {
    std::wstring instanceId;
    float scalar = 0.0f;
};

struct NormalizationStep {
    FeedbackUpdate feedback;
    std::vector<SessionVolumeCommand> commands;
    bool externalChangeDetected = false;
};

struct SessionRestoreValue {
    std::wstring instanceId;
    float scalar = 0.0f;
};

class NormalizationEngine {
public:
    explicit NormalizationEngine(FeedbackControllerConfig config = {});

    void UpdateConfig(FeedbackControllerConfig config);

    bool Start(
        const std::vector<SessionVolumeObservation>& sessions,
        std::wstring* errorMessage);
    MEETING_AUDIO_NOINLINE bool Process(
        const AudioStats& stats,
        const std::vector<SessionVolumeObservation>& sessions,
        std::chrono::steady_clock::time_point now,
        NormalizationStep* step,
        std::wstring* errorMessage);

    bool started() const { return started_; }
    const std::vector<SessionRestoreValue>& restoreValues() const {
        return restoreValues_;
    }

private:
    struct SessionState {
        std::wstring instanceId;
        float baselineScalar = 0.0f;
        float lastCommandedScalar = 0.0f;
        float restoreScalar = 0.0f;
    };

    static float ClampScalar(float scalar);
    SessionState* FindState(const std::wstring& instanceId);
    const SessionState* FindState(const std::wstring& instanceId) const;

    FeedbackController controller_;
    std::vector<SessionState> states_;
    std::vector<SessionRestoreValue> restoreValues_;
    bool started_ = false;
};

}  // namespace meeting_audio

#undef MEETING_AUDIO_NOINLINE
