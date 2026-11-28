#pragma once

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <Windows.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace meeting_audio {

struct AudioSessionInfo {
    std::size_t index = 0;
    DWORD processId = 0;
    std::wstring sessionInstanceId;
    std::wstring displayName;
    std::wstring processPath;
    AudioSessionState state = AudioSessionStateInactive;
    float volumeScalar = 0.0f;
    bool muted = false;
};

inline bool HasPotentiallyAudibleSessionOutsideProcessTree(
    const std::vector<AudioSessionInfo>& endpointSessions,
    const std::vector<DWORD>& targetProcessIds,
    DWORD ignoredProcessId = 0) {
    return std::any_of(
        endpointSessions.begin(), endpointSessions.end(),
        [&targetProcessIds, ignoredProcessId](const AudioSessionInfo& session) {
            return session.state == AudioSessionStateActive &&
                !session.muted && session.volumeScalar > 0.001f &&
                session.processId != ignoredProcessId &&
                std::find(targetProcessIds.begin(), targetProcessIds.end(),
                    session.processId) == targetProcessIds.end();
        });
}

enum class AudioEndpointDirection {
    Playback,
    Capture,
};

struct AudioEndpointInfo {
    std::wstring id;
    std::wstring friendlyName;
    std::wstring formFactor;
    std::wstring containerId;
    AudioEndpointDirection direction = AudioEndpointDirection::Playback;
    DWORD state = 0;
    bool defaultConsole = false;
    bool defaultCommunications = false;
};

bool EnumerateAudioEndpoints(
    std::vector<AudioEndpointInfo>* endpoints,
    std::wstring* errorMessage);

bool EnumerateRenderEndpoints(
    std::vector<AudioEndpointInfo>* endpoints,
    std::wstring* errorMessage);

class SessionManager {
public:
    bool Refresh(std::wstring* errorMessage);
    bool RefreshForEndpoint(
        const std::wstring& endpointId,
        std::wstring* errorMessage);
    bool SetSessionVolume(
        std::size_t index,
        float scalar,
        std::wstring* errorMessage);
    bool SetSessionVolumeByProcessId(
        DWORD processId,
        float scalar,
        std::wstring* errorMessage);
    bool SetSessionVolumeByInstanceId(
        const std::wstring& sessionInstanceId,
        float scalar,
        std::wstring* errorMessage);
    bool GetSessionVolumesByProcessId(
        DWORD processId,
        std::vector<AudioSessionInfo>* matchingSessions,
        std::wstring* errorMessage);
    bool GetSessionVolumesByProcessIds(
        const std::vector<DWORD>& processIds,
        std::vector<AudioSessionInfo>* matchingSessions,
        std::wstring* errorMessage);
    bool GetSessionVolumeByProcessId(
        DWORD processId,
        float* scalar,
        std::wstring* errorMessage);
    bool SetSessionVolumeByProcessIds(
        const std::vector<DWORD>& processIds,
        float scalar,
        std::wstring* errorMessage);
    bool GetEndpointVolume(float* scalar, std::wstring* errorMessage);
    bool SetEndpointVolume(float scalar, std::wstring* errorMessage);

    const std::vector<AudioSessionInfo>& sessions() const { return sessions_; }
    const std::wstring& endpointId() const { return endpointId_; }

private:
    static std::wstring ProcessPath(DWORD processId);
    static std::wstring SessionStateName(AudioSessionState state);

    Microsoft::WRL::ComPtr<IMMDevice> device_;
    Microsoft::WRL::ComPtr<IAudioSessionManager2> sessionManager_;
    std::wstring endpointId_;
    std::vector<AudioSessionInfo> sessions_;
};

std::wstring ToString(AudioSessionState state);

}  // namespace meeting_audio
