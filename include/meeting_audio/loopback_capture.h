#pragma once

#include "meeting_audio/level_analyzer.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <string>

namespace meeting_audio {

class LoopbackCapture {
public:
    LoopbackCapture() = default;
    ~LoopbackCapture();

    LoopbackCapture(const LoopbackCapture&) = delete;
    LoopbackCapture& operator=(const LoopbackCapture&) = delete;

    bool Initialize(std::wstring* errorMessage);
    bool InitializeForEndpoint(const std::wstring& endpointId,
                               std::wstring* errorMessage);
    bool InitializeForProcess(DWORD processId, std::wstring* errorMessage);
    void SetVoiceBandSettings(VoiceBandSettings settings) { voiceBandSettings_ = settings; }
    bool Start(std::wstring* errorMessage);
    void Stop();

    bool ReadNext(AudioStats* stats, bool* hadPacket, std::wstring* errorMessage);

    const WAVEFORMATEX* format() const { return mixFormat_; }
    bool isProcessScoped() const { return processLoopback_; }

private:
    bool CompleteInitialization(std::wstring* errorMessage);
    void Reset();

    Microsoft::WRL::ComPtr<IMMDevice> device_;
    Microsoft::WRL::ComPtr<IAudioClient> audioClient_;
    Microsoft::WRL::ComPtr<IAudioCaptureClient> captureClient_;
    WAVEFORMATEX* mixFormat_ = nullptr;
    WAVEFORMATEX processFormat_{};
    bool ownsMixFormat_ = false;
    bool processLoopback_ = false;
    bool running_ = false;
    VoiceBandSettings voiceBandSettings_{};
    LoudnessAnalyzer loudnessAnalyzer_;
};

}  // namespace meeting_audio
