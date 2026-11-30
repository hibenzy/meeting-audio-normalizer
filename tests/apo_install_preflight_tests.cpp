#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/system_gain_apo.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

meeting_audio::ApoFxRegistryValue MakeStringValue(
    std::wstring name, DWORD type, std::initializer_list<std::wstring> strings) {
    meeting_audio::ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = type;
    std::vector<wchar_t> buffer;
    for (const auto& string : strings) {
        buffer.insert(buffer.end(), string.begin(), string.end());
        buffer.push_back(L'\0');
    }
    if (type == REG_MULTI_SZ || strings.size() == 0) {
        buffer.push_back(L'\0');
    }
    value.data.resize(buffer.size() * sizeof(wchar_t));
    if (!buffer.empty()) {
        std::memcpy(value.data.data(), buffer.data(), value.data.size());
    }
    return value;
}

meeting_audio::ApoFxRegistryValue MakeDwordValue(
    std::wstring name, std::uint32_t number) {
    meeting_audio::ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = REG_DWORD;
    value.data.resize(sizeof(number));
    std::memcpy(value.data.data(), &number, sizeof(number));
    return value;
}

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

meeting_audio::ApoEndpointFxSnapshot EmptySnapshot() {
    meeting_audio::ApoEndpointFxSnapshot snapshot;
    snapshot.endpointId = L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}";
    snapshot.endpointGuid = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
    snapshot.keyExists = true;
    return snapshot;
}

}  // namespace

int main() {
    using meeting_audio::ApoGlobalRegistrationSnapshot;
    using meeting_audio::ApoGlobalRegistrationStatus;
    using meeting_audio::ApoInstallPreflightStatus;
    using meeting_audio::ApoProductReferenceKind;
    using meeting_audio::ApoEndpointFxRestorePlanStatus;
    using meeting_audio::ApoComponentDeviceSnapshot;
    using meeting_audio::ApoComponentPreflightStatus;
    using meeting_audio::ApoEndpointComponentSnapshot;
    using meeting_audio::ClassifyApoEndpointComponentSnapshot;
    using meeting_audio::ClassifyApoGlobalRegistrationSnapshot;
    using meeting_audio::CanAttemptApoGlobalRuntimeProbe;
    using meeting_audio::CanAdoptApoGlobalAudioEngineOnlyRegistration;
    using meeting_audio::AreApoGlobalAudioEngineRegistrationValuesCompatible;
    using meeting_audio::ClassifyApoEndpointFxSnapshot;
    using meeting_audio::CanPreserveExistingApoComponentizedEfxReference;
    using meeting_audio::CanPreserveExistingApoClassicGlobalEfxReference;
    using meeting_audio::CanInstallApoEndpoint;
    using meeting_audio::CanMigrateClassicGlobalApoEndpoint;
    using meeting_audio::CanSelectApoEndpointForGain;
    using meeting_audio::ExtractApoEndpointEfxChain;
    using meeting_audio::BuildClassicGlobalApoEndpointEfxChain;
    using meeting_audio::BuildClassicGlobalApoMigrationChain;
    using meeting_audio::BuildComponentizedApoMigrationChain;
    using meeting_audio::IsApoInstallParentHardwareIdSupported;
    using meeting_audio::IsApoEndpointSelectionChangeAllowed;
    using meeting_audio::IsApoProductReferenceDefinitelyAbsent;
    using meeting_audio::ParsePnpDevicePropertyStringList;
    using meeting_audio::PlanApoEndpointSelectionChanges;
    using meeting_audio::PlanApoEndpointFxRestore;
    constexpr wchar_t kLegacySfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5";
    constexpr wchar_t kLegacyMfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},6";
    constexpr wchar_t kOffloadSfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},11";
    constexpr wchar_t kOffloadMfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},12";
    constexpr wchar_t kCompositeOffloadSfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},19";
    constexpr wchar_t kCompositeOffloadMfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},20";
    constexpr wchar_t kAuxiliaryEffect[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},1";
    constexpr wchar_t kCompositeSfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},13";
    constexpr wchar_t kCompositeMfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},14";
    constexpr wchar_t kLegacyEfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7";
    constexpr wchar_t kCompositeEfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15";
    int failures = 0;

    failures += !Expect(
        IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::ReadyForPackage) &&
        IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended) &&
        IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::FxPropertiesMissing),
        "a readable baseline without a product reference is definitive absence");
    failures += !Expect(
        !IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::ProductApoReferenceFound) &&
        !IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery) &&
        !IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation) &&
        !IsApoProductReferenceDefinitelyAbsent(
            ApoInstallPreflightStatus::InvalidFxProperties),
        "linked, legacy, ambiguous, and invalid effect chains are not treated as absent");

    const std::vector<std::wstring> installedEndpointIds{
        L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"{11234567-89AB-CDEF-0123-456789ABCDEF}"};
    const std::vector<std::wstring> requestedEndpointIds{
        L"{01234567-89ab-cdef-0123-456789abcdef}",
        L"{21234567-89AB-CDEF-0123-456789ABCDEF}",
        L"{21234567-89ab-cdef-0123-456789abcdef}",
        L""};
    const auto endpointSelectionChanges = PlanApoEndpointSelectionChanges(
        installedEndpointIds, requestedEndpointIds);
    failures += !Expect(
        endpointSelectionChanges.installEndpointIds ==
                std::vector<std::wstring>{
                    L"{21234567-89AB-CDEF-0123-456789ABCDEF}"} &&
            endpointSelectionChanges.restoreEndpointIds ==
                std::vector<std::wstring>{
                    L"{11234567-89AB-CDEF-0123-456789ABCDEF}"},
        "endpoint checkbox changes produce case-insensitive, unique install and restore requests");

    const auto unchangedEndpointSelection = PlanApoEndpointSelectionChanges(
        installedEndpointIds, installedEndpointIds);
    failures += !Expect(unchangedEndpointSelection.installEndpointIds.empty() &&
            unchangedEndpointSelection.restoreEndpointIds.empty(),
        "an unchanged installed endpoint selection produces no device operations");

    std::vector<std::wstring> parsedDeviceIds;
    const std::vector<wchar_t> singleTerminatedIds{L'A', L'\0'};
    failures += !Expect(ParsePnpDevicePropertyStringList(singleTerminatedIds,
            &parsedDeviceIds) && parsedDeviceIds == std::vector<std::wstring>{L"A"},
        "a bounded PnP string list with one final NUL is accepted");
    const std::vector<wchar_t> multiTerminatedIds{
        L'A', L'\0', L'B', L'\0', L'\0'};
    failures += !Expect(ParsePnpDevicePropertyStringList(multiTerminatedIds,
            &parsedDeviceIds) && parsedDeviceIds ==
            std::vector<std::wstring>{L"A", L"B"},
        "a standard multi-string PnP property preserves all entries");
    const std::vector<wchar_t> malformedInteriorEmpty{
        L'A', L'\0', L'\0', L'B', L'\0'};
    parsedDeviceIds = {L"stale"};
    failures += !Expect(!ParsePnpDevicePropertyStringList(malformedInteriorEmpty,
            &parsedDeviceIds) && parsedDeviceIds.empty(),
        "an interior empty PnP string-list entry is rejected and clears output");

    auto fxBaseline = EmptySnapshot();
    fxBaseline.values = {
        {L"FirstValue", REG_BINARY, {0x01, 0x02}},
        {L"SecondValue", REG_DWORD, {0x03, 0x00, 0x00, 0x00}}};
    auto reorderedFxBaseline = fxBaseline;
    std::reverse(reorderedFxBaseline.values.begin(),
        reorderedFxBaseline.values.end());
    failures += !Expect(meeting_audio::AreApoEndpointFxSnapshotsEqual(
            fxBaseline, reorderedFxBaseline),
        "FxProperties equality ignores registry enumeration order");
    reorderedFxBaseline.values.front().data[0] ^= 0x01;
    failures += !Expect(!meeting_audio::AreApoEndpointFxSnapshotsEqual(
            fxBaseline, reorderedFxBaseline),
        "FxProperties equality compares exact registry value bytes");

    const std::vector<std::wstring> supportedParentIds{
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774&REV_1001",
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774"};
    failures += !Expect(IsApoInstallParentHardwareIdSupported(supportedParentIds),
        "the verified Realtek 0298 subsystem matches the first install profile");
    const std::vector<std::wstring> hdaudioCompatibleId{
        meeting_audio::kApoHdaudioAudioFunctionCompatibleId};
    failures += !Expect(IsApoInstallParentHardwareIdSupported(hdaudioCompatibleId),
        "the generic HDAUDIO audio-function compatible ID is an explicit package candidate");
    const std::vector<std::wstring> intelAudioCompatibleId{
        meeting_audio::kApoIntelAudioFunctionCompatibleId};
    failures += !Expect(IsApoInstallParentHardwareIdSupported(intelAudioCompatibleId),
        "the generic INTELAUDIO function ID is an explicit package candidate");
    const std::vector<std::wstring> usbAudioCompatibleId{
        L"USB\\Class_01&SubClass_01&Prot_20",
        L"USB\\Class_01&SubClass_01"};
    failures += !Expect(!IsApoInstallParentHardwareIdSupported(usbAudioCompatibleId),
        "generic USB Audio Class compatible IDs stay blocked until a VID/PID-specific profile exists");
    const std::vector<std::wstring> xinyiBluetoothParentId{
        meeting_audio::kApoXinYiBluetoothA2dpParentHardwareId};
    failures += !Expect(IsApoInstallParentHardwareIdSupported(xinyiBluetoothParentId),
        "the inventoried XinYi Bluetooth A2DP VID/PID matches its exact profile");
    const std::vector<std::wstring> unprofiledBluetoothParentId{
        meeting_audio::kApoBluetoothA2dpSinkCompatibleId};
    failures += !Expect(!IsApoInstallParentHardwareIdSupported(
            unprofiledBluetoothParentId),
        "an unprofiled Bluetooth A2DP device is rejected without its own VID/PID profile");
    const std::vector<std::wstring> intelDisplayParentIds{
        L"HDAUDIO\\FUNC_01&VEN_8086&DEV_280B&SUBSYS_80860101&REV_1000",
        L"HDAUDIO\\FUNC_01&VEN_8086&DEV_280B&SUBSYS_80860101"};
    failures += !Expect(IsApoInstallParentHardwareIdSupported(intelDisplayParentIds),
        "the inventoried Intel Display Audio hardware profile is recognized");
    const std::vector<std::wstring> nvidiaDisplayParentIds{
        L"HDAUDIO\\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_102807C0&REV_1001",
        L"HDAUDIO\\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_102807C0"};
    failures += !Expect(IsApoInstallParentHardwareIdSupported(nvidiaDisplayParentIds),
        "the inventoried NVIDIA High Definition Audio hardware profile is recognized");
    const std::vector<std::wstring> differentSubsystem{
        L"HDAUDIO\\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_00000000"};
    failures += !Expect(!IsApoInstallParentHardwareIdSupported(differentSubsystem),
        "a different HDMI subsystem does not inherit a profile");

    const auto MakeComponentSnapshot = [] {
        ApoEndpointComponentSnapshot componentSnapshot;
        componentSnapshot.endpointId =
            L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}";
        componentSnapshot.endpointGuid = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
        componentSnapshot.endpointInstanceId =
            L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}";
        componentSnapshot.osBuild = 19044;
        componentSnapshot.endpointPresent = true;
        componentSnapshot.supportedAudioParentFound = true;
        componentSnapshot.audioParentMatchingIds = {
            meeting_audio::kApoRealtek0298ParentHardwareId};

        ApoComponentDeviceSnapshot component;
        component.instanceId = L"SWD\\SYSTEMGAINAPO\\0000";
        component.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
        component.hardwareId = meeting_audio::kSystemGainApoComponentHardwareId;
        component.deviceClass = L"SoftwareComponent";
        component.publishedInfPath = L"oem42.inf";
        component.driverProvider =
            meeting_audio::kSystemGainApoComponentProvider;
        component.driverVersion = meeting_audio::kSystemGainApoComponentDriverVersion;
        component.parentMatchesEndpointPath = true;
        component.present = true;
        component.started = true;
        componentSnapshot.components.push_back(std::move(component));
        return componentSnapshot;
    };

    auto componentSnapshot = MakeComponentSnapshot();
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::Ready,
        "a started Win10 SoftwareComponent with matching package metadata is accepted");

    componentSnapshot = MakeComponentSnapshot();
    for (const auto previousVersion :
            meeting_audio::kSystemGainApoPreviousComponentDriverVersions) {
        componentSnapshot = MakeComponentSnapshot();
        componentSnapshot.components[0].driverProvider =
            meeting_audio::kSystemGainApoComponentProvider;
        componentSnapshot.components[0].driverVersion =
            std::wstring(previousVersion);
        failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
                ApoComponentPreflightStatus::PriorPackageUpdateCandidate &&
            CanInstallApoEndpoint(ApoInstallPreflightStatus::ReadyForPackage,
                ApoProductReferenceKind::None,
                ApoComponentPreflightStatus::PriorPackageUpdateCandidate, true) &&
            !CanSelectApoEndpointForGain(ApoInstallPreflightStatus::ReadyForPackage,
                ApoProductReferenceKind::None,
                ApoComponentPreflightStatus::PriorPackageUpdateCandidate, false),
            "a known prior product package is an update candidate but cannot enable gain before signed package verification");
    }
    componentSnapshot.components[0].driverVersion = L"0.9.0.0";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
            ApoComponentPreflightStatus::PackageMismatch,
        "an unknown older package version is not accepted as an update candidate");
    componentSnapshot.components[0].driverVersion =
        L"1.0.1.0";
    componentSnapshot.components[0].driverProvider = L"Untrusted Publisher";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
            ApoComponentPreflightStatus::PackageMismatch,
        "the previous version is not an update candidate under another provider");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.components[0].publishedInfPath =
        meeting_audio::kApoWin10MicrosoftInboxComponentInf;
    componentSnapshot.components[0].driverProvider =
        meeting_audio::kApoWin10MicrosoftInboxComponentProvider;
    componentSnapshot.components[0].driverVersion =
        meeting_audio::kApoWin10MicrosoftInboxComponentVersion;
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
            ApoComponentPreflightStatus::MicrosoftInboxFallbackReady &&
        CanInstallApoEndpoint(ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::MicrosoftInboxFallbackReady, true) &&
        !CanSelectApoEndpointForGain(ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::MicrosoftInboxFallbackReady, false),
        "the exact Win10 Microsoft inbox fallback is installable but cannot enable gain before migration");

    componentSnapshot.components[0].driverProvider = L"Other Publisher";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
            ApoComponentPreflightStatus::PackageMismatch,
        "an arbitrary provider using the inbox INF name is not treated as the Microsoft fallback");
    componentSnapshot.components[0].driverProvider =
        meeting_audio::kApoWin10MicrosoftInboxComponentProvider;
    componentSnapshot.components[0].publishedInfPath = L"oem42.inf";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
            ApoComponentPreflightStatus::PackageMismatch,
        "a product package with a different version is not treated as the Microsoft fallback");

    failures += !Expect(CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::NotInstalled, false) &&
        CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::NotInstalled, false) &&
        CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::Componentized,
            ApoComponentPreflightStatus::Ready, false) &&
        CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::NotInstalled, true) &&
        !CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::NotInstalled, false) &&
        !CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::Componentized,
            ApoComponentPreflightStatus::NotInstalled, true) &&
        !CanSelectApoEndpointForGain(
            ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::UnsupportedAudioFamily, false),
        "selection requires a matching global/componentized CLSID and ready install path");

    failures += !Expect(CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::NotInstalled, true) &&
        CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::Ready, true) &&
        CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::PriorPackageUpdateCandidate, true) &&
        !CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::Ready, false) &&
        CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::Componentized,
            ApoComponentPreflightStatus::Ready, true) &&
        !CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::Ready, true) &&
        !CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::NotInstalled, true) &&
        !CanInstallApoEndpoint(
            ApoInstallPreflightStatus::ReadyForPackage,
            ApoProductReferenceKind::None,
            ApoComponentPreflightStatus::ComponentNotStarted, true),
        "installation accepts only the matching already-linked component, never a ClassicGlobal chain");

    failures += !Expect(CanMigrateClassicGlobalApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::Ready, true) &&
        CanMigrateClassicGlobalApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::NotInstalled, true) &&
        CanMigrateClassicGlobalApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::PriorPackageUpdateCandidate, true) &&
        !CanMigrateClassicGlobalApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::Componentized,
            ApoComponentPreflightStatus::Ready, true) &&
        !CanMigrateClassicGlobalApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::Ambiguous, true) &&
        !CanMigrateClassicGlobalApoEndpoint(
            ApoInstallPreflightStatus::ProductApoReferenceFound,
            ApoProductReferenceKind::ClassicGlobal,
            ApoComponentPreflightStatus::Ready, false),
        "explicit migration accepts only a unique ClassicGlobal reference and a provisionable component state");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.osBuild = 22621;
    componentSnapshot.components[0].deviceClass = L"AudioProcessingObject";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::Ready,
        "a started Win11 AudioProcessingObject with matching package metadata is accepted");

    componentSnapshot.components[0].deviceClass = L"SoftwareComponent";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::ComponentClassMismatch,
        "the component class must match the current Windows generation");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.components[0].driverVersion = L"0.9.0.0";
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::PackageMismatch,
        "a different installed package version is rejected");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.components.clear();
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::NotInstalled,
        "a supported endpoint without the APO child is reported as not installed");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.components.push_back(componentSnapshot.components.front());
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::Ambiguous,
        "multiple matching APO children are rejected as ambiguous");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.supportedAudioParentFound = false;
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::UnsupportedAudioFamily,
        "an endpoint outside the supported audio hardware families is rejected");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.components[0].started = false;
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::ComponentNotStarted,
        "a matching but stopped APO child keeps compensation locked");

    componentSnapshot = MakeComponentSnapshot();
    componentSnapshot.components[0].parentMatchesEndpointPath = false;
    failures += !Expect(ClassifyApoEndpointComponentSnapshot(componentSnapshot).status ==
        ApoComponentPreflightStatus::ParentMismatch,
        "an APO child outside the selected endpoint ancestry is rejected");

    failures += !Expect(!IsApoEndpointSelectionChangeAllowed(false, false, true),
        "a blocked endpoint cannot be newly selected");
    failures += !Expect(IsApoEndpointSelectionChangeAllowed(false, true, false),
        "a previously selected blocked endpoint can still be cleared");
    failures += !Expect(IsApoEndpointSelectionChangeAllowed(true, false, true),
        "a selectable endpoint can be selected");

    auto originalFx = EmptySnapshot();
    originalFx.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    auto installedFx = originalFx;
    installedFx.values[0] = MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"});
    auto currentFx = installedFx;
    auto restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::Ready &&
        restorePlan.values.size() == 1 &&
        restorePlan.values[0].expectedCurrent.has_value() &&
        restorePlan.values[0].restoreTo.has_value() &&
        restorePlan.values[0].restoreTo->data == originalFx.values[0].data,
        "a value still matching the product write can be planned back to its original value");

    currentFx = originalFx;
    currentFx.values.push_back(MakeStringValue(L"ThirdPartyValue", REG_SZ,
        {L"preserve"}));
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::NoChanges &&
        restorePlan.values.empty(),
        "a value already restored to baseline is left alone and unrelated values are preserved");
    currentFx = installedFx;
    currentFx.values.push_back(MakeStringValue(L"ThirdPartyValue", REG_SZ,
        {L"preserve"}));
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::Ready &&
        restorePlan.values.size() == 1 &&
        restorePlan.values[0].name == kLegacyEfx,
        "a product-owned value can be restored without overwriting an unrelated value");

    originalFx = EmptySnapshot();
    installedFx = originalFx;
    installedFx.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    currentFx = installedFx;
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::Ready &&
        restorePlan.values.size() == 1 && !restorePlan.values[0].restoreTo.has_value(),
        "a product-added value is planned for removal when it still matches the recorded write");

    currentFx.values[0] = MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"});
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::Conflict &&
        restorePlan.values.empty() && restorePlan.conflictingValues.size() == 1,
        "a product-owned value changed externally and blocks the entire restore plan");

    currentFx = installedFx;
    currentFx.endpointGuid = L"{11111111-2222-3333-4444-555555555555}";
    currentFx.endpointId =
        L"{0.0.0.00000000}.{11111111-2222-3333-4444-555555555555}";
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::EndpointMismatch &&
        restorePlan.values.empty(),
        "a changed endpoint identity cannot reuse another endpoint's restore plan");

    originalFx = EmptySnapshot();
    originalFx.keyExists = false;
    installedFx = originalFx;
    installedFx.keyExists = true;
    installedFx.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    currentFx = installedFx;
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, currentFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::Ready &&
        restorePlan.removeKeyIfEmpty && restorePlan.restoreKeyExists == false,
        "a transaction-created FxProperties key is marked for removal only if empty after value restoration");

    auto invalidFx = installedFx;
    invalidFx.values.push_back(invalidFx.values[0]);
    restorePlan = PlanApoEndpointFxRestore(originalFx, installedFx, invalidFx);
    failures += !Expect(restorePlan.status == ApoEndpointFxRestorePlanStatus::InvalidSnapshot &&
        restorePlan.values.empty(),
        "duplicate registry value names invalidate the snapshot and produce no restore writes");

    ApoGlobalRegistrationSnapshot globalRegistration;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::NotRegistered,
        "an empty machine-wide registration is reported as not registered");
    globalRegistration.audioEngineKeyExists = true;
    globalRegistration.audioEngineValueCount = 12;
    globalRegistration.audioEngineFriendlyNameMatches = true;
    globalRegistration.audioEngineInterfacePresent = true;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::RegistrationIncomplete,
        "a partial machine-wide registration is rejected");
    failures += !Expect(CanAdoptApoGlobalAudioEngineOnlyRegistration(
            globalRegistration, 12),
        "a complete matching AudioEngine-only registration can be adopted into a journaled install");
    auto mismatchedAudioEngine = globalRegistration;
    mismatchedAudioEngine.audioEngineValueCount = 11;
    failures += !Expect(!CanAdoptApoGlobalAudioEngineOnlyRegistration(
            mismatchedAudioEngine, 12),
        "an incomplete orphan AudioEngine value set cannot be adopted");
    mismatchedAudioEngine = globalRegistration;
    mismatchedAudioEngine.audioEngineSubKeyCount = 1;
    failures += !Expect(!CanAdoptApoGlobalAudioEngineOnlyRegistration(
            mismatchedAudioEngine, 12),
        "an orphan AudioEngine key with child keys cannot be adopted");
    globalRegistration.comClassKeyExists = true;
    globalRegistration.inprocServerKeyExists = true;
    globalRegistration.inprocServerPathPresent = true;
    globalRegistration.inprocServerFileExists = true;
    globalRegistration.threadingModelBoth = true;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::Registered,
        "a complete COM and audio-engine registration is accepted");
    failures += !Expect(CanAttemptApoGlobalRuntimeProbe(globalRegistration),
        "a complete global registration permits a runtime probe with default AudioDG policy");
    globalRegistration.unsignedApoLoadEnabled = true;
    failures += !Expect(CanAttemptApoGlobalRuntimeProbe(globalRegistration),
        "the existing AudioDG compatibility setting does not alter runtime probe eligibility");
    globalRegistration.unsignedApoLoadEnabled = false;
    auto protectedGlobalRegistration = globalRegistration;
    protectedGlobalRegistration.inprocServerFileExists = false;
    protectedGlobalRegistration.inprocServerFileAccessDenied = true;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(
            protectedGlobalRegistration) ==
            ApoGlobalRegistrationStatus::RegistrationIncomplete &&
        CanAttemptApoGlobalRuntimeProbe(protectedGlobalRegistration),
        "a protected DLL path stays unknown to install classification but can be checked by live callback telemetry");
    auto missingGlobalDll = protectedGlobalRegistration;
    missingGlobalDll.inprocServerFileAccessDenied = false;
    failures += !Expect(!CanAttemptApoGlobalRuntimeProbe(missingGlobalDll),
        "a visible missing ClassicGlobal DLL does not permit a runtime probe");
    failures += !Expect(!CanAdoptApoGlobalAudioEngineOnlyRegistration(
            globalRegistration, 12),
        "AudioEngine-only adoption is rejected when a COM registration is already present");
    failures += !Expect(AreApoGlobalAudioEngineRegistrationValuesCompatible(
            MakeDwordValue(L"MaxInstances", 16),
            MakeDwordValue(L"MaxInstances", 64)) &&
        AreApoGlobalAudioEngineRegistrationValuesCompatible(
            MakeStringValue(L"FriendlyName", REG_SZ,
                {L"Meeting Audio Normalizer system gain"}),
            MakeStringValue(L"FriendlyName", REG_SZ,
                {L"Meeting Audio Normalizer system gain"})),
        "a dormant prior registration can be journal-upgraded only for the known 16-to-64 MaxInstances change");
    failures += !Expect(!AreApoGlobalAudioEngineRegistrationValuesCompatible(
            MakeDwordValue(L"MaxInstances", 16),
            MakeDwordValue(L"MaxInstances", 32)) &&
        !AreApoGlobalAudioEngineRegistrationValuesCompatible(
            MakeStringValue(L"Copyright", REG_SZ,
                {L"Different publisher"}),
            MakeStringValue(L"Copyright", REG_SZ,
                {L"Meeting Audio Normalizer"})),
        "other or unknown orphan registration differences remain blocked");
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::Registered,
        "registration completeness is classified separately from load policy");

    auto snapshot = EmptySnapshot();
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ReadyForPackage,
        "empty playback effect slots are eligible for later package checks");

    snapshot.keyExists = false;
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::FxPropertiesMissing,
        "a missing FxProperties key is reported explicitly");
    snapshot.keyExists = true;

    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {meeting_audio::kLegacyR6SystemGainApoClsid}));
    auto result = ClassifyApoEndpointFxSnapshot(snapshot);
    failures += !Expect(result.status ==
        ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery,
        "a stale R6 CLSID in CompositeFX requires recovery");
    failures += !Expect(result.referencedClsids.size() == 1 &&
        result.referencedClsids.front() == meeting_audio::kLegacyR6SystemGainApoClsid,
        "the preflight preserves the unresolved CLSID for diagnostics");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {meeting_audio::kLegacyR6SystemGainApoClsid}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery,
        "a stale R6 CLSID in legacy EFX also requires recovery");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacySfx, REG_SZ,
        {meeting_audio::kLegacyR6SystemGainApoClsid}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery,
        "a stale R6 CLSID in a stream effect slot also requires recovery");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    result = ClassifyApoEndpointFxSnapshot(snapshot);
    failures += !Expect(result.status ==
            ApoInstallPreflightStatus::ProductApoReferenceFound &&
        result.productReferenceKind == ApoProductReferenceKind::ClassicGlobal,
        "the product CLSID is reported separately from third-party effects");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}"}));
    result = ClassifyApoEndpointFxSnapshot(snapshot);
    failures += !Expect(result.status ==
            ApoInstallPreflightStatus::ProductApoReferenceFound &&
        result.productReferenceKind == ApoProductReferenceKind::Componentized,
        "the device-relative componentized APO CLSID is recognized as this product");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
         L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}",
         L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    result = ClassifyApoEndpointFxSnapshot(snapshot);
    failures += !Expect(result.status ==
            ApoInstallPreflightStatus::ProductApoReferenceFound &&
        result.productReferenceKind == ApoProductReferenceKind::ClassicGlobal &&
        result.reason.find(L"componentized install request is blocked") !=
            std::wstring::npos &&
        result.reason.find(L"retains other endpoint APOs") !=
            std::wstring::npos,
        "a ClassicGlobal reference with retained OEM/EAPO entries explains why componentized install is blocked");

    snapshot.values[0] = MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}",
         L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"});
    failures += !Expect(CanPreserveExistingApoComponentizedEfxReference(snapshot),
        "a unique componentized APO reference can be retained while refreshing its PnP package");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}",
         L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(!CanPreserveExistingApoComponentizedEfxReference(snapshot),
        "a classic global APO reference cannot enter the component package refresh path");

    failures += !Expect(CanPreserveExistingApoClassicGlobalEfxReference(snapshot),
        "a unique ClassicGlobal reference in Composite EFX is a migration baseline");
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    failures += !Expect(!CanPreserveExistingApoClassicGlobalEfxReference(snapshot),
        "a duplicate ClassicGlobal reference across EFX slots is not a valid migration baseline");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}"}));
    snapshot.values.push_back(MakeStringValue(kAuxiliaryEffect, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(!CanPreserveExistingApoComponentizedEfxReference(snapshot),
        "unvalidated non-EFX APO slots still block package refresh");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}"}));
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ProductApoReferenceFound,
        "an existing legacy EFX APO remains alongside the product in Composite EFX");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    snapshot.values.push_back(MakeStringValue(kLegacySfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ProductApoReferenceFound,
        "a standard stream APO remains unchanged alongside the product endpoint APO");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeMfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ReadyForPackage,
        "a standard mode effect remains unchanged while endpoint installation can proceed");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacySfx, REG_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "the product APO is not accepted when installed in the stream slot");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "multiple product APO references require layout validation");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "a sole legacy endpoint EFX chain can be preserved and extended experimentally");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}",
         L"{11111111-2222-3333-4444-555555555555}"}));
    std::vector<std::wstring> extractedEfxChain;
    failures += !Expect(ExtractApoEndpointEfxChain(snapshot, &extractedEfxChain) &&
        extractedEfxChain.size() == 2 &&
        extractedEfxChain[0] == L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}" &&
        extractedEfxChain[1] == L"{11111111-2222-3333-4444-555555555555}",
        "composite EFX CLSIDs are extracted in their original chain order");
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "a composite endpoint EFX list can be extended while standard stream or mode slots remain unchanged");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
         L"{11111111-2222-3333-4444-555555555555}"}));
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"}));
    failures += !Expect(BuildClassicGlobalApoEndpointEfxChain(
            snapshot, &extractedEfxChain) &&
        extractedEfxChain == std::vector<std::wstring>{
            L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
            L"{11111111-2222-3333-4444-555555555555}",
            L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"},
        "coexisting legacy EFX is merged after the ordered composite EFX chain");

    snapshot.values.back() = MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}"});
    failures += !Expect(BuildClassicGlobalApoEndpointEfxChain(
            snapshot, &extractedEfxChain) &&
        extractedEfxChain.size() == 2 &&
        extractedEfxChain[0] == L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}" &&
        extractedEfxChain[1] == L"{11111111-2222-3333-4444-555555555555}",
        "duplicate CLSIDs across legacy and composite EFX slots are included only once");

    const std::vector<std::wstring> componentizedEfxChain{
        L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}"};
    std::vector<std::wstring> classicGlobalEfxChain;
    failures += !Expect(BuildClassicGlobalApoMigrationChain(
            componentizedEfxChain, &classicGlobalEfxChain) &&
        classicGlobalEfxChain.size() == 2 &&
        classicGlobalEfxChain[0] == componentizedEfxChain[0] &&
        classicGlobalEfxChain[1] == L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}",
        "Win10 global migration replaces only the componentized product CLSID and preserves OEM EFX order");
    const std::vector<std::wstring> duplicateComponentizedChain{
        componentizedEfxChain[1], componentizedEfxChain[0], componentizedEfxChain[1]};
    failures += !Expect(!BuildClassicGlobalApoMigrationChain(
            duplicateComponentizedChain, &classicGlobalEfxChain) &&
        !BuildClassicGlobalApoMigrationChain(
            std::span<const std::wstring>{componentizedEfxChain.data(), 1},
            &classicGlobalEfxChain),
        "Win10 global migration rejects missing or duplicate componentized product references");
    const std::vector<std::wstring> mixedLegacyCompositeChain{
        L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}",
        L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"};
    failures += !Expect(BuildClassicGlobalApoMigrationChain(
            mixedLegacyCompositeChain, &classicGlobalEfxChain) &&
        classicGlobalEfxChain == std::vector<std::wstring>{
            L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
            L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}",
            L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"},
        "componentized APO migration preserves the legacy EFX entry and places product gain last");
    const std::vector<std::wstring> mixedProductChain{
        componentizedEfxChain[1], L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"};
    failures += !Expect(!BuildClassicGlobalApoMigrationChain(
            mixedProductChain, &classicGlobalEfxChain),
        "Win10 global migration rejects chains already containing the classic product APO");

    const std::vector<std::wstring> classicGlobalChain{
        L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
        L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}",
        L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"};
    std::vector<std::wstring> componentizedMigrationChain;
    failures += !Expect(BuildComponentizedApoMigrationChain(
            classicGlobalChain, &componentizedMigrationChain) &&
        componentizedMigrationChain == std::vector<std::wstring>{
            L"{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}",
            L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}",
            L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"},
        "ClassicGlobal migration replaces its CLSID in place and preserves other EFX order");
    const std::vector<std::wstring> invalidClassicMigrationChain{
        classicGlobalChain[0], classicGlobalChain[1], classicGlobalChain[1]};
    failures += !Expect(!BuildComponentizedApoMigrationChain(
            invalidClassicMigrationChain, &componentizedMigrationChain) &&
        !BuildComponentizedApoMigrationChain(
            componentizedEfxChain, &componentizedMigrationChain) &&
        !BuildComponentizedApoMigrationChain(
            std::span<const std::wstring>{classicGlobalChain.data(), 1},
            &componentizedMigrationChain),
        "ClassicGlobal migration rejects missing, duplicate, or already-componentized product references");

    snapshot.values.push_back(MakeStringValue(kLegacySfx, REG_SZ,
        {L"{22222222-3333-4444-5555-666666666666}"}));
    snapshot.values.push_back(MakeStringValue(kCompositeMfx, REG_MULTI_SZ,
        {L"{33333333-4444-5555-6666-777777777777}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "standard stream and mode effects do not block append-only endpoint-chain extension");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    snapshot.values.push_back(MakeStringValue(kLegacySfx, REG_SZ,
        {L"{22222222-3333-4444-5555-666666666666}"}));
    snapshot.values.push_back(MakeStringValue(kLegacyMfx, REG_SZ,
        {L"{33333333-4444-5555-6666-777777777777}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "a legacy SFX and MFX layout like the default A2DP endpoint can be extended experimentally");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    snapshot.values.push_back(MakeStringValue(kCompositeSfx, REG_MULTI_SZ,
        {L"{22222222-3333-4444-5555-666666666666}"}));
    snapshot.values.push_back(MakeStringValue(kCompositeMfx, REG_MULTI_SZ,
        {L"{33333333-4444-5555-6666-777777777777}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "a composite SFX and MFX layout can be extended without rewriting those slots");

    snapshot.values.push_back(MakeStringValue(kCompositeOffloadMfx, REG_MULTI_SZ,
        {L"{44444444-5555-6666-7777-888888888888}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "a known composite offload mode slot is preserved while endpoint EFX is extended");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    snapshot.values.push_back(MakeStringValue(kOffloadMfx, REG_SZ,
        {L"{44444444-5555-6666-7777-888888888888}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "a known legacy offload mode slot is preserved while endpoint EFX is extended");

    snapshot.values.push_back(MakeStringValue(kOffloadSfx, REG_SZ,
        {L"{66666666-7777-8888-9999-AAAAAAAAAAAA}"}));
    snapshot.values.push_back(MakeStringValue(kCompositeOffloadSfx, REG_MULTI_SZ,
        {L"{77777777-8888-9999-AAAA-BBBBBBBBBBBB}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended,
        "known legacy and composite offload stream slots remain outside endpoint EFX writes");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kAuxiliaryEffect, REG_SZ,
        {L"{55555555-6666-7777-8888-999999999999}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "an auxiliary effect slot without a coexistence profile remains blocked");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{11111111-2222-3333-4444-555555555555}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended &&
        ExtractApoEndpointEfxChain(snapshot, &extractedEfxChain) &&
        extractedEfxChain.size() == 1 &&
        extractedEfxChain.front() ==
            L"{11111111-2222-3333-4444-555555555555}",
        "both EFX values are accepted and Composite EFX is selected as the append chain");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"not-a-clsid"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::InvalidFxProperties,
        "a malformed CLSID list is rejected");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_DWORD, {L"1"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::InvalidFxProperties,
        "an unsupported registry value type is rejected");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::InvalidFxProperties,
        "a duplicated playback property name is rejected");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{00000000-0000-0000-0000-000000000000}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ReadyForPackage,
        "the null APO CLSID is treated as an empty effect slot");

    if (failures != 0) {
        std::cerr << failures << " APO install preflight checks failed.\n";
        return 1;
    }
    std::cout << "APO install preflight checks passed.\n";
    return 0;
}
