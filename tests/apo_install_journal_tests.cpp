#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_journal.h"

#include <Windows.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kEndpointGuid[] = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kEndpointId[] =
    L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kEffectValueName[] = L"CompositeFxEndpointEffectClsid";

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

meeting_audio::ApoFxRegistryValue MakeValue(
    std::wstring name, std::vector<std::uint8_t> data) {
    meeting_audio::ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = REG_BINARY;
    value.data = std::move(data);
    return value;
}

meeting_audio::ApoInstallJournal MakeJournal() {
    meeting_audio::ApoInstallJournal journal;
    journal.transactionId = L"{AAAAAAAA-1111-2222-3333-444444444444}";
    journal.endpointId = kEndpointId;
    journal.endpointGuid = kEndpointGuid;
    journal.endpointInstanceId = L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}";
    journal.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
    journal.osBuild = 19044;
    journal.componentInstanceId = L"SWD\\SYSTEMGAINAPO\\0000";
    journal.componentHardwareId = meeting_audio::kSystemGainApoComponentHardwareId;
    journal.publishedInfPath = L"oem42.inf";
    journal.driverVersion = meeting_audio::kSystemGainApoComponentDriverVersion;
    journal.packageInfName = meeting_audio::kSystemGainApoComponentInfName;
    journal.packageSha256 = std::wstring(64, L'A');
    journal.catalogSha256 = std::wstring(64, L'B');

    journal.originalFx.endpointId = kEndpointId;
    journal.originalFx.endpointGuid = kEndpointGuid;
    journal.originalFx.keyExists = true;
    journal.originalFx.values.push_back(MakeValue(kEffectValueName, {0x10, 0x20}));

    meeting_audio::ApoInstallJournalOperation operation;
    operation.kind = meeting_audio::ApoInstallJournalOperationKind::SetFxValue;
    operation.valueName = kEffectValueName;
    operation.expectedKeyExists = true;
    operation.expectedCurrent = journal.originalFx.values.front();
    operation.desiredKeyExists = true;
    operation.desiredValue = MakeValue(kEffectValueName, {0x30, 0x40});
    journal.operations.push_back(std::move(operation));
    return journal;
}

meeting_audio::ApoInstallJournalDeviceSnapshot MakeDeviceSnapshot(
    const meeting_audio::ApoEndpointFxSnapshot& fx) {
    meeting_audio::ApoInstallJournalDeviceSnapshot current;
    current.endpointFx = fx;
    current.endpointInstanceId = L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}";
    current.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
    current.componentInstanceId = L"SWD\\SYSTEMGAINAPO\\0000";
    current.componentHardwareId = meeting_audio::kSystemGainApoComponentHardwareId;
    current.publishedInfPath = L"oem42.inf";
    current.driverVersion = meeting_audio::kSystemGainApoComponentDriverVersion;
    current.osBuild = 19044;
    return current;
}

class JournalFiles final {
public:
    JournalFiles() {
        const auto root = std::filesystem::temp_directory_path();
        const auto name = L"MeetingAudioNormalizer-ApoJournal-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L".bin";
        path_ = (root / name).wstring();
    }
    ~JournalFiles() {
        std::error_code ignored;
        std::filesystem::remove(std::filesystem::path(path_), ignored);
        ignored.clear();
        std::filesystem::remove(std::filesystem::path(path_ + L".lock"), ignored);
        ignored.clear();
        std::filesystem::remove(std::filesystem::path(corruptPath_), ignored);
        ignored.clear();
        std::filesystem::remove(std::filesystem::path(corruptPath_ + L".lock"), ignored);
    }
    const std::wstring& Path() const noexcept { return path_; }
    std::wstring CorruptPath() {
        corruptPath_ = path_ + L".corrupt";
        return corruptPath_;
    }

private:
    std::wstring path_;
    std::wstring corruptPath_;
};

int RunTests() {
    using meeting_audio::ApoInstallJournal;
    using meeting_audio::ApoInstallJournalPhase;
    using meeting_audio::ApoInstallJournalRecoveryAction;
    using meeting_audio::BeginApoInstallJournalOperation;
    using meeting_audio::BuildApoInstallRestoreJournal;
    using meeting_audio::CompleteApoInstallJournalOperation;
    using meeting_audio::LoadApoInstallJournal;
    using meeting_audio::MarkApoInstallJournalConflict;
    using meeting_audio::PlanApoInstallJournalRecovery;
    using meeting_audio::RecordApoInstallJournalOperationRecovered;
    using meeting_audio::SaveApoInstallJournal;
    using meeting_audio::ValidateApoInstallJournal;

    int failures = 0;
    JournalFiles files;
    auto journal = MakeJournal();
    auto current = MakeDeviceSnapshot(journal.originalFx);
    std::wstring error;
    failures += !Expect(ValidateApoInstallJournal(journal, &error),
        "a complete prepared journal validates");
    failures += !Expect(PlanApoInstallJournalRecovery(journal, 0, current).action ==
        ApoInstallJournalRecoveryAction::Execute,
        "an unchanged endpoint is ready for its first write-ahead operation");
    failures += !Expect(BeginApoInstallJournalOperation(&journal, 0, current, &error) &&
        journal.phase == ApoInstallJournalPhase::Applying &&
        journal.operations[0].state ==
            meeting_audio::ApoInstallJournalOperationState::IntentDurable,
        "the operation intent is recorded before a system mutation");
    failures += !Expect(SaveApoInstallJournal(files.Path(), journal, &error),
        "the initial write-ahead journal is flushed and saved atomically");

    ApoInstallJournal loaded;
    const bool loadedOk = LoadApoInstallJournal(files.Path(), &loaded, &error) &&
        loaded.revision == journal.revision &&
        !loaded.operations.empty() &&
        loaded.operations[0].expectedCurrent.has_value() &&
        loaded.operations[0].expectedCurrent->data ==
            journal.operations[0].expectedCurrent->data;
    failures += !Expect(loadedOk,
        "journal values and revision survive a file round trip");
    failures += !Expect(!SaveApoInstallJournal(files.Path(), journal, &error),
        "an equal or older revision cannot overwrite the durable journal");

    const auto unchangedAfterCrash = loadedOk
        ? PlanApoInstallJournalRecovery(loaded, 0, current)
        : meeting_audio::ApoInstallJournalRecoveryPlan{};
    failures += !Expect(unchangedAfterCrash.action ==
        ApoInstallJournalRecoveryAction::RetryAfterCrash,
        "a crash before registry mutation allows a compare-before-write retry");

    if (loadedOk) current.endpointFx.values[0] = *loaded.operations[0].desiredValue;
    const auto appliedAfterCrash = PlanApoInstallJournalRecovery(loaded, 0, current);
    failures += !Expect(appliedAfterCrash.action ==
        ApoInstallJournalRecoveryAction::RecordAppliedAfterCrash,
        "a crash after mutation but before completion record does not repeat the write");
    const bool installRecovered = RecordApoInstallJournalOperationRecovered(
            &loaded, 0, current, &error) &&
        loaded.phase == ApoInstallJournalPhase::AppliedPendingValidation;
    failures += !Expect(installRecovered,
        "a readback-matched operation can be finalized after restart");
    failures += !Expect(installRecovered && SaveApoInstallJournal(files.Path(), loaded, &error),
        "the post-crash completion state advances the durable revision");

    ApoInstallJournal restoreJournal;
    const bool restoreBuilt = installRecovered && BuildApoInstallRestoreJournal(loaded, current,
            L"{BBBBBBBB-1111-2222-3333-444444444444}", &restoreJournal, &error) &&
        restoreJournal.phase == ApoInstallJournalPhase::RestorePending &&
        restoreJournal.relatedTransactionId == loaded.transactionId &&
        restoreJournal.operations.size() == 1 &&
        restoreJournal.operations[0].desiredValue.has_value() &&
        restoreJournal.operations[0].desiredValue->data ==
            loaded.originalFx.values[0].data;
    failures += !Expect(restoreBuilt,
        "restore planning records the original value in a linked transaction");
    const bool restoreStarted = restoreBuilt && BeginApoInstallJournalOperation(
            &restoreJournal, 0, current, &error);
    failures += !Expect(restoreStarted,
        "restore writes also require a durable intent transition");
    if (restoreStarted) {
        current.endpointFx.values[0] = restoreJournal.operations[0].desiredValue.value();
    }
    const auto restoreRecovery = restoreStarted
        ? PlanApoInstallJournalRecovery(restoreJournal, 0, current)
        : meeting_audio::ApoInstallJournalRecoveryPlan{};
    failures += !Expect(restoreRecovery.action ==
        ApoInstallJournalRecoveryAction::RecordAppliedAfterCrash,
        "a restore interrupted after its value write is recognized safely");
    const bool restoreRecovered = restoreStarted &&
        RecordApoInstallJournalOperationRecovered(&restoreJournal, 0, current, &error) &&
        restoreJournal.phase == ApoInstallJournalPhase::Restored;
    failures += !Expect(restoreRecovered,
        "the completed restore transaction reaches Restored");

    auto currentWithThirdPartyValue = MakeDeviceSnapshot(
        loaded.originalFx);
    if (!loaded.operations.empty()) {
        currentWithThirdPartyValue.endpointFx.values[0] =
            *loaded.operations[0].desiredValue;
    }
    currentWithThirdPartyValue.endpointFx.values.push_back(
        MakeValue(L"ThirdPartyValue", {0x55}));
    ApoInstallJournal restoreWithThirdPartyValue;
    failures += !Expect(installRecovered && BuildApoInstallRestoreJournal(
            loaded, currentWithThirdPartyValue,
            L"{CCCCCCCC-1111-2222-3333-444444444444}",
            &restoreWithThirdPartyValue, &error) &&
        restoreWithThirdPartyValue.operations.size() == 1 &&
        restoreWithThirdPartyValue.originalFx.values.size() == 2 &&
        restoreWithThirdPartyValue.originalFx.values[1].name == L"ThirdPartyValue",
        "restore journals preserve unrelated values added outside the transaction");

    auto wrongParent = MakeDeviceSnapshot(current.endpointFx);
    wrongParent.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_FFFF";
    failures += !Expect(PlanApoInstallJournalRecovery(
            loaded, 0, wrongParent).action ==
        ApoInstallJournalRecoveryAction::EndpointMismatch,
        "the same endpoint ID cannot authorize recovery under a different PnP parent");

    auto externalEdit = MakeJournal();
    current = MakeDeviceSnapshot(externalEdit.originalFx);
    current.endpointFx.values[0] = MakeValue(kEffectValueName, {0x99, 0x88});
    failures += !Expect(PlanApoInstallJournalRecovery(
            externalEdit, 0, current).action ==
        ApoInstallJournalRecoveryAction::Conflict,
        "an external edit blocks automatic registry overwrite");
    failures += !Expect(MarkApoInstallJournalConflict(
            &externalEdit, 0, L"value changed externally", &error) &&
        externalEdit.phase == ApoInstallJournalPhase::Conflict &&
        externalEdit.operations[0].state ==
            meeting_audio::ApoInstallJournalOperationState::Conflict &&
        PlanApoInstallJournalRecovery(externalEdit, 0, current).action ==
            ApoInstallJournalRecoveryAction::Conflict,
        "a blocked compare-before-write conflict can be durably recorded");

    ApoInstallJournal corruptSource = MakeJournal();
    failures += !Expect(SaveApoInstallJournal(files.CorruptPath(), corruptSource, &error),
        "a second journal can be stored independently");
    {
        std::fstream file(std::filesystem::path(files.CorruptPath()),
            std::ios::binary | std::ios::in | std::ios::out);
        file.seekg(-1, std::ios::end);
        char byte = 0;
        file.read(&byte, 1);
        file.seekp(-1, std::ios::end);
        byte ^= 0x5a;
        file.write(&byte, 1);
    }
    failures += !Expect(!LoadApoInstallJournal(files.CorruptPath(), &loaded, &error),
        "a corrupted journal is rejected by its checksum");

    return failures;
}

}  // namespace

int main() {
    const int failures = RunTests();
    if (failures != 0) {
        std::cerr << failures << " APO install journal checks failed.\n";
        return 1;
    }
    std::cout << "APO install journal checks passed.\n";
    return 0;
}
