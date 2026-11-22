#include "meeting_audio/loopback_capture.h"

#include <audioclientactivationparams.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/implements.h>

#include <algorithm>
#include <format>

namespace meeting_audio {
namespace {

std::wstring HResultMessage(HRESULT hr) {
    const auto code = static_cast<unsigned long>(hr);
    wchar_t* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
        FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(
        flags,
        nullptr,
        static_cast<DWORD>(hr),
        0,
        reinterpret_cast<LPWSTR>(&buffer),
        0,
        nullptr);

    if (length == 0 || buffer == nullptr) {
        return std::format(L"HRESULT 0x{:08X}", code);
    }

    std::wstring message(buffer, length);
    LocalFree(buffer);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n')) {
        message.pop_back();
    }
    if (message.empty()) {
        return std::format(L"HRESULT 0x{:08X}", code);
    }
    return std::format(L"{} (HRESULT 0x{:08X})", message, code);
}

void SetError(std::wstring* errorMessage, const wchar_t* operation, HRESULT hr) {
    if (errorMessage != nullptr) {
        *errorMessage = std::format(
            L"{} failed: HRESULT 0x{:08X} ({})",
            operation,
            static_cast<unsigned long>(hr),
            HResultMessage(hr));
    }
}

class ProcessLoopbackActivationHandler final
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          Microsoft::WRL::FtmBase,
          IActivateAudioInterfaceCompletionHandler> {
public:
    ProcessLoopbackActivationHandler()
        : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

    ~ProcessLoopbackActivationHandler() override {
        if (event_ != nullptr) {
            CloseHandle(event_);
        }
    }

    HANDLE event() const { return event_; }
    HRESULT result() const { return result_; }
    Microsoft::WRL::ComPtr<IAudioClient> audioClient() const { return audioClient_; }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(
        IActivateAudioInterfaceAsyncOperation* operation) override {
        if (operation == nullptr) {
            result_ = E_INVALIDARG;
            if (event_ != nullptr) {
                SetEvent(event_);
            }
            return S_OK;
        }

        HRESULT activationResult = E_FAIL;
        Microsoft::WRL::ComPtr<IUnknown> activatedInterface;
        const HRESULT hr = operation->GetActivateResult(
            &activationResult,
            &activatedInterface);
        result_ = FAILED(hr) ? hr : activationResult;

        if (SUCCEEDED(result_)) {
            if (activatedInterface == nullptr) {
                result_ = E_NOINTERFACE;
            } else {
                result_ = activatedInterface.As(&audioClient_);
            }
        }

        if (event_ != nullptr) {
            SetEvent(event_);
        }
        return S_OK;
    }

private:
    HANDLE event_ = nullptr;
    HRESULT result_ = E_PENDING;
    Microsoft::WRL::ComPtr<IAudioClient> audioClient_;
};

}  // namespace

LoopbackCapture::~LoopbackCapture() {
    Reset();
}

void LoopbackCapture::Reset() {
    if (audioClient_ != nullptr && running_) {
        audioClient_->Stop();
    }
    running_ = false;
    captureClient_.Reset();
    audioClient_.Reset();
    device_.Reset();
    if (mixFormat_ != nullptr && ownsMixFormat_) {
        CoTaskMemFree(mixFormat_);
    }
    mixFormat_ = nullptr;
    processFormat_ = {};
    ownsMixFormat_ = false;
    processLoopback_ = false;
    loudnessAnalyzer_.Reset();
}

bool LoopbackCapture::Initialize(std::wstring* errorMessage) {
    return InitializeForEndpoint(L"", errorMessage);
}

bool LoopbackCapture::InitializeForEndpoint(
    const std::wstring& endpointId,
    std::wstring* errorMessage) {
    Reset();

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        SetError(errorMessage, L"CoCreateInstance(MMDeviceEnumerator)", hr);
        return false;
    }

    hr = endpointId.empty()
        ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device_)
        : enumerator->GetDevice(endpointId.c_str(), &device_);
    if (FAILED(hr)) {
        SetError(errorMessage, endpointId.empty()
            ? L"GetDefaultAudioEndpoint"
            : L"IMMDeviceEnumerator::GetDevice", hr);
        return false;
    }

    hr = device_->Activate(
        __uuidof(IAudioClient),
        CLSCTX_ALL,
        nullptr,
        reinterpret_cast<void**>(audioClient_.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(errorMessage, L"IMMDevice::Activate(IAudioClient)", hr);
        return false;
    }

    return CompleteInitialization(errorMessage);
}

bool LoopbackCapture::InitializeForProcess(
    DWORD processId,
    std::wstring* errorMessage) {
    Reset();

    if (processId == 0) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A process ID is required for process loopback";
        }
        return false;
    }

    AUDIOCLIENT_ACTIVATION_PARAMS activationParams{};
    activationParams.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    activationParams.ProcessLoopbackParams.TargetProcessId = processId;
    activationParams.ProcessLoopbackParams.ProcessLoopbackMode =
        PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

    PROPVARIANT activationProperty{};
    activationProperty.vt = VT_BLOB;
    activationProperty.blob.cbSize = sizeof(activationParams);
    activationProperty.blob.pBlobData =
        reinterpret_cast<BYTE*>(&activationParams);

    auto handler = Microsoft::WRL::Make<ProcessLoopbackActivationHandler>();
    if (handler == nullptr || handler->event() == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Unable to create process loopback activation handler";
        }
        return false;
    }

    Microsoft::WRL::ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    const HRESULT hr = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &activationProperty,
        handler.Get(),
        operation.GetAddressOf());
    if (FAILED(hr)) {
        SetError(errorMessage, L"ActivateAudioInterfaceAsync", hr);
        return false;
    }

    const DWORD waitResult = WaitForSingleObject(handler->event(), 10000);
    if (waitResult != WAIT_OBJECT_0) {
        if (errorMessage != nullptr) {
            *errorMessage = waitResult == WAIT_TIMEOUT
                ? L"Process loopback activation timed out"
                : L"Process loopback activation wait failed";
        }
        return false;
    }

    if (FAILED(handler->result())) {
        SetError(errorMessage, L"Process loopback activation", handler->result());
        return false;
    }

    audioClient_ = handler->audioClient();
    if (audioClient_ == nullptr) {
        SetError(errorMessage, L"Process loopback activation returned no audio client", E_NOINTERFACE);
        return false;
    }

    processLoopback_ = true;
    return CompleteInitialization(errorMessage);
}

bool LoopbackCapture::CompleteInitialization(std::wstring* errorMessage) {
    if (audioClient_ == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Audio client is not initialized";
        }
        return false;
    }

    HRESULT hr = S_OK;
    if (processLoopback_) {
        processFormat_ = {};
        processFormat_.wFormatTag = WAVE_FORMAT_PCM;
        processFormat_.nChannels = 2;
        processFormat_.nSamplesPerSec = 44100;
        processFormat_.wBitsPerSample = 16;
        processFormat_.nBlockAlign =
            processFormat_.nChannels * processFormat_.wBitsPerSample / 8;
        processFormat_.nAvgBytesPerSec =
            processFormat_.nSamplesPerSec * processFormat_.nBlockAlign;
        mixFormat_ = &processFormat_;
    } else {
        hr = audioClient_->GetMixFormat(&mixFormat_);
        if (FAILED(hr) || mixFormat_ == nullptr) {
            SetError(errorMessage, L"IAudioClient::GetMixFormat", FAILED(hr) ? hr : E_FAIL);
            return false;
        }
        ownsMixFormat_ = true;
    }

    if (!loudnessAnalyzer_.Initialize(*mixFormat_, voiceBandSettings_)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Unable to initialize LUFS analyzer for the capture format";
        }
        return false;
    }

    DWORD streamFlags = AUDCLNT_STREAMFLAGS_LOOPBACK;
    if (processLoopback_) {
        streamFlags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
    }

    hr = audioClient_->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        streamFlags,
        0,
        0,
        mixFormat_,
        nullptr);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioClient::Initialize(loopback)", hr);
        return false;
    }

    hr = audioClient_->GetService(
        __uuidof(IAudioCaptureClient),
        reinterpret_cast<void**>(captureClient_.GetAddressOf()));
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioClient::GetService(IAudioCaptureClient)", hr);
        return false;
    }

    return true;
}

bool LoopbackCapture::Start(std::wstring* errorMessage) {
    if (audioClient_ == nullptr || captureClient_ == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Start called before successful Initialize";
        }
        return false;
    }

    const HRESULT hr = audioClient_->Start();
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioClient::Start", hr);
        return false;
    }

    running_ = true;
    return true;
}

void LoopbackCapture::Stop() {
    if (audioClient_ != nullptr && running_) {
        audioClient_->Stop();
    }
    running_ = false;
}

bool LoopbackCapture::ReadNext(
    AudioStats* stats,
    bool* hadPacket,
    std::wstring* errorMessage) {
    if (stats == nullptr || hadPacket == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"ReadNext received a null output argument";
        }
        return false;
    }

    *stats = AudioStats{};
    *hadPacket = false;

    if (!running_ || captureClient_ == nullptr || mixFormat_ == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"ReadNext called before a running capture";
        }
        return false;
    }

    UINT32 packetFrames = 0;
    HRESULT hr = captureClient_->GetNextPacketSize(&packetFrames);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioCaptureClient::GetNextPacketSize", hr);
        return false;
    }

    if (packetFrames == 0) {
        return true;
    }

    BYTE* data = nullptr;
    DWORD bufferFlags = 0;
    UINT64 devicePosition = 0;
    UINT64 performanceCounter = 0;
    hr = captureClient_->GetBuffer(
        &data,
        &packetFrames,
        &bufferFlags,
        &devicePosition,
        &performanceCounter);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioCaptureClient::GetBuffer", hr);
        return false;
    }

    const auto loudness = loudnessAnalyzer_.Analyze(
        data, packetFrames, *mixFormat_, bufferFlags);
    if (voiceBandSettings_.enabled) {
        stats->frames = loudness.frames;
        stats->rmsDbfs = loudness.rmsDbfs;
        stats->peakDbfs = loudness.peakDbfs;
        stats->silent = loudness.silent;
    } else {
        *stats = LevelAnalyzer::Analyze(data, packetFrames, *mixFormat_, bufferFlags);
    }
    stats->momentaryLufs = loudness.momentaryLufs;
    stats->shortTermLufs = loudness.shortTermLufs;
    stats->momentaryLufsValid = loudness.momentaryValid;
    stats->shortTermLufsValid = loudness.shortTermValid;
    *hadPacket = true;

    hr = captureClient_->ReleaseBuffer(packetFrames);
    if (FAILED(hr)) {
        SetError(errorMessage, L"IAudioCaptureClient::ReleaseBuffer", hr);
        return false;
    }

    return true;
}

}  // namespace meeting_audio
