#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/system_gain_apo.h"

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
    using meeting_audio::ClassifyApoGlobalRegistrationSnapshot;
    using meeting_audio::ClassifyApoEndpointFxSnapshot;
    using meeting_audio::IsApoEndpointSelectionChangeAllowed;
    constexpr wchar_t kLegacySfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5";
    constexpr wchar_t kCompositeMfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},14";
    constexpr wchar_t kLegacyEfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7";
    constexpr wchar_t kCompositeEfx[] = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15";
    int failures = 0;

    failures += !Expect(!IsApoEndpointSelectionChangeAllowed(false, false, true),
        "a blocked endpoint cannot be newly selected");
    failures += !Expect(IsApoEndpointSelectionChangeAllowed(false, true, false),
        "a previously selected blocked endpoint can still be cleared");
    failures += !Expect(IsApoEndpointSelectionChangeAllowed(true, false, true),
        "a selectable endpoint can be selected");

    ApoGlobalRegistrationSnapshot globalRegistration;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::NotRegistered,
        "an empty machine-wide registration is reported as not registered");
    globalRegistration.audioEngineKeyExists = true;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::RegistrationIncomplete,
        "a partial machine-wide registration is rejected");
    globalRegistration.comClassKeyExists = true;
    globalRegistration.inprocServerKeyExists = true;
    globalRegistration.inprocServerPathPresent = true;
    globalRegistration.inprocServerFileExists = true;
    globalRegistration.threadingModelBoth = true;
    globalRegistration.audioEngineFriendlyNameMatches = true;
    globalRegistration.audioEngineInterfacePresent = true;
    failures += !Expect(ClassifyApoGlobalRegistrationSnapshot(globalRegistration) ==
        ApoGlobalRegistrationStatus::Registered,
        "a complete COM and audio-engine registration is accepted");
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
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ProductApoReferenceFound,
        "the product CLSID is reported separately from third-party effects");

    snapshot.values.push_back(MakeStringValue(kLegacyEfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "an unvalidated APO alongside the product keeps compensation locked");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeEfx, REG_MULTI_SZ,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    snapshot.values.push_back(MakeStringValue(kLegacySfx, REG_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "an unvalidated stream APO alongside the product keeps compensation locked");

    snapshot = EmptySnapshot();
    snapshot.values.push_back(MakeStringValue(kCompositeMfx, REG_MULTI_SZ,
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    failures += !Expect(ClassifyApoEndpointFxSnapshot(snapshot).status ==
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "a mode effect is included in playback-chain preflight");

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
        ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation,
        "an existing OEM/third-party effect is held until a coexistence profile is validated");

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
