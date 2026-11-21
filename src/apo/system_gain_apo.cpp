#include "meeting_audio/system_gain_control.h"
#include "meeting_audio/system_gain_apo.h"
#include "meeting_audio/system_gain_meter.h"
#include "meeting_audio/system_gain_stage.h"

#include <Windows.h>
#include <audioenginebaseapo.h>
#include <mmdeviceapi.h>
#include <TraceLoggingProvider.h>

#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <new>
#include <string>

#include <wrl/client.h>

namespace {

TRACELOGGING_DEFINE_PROVIDER(
    g_systemGainApoTrace,
    "MeetingAudioNormalizer.SystemGainApo",
    (0xe591d539, 0x47d8, 0x4c8b, 0xaf, 0x72, 0x0e, 0x74, 0x37, 0x11, 0xa2, 0xc4));

INIT_ONCE g_systemGainApoTraceInitOnce = INIT_ONCE_STATIC_INIT;
std::atomic<long> g_liveObjects{0};
constexpr float kCompensationRiseDbPerSecond = 3.0f;
constexpr float kCompensationReleaseDbPerSecond = 12.0f;

BOOL CALLBACK RegisterSystemGainApoTrace(PINIT_ONCE, PVOID, PVOID*) noexcept {
    TraceLoggingRegister(g_systemGainApoTrace);
    return TRUE;
}

void TraceSystemGainApoActivation(const char* stage, HRESULT result) noexcept {
    if (!InitOnceExecuteOnce(&g_systemGainApoTraceInitOnce,
            RegisterSystemGainApoTrace, nullptr, nullptr)) {
        return;
    }
    TraceLoggingWrite(g_systemGainApoTrace, "ApoActivation",
        TraceLoggingString(stage, "Stage"),
        TraceLoggingUInt32(static_cast<UINT32>(result), "HResult"));
}

void TraceSystemGainApoInitialization(
    const char* stage,
    HRESULT result,
    UINT32 dataSize = 0,
    UINT32 initSize = 0,
    BOOL discoveryOnly = FALSE,
    BOOL hasDeviceCollection = FALSE,
    UINT32 deviceCount = 0,
    BOOL mappingOpened = FALSE,
    DWORD mappingError = ERROR_SUCCESS,
    BOOL endpointRegistered = FALSE,
    UINT32 endpointSlot = meeting_audio::SystemGainControl::kInvalidEndpointSlot,
    const wchar_t* endpointId = L"",
    const wchar_t* detail = L"") noexcept {
    if (!InitOnceExecuteOnce(&g_systemGainApoTraceInitOnce,
            RegisterSystemGainApoTrace, nullptr, nullptr)) {
        return;
    }
    TraceLoggingWrite(g_systemGainApoTrace, "ApoInitialize",
        TraceLoggingString(stage, "Stage"),
        TraceLoggingUInt32(static_cast<UINT32>(result), "HResult"),
        TraceLoggingUInt32(dataSize, "DataSize"),
        TraceLoggingUInt32(initSize, "InitSize"),
        TraceLoggingBool(discoveryOnly != FALSE, "DiscoveryOnly"),
        TraceLoggingBool(hasDeviceCollection != FALSE, "HasDeviceCollection"),
        TraceLoggingUInt32(deviceCount, "DeviceCount"),
        TraceLoggingBool(mappingOpened != FALSE, "MappingOpened"),
        TraceLoggingUInt32(mappingError, "MappingError"),
        TraceLoggingBool(endpointRegistered != FALSE, "EndpointRegistered"),
        TraceLoggingUInt32(endpointSlot, "EndpointSlot"),
        TraceLoggingWideString(endpointId, "EndpointId"),
        TraceLoggingWideString(detail, "Detail"));
}

std::wstring ControlMappingName() {
#if defined(MEETING_AUDIO_SYSTEM_GAIN_APO_TEST_LOCAL_MAPPING)
    return L"Local\\MeetingAudioNormalizer.SystemGain.ApoTest." +
        std::to_wstring(GetCurrentProcessId());
#else
    return meeting_audio::SystemGainControl::kDefaultMappingName;
#endif
}

meeting_audio::SystemGainControl* OpenProcessControl(
    std::wstring* errorMessage) {
    static std::mutex controlMutex;
    static meeting_audio::SystemGainControl control;
    static bool opened = false;

    std::lock_guard<std::mutex> lock(controlMutex);
    if (!opened) {
        opened = control.Open(ControlMappingName(), true, errorMessage);
    }
    return opened ? &control : nullptr;
}

bool IsFloat32Format(IAudioMediaType* mediaType,
                     const WAVEFORMATEX** format = nullptr) noexcept {
    if (mediaType == nullptr) {
        return false;
    }
    const WAVEFORMATEX* waveFormat = mediaType->GetAudioFormat();
    if (waveFormat == nullptr || waveFormat->nChannels == 0 ||
        waveFormat->nSamplesPerSec == 0 || waveFormat->wBitsPerSample != 32) {
        return false;
    }
    bool isFloat = waveFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (waveFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        waveFormat->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(waveFormat);
        isFloat = extensible->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT &&
            extensible->Samples.wValidBitsPerSample == 32;
    }
    if (isFloat && format != nullptr) {
        *format = waveFormat;
    }
    return isFloat;
}

class SystemGainApo final : public IAudioProcessingObject,
                            public IAudioProcessingObjectRT,
                            public IAudioProcessingObjectConfiguration,
                            public IAudioSystemEffects2 {
public:
    SystemGainApo(IUnknown* outer, REFCLSID classId)
        : classId_(classId), innerUnknown_(this), controllingUnknown_(outer != nullptr
            ? outer : static_cast<IUnknown*>(&innerUnknown_)) {
        g_liveObjects.fetch_add(1, std::memory_order_relaxed);
    }

    ~SystemGainApo() {
        g_liveObjects.fetch_sub(1, std::memory_order_relaxed);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                             void** object) override {
        return controllingUnknown_->QueryInterface(interfaceId, object);
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return controllingUnknown_->AddRef();
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return controllingUnknown_->Release();
    }

    HRESULT NondelegatingQueryInterface(REFIID interfaceId, void** object) {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (interfaceId == __uuidof(IUnknown)) {
            *object = static_cast<IUnknown*>(&innerUnknown_);
            NondelegatingAddRef();
            return S_OK;
        }
        if (interfaceId == __uuidof(IAudioProcessingObject)) {
            *object = static_cast<IAudioProcessingObject*>(this);
        } else if (interfaceId == __uuidof(IAudioProcessingObjectRT)) {
            *object = static_cast<IAudioProcessingObjectRT*>(this);
        } else if (interfaceId == __uuidof(IAudioProcessingObjectConfiguration)) {
            *object = static_cast<IAudioProcessingObjectConfiguration*>(this);
        } else if (interfaceId == __uuidof(IAudioSystemEffects2)) {
            *object = static_cast<IAudioSystemEffects2*>(this);
        } else if (interfaceId == __uuidof(IAudioSystemEffects)) {
            *object = static_cast<IAudioSystemEffects*>(
                static_cast<IAudioSystemEffects2*>(this));
        } else {
            return E_NOINTERFACE;
        }
        controllingUnknown_->AddRef();
        return S_OK;
    }

    ULONG NondelegatingAddRef() {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }

    ULONG NondelegatingRelease() {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&references_));
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        gainStage_.Reset();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetLatency(HNSTIME* latency) override {
        if (latency == nullptr) {
            return E_POINTER;
        }
        *latency = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRegistrationProperties(
        APO_REG_PROPERTIES** properties) override {
        if (properties == nullptr) {
            TraceSystemGainApoActivation("GetRegistrationPropertiesNullOutput",
                E_POINTER);
            return E_POINTER;
        }
        *properties = nullptr;
        // The INF's APOInterface0 declares the primary APO interface. The
        // remaining standard interfaces are queried from this COM object but
        // are not additional registration IIDs.
        constexpr UINT32 interfaceCount = 1;
        constexpr std::size_t allocationSize = sizeof(APO_REG_PROPERTIES) +
            (interfaceCount - 1) * sizeof(IID);
        auto* registration = static_cast<APO_REG_PROPERTIES*>(
            CoTaskMemAlloc(allocationSize));
        if (registration == nullptr) {
            TraceSystemGainApoActivation("GetRegistrationPropertiesOutOfMemory",
                E_OUTOFMEMORY);
            return E_OUTOFMEMORY;
        }
        std::memset(registration, 0, allocationSize);
        registration->clsid = classId_;
        registration->Flags = static_cast<APO_FLAG>(
            APO_FLAG_DEFAULT | APO_FLAG_INPLACE);
        wcscpy_s(registration->szFriendlyName,
            L"Meeting Audio Normalizer system gain");
        wcscpy_s(registration->szCopyrightInfo,
            L"Meeting Audio Normalizer");
        registration->u32MajorVersion = 1;
        registration->u32MinorVersion = 0;
        registration->u32MinInputConnections = 1;
        registration->u32MaxInputConnections = 1;
        registration->u32MinOutputConnections = 1;
        registration->u32MaxOutputConnections = 1;
        registration->u32MaxInstances =
            meeting_audio::SystemGainControl::kEndpointSlotCount;
        registration->u32NumAPOInterfaces = interfaceCount;
        registration->iidAPOInterfaceList[0] = __uuidof(IAudioProcessingObject);
        *properties = registration;
        TraceSystemGainApoActivation("GetRegistrationPropertiesCompleted",
            S_OK);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Initialize(UINT32 dataSize, BYTE* data) override {
        TraceSystemGainApoInitialization("Entered", S_OK, dataSize);
        if (data == nullptr || dataSize < sizeof(APOInitBaseStruct)) {
            TraceSystemGainApoInitialization("InvalidBaseData", E_INVALIDARG,
                dataSize);
            return E_INVALIDARG;
        }
        const auto* init = reinterpret_cast<const APOInitBaseStruct*>(data);
        if (init->cbSize < sizeof(APOInitBaseStruct) || init->cbSize > dataSize) {
            TraceSystemGainApoInitialization("InvalidInitSize", E_INVALIDARG,
                dataSize, init->cbSize);
            return E_INVALIDARG;
        }
        if (init->clsid != classId_) {
            TraceSystemGainApoInitialization("InvalidClassId",
                APOERR_INVALID_APO_CLSID, dataSize, init->cbSize);
            return APOERR_INVALID_APO_CLSID;
        }

        endpointSlot_ = meeting_audio::SystemGainControl::kInvalidEndpointSlot;
        const APOInitSystemEffects* systemEffectsInit = nullptr;
        bool discoveryOnly = false;
        if (init->cbSize == sizeof(APOInitSystemEffects2)) {
            if (dataSize < sizeof(APOInitSystemEffects2)) {
                return E_INVALIDARG;
            }
            const auto* systemEffectsInit2 =
                reinterpret_cast<const APOInitSystemEffects2*>(data);
            systemEffectsInit = reinterpret_cast<const APOInitSystemEffects*>(data);
            discoveryOnly = systemEffectsInit2->InitializeForDiscoveryOnly != FALSE;
        } else if (init->cbSize == sizeof(APOInitSystemEffects)) {
            systemEffectsInit = reinterpret_cast<const APOInitSystemEffects*>(data);
        } else {
            TraceSystemGainApoInitialization("UnsupportedInitStructure",
                E_INVALIDARG, dataSize, init->cbSize);
            return E_INVALIDARG;
        }

        UINT deviceCount = 0;
        BOOL mappingOpened = FALSE;
        DWORD mappingError = ERROR_SUCCESS;
        BOOL endpointRegistered = FALSE;
        std::wstring endpointIdString;
        if (!discoveryOnly && systemEffectsInit != nullptr &&
            systemEffectsInit->pDeviceCollection != nullptr) {
            const BOOL hasDeviceCollection = TRUE;
            HRESULT result = systemEffectsInit->pDeviceCollection->GetCount(&deviceCount);
            if (FAILED(result) || deviceCount == 0) {
                TraceSystemGainApoInitialization("DeviceCollectionFailed",
                    FAILED(result) ? result : E_INVALIDARG, dataSize,
                    init->cbSize, discoveryOnly, hasDeviceCollection,
                    deviceCount);
                return FAILED(result) ? result : E_INVALIDARG;
            }
            Microsoft::WRL::ComPtr<IMMDevice> endpoint;
            result = systemEffectsInit->pDeviceCollection->Item(
                deviceCount - 1, endpoint.GetAddressOf());
            if (FAILED(result) || endpoint == nullptr) {
                TraceSystemGainApoInitialization("EndpointLookupFailed",
                    FAILED(result) ? result : E_INVALIDARG, dataSize,
                    init->cbSize, discoveryOnly, hasDeviceCollection,
                    deviceCount);
                return FAILED(result) ? result : E_INVALIDARG;
            }
            LPWSTR endpointId = nullptr;
            result = endpoint->GetId(&endpointId);
            if (FAILED(result) || endpointId == nullptr) {
                TraceSystemGainApoInitialization("EndpointIdFailed",
                    FAILED(result) ? result : E_INVALIDARG, dataSize,
                    init->cbSize, discoveryOnly, hasDeviceCollection,
                    deviceCount);
                CoTaskMemFree(endpointId);
                return FAILED(result) ? result : E_INVALIDARG;
            }
            endpointIdString = endpointId;
            CoTaskMemFree(endpointId);

            // Both system-effects initialization versions include the endpoint
            // collection. Register it so legacy Windows audio-engine calls can
            // use the same endpoint-bound control channel as version 2.
            std::wstring mappingDetail;
            control_ = OpenProcessControl(&mappingDetail);
            mappingOpened = control_ != nullptr ? TRUE : FALSE;
            if (!mappingOpened) {
                mappingError = GetLastError();
            } else {
                endpointRegistered = control_->RegisterApoEndpoint(
                    endpointIdString, &endpointSlot_) ? TRUE : FALSE;
            }
            TraceSystemGainApoInitialization("ControlChannelReady", S_OK,
                dataSize, init->cbSize, discoveryOnly, hasDeviceCollection,
                deviceCount, mappingOpened, mappingError, endpointRegistered,
                endpointSlot_, endpointIdString.c_str(), mappingDetail.c_str());
        } else {
            TraceSystemGainApoInitialization("NoRuntimeDeviceCollection",
                S_OK, dataSize, init->cbSize, discoveryOnly,
                systemEffectsInit != nullptr &&
                    systemEffectsInit->pDeviceCollection != nullptr,
                deviceCount);
        }

        // The mapping is established during APO initialization, never from
        // APOProcess. Missing control leaves playback at unity gain.
        initialized_ = true;
        TraceSystemGainApoInitialization("Completed", S_OK, dataSize,
            init->cbSize, discoveryOnly,
            systemEffectsInit != nullptr &&
                systemEffectsInit->pDeviceCollection != nullptr,
            deviceCount, mappingOpened, mappingError, endpointRegistered,
            endpointSlot_, endpointIdString.c_str());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEffectsList(
        LPGUID* effectIds, UINT* effectCount, HANDLE) override {
        if (effectIds == nullptr || effectCount == nullptr) {
            return E_POINTER;
        }
        *effectIds = nullptr;
        *effectCount = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsInputFormatSupported(
        IAudioMediaType* oppositeFormat,
        IAudioMediaType* requestedFormat,
        IAudioMediaType** supportedFormat) override {
        return NegotiateFormat(oppositeFormat, requestedFormat, supportedFormat);
    }

    HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(
        IAudioMediaType* oppositeFormat,
        IAudioMediaType* requestedFormat,
        IAudioMediaType** supportedFormat) override {
        return NegotiateFormat(oppositeFormat, requestedFormat, supportedFormat);
    }

    HRESULT STDMETHODCALLTYPE GetInputChannelCount(UINT32* channelCount) override {
        if (channelCount == nullptr) {
            return E_POINTER;
        }
        if (!locked_) {
            return APOERR_NOT_INITIALIZED;
        }
        *channelCount = channels_;
        return S_OK;
    }

    void STDMETHODCALLTYPE APOProcess(
        UINT32 inputConnectionCount,
        APO_CONNECTION_PROPERTY** inputConnections,
        UINT32 outputConnectionCount,
        APO_CONNECTION_PROPERTY** outputConnections) override {
        if (inputConnectionCount != 1 || outputConnectionCount != 1 ||
            inputConnections == nullptr || outputConnections == nullptr ||
            inputConnections[0] == nullptr || outputConnections[0] == nullptr) {
            return;
        }
        if (control_ != nullptr) {
            control_->ReportProcess(endpointSlot_);
        }

        const APO_CONNECTION_PROPERTY& input = *inputConnections[0];
        APO_CONNECTION_PROPERTY& output = *outputConnections[0];
        output.u32ValidFrameCount = input.u32ValidFrameCount;
        output.u32BufferFlags = input.u32BufferFlags;
        output.u32Signature = APO_CONNECTION_PROPERTY_SIGNATURE;
        if (!locked_ || input.u32ValidFrameCount == 0 ||
            (input.u32BufferFlags != BUFFER_VALID &&
                input.u32BufferFlags != BUFFER_SILENT) ||
            (input.u32BufferFlags == BUFFER_VALID && input.pBuffer == 0)) {
            return;
        }

        const bool silentBuffer = input.u32BufferFlags == BUFFER_SILENT;
        if (!silentBuffer && output.pBuffer != 0 &&
            output.pBuffer != input.pBuffer) {
            const std::size_t sampleCount =
                static_cast<std::size_t>(input.u32ValidFrameCount) * channels_;
            std::memcpy(reinterpret_cast<void*>(output.pBuffer),
                reinterpret_cast<const void*>(input.pBuffer),
                sampleCount * sizeof(float));
        }
        const auto measurement = meter_.Analyze(
            silentBuffer ? nullptr :
                reinterpret_cast<const float*>(input.pBuffer),
            input.u32ValidFrameCount,
            silentBuffer);
        if (control_ != nullptr) {
            control_->PublishEndpointMeasurement(endpointSlot_, {
                measurement.rmsDbfs,
                measurement.momentaryLufs,
                measurement.frames,
                0,
                measurement.frames > 0,
                measurement.silent,
                measurement.rmsWindowValid,
                measurement.momentaryLufsValid});
        }
        if (input.u32BufferFlags == BUFFER_SILENT || output.pBuffer == 0) {
            return;
        }

        meeting_audio::SystemGainSnapshot snapshot;
        const float targetGainDb = control_ != nullptr &&
                endpointSlot_ != meeting_audio::SystemGainControl::kInvalidEndpointSlot &&
                control_->ReadEndpointControl(endpointSlot_, &snapshot) && snapshot.enabled
            ? snapshot.targetGainDb
            : 0.0f;
        const float slewRateDbPerSecond = targetGainDb < gainStage_.currentGainDb()
            ? kCompensationReleaseDbPerSecond
            : kCompensationRiseDbPerSecond;
        meeting_audio::SystemGainStageResult result;
        if (gainStage_.Process(
                reinterpret_cast<float*>(output.pBuffer),
                input.u32ValidFrameCount,
                channels_,
                sampleRate_,
                targetGainDb,
                slewRateDbPerSecond,
                0.98f,
                &result)) {
            if (control_ != nullptr) {
                control_->PublishEndpoint(endpointSlot_, result.appliedGainDb,
                    result.inputPeak, result.outputPeak, result.peakLimited);
            }
        }
    }

    UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32 outputFrameCount) override {
        return outputFrameCount;
    }

    UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32 inputFrameCount) override {
        return inputFrameCount;
    }

    HRESULT STDMETHODCALLTYPE LockForProcess(
        UINT32 inputConnectionCount,
        APO_CONNECTION_DESCRIPTOR** inputConnections,
        UINT32 outputConnectionCount,
        APO_CONNECTION_DESCRIPTOR** outputConnections) override {
        TraceSystemGainApoActivation("LockForProcessEntered", S_OK);
        if (!initialized_ || locked_ || inputConnectionCount != 1 ||
            outputConnectionCount != 1 || inputConnections == nullptr ||
            outputConnections == nullptr || inputConnections[0] == nullptr ||
            outputConnections[0] == nullptr) {
            TraceSystemGainApoActivation("LockForProcessInvalidConnections",
                APOERR_NUM_CONNECTIONS_INVALID);
            return APOERR_NUM_CONNECTIONS_INVALID;
        }

        const WAVEFORMATEX* inputFormat = nullptr;
        const WAVEFORMATEX* outputFormat = nullptr;
        if (!IsFloat32Format(inputConnections[0]->pFormat, &inputFormat) ||
            !IsFloat32Format(outputConnections[0]->pFormat, &outputFormat) ||
            inputFormat->nChannels != outputFormat->nChannels ||
            inputFormat->nSamplesPerSec != outputFormat->nSamplesPerSec) {
            TraceSystemGainApoActivation("LockForProcessUnsupportedFormat",
                APOERR_FORMAT_NOT_SUPPORTED);
            return APOERR_FORMAT_NOT_SUPPORTED;
        }

        DWORD channelMask = 0;
        if (inputFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
            inputFormat->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) -
                sizeof(WAVEFORMATEX)) {
            channelMask = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(
                inputFormat)->dwChannelMask;
        }
        if (inputFormat->nSamplesPerSec <= 2u * 1682u ||
            inputFormat->nChannels > 32) {
            TraceSystemGainApoActivation("LockForProcessUnsupportedDimensions",
                APOERR_FORMAT_NOT_SUPPORTED);
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        if (!meter_.Initialize(inputFormat->nSamplesPerSec,
                inputFormat->nChannels, channelMask)) {
            TraceSystemGainApoActivation("LockForProcessMeterInitializationFailed",
                E_OUTOFMEMORY);
            return E_OUTOFMEMORY;
        }

        channels_ = inputFormat->nChannels;
        sampleRate_ = inputFormat->nSamplesPerSec;
        locked_ = true;
        gainStage_.Reset();
        TraceSystemGainApoActivation("LockForProcessCompleted", S_OK);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UnlockForProcess() override {
        if (!locked_) {
            TraceSystemGainApoActivation("UnlockForProcessAlreadyUnlocked",
                APOERR_ALREADY_UNLOCKED);
            return APOERR_ALREADY_UNLOCKED;
        }
        locked_ = false;
        channels_ = 0;
        sampleRate_ = 0;
        gainStage_.Reset();
        meter_.Reset();
        TraceSystemGainApoActivation("UnlockForProcessCompleted", S_OK);
        return S_OK;
    }

private:
    static HRESULT NegotiateFormat(IAudioMediaType* oppositeFormat,
                                   IAudioMediaType* requestedFormat,
                                   IAudioMediaType** supportedFormat) {
        if (supportedFormat == nullptr) {
            return E_POINTER;
        }
        *supportedFormat = nullptr;
        IAudioMediaType* candidate = requestedFormat != nullptr
            ? requestedFormat : oppositeFormat;
        if (!IsFloat32Format(candidate)) {
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        candidate->AddRef();
        *supportedFormat = candidate;
        return S_OK;
    }

    class InnerUnknown final : public IUnknown {
    public:
        explicit InnerUnknown(SystemGainApo* owner) : owner_(owner) {}

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                                 void** object) override {
            return owner_->NondelegatingQueryInterface(interfaceId, object);
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return owner_->NondelegatingAddRef();
        }

        ULONG STDMETHODCALLTYPE Release() override {
            return owner_->NondelegatingRelease();
        }

    private:
        SystemGainApo* owner_;
    };

    CLSID classId_;
    InnerUnknown innerUnknown_;
    IUnknown* controllingUnknown_;
    volatile LONG references_ = 1;
    bool initialized_ = false;
    bool locked_ = false;
    UINT32 channels_ = 0;
    UINT32 sampleRate_ = 0;
    std::uint32_t endpointSlot_ =
        meeting_audio::SystemGainControl::kInvalidEndpointSlot;
    meeting_audio::SystemGainControl* control_ = nullptr;
    meeting_audio::SystemGainStage gainStage_;
    meeting_audio::SystemGainMeter meter_;
};

class SystemGainClassFactory final : public IClassFactory {
public:
    explicit SystemGainClassFactory(REFCLSID classId) : classId_(classId) {
        g_liveObjects.fetch_add(1, std::memory_order_relaxed);
    }

    ~SystemGainClassFactory() {
        g_liveObjects.fetch_sub(1, std::memory_order_relaxed);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                             void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (interfaceId != __uuidof(IUnknown) &&
            interfaceId != __uuidof(IClassFactory)) {
            return E_NOINTERFACE;
        }
        *object = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&references_));
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer,
                                             REFIID interfaceId,
                                             void** object) override {
        TraceSystemGainApoActivation("ClassFactoryCreateInstanceEntered", S_OK);
        if (object == nullptr) {
            TraceSystemGainApoActivation("ClassFactoryCreateInstanceNullOutput",
                E_POINTER);
            return E_POINTER;
        }
        *object = nullptr;
        if (outer != nullptr && interfaceId != __uuidof(IUnknown)) {
            TraceSystemGainApoActivation("ClassFactoryCreateInstanceAggregationRejected",
                CLASS_E_NOAGGREGATION);
            return CLASS_E_NOAGGREGATION;
        }

        auto* instance = new (std::nothrow) SystemGainApo(outer, classId_);
        if (instance == nullptr) {
            TraceSystemGainApoActivation("ClassFactoryCreateInstanceOutOfMemory",
                E_OUTOFMEMORY);
            return E_OUTOFMEMORY;
        }
        const HRESULT result = instance->NondelegatingQueryInterface(interfaceId,
            object);
        instance->NondelegatingRelease();
        TraceSystemGainApoActivation("ClassFactoryCreateInstanceCompleted",
            result);
        return result;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) {
            g_liveObjects.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_liveObjects.fetch_sub(1, std::memory_order_relaxed);
        }
        return S_OK;
    }

private:
    CLSID classId_;
    volatile LONG references_ = 1;
};

}  // namespace

STDAPI DllCanUnloadNow() {
    return g_liveObjects.load(std::memory_order_relaxed) == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID classId, REFIID interfaceId, void** object) {
    TraceSystemGainApoActivation("DllGetClassObjectEntered", S_OK);
    if (object == nullptr) {
        TraceSystemGainApoActivation("DllGetClassObjectNullOutput", E_POINTER);
        return E_POINTER;
    }
    *object = nullptr;
    if (classId != meeting_audio::CLSID_SystemGainApo &&
        classId != meeting_audio::CLSID_SystemGainApoComponentized) {
        TraceSystemGainApoActivation("DllGetClassObjectClassNotAvailable",
            CLASS_E_CLASSNOTAVAILABLE);
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    auto* factory = new (std::nothrow) SystemGainClassFactory(classId);
    if (factory == nullptr) {
        TraceSystemGainApoActivation("DllGetClassObjectOutOfMemory",
            E_OUTOFMEMORY);
        return E_OUTOFMEMORY;
    }
    const HRESULT result = factory->QueryInterface(interfaceId, object);
    factory->Release();
    TraceSystemGainApoActivation("DllGetClassObjectCompleted", result);
    return result;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
