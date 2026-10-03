#include <Windows.h>
#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <roapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iostream>
#include <limits>
#include <string>

namespace {

using Microsoft::WRL::ComPtr;

constexpr double kPi = 3.14159265358979323846;

std::wstring HResultMessage(HRESULT hr) {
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
        return std::format(L"HRESULT 0x{:08X}", static_cast<unsigned long>(hr));
    }

    std::wstring result(buffer, length);
    LocalFree(buffer);
    while (!result.empty() &&
           (result.back() == L'\r' || result.back() == L'\n')) {
        result.pop_back();
    }
    if (result.empty()) {
        return std::format(L"HRESULT 0x{:08X}", static_cast<unsigned long>(hr));
    }
    return result;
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

bool TryParseInteger(const wchar_t* value, long* result) {
    if (value == nullptr || result == nullptr || *value == L'\0') {
        return false;
    }
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(value, &end, 10);
    if (end == value || *end != L'\0') {
        return false;
    }
    *result = parsed;
    return true;
}

bool TryParseDouble(const wchar_t* value, double* result) {
    if (value == nullptr || result == nullptr || *value == L'\0') {
        return false;
    }
    wchar_t* end = nullptr;
    const double parsed = std::wcstod(value, &end);
    if (end == value || *end != L'\0' || !std::isfinite(parsed)) {
        return false;
    }
    *result = parsed;
    return true;
}

class ToneSource {
public:
    ~ToneSource() {
        Stop();
        if (format_ != nullptr) {
            CoTaskMemFree(format_);
        }
        if (event_ != nullptr) {
            CloseHandle(event_);
        }
    }

    bool Initialize(std::wstring* errorMessage) {
        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_ALL,
            IID_PPV_ARGS(&enumerator));
        if (FAILED(hr)) {
            SetError(errorMessage, L"CoCreateInstance(MMDeviceEnumerator)", hr);
            return false;
        }

        ComPtr<IMMDevice> device;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (FAILED(hr)) {
            SetError(errorMessage, L"GetDefaultAudioEndpoint", hr);
            return false;
        }

        hr = device->Activate(
            __uuidof(IAudioClient),
            CLSCTX_ALL,
            nullptr,
            reinterpret_cast<void**>(audioClient_.GetAddressOf()));
        if (FAILED(hr)) {
            SetError(errorMessage, L"IMMDevice::Activate(IAudioClient)", hr);
            return false;
        }

        hr = audioClient_->GetMixFormat(&format_);
        if (FAILED(hr) || format_ == nullptr) {
            SetError(errorMessage, L"IAudioClient::GetMixFormat", FAILED(hr) ? hr : E_FAIL);
            return false;
        }
        if (format_->nChannels == 0 || format_->nBlockAlign == 0 ||
            format_->nSamplesPerSec == 0) {
            if (errorMessage != nullptr) {
                *errorMessage = L"The default render format is invalid";
            }
            return false;
        }

        if (format_->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
            floatFormat_ = true;
        } else if (format_->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                   format_->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) -
                       sizeof(WAVEFORMATEX)) {
            const auto& extensible =
                reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(*format_);
            floatFormat_ = IsEqualGUID(
                extensible.SubFormat,
                KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
            validBits_ = extensible.Samples.wValidBitsPerSample;
        }
        if (validBits_ == 0) {
            validBits_ = format_->wBitsPerSample;
        }

        const bool supportedPcm = !floatFormat_ &&
            (validBits_ == 16 || validBits_ == 24 || validBits_ == 32);
        const bool supportedFloat = floatFormat_ &&
            format_->wBitsPerSample == 32 &&
            format_->nBlockAlign / format_->nChannels >= sizeof(float);
        if (!supportedPcm && !supportedFloat) {
            if (errorMessage != nullptr) {
                *errorMessage = L"The default render format is not supported by the test tone source";
            }
            return false;
        }

        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event_ == nullptr) {
            if (errorMessage != nullptr) {
                *errorMessage = L"CreateEvent failed for the tone source";
            }
            return false;
        }

        constexpr REFERENCE_TIME kBufferDuration = 2000000;
        hr = audioClient_->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
            kBufferDuration,
            0,
            format_,
            nullptr);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioClient::Initialize(render)", hr);
            return false;
        }

        hr = audioClient_->SetEventHandle(event_);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioClient::SetEventHandle", hr);
            return false;
        }

        hr = audioClient_->GetBufferSize(&bufferFrames_);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioClient::GetBufferSize", hr);
            return false;
        }

        hr = audioClient_->GetService(
            __uuidof(IAudioRenderClient),
            reinterpret_cast<void**>(renderClient_.GetAddressOf()));
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioClient::GetService(IAudioRenderClient)", hr);
            return false;
        }
        return true;
    }

    bool Run(
        int durationSeconds,
        double frequencyHz,
        double amplitude,
        std::wstring* errorMessage) {
        if (audioClient_ == nullptr || renderClient_ == nullptr ||
            event_ == nullptr || format_ == nullptr) {
            if (errorMessage != nullptr) {
                *errorMessage = L"Tone source was not initialized";
            }
            return false;
        }

        if (!FillAvailable(frequencyHz, amplitude, errorMessage)) {
            return false;
        }

        HRESULT hr = audioClient_->Start();
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioClient::Start", hr);
            return false;
        }
        running_ = true;

        const auto deadline = std::chrono::steady_clock::now() +
            std::chrono::seconds(durationSeconds);
        while (std::chrono::steady_clock::now() < deadline) {
            const DWORD waitResult = WaitForSingleObject(event_, 1000);
            if (waitResult == WAIT_FAILED) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"WaitForSingleObject failed for the tone source";
                }
                Stop();
                return false;
            }
            if (!FillAvailable(frequencyHz, amplitude, errorMessage)) {
                Stop();
                return false;
            }
        }

        Stop();
        return true;
    }

private:
    bool FillAvailable(
        double frequencyHz,
        double amplitude,
        std::wstring* errorMessage) {
        UINT32 padding = 0;
        HRESULT hr = audioClient_->GetCurrentPadding(&padding);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioClient::GetCurrentPadding", hr);
            return false;
        }
        if (padding > bufferFrames_) {
            if (errorMessage != nullptr) {
                *errorMessage = L"The render buffer reported invalid padding";
            }
            return false;
        }

        const UINT32 frames = bufferFrames_ - padding;
        if (frames == 0) {
            return true;
        }

        BYTE* data = nullptr;
        hr = renderClient_->GetBuffer(frames, &data);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioRenderClient::GetBuffer", hr);
            return false;
        }

        const UINT32 channels = format_->nChannels;
        const UINT32 bytesPerSample = format_->nBlockAlign / channels;
        const double phaseStep = 2.0 * kPi * frequencyHz /
            static_cast<double>(format_->nSamplesPerSec);
        for (UINT32 frame = 0; frame < frames; ++frame) {
            const float sample = static_cast<float>(
                std::sin(phase_) * std::clamp(amplitude, 0.0, 1.0));
            phase_ += phaseStep;
            if (phase_ >= 2.0 * kPi) {
                phase_ = std::fmod(phase_, 2.0 * kPi);
            }

            BYTE* frameData = data + frame * format_->nBlockAlign;
            for (UINT32 channel = 0; channel < channels; ++channel) {
                WriteSample(frameData + channel * bytesPerSample, sample, bytesPerSample);
            }
        }

        hr = renderClient_->ReleaseBuffer(frames, 0);
        if (FAILED(hr)) {
            SetError(errorMessage, L"IAudioRenderClient::ReleaseBuffer", hr);
            return false;
        }
        return true;
    }

    void WriteSample(BYTE* destination, float sample, UINT32 bytesPerSample) const {
        if (floatFormat_ && bytesPerSample >= sizeof(float)) {
            std::memcpy(destination, &sample, sizeof(sample));
            return;
        }

        if (validBits_ == 16 && bytesPerSample >= sizeof(std::int16_t)) {
            const auto value = static_cast<std::int16_t>(std::lrintf(sample * 32767.0f));
            std::memcpy(destination, &value, sizeof(value));
            return;
        }

        if (validBits_ == 24 && bytesPerSample == 3) {
            const auto value = static_cast<std::int32_t>(
                std::lrintf(sample * 8388607.0f));
            destination[0] = static_cast<BYTE>(value & 0xFF);
            destination[1] = static_cast<BYTE>((value >> 8) & 0xFF);
            destination[2] = static_cast<BYTE>((value >> 16) & 0xFF);
            return;
        }

        if (validBits_ == 24 || validBits_ == 32) {
            const auto value = static_cast<std::int32_t>(
                std::lrintf(sample * 2147483647.0f));
            std::memcpy(
                destination,
                &value,
                std::min<UINT32>(bytesPerSample, sizeof(value)));
        }
    }

    void Stop() {
        if (audioClient_ != nullptr && running_) {
            audioClient_->Stop();
        }
        running_ = false;
    }

    ComPtr<IAudioClient> audioClient_;
    ComPtr<IAudioRenderClient> renderClient_;
    WAVEFORMATEX* format_ = nullptr;
    HANDLE event_ = nullptr;
    UINT32 bufferFrames_ = 0;
    UINT16 validBits_ = 0;
    bool floatFormat_ = false;
    bool running_ = false;
    double phase_ = 0.0;
};

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    long durationSeconds = 15;
    double frequencyHz = 440.0;
    double amplitude = 0.1;
    if (argc > 1 && !TryParseInteger(argv[1], &durationSeconds)) {
        std::wcerr << L"Usage: meeting_tone_source [seconds] [frequency-hz] [amplitude]\n";
        return 1;
    }
    if (argc > 2 && !TryParseDouble(argv[2], &frequencyHz)) {
        std::wcerr << L"Frequency must be a finite number.\n";
        return 1;
    }
    if (argc > 3 && !TryParseDouble(argv[3], &amplitude)) {
        std::wcerr << L"Amplitude must be a finite number.\n";
        return 1;
    }
    if (argc > 4 || durationSeconds <= 0 || durationSeconds > 3600 ||
        frequencyHz <= 0.0 || frequencyHz > 20000.0 ||
        amplitude <= 0.0 || amplitude > 1.0) {
        std::wcerr << L"Usage: meeting_tone_source [seconds 1..3600] "
                      L"[frequency-hz 0..20000] [amplitude 0..1]\n";
        return 1;
    }

    const HRESULT initResult = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(initResult)) {
        std::wcerr << std::format(
            L"COM initialization failed: HRESULT 0x{:08X}\n",
            static_cast<unsigned long>(initResult));
        return 1;
    }

    std::wcout << std::format(
        L"tone-source pid={} duration={} frequency={:.1f}Hz amplitude={:.3f}\n",
        GetCurrentProcessId(),
        durationSeconds,
        frequencyHz,
        amplitude);

    bool ran = false;
    {
        ToneSource source;
        std::wstring error;
        const bool initialized = source.Initialize(&error);
        ran = initialized && source.Run(
            static_cast<int>(durationSeconds),
            frequencyHz,
            amplitude,
            &error);
        if (!ran) {
            std::wcerr << L"Tone source failed: " << error << L"\n";
        }
    }

    RoUninitialize();
    return ran ? 0 : 1;
}
