#include "meeting_audio/apo_global_install_journal.h"

#include <Windows.h>

#include <array>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

meeting_audio::ApoGlobalInstallJournal MakeJournal() {
    using namespace meeting_audio;
    ApoGlobalInstallJournal journal;
    journal.transactionId = L"{AAAAAAAA-1111-2222-3333-444444444444}";
    journal.endpointGuid = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
    journal.endpointId = L"SWD\\MMDEVAPI\\{0.0.0.00000000}." + journal.endpointGuid;
    journal.osBuild = 19044;
    journal.sourceDllPath =
        L"C:\\MNA\\apo-packages\\MeetingAudioNormalizerSystemGainAPO.dll";
    journal.targetDllPath =
        L"C:\\Program Files\\Meeting Audio Normalizer\\APO\\MeetingAudioNormalizerSystemGainAPO.dll";
    journal.dllSha256 = std::wstring(64, L'a');
    journal.originalFx.endpointId = journal.endpointId;
    journal.originalFx.endpointGuid = journal.endpointGuid;
    journal.originalFx.keyExists = true;

    ApoGlobalInstallJournalOperation file;
    file.kind = ApoGlobalInstallOperationKind::ApoDllFile;
    file.objectPath = journal.targetDllPath;
    file.desiredFileExists = true;
    file.desiredFileSha256 = journal.dllSha256;
    journal.operations.push_back(std::move(file));

    ApoGlobalInstallJournalOperation registration;
    registration.kind = ApoGlobalInstallOperationKind::RegistryValue;
    registration.objectPath =
        L"SOFTWARE\\Classes\\CLSID\\{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}\\InProcServer32";
    registration.valueName = L"";
    registration.desiredKeyExists = true;
    ApoFxRegistryValue serverPath;
    serverPath.name = L"";
    serverPath.type = REG_SZ;
    const std::wstring serverPathData = journal.targetDllPath + L'\0';
    serverPath.data.resize(serverPathData.size() * sizeof(wchar_t));
    std::memcpy(serverPath.data.data(), serverPathData.data(), serverPath.data.size());
    registration.desiredValue = std::move(serverPath);
    journal.operations.push_back(std::move(registration));
    return journal;
}

std::wstring MakeTempPath(std::wstring_view suffix) {
    std::array<wchar_t, MAX_PATH + 1> temp{};
    const DWORD length = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    if (length == 0 || length >= temp.size()) return {};
    return (std::filesystem::path(temp.data()) /
        (L"mna-global-journal-test-" + std::wstring(suffix))).wstring();
}

}  // namespace

int main() {
    using namespace meeting_audio;
    int failures = 0;
    auto journal = MakeJournal();
    std::wstring error;
    failures += !Expect(ValidateApoGlobalInstallJournal(journal, &error),
        "prepared global journal validates");

    ApoGlobalInstallOperationSnapshot missingFile;
    const auto initialPlan = PlanApoGlobalInstallJournalRecovery(journal, 0, missingFile);
    failures += !Expect(initialPlan.action == ApoGlobalInstallRecoveryAction::Execute,
        "planned operation executes only from its recorded pre-state");
    failures += !Expect(BeginApoGlobalInstallJournalOperation(&journal, 0, &error) &&
            journal.revision == 2 &&
            journal.operations[0].state == ApoGlobalInstallOperationState::IntentDurable,
        "operation intent is recorded before system writes");

    const auto retryPlan = PlanApoGlobalInstallJournalRecovery(journal, 0, missingFile);
    failures += !Expect(retryPlan.action == ApoGlobalInstallRecoveryAction::RetryAfterCrash,
        "durable intent with unchanged file state can safely retry");
    ApoGlobalInstallOperationSnapshot installedFile;
    installedFile.fileExists = true;
    installedFile.fileSha256 = journal.dllSha256;
    const auto recoveredPlan = PlanApoGlobalInstallJournalRecovery(
        journal, 0, installedFile);
    failures += !Expect(recoveredPlan.action ==
            ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash,
        "durable intent with the desired file state can be recovered by readback");
    failures += !Expect(CompleteApoGlobalInstallJournalOperation(
            &journal, 0, installedFile, &error) && journal.revision == 3,
        "operation completes only after the desired file hash is read back");

    ApoGlobalInstallOperationSnapshot externalFile;
    externalFile.fileExists = true;
    externalFile.fileSha256 = std::wstring(64, L'b');
    failures += !Expect(PlanApoGlobalInstallJournalRecovery(
            journal, 0, externalFile).action == ApoGlobalInstallRecoveryAction::Conflict,
        "an unexpected installed file hash is a conflict");

    const std::wstring journalPath = MakeTempPath(journal.transactionId + L".mna-global");
    if (journalPath.empty()) {
        failures += !Expect(false, "test obtains a temporary journal path");
    } else {
        failures += !Expect(SaveApoGlobalInstallJournal(journalPath, journal, &error),
            "global journal saves atomically");
        ApoGlobalInstallJournal loaded;
        failures += !Expect(LoadApoGlobalInstallJournal(journalPath, &loaded, &error) &&
                loaded.transactionId == journal.transactionId &&
                loaded.operations.size() == journal.operations.size() &&
                loaded.operations[0].state == ApoGlobalInstallOperationState::Applied,
            "global journal round-trips its transaction and operation state");

        const auto priorRevision = journal;
        failures += !Expect(BeginApoGlobalInstallJournalOperation(&journal, 1, &error) &&
                SaveApoGlobalInstallJournal(journalPath, journal, &error),
            "journal advances with a durable intent revision");
        failures += !Expect(!SaveApoGlobalInstallJournal(journalPath, priorRevision, &error),
            "journal rejects revision rollback");

        ApoGlobalInstallOperationSnapshot missingRegistry;
        const auto registryPlan = PlanApoGlobalInstallJournalRecovery(
            journal, 1, missingRegistry);
        failures += !Expect(registryPlan.action == ApoGlobalInstallRecoveryAction::RetryAfterCrash,
            "registry intent can retry when the original value remains absent");
        ApoGlobalInstallOperationSnapshot registered;
        registered.keyExists = true;
        registered.registryValue = journal.operations[1].desiredValue;
        failures += !Expect(PlanApoGlobalInstallJournalRecovery(
                journal, 1, registered).action ==
                    ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash,
            "registry intent can be recovered when exact desired bytes are present");

        HANDLE corrupt = CreateFileW(journalPath.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (corrupt != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER end{};
            if (GetFileSizeEx(corrupt, &end) && end.QuadPart > 0) {
                LARGE_INTEGER offset{};
                offset.QuadPart = end.QuadPart - 1;
                SetFilePointerEx(corrupt, offset, nullptr, FILE_BEGIN);
                const std::uint8_t altered = 0xff;
                DWORD written = 0;
                WriteFile(corrupt, &altered, sizeof(altered), &written, nullptr);
                FlushFileBuffers(corrupt);
            }
            CloseHandle(corrupt);
        }
        failures += !Expect(!LoadApoGlobalInstallJournal(journalPath, &loaded, &error),
            "journal rejects a CRC mismatch");
        DeleteFileW(journalPath.c_str());
        DeleteFileW((journalPath + L".lock").c_str());
    }

    auto invalidPolicy = MakeJournal();
    ApoGlobalInstallJournalOperation policy;
    policy.kind = ApoGlobalInstallOperationKind::RegistryValue;
    policy.objectPath = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
    policy.valueName = L"DisableProtectedAudioDG";
    policy.desiredKeyExists = true;
    ApoFxRegistryValue value;
    value.name = policy.valueName;
    value.type = REG_DWORD;
    value.data = {1, 0, 0, 0};
    policy.desiredValue = std::move(value);
    invalidPolicy.operations.push_back(std::move(policy));
    failures += !Expect(!ValidateApoGlobalInstallJournal(invalidPolicy, &error),
        "policy registry writes are rejected without explicit opt-in");
    invalidPolicy.allowUnprotectedAudio = true;
    failures += !Expect(ValidateApoGlobalInstallJournal(invalidPolicy, &error),
        "the explicit compatibility choice allows only the recorded policy path");

    if (failures == 0) {
        std::cout << "All global APO install-journal tests passed.\n";
    }
    return failures == 0 ? 0 : 1;
}
