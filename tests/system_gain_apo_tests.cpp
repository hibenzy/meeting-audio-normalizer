#include "meeting_audio/system_gain_apo.h"
#include "meeting_audio/system_gain_control.h"

#include <Windows.h>
#include <audioenginebaseapo.h>
#include <mmdeviceapi.h>

#include <atomic>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

using DllGetClassObjectFunction = HRESULT(STDAPICALLTYPE*)(
    REFCLSID, REFIID, LPVOID*);
using DllCanUnloadNowFunction = HRESULT(STDAPICALLTYPE*)();

class TestAudioDevice final : public IMMDevice {
public:
    explicit TestAudioDevice(std::wstring id) : id_(std::move(id)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                             void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (interfaceId != __uuidof(IUnknown) &&
            interfaceId != __uuidof(IMMDevice)) {
            return E_NOINTERFACE;
        }
        *object = static_cast<IMMDevice*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return references_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = references_.fetch_sub(1, std::memory_order_relaxed) - 1;
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE Activate(REFIID, DWORD, PROPVARIANT*,
                                       void** object) override {
        if (object != nullptr) {
            *object = nullptr;
        }
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE OpenPropertyStore(DWORD,
                                                 IPropertyStore** properties) override {
        if (properties != nullptr) {
            *properties = nullptr;
        }
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetId(LPWSTR* id) override {
        if (id == nullptr) {
            return E_POINTER;
        }
        *id = static_cast<LPWSTR>(CoTaskMemAlloc((id_.size() + 1) * sizeof(wchar_t)));
        if (*id == nullptr) {
            return E_OUTOFMEMORY;
        }
        wcscpy_s(*id, id_.size() + 1, id_.c_str());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetState(DWORD* state) override {
        if (state != nullptr) {
            *state = DEVICE_STATE_ACTIVE;
        }
        return E_NOTIMPL;
    }

private:
    std::atomic<ULONG> references_{1};
    std::wstring id_;
};

class TestAudioDeviceCollection final : public IMMDeviceCollection {
public:
    explicit TestAudioDeviceCollection(IMMDevice* device) : device_(device) {
        device_->AddRef();
    }

    ~TestAudioDeviceCollection() {
        device_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                             void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (interfaceId != __uuidof(IUnknown) &&
            interfaceId != __uuidof(IMMDeviceCollection)) {
            return E_NOINTERFACE;
        }
        *object = static_cast<IMMDeviceCollection*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return references_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = references_.fetch_sub(1, std::memory_order_relaxed) - 1;
        if (remaining == 0) {
            delete this;
        }
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE GetCount(UINT* count) override {
        if (count == nullptr) {
            return E_POINTER;
        }
        *count = 1;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Item(UINT index, IMMDevice** device) override {
        if (device == nullptr) {
            return E_POINTER;
        }
        *device = nullptr;
        if (index != 0) {
            return E_INVALIDARG;
        }
        *device = device_;
        device_->AddRef();
        return S_OK;
    }

private:
    std::atomic<ULONG> references_{1};
    IMMDevice* device_;
};

class TestAudioMediaType final : public IAudioMediaType {
public:
    TestAudioMediaType() {
        format_.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format_.nChannels = 2;
        format_.nSamplesPerSec = 48000;
        format_.nAvgBytesPerSec = 48000 * 2 * sizeof(float);
        format_.nBlockAlign = 2 * sizeof(float);
        format_.wBitsPerSample = 32;
        format_.cbSize = 0;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                             void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (interfaceId != __uuidof(IUnknown) &&
            interfaceId != __uuidof(IAudioMediaType)) {
            return E_NOINTERFACE;
        }
        *object = static_cast<IAudioMediaType*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return references_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return references_.fetch_sub(1, std::memory_order_relaxed) - 1;
    }

    HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL* compressed) override {
        if (compressed == nullptr) {
            return E_POINTER;
        }
        *compressed = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsEqual(IAudioMediaType*, DWORD* flags) override {
        if (flags == nullptr) {
            return E_POINTER;
        }
        *flags = 0;
        return S_OK;
    }

    const WAVEFORMATEX* STDMETHODCALLTYPE GetAudioFormat() override {
        return &format_;
    }

    HRESULT STDMETHODCALLTYPE GetUncompressedAudioFormat(
        UNCOMPRESSEDAUDIOFORMAT*) override {
        return E_NOTIMPL;
    }

private:
    std::atomic<ULONG> references_{1};
    WAVEFORMATEX format_{};
};

bool Near(float actual, float expected, float tolerance = 0.0002f) {
    return std::abs(actual - expected) <= tolerance;
}

class TestOuterUnknown final : public IUnknown {
public:
    ~TestOuterUnknown() {
        if (inner_ != nullptr) {
            inner_->Release();
        }
    }

    void Attach(IUnknown* inner) { inner_ = inner; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interfaceId,
                                             void** object) override {
        if (object == nullptr) {
            return E_POINTER;
        }
        *object = nullptr;
        if (interfaceId == __uuidof(IUnknown)) {
            *object = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        return inner_ != nullptr
            ? inner_->QueryInterface(interfaceId, object) : E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return references_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return references_.fetch_sub(1, std::memory_order_relaxed) - 1;
    }

    ULONG References() const { return references_.load(std::memory_order_relaxed); }

private:
    std::atomic<ULONG> references_{1};
    IUnknown* inner_ = nullptr;
};

bool TestAggregation(DllGetClassObjectFunction getClassObject,
                     DllCanUnloadNowFunction canUnloadNow,
                     REFCLSID classId) {
    IClassFactory* factory = nullptr;
    if (FAILED(getClassObject(classId,
            __uuidof(IClassFactory), reinterpret_cast<void**>(&factory))) ||
        factory == nullptr) {
        return false;
    }

    bool passed = true;
    {
        TestOuterUnknown outer;
        void* invalid = nullptr;
        passed = factory->CreateInstance(&outer,
            __uuidof(IAudioProcessingObject), &invalid) ==
                CLASS_E_NOAGGREGATION && invalid == nullptr;

        IUnknown* inner = nullptr;
        const HRESULT creation = factory->CreateInstance(&outer,
            __uuidof(IUnknown), reinterpret_cast<void**>(&inner));
        if (FAILED(creation) || inner == nullptr) {
            passed = false;
        } else {
            outer.Attach(inner);
            IAudioProcessingObject* apo = nullptr;
            IUnknown* identity = nullptr;
            IUnknown* innerIdentity = nullptr;
            IAudioProcessingObjectRT* realtime = nullptr;
            passed = passed && inner != static_cast<IUnknown*>(&outer) &&
                SUCCEEDED(inner->QueryInterface(__uuidof(IAudioProcessingObject),
                    reinterpret_cast<void**>(&apo))) && apo != nullptr;
            if (apo != nullptr) {
                APO_REG_PROPERTIES* properties = nullptr;
                const HRESULT registration = apo->GetRegistrationProperties(&properties);
                passed = passed && SUCCEEDED(registration) && properties != nullptr &&
                    properties->clsid == classId;
                if (properties != nullptr) CoTaskMemFree(properties);

                constexpr wchar_t kAggregateEndpointId[] =
                    L"{TEST-APO-AGGREGATE-ENDPOINT-ID}";
                auto* device = new TestAudioDevice(kAggregateEndpointId);
                auto* devices = new TestAudioDeviceCollection(device);
                APOInitSystemEffects initialization{};
                initialization.APOInit.cbSize = sizeof(initialization);
                initialization.APOInit.clsid = classId;
                initialization.pDeviceCollection = devices;
                const HRESULT initResult = apo->Initialize(sizeof(initialization),
                    reinterpret_cast<BYTE*>(&initialization));
                devices->Release();
                device->Release();
                passed = passed && SUCCEEDED(initResult);

                passed = passed && SUCCEEDED(apo->QueryInterface(
                    __uuidof(IUnknown), reinterpret_cast<void**>(&identity))) &&
                    identity == static_cast<IUnknown*>(&outer);
                passed = passed && SUCCEEDED(apo->QueryInterface(
                    __uuidof(IAudioProcessingObjectRT),
                    reinterpret_cast<void**>(&realtime))) && realtime != nullptr;
            }
            passed = passed && SUCCEEDED(inner->QueryInterface(
                __uuidof(IUnknown), reinterpret_cast<void**>(&innerIdentity))) &&
                innerIdentity == inner;

            if (innerIdentity != nullptr) innerIdentity->Release();
            if (realtime != nullptr) realtime->Release();
            if (identity != nullptr) identity->Release();
            if (apo != nullptr) apo->Release();
            passed = passed && outer.References() == 1 &&
                canUnloadNow() == S_FALSE;
        }
    }
    factory->Release();
    return passed && canUnloadNow() == S_OK;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::wcerr << L"Usage: system_gain_apo_tests <APO DLL path>\n";
        return 2;
    }

    HMODULE module = LoadLibraryW(argv[1]);
    if (module == nullptr) {
        std::wcerr << L"Unable to load APO DLL: " << GetLastError() << L'\n';
        return 1;
    }
    const auto getClassObject = reinterpret_cast<DllGetClassObjectFunction>(
        GetProcAddress(module, "DllGetClassObject"));
    const auto canUnloadNow = reinterpret_cast<DllCanUnloadNowFunction>(
        GetProcAddress(module, "DllCanUnloadNow"));
    if (getClassObject == nullptr || canUnloadNow == nullptr) {
        std::cerr << "APO COM exports are missing\n";
        FreeLibrary(module);
        return 1;
    }

    if (!TestAggregation(getClassObject, canUnloadNow,
            meeting_audio::CLSID_SystemGainApo) ||
        !TestAggregation(getClassObject, canUnloadNow,
            meeting_audio::CLSID_SystemGainApoComponentized)) {
        std::cerr << "APO COM aggregation identity or lifetime is invalid\n";
        FreeLibrary(module);
        return 1;
    }

    IClassFactory* factory = nullptr;
    HRESULT result = getClassObject(meeting_audio::CLSID_SystemGainApo,
        __uuidof(IClassFactory), reinterpret_cast<void**>(&factory));
    if (FAILED(result) || factory == nullptr) {
        std::cerr << "DllGetClassObject failed\n";
        FreeLibrary(module);
        return 1;
    }

    IAudioProcessingObject* apo = nullptr;
    result = factory->CreateInstance(nullptr, __uuidof(IAudioProcessingObject),
        reinterpret_cast<void**>(&apo));
    factory->Release();
    if (FAILED(result) || apo == nullptr) {
        std::cerr << "APO COM object creation failed\n";
        FreeLibrary(module);
        return 1;
    }

    APO_REG_PROPERTIES* properties = nullptr;
    result = apo->GetRegistrationProperties(&properties);
    if (FAILED(result) || properties == nullptr ||
        properties->clsid != meeting_audio::CLSID_SystemGainApo ||
        properties->u32NumAPOInterfaces != 1 ||
        properties->iidAPOInterfaceList[0] !=
            __uuidof(IAudioProcessingObject) ||
        properties->u32MaxInstances !=
            meeting_audio::SystemGainControl::kEndpointSlotCount) {
        std::cerr << "APO registration properties are invalid\n";
        if (properties != nullptr) {
            CoTaskMemFree(properties);
        }
        apo->Release();
        FreeLibrary(module);
        return 1;
    }
    CoTaskMemFree(properties);

    IAudioSystemEffects* systemEffects = nullptr;
    result = apo->QueryInterface(__uuidof(IAudioSystemEffects),
        reinterpret_cast<void**>(&systemEffects));
    if (FAILED(result) || systemEffects == nullptr) {
        std::cerr << "APO system-effects marker interface is missing\n";
        apo->Release();
        FreeLibrary(module);
        return 1;
    }
    systemEffects->Release();

    IAudioSystemEffects2* systemEffects2 = nullptr;
    result = apo->QueryInterface(__uuidof(IAudioSystemEffects2),
        reinterpret_cast<void**>(&systemEffects2));
    LPGUID effectIds = nullptr;
    UINT effectCount = 1;
    if (FAILED(result) || systemEffects2 == nullptr ||
        FAILED(systemEffects2->GetEffectsList(&effectIds, &effectCount, nullptr)) ||
        effectIds != nullptr || effectCount != 0) {
        std::cerr << "APO system-effects v2 interface is invalid\n";
        if (effectIds != nullptr) {
            CoTaskMemFree(effectIds);
        }
        if (systemEffects2 != nullptr) {
            systemEffects2->Release();
        }
        apo->Release();
        FreeLibrary(module);
        return 1;
    }
    systemEffects2->Release();

    IClassFactory* legacyFactory = nullptr;
    result = getClassObject(meeting_audio::CLSID_SystemGainApo,
        __uuidof(IClassFactory), reinterpret_cast<void**>(&legacyFactory));
    IAudioProcessingObject* legacyApo = nullptr;
    if (SUCCEEDED(result) && legacyFactory != nullptr) {
        result = legacyFactory->CreateInstance(nullptr,
            __uuidof(IAudioProcessingObject),
            reinterpret_cast<void**>(&legacyApo));
        legacyFactory->Release();
    }
    constexpr wchar_t kLegacyTestEndpointId[] = L"{TEST-APO-LEGACY-ENDPOINT-ID}";
    auto* legacyDevice = new TestAudioDevice(kLegacyTestEndpointId);
    auto* legacyDeviceCollection = new TestAudioDeviceCollection(legacyDevice);
    APOInitSystemEffects legacyInit{};
    legacyInit.APOInit.cbSize = sizeof(legacyInit);
    legacyInit.APOInit.clsid = meeting_audio::CLSID_SystemGainApo;
    legacyInit.pDeviceCollection = legacyDeviceCollection;
    if (FAILED(result) || legacyApo == nullptr ||
        FAILED(legacyApo->Initialize(sizeof(legacyInit),
            reinterpret_cast<BYTE*>(&legacyInit)))) {
        std::cerr << "Legacy APO system-effects initialization failed\n";
        legacyDeviceCollection->Release();
        legacyDevice->Release();
        if (legacyApo != nullptr) {
            legacyApo->Release();
        }
        apo->Release();
        FreeLibrary(module);
        return 1;
    }
    legacyDeviceCollection->Release();
    legacyDevice->Release();
    meeting_audio::SystemGainControl legacyControl;
    std::uint64_t legacyProcessCount = 0;
    const bool legacyEndpointRegistered =
        legacyControl.Open(
            L"Local\\MeetingAudioNormalizer.SystemGain.ApoTest." +
                std::to_wstring(GetCurrentProcessId()), false, nullptr) &&
        legacyControl.ReadEndpointProcessCount(kLegacyTestEndpointId,
            &legacyProcessCount) && legacyProcessCount == 0;
    legacyControl.Close();
    legacyApo->Release();
    const std::wstring testMappingName =
        L"Local\\MeetingAudioNormalizer.SystemGain.ApoTest." +
        std::to_wstring(GetCurrentProcessId());
    meeting_audio::SystemGainControl mappingLifetimeCheck;
    std::uint64_t processCountAfterApoRelease = 0;
    const bool mappingSurvivedApoRelease =
        mappingLifetimeCheck.Open(testMappingName, false, nullptr) &&
        mappingLifetimeCheck.ReadEndpointProcessCount(kLegacyTestEndpointId,
            &processCountAfterApoRelease) && processCountAfterApoRelease == 0;
    mappingLifetimeCheck.Close();
    if (!legacyEndpointRegistered) {
        std::cerr << "Legacy APO initialization did not register its endpoint\n";
        apo->Release();
        FreeLibrary(module);
        return 1;
    }
    if (!mappingSurvivedApoRelease) {
        std::cerr << "APO-owned control mapping did not survive instance release\n";
        apo->Release();
        FreeLibrary(module);
        return 1;
    }

    constexpr wchar_t kTestEndpointId[] = L"{TEST-APO-ENDPOINT-ID}";
    auto* testDevice = new TestAudioDevice(kTestEndpointId);
    auto* testDeviceCollection = new TestAudioDeviceCollection(testDevice);
    APOInitSystemEffects2 init{};
    init.APOInit.cbSize = sizeof(init);
    init.APOInit.clsid = meeting_audio::CLSID_SystemGainApo;
    init.pDeviceCollection = testDeviceCollection;
    result = apo->Initialize(sizeof(init), reinterpret_cast<BYTE*>(&init));
    testDeviceCollection->Release();
    testDevice->Release();
    if (FAILED(result)) {
        std::cerr << "APO initialization failed\n";
        apo->Release();
        FreeLibrary(module);
        return 1;
    }

    meeting_audio::SystemGainControl control;
    if (!control.Open(testMappingName,
            false, nullptr) ||
        !control.AcquireEndpointControl(kTestEndpointId) ||
        !control.SetEnabled(true) || !control.SetTargetGainDb(6.0f)) {
        std::cerr << "APO shared control channel failed\n";
        apo->Release();
        FreeLibrary(module);
        return 1;
    }

    TestAudioMediaType mediaType;
    APO_CONNECTION_DESCRIPTOR inputDescriptor{};
    inputDescriptor.Type = APO_CONNECTION_BUFFER_TYPE_EXTERNAL;
    inputDescriptor.u32MaxFrameCount = 48000;
    inputDescriptor.pFormat = &mediaType;
    inputDescriptor.u32Signature = APO_CONNECTION_DESCRIPTOR_SIGNATURE;
    APO_CONNECTION_DESCRIPTOR outputDescriptor = inputDescriptor;
    APO_CONNECTION_DESCRIPTOR* inputDescriptors[] = {&inputDescriptor};
    APO_CONNECTION_DESCRIPTOR* outputDescriptors[] = {&outputDescriptor};

    IAudioProcessingObjectConfiguration* configuration = nullptr;
    result = apo->QueryInterface(__uuidof(IAudioProcessingObjectConfiguration),
        reinterpret_cast<void**>(&configuration));
    if (FAILED(result) || configuration == nullptr ||
        FAILED(configuration->LockForProcess(1, inputDescriptors, 1, outputDescriptors))) {
        std::cerr << "APO format lock failed\n";
        if (configuration != nullptr) {
            configuration->Release();
        }
        apo->Release();
        FreeLibrary(module);
        return 1;
    }

    std::vector<float> samples(48000 * 2, 0.1f);
    APO_CONNECTION_PROPERTY inputProperty{};
    inputProperty.pBuffer = reinterpret_cast<UINT_PTR>(samples.data());
    inputProperty.u32ValidFrameCount = 48000;
    inputProperty.u32BufferFlags = BUFFER_VALID;
    inputProperty.u32Signature = APO_CONNECTION_PROPERTY_SIGNATURE;
    APO_CONNECTION_PROPERTY outputProperty = inputProperty;
    APO_CONNECTION_PROPERTY* inputProperties[] = {&inputProperty};
    APO_CONNECTION_PROPERTY* outputProperties[] = {&outputProperty};

    IAudioProcessingObjectRT* realtime = nullptr;
    result = apo->QueryInterface(__uuidof(IAudioProcessingObjectRT),
        reinterpret_cast<void**>(&realtime));
    if (FAILED(result) || realtime == nullptr) {
        std::cerr << "APO real-time interface query failed\n";
        configuration->UnlockForProcess();
        configuration->Release();
        apo->Release();
        FreeLibrary(module);
        return 1;
    }
    realtime->APOProcess(1, inputProperties, 1, outputProperties);

    meeting_audio::SystemGainSnapshot snapshot;
    meeting_audio::SystemGainEndpointMeasurement measurement;
    const bool outputValid = outputProperty.u32BufferFlags == BUFFER_VALID &&
        Near(samples.back(), 0.1f * std::pow(10.0f, 3.0f / 20.0f)) &&
        control.Read(&snapshot) && snapshot.enabled &&
        snapshot.apoProcessCount > 0 &&
        control.ReadEndpointProcessCount(kTestEndpointId,
            &snapshot.apoProcessCount) && snapshot.apoProcessCount == 1 &&
        Near(snapshot.appliedGainDb, 3.0f);
    const bool measurementValid = control.ReadEndpointMeasurement(
            kTestEndpointId, &measurement) && measurement.hasSample &&
        !measurement.silent && measurement.frames == 48000 &&
        Near(measurement.rmsDbfs, -20.0f, 0.02f) &&
        measurement.rmsWindowValid &&
        measurement.momentaryLufsValid;

    for (float& sample : samples) {
        sample = 0.1f;
    }
    realtime->APOProcess(1, inputProperties, 1, outputProperties);
    meeting_audio::SystemGainSnapshot attackSnapshot;
    const bool attackRateValid =
        Near(samples.back(), 0.1f * std::pow(10.0f, 6.0f / 20.0f)) &&
        control.Read(&attackSnapshot) &&
        Near(attackSnapshot.appliedGainDb, 6.0f);

    std::vector<float> splitInput(48000 * 2, 0.1f);
    std::vector<float> splitOutput(48000 * 2, 0.0f);
    APO_CONNECTION_PROPERTY splitInputProperty = inputProperty;
    splitInputProperty.pBuffer = reinterpret_cast<UINT_PTR>(splitInput.data());
    APO_CONNECTION_PROPERTY splitOutputProperty = outputProperty;
    splitOutputProperty.pBuffer = reinterpret_cast<UINT_PTR>(splitOutput.data());
    APO_CONNECTION_PROPERTY* splitInputProperties[] = {&splitInputProperty};
    APO_CONNECTION_PROPERTY* splitOutputProperties[] = {&splitOutputProperty};
    realtime->APOProcess(1, splitInputProperties, 1, splitOutputProperties);
    const bool splitBufferValid = splitInput.front() == 0.1f &&
        Near(splitOutput.back(), 0.1f * std::pow(10.0f, 6.0f / 20.0f));

    bool attenuationValid = control.SetTargetGainDb(-6.0f);
    for (unsigned block = 0; attenuationValid && block < 3; ++block) {
        for (float& sample : samples) {
            sample = 0.1f;
        }
        realtime->APOProcess(1, inputProperties, 1, outputProperties);
    }
    meeting_audio::SystemGainSnapshot attenuationSnapshot;
    attenuationValid = attenuationValid &&
        outputProperty.u32BufferFlags == BUFFER_VALID &&
        Near(samples.back(), 0.1f * std::pow(10.0f, -6.0f / 20.0f)) &&
        control.Read(&attenuationSnapshot) && attenuationSnapshot.enabled &&
        Near(attenuationSnapshot.appliedGainDb, -6.0f);

    bool restoreValid = control.SetEnabled(false);
    if (restoreValid) {
        for (float& sample : samples) {
            sample = 0.1f;
        }
        realtime->APOProcess(1, inputProperties, 1, outputProperties);
        const bool firstReleaseBlockValid =
            Near(samples.front(),
                0.1f * std::pow(10.0f, -6.0f / 20.0f), 0.0001f) &&
            Near(samples.back(),
                0.1f * std::pow(10.0f, -3.0f / 20.0f), 0.0001f);
        for (float& sample : samples) {
            sample = 0.1f;
        }
        realtime->APOProcess(1, inputProperties, 1, outputProperties);
        restoreValid = firstReleaseBlockValid;
    }
    meeting_audio::SystemGainSnapshot restoreSnapshot;
    restoreValid = restoreValid &&
        outputProperty.u32BufferFlags == BUFFER_VALID &&
        Near(samples.front(),
            0.1f * std::pow(10.0f, -3.0f / 20.0f), 0.0001f) &&
        Near(samples.back(), 0.1f) &&
        control.Read(&restoreSnapshot) && !restoreSnapshot.enabled &&
        Near(restoreSnapshot.appliedGainDb, 0.0f);

    bool limiterValid = control.SetTargetGainDb(36.0f) &&
        control.SetEnabled(true);
    if (limiterValid) {
        for (float& sample : samples) {
            sample = 0.9f;
        }
        realtime->APOProcess(1, inputProperties, 1, outputProperties);
    }
    meeting_audio::SystemGainSnapshot limiterSnapshot;
    limiterValid = limiterValid &&
        control.Read(&limiterSnapshot) && limiterSnapshot.enabled &&
        limiterSnapshot.peakLimited &&
        limiterSnapshot.outputPeak <= 0.98001f &&
        std::abs(samples.back()) <= 0.98001f;

    realtime->Release();
    configuration->UnlockForProcess();
    configuration->Release();
    apo->Release();
    control.Close();
    const HRESULT unloadResult = canUnloadNow();
    FreeLibrary(module);

    if (!outputValid || !measurementValid || !attackRateValid || !splitBufferValid || !attenuationValid ||
        !restoreValid || !limiterValid || unloadResult != S_OK) {
        std::cerr << "APO did not apply positive/negative gain, restore to "
                     "unity, limit output peaks, publish pre-gain measurement, "
                     "or release cleanly\n";
        return 1;
    }
    std::cout << "System gain APO integration tests passed\n";
    return 0;
}
