#include "meeting_audio/apo_global_install_journal.h"
#include "meeting_audio/win32_apo_global_install_device_store.h"
#include "meeting_audio/win32_apo_driver_package.h"

#include <Windows.h>

#include <algorithm>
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
    journal.managerSha256 = std::wstring(64, L'b');
    journal.dllSignerName = L"MNA TEST SIGNER";
    journal.dllSignerThumbprint = std::wstring(64, L'c');
    journal.startedAtFileTime = 1;
    journal.originalFx.endpointId = journal.endpointId;
    journal.originalFx.endpointGuid = journal.endpointGuid;
    journal.originalFx.keyExists = true;
    for (std::uint32_t index = 0; index < 180; ++index) {
        ApoFxRegistryValue value;
        value.name = L"VendorValue" + std::to_wstring(index);
        value.type = REG_DWORD;
        value.data.resize(sizeof(index));
        std::memcpy(value.data.data(), &index, sizeof(index));
        journal.originalFx.values.push_back(std::move(value));
    }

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

int main(int argc, char** argv) {
    using namespace meeting_audio;
    int failures = 0;

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInitialized = SUCCEEDED(comResult);
    failures += !Expect(comInitialized,
        "COM initializes before reading APO registration metadata");
    if (comInitialized && argc == 2) {
        const std::filesystem::path apoDll(argv[1]);
        const std::filesystem::path installedPath(
            L"C:\\Program Files\\Meeting Audio Normalizer\\APO\\MeetingAudioNormalizerSystemGainAPO.dll");
        std::vector<ApoGlobalRegistrationValue> registrationValues;
        std::wstring registrationError;
        failures += !Expect(ReadSystemGainApoGlobalRegistrationValues(
                apoDll, installedPath, &registrationValues, &registrationError) &&
                registrationValues.size() == 15,
            "registration values are read from the APO class factory");
        if (registrationValues.size() == 15) {
            const auto server = std::find_if(registrationValues.begin(),
                registrationValues.end(), [](const auto& entry) {
                    return entry.value.name.empty() &&
                        entry.keyPath.ends_with(L"\\InProcServer32");
                });
            failures += !Expect(server != registrationValues.end(),
                "COM InProcServer32 path is emitted from the requested target path");
            if (server != registrationValues.end()) {
                const std::wstring expected = installedPath.native() + L'\0';
                failures += !Expect(server->value.type == REG_SZ &&
                        server->value.data.size() == expected.size() * sizeof(wchar_t) &&
                        std::memcmp(server->value.data.data(), expected.data(),
                            server->value.data.size()) == 0,
                    "COM server path value contains the stable installed DLL path");
            }
        }
    } else {
        failures += !Expect(argc == 2,
            "test receives the APO DLL built for registration metadata extraction");
    }
    auto journal = MakeJournal();
    std::wstring error;
    failures += !Expect(ValidateApoGlobalInstallJournal(journal, &error),
        "prepared global journal validates");

    auto caseVariantNameJournal = MakeJournal();
    caseVariantNameJournal.operations.clear();
    ApoGlobalInstallJournalOperation caseVariantFxOperation;
    caseVariantFxOperation.kind = ApoGlobalInstallOperationKind::RegistryValue;
    caseVariantFxOperation.objectPath =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\" +
        caseVariantNameJournal.endpointGuid + L"\\FxProperties";
    caseVariantFxOperation.valueName =
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15";
    caseVariantFxOperation.expectedKeyExists = true;
    caseVariantFxOperation.desiredKeyExists = true;
    ApoFxRegistryValue lowerCaseFxValue;
    lowerCaseFxValue.name =
        L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15";
    lowerCaseFxValue.type = REG_MULTI_SZ;
    lowerCaseFxValue.data.resize(2 * sizeof(wchar_t));
    caseVariantFxOperation.expectedValue = lowerCaseFxValue;
    ApoFxRegistryValue upperCaseFxValue = lowerCaseFxValue;
    upperCaseFxValue.name = caseVariantFxOperation.valueName;
    caseVariantFxOperation.desiredValue = upperCaseFxValue;
    caseVariantNameJournal.operations.push_back(caseVariantFxOperation);
    failures += !Expect(ValidateApoGlobalInstallJournal(
            caseVariantNameJournal, &error),
        "registry value names validate case-insensitively like Windows Registry names");
    ApoGlobalInstallOperationSnapshot caseVariantCurrent;
    caseVariantCurrent.keyExists = true;
    caseVariantCurrent.registryValue = upperCaseFxValue;
    failures += !Expect(PlanApoGlobalInstallJournalRecovery(
            caseVariantNameJournal, 0, caseVariantCurrent).action ==
                ApoGlobalInstallRecoveryAction::Execute,
        "global journal pre-state matching accepts registry name case differences with exact type and bytes");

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

    auto accessJournal = MakeJournal();
    accessJournal.operations.clear();
    ApoGlobalInstallJournalOperation fileAccess;
    fileAccess.kind = ApoGlobalInstallOperationKind::ApoDllFileAccess;
    fileAccess.objectPath = accessJournal.targetDllPath;
    fileAccess.expectedFileExists = true;
    fileAccess.expectedFileSha256 = accessJournal.dllSha256;
    fileAccess.desiredFileExists = true;
    fileAccess.desiredFileSha256 = accessJournal.dllSha256;
    fileAccess.expectedFileDaclSddl = L"D:(A;;FA;;;SY)(A;;FA;;;BA)";
    fileAccess.desiredFileDaclSddl =
        L"D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGX;;;LS)";
    accessJournal.operations.push_back(fileAccess);
    failures += !Expect(ValidateApoGlobalInstallJournal(accessJournal, &error),
        "AudioDG file-access operation validates with exact before and after DACL snapshots");
    ApoGlobalInstallOperationSnapshot beforeFileAccess;
    beforeFileAccess.fileExists = true;
    beforeFileAccess.fileSha256 = accessJournal.dllSha256;
    beforeFileAccess.fileDaclSddl = fileAccess.expectedFileDaclSddl;
    failures += !Expect(PlanApoGlobalInstallJournalRecovery(
            accessJournal, 0, beforeFileAccess).action ==
                ApoGlobalInstallRecoveryAction::Execute,
        "AudioDG access operation executes only from the recorded DLL hash and DACL");
    failures += !Expect(BeginApoGlobalInstallJournalOperation(
            &accessJournal, 0, &error),
        "AudioDG access intent is durable before changing the DLL DACL");
    ApoGlobalInstallOperationSnapshot afterFileAccess = beforeFileAccess;
    afterFileAccess.fileDaclSddl = fileAccess.desiredFileDaclSddl;
    failures += !Expect(PlanApoGlobalInstallJournalRecovery(
            accessJournal, 0, afterFileAccess).action ==
                ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash,
        "AudioDG access operation can recover after an ACL write and exact readback");

    const std::wstring desiredRuntimeDacl =
        L"D:(A;;0x1200a9;;;LS)(A;ID;FA;;;SY)(A;ID;FA;;;BA)";
    const std::wstring normalizedRuntimeDacl =
        L"D:AI(A;;0x1200a9;;;LS)(A;ID;FA;;;SY)(A;ID;FA;;;BA)";
    failures += !Expect(SameApoGlobalInstallFileDacl(
            desiredRuntimeDacl, normalizedRuntimeDacl),
        "DACL comparison accepts only Windows-added auto-inherited metadata");
    failures += !Expect(!SameApoGlobalInstallFileDacl(
            desiredRuntimeDacl,
            L"D:PAI(A;;0x1200a9;;;LS)(A;ID;FA;;;SY)(A;ID;FA;;;BA)"),
        "DACL comparison still requires the original protected state");
    failures += !Expect(!SameApoGlobalInstallFileDacl(
            desiredRuntimeDacl,
            L"D:AI(A;;FA;;;WD)(A;;0x1200a9;;;LS)(A;ID;FA;;;SY)(A;ID;FA;;;BA)"),
        "DACL comparison rejects any unexpected ACE");

    auto interruptedAccessJournal = MakeJournal();
    interruptedAccessJournal.operations.clear();
    interruptedAccessJournal.phase = ApoGlobalInstallJournalPhase::Conflict;
    interruptedAccessJournal.lastError = L"test conflict";
    auto interruptedAccess = fileAccess;
    interruptedAccess.expectedFileDaclSddl =
        L"D:(A;ID;FA;;;SY)(A;ID;FA;;;BA)";
    interruptedAccess.desiredFileDaclSddl = desiredRuntimeDacl;
    interruptedAccess.state = ApoGlobalInstallOperationState::Conflict;
    interruptedAccessJournal.operations.push_back(interruptedAccess);
    ApoGlobalInstallOperationSnapshot normalizedDesired = beforeFileAccess;
    normalizedDesired.fileDaclSddl = normalizedRuntimeDacl;
    failures += !Expect(ResolveApoGlobalInstallJournalConflict(
            &interruptedAccessJournal, 0, normalizedDesired, &error) &&
            interruptedAccessJournal.phase ==
                ApoGlobalInstallJournalPhase::AppliedPendingValidation &&
            interruptedAccessJournal.operations[0].state ==
                ApoGlobalInstallOperationState::Applied &&
            interruptedAccessJournal.lastError.empty(),
        "conflict recovery records an ACL already at the normalized target");

    auto retryAccessJournal = MakeJournal();
    retryAccessJournal.operations.clear();
    retryAccessJournal.phase = ApoGlobalInstallJournalPhase::Conflict;
    retryAccessJournal.lastError = L"test conflict";
    interruptedAccess.state = ApoGlobalInstallOperationState::Conflict;
    retryAccessJournal.operations.push_back(interruptedAccess);
    auto originalExpected = beforeFileAccess;
    originalExpected.fileDaclSddl = interruptedAccess.expectedFileDaclSddl;
    failures += !Expect(ResolveApoGlobalInstallJournalConflict(
            &retryAccessJournal, 0, originalExpected, &error) &&
            retryAccessJournal.phase == ApoGlobalInstallJournalPhase::Applying &&
            retryAccessJournal.operations[0].state ==
                ApoGlobalInstallOperationState::Planned,
        "conflict recovery retries only after an exact expected-state match");

    auto unresolvedAccessJournal = MakeJournal();
    unresolvedAccessJournal.operations.clear();
    unresolvedAccessJournal.phase = ApoGlobalInstallJournalPhase::Conflict;
    unresolvedAccessJournal.lastError = L"test conflict";
    unresolvedAccessJournal.operations.push_back(interruptedAccess);
    const auto unresolvedRevision = unresolvedAccessJournal.revision;
    auto unexpectedDacl = normalizedDesired;
    unexpectedDacl.fileDaclSddl =
        L"D:AI(A;;FA;;;WD)(A;;0x1200a9;;;LS)(A;ID;FA;;;SY)(A;ID;FA;;;BA)";
    failures += !Expect(!ResolveApoGlobalInstallJournalConflict(
            &unresolvedAccessJournal, 0, unexpectedDacl, &error) &&
            unresolvedAccessJournal.phase == ApoGlobalInstallJournalPhase::Conflict &&
            unresolvedAccessJournal.operations[0].state ==
                ApoGlobalInstallOperationState::Conflict &&
            unresolvedAccessJournal.revision == unresolvedRevision,
        "unrecognized external ACL changes remain blocked without journal mutation");

    auto completedConflictJournal = MakeJournal();
    for (auto& operation : completedConflictJournal.operations) {
        operation.state = ApoGlobalInstallOperationState::Applied;
    }
    completedConflictJournal.phase =
        ApoGlobalInstallJournalPhase::AppliedPendingValidation;
    const std::wstring completedConflictPath = MakeTempPath(
        completedConflictJournal.transactionId + L".completed-conflict");
    failures += !Expect(SaveApoGlobalInstallJournal(
            completedConflictPath, completedConflictJournal, &error),
        "fully applied journal is saved before simulating an external change");
    failures += !Expect(MarkApoGlobalInstallJournalConflict(
            &completedConflictJournal, 0,
            L"test external change to a previously completed operation", &error) &&
            ValidateApoGlobalInstallJournal(completedConflictJournal, &error) &&
            completedConflictJournal.operations[0].state ==
                ApoGlobalInstallOperationState::Conflict &&
            completedConflictJournal.operations[1].state ==
                ApoGlobalInstallOperationState::Applied &&
            SaveApoGlobalInstallJournal(
                completedConflictPath, completedConflictJournal, &error),
        "external changes to an applied operation persist conflict state with the completed suffix");
    ApoGlobalInstallJournal loadedCompletedConflict;
    failures += !Expect(LoadApoGlobalInstallJournal(completedConflictPath,
            &loadedCompletedConflict, &error) &&
            loadedCompletedConflict.phase == ApoGlobalInstallJournalPhase::Conflict &&
            loadedCompletedConflict.operations[0].state ==
                ApoGlobalInstallOperationState::Conflict &&
            loadedCompletedConflict.operations[1].state ==
                ApoGlobalInstallOperationState::Applied,
        "completed-operation conflict round-trips through the protected journal format");

    const auto completedConflictRevision =
        completedConflictJournal.revision;
    ApoGlobalInstallOperationSnapshot originalFileState;
    failures += !Expect(!ResolveApoGlobalInstallJournalConflict(
            &completedConflictJournal, 0, originalFileState, &error) &&
            completedConflictJournal.phase == ApoGlobalInstallJournalPhase::Conflict &&
            completedConflictJournal.operations[0].state ==
                ApoGlobalInstallOperationState::Conflict &&
            completedConflictJournal.revision == completedConflictRevision,
        "an externally reverted operation is not resumed ahead of an already-applied suffix");
    ApoGlobalInstallOperationSnapshot desiredFileState;
    desiredFileState.fileExists = true;
    desiredFileState.fileSha256 = completedConflictJournal.dllSha256;
    failures += !Expect(ResolveApoGlobalInstallJournalConflict(
            &completedConflictJournal, 0, desiredFileState, &error) &&
            completedConflictJournal.phase ==
                ApoGlobalInstallJournalPhase::AppliedPendingValidation &&
            std::all_of(completedConflictJournal.operations.begin(),
                completedConflictJournal.operations.end(), [](const auto& operation) {
                    return operation.state == ApoGlobalInstallOperationState::Applied;
                }),
        "a completed-operation conflict clears when the exact installed target is already present");
    DeleteFileW(completedConflictPath.c_str());
    DeleteFileW((completedConflictPath + L".lock").c_str());

    auto partiallyAppliedJournal = MakeJournal();
    partiallyAppliedJournal.operations[0].state =
        ApoGlobalInstallOperationState::Applied;
    partiallyAppliedJournal.operations[1].state =
        ApoGlobalInstallOperationState::Applied;
    auto interruptedIntent = partiallyAppliedJournal.operations[1];
    interruptedIntent.state = ApoGlobalInstallOperationState::IntentDurable;
    partiallyAppliedJournal.operations.push_back(interruptedIntent);
    auto trailingPlanned = interruptedIntent;
    trailingPlanned.state = ApoGlobalInstallOperationState::Planned;
    partiallyAppliedJournal.operations.push_back(trailingPlanned);
    partiallyAppliedJournal.phase = ApoGlobalInstallJournalPhase::Applying;
    failures += !Expect(ValidateApoGlobalInstallJournal(
            partiallyAppliedJournal, &error),
        "partial transaction state accepts applied operations, one durable intent, and planned suffix");
    const std::wstring partiallyAppliedPath = MakeTempPath(
        partiallyAppliedJournal.transactionId + L".partial-conflict");
    failures += !Expect(MarkApoGlobalInstallJournalConflict(
            &partiallyAppliedJournal, 0,
            L"test external change to an earlier applied operation", &error) &&
            ValidateApoGlobalInstallJournal(partiallyAppliedJournal, &error) &&
            SaveApoGlobalInstallJournal(partiallyAppliedPath,
                partiallyAppliedJournal, &error),
        "earlier conflict persists with applied, intent-durable, and planned suffix states");
    ApoGlobalInstallJournal loadedPartiallyAppliedConflict;
    failures += !Expect(LoadApoGlobalInstallJournal(partiallyAppliedPath,
            &loadedPartiallyAppliedConflict, &error) &&
            loadedPartiallyAppliedConflict.operations[0].state ==
                ApoGlobalInstallOperationState::Conflict &&
            loadedPartiallyAppliedConflict.operations[1].state ==
                ApoGlobalInstallOperationState::Applied &&
            loadedPartiallyAppliedConflict.operations[2].state ==
                ApoGlobalInstallOperationState::IntentDurable &&
            loadedPartiallyAppliedConflict.operations[3].state ==
                ApoGlobalInstallOperationState::Planned,
        "mixed conflict suffix round-trips in the protected journal format");
    auto expectedFileState = ApoGlobalInstallOperationSnapshot{};
    const auto partialConflictRevision = loadedPartiallyAppliedConflict.revision;
    failures += !Expect(!ResolveApoGlobalInstallJournalConflict(
            &loadedPartiallyAppliedConflict, 0, expectedFileState, &error) &&
            loadedPartiallyAppliedConflict.phase ==
                ApoGlobalInstallJournalPhase::Conflict &&
            loadedPartiallyAppliedConflict.revision == partialConflictRevision,
        "an earlier conflict at its write-before state remains blocked while later work exists");
    failures += !Expect(ResolveApoGlobalInstallJournalConflict(
            &loadedPartiallyAppliedConflict, 0, desiredFileState, &error) &&
            loadedPartiallyAppliedConflict.phase ==
                ApoGlobalInstallJournalPhase::Applying &&
            ValidateApoGlobalInstallJournal(loadedPartiallyAppliedConflict, &error),
        "a mixed conflict suffix resumes only after the conflicted operation matches its exact target");
    DeleteFileW(partiallyAppliedPath.c_str());
    DeleteFileW((partiallyAppliedPath + L".lock").c_str());

    const std::wstring accessJournalPath =
        MakeTempPath(accessJournal.transactionId + L".access");
    failures += !Expect(!accessJournalPath.empty() &&
            SaveApoGlobalInstallJournal(accessJournalPath, accessJournal, &error),
        "schema 3 journal serializes the original and desired DLL DACLs");
    ApoGlobalInstallJournal loadedAccessJournal;
    failures += !Expect(LoadApoGlobalInstallJournal(
            accessJournalPath, &loadedAccessJournal, &error) &&
            loadedAccessJournal.schemaVersion == 3 &&
            loadedAccessJournal.operations.size() == 1 &&
            loadedAccessJournal.operations[0].expectedFileDaclSddl ==
                fileAccess.expectedFileDaclSddl &&
            loadedAccessJournal.operations[0].desiredFileDaclSddl ==
                fileAccess.desiredFileDaclSddl,
        "schema 3 journal round-trips the write-ahead DACL snapshots");
    DeleteFileW(accessJournalPath.c_str());
    DeleteFileW((accessJournalPath + L".lock").c_str());

    const std::wstring daclTestDirectory = MakeTempPath(
        L"audio-dacl-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64()));
    const auto daclTestDll = std::filesystem::path(daclTestDirectory) /
        L"MeetingAudioNormalizerSystemGainAPO.dll";
    const bool daclTestDirectoryCreated =
        CreateDirectoryW(daclTestDirectory.c_str(), nullptr) != FALSE;
    failures += !Expect(daclTestDirectoryCreated,
        "test creates a private temporary directory for the DLL ACL round-trip");
    std::wstring daclTestSha256;
    const auto sourceDllPath = argc == 2
        ? std::filesystem::path(argv[1]) : std::filesystem::path{};
    if (daclTestDirectoryCreated && argc == 2 &&
        CopyFileW(sourceDllPath.c_str(), daclTestDll.c_str(), TRUE) &&
        ReadApoDriverFileSha256(daclTestDll, &daclTestSha256, &error)) {
        auto daclJournal = MakeJournal();
        daclJournal.targetDllPath = daclTestDll.native();
        daclJournal.dllSha256 = daclTestSha256;
        daclJournal.operations.clear();
        ApoGlobalInstallJournalOperation daclOperation;
        daclOperation.kind = ApoGlobalInstallOperationKind::ApoDllFileAccess;
        daclOperation.objectPath = daclJournal.targetDllPath;
        daclOperation.expectedFileExists = true;
        daclOperation.expectedFileSha256 = daclTestSha256;
        daclOperation.desiredFileExists = true;
        daclOperation.desiredFileSha256 = daclTestSha256;
        failures += !Expect(PrepareApoDllFileAccessOperation(
                &daclOperation, &error),
            "AudioDG read-execute DACL is prepared from the exact temp-file ACL");
        daclJournal.operations.push_back(daclOperation);
        failures += !Expect(ValidateApoGlobalInstallJournal(daclJournal, &error),
            "prepared AudioDG DACL operation validates before writing");
        const std::wstring originalDacl = daclOperation.expectedFileDaclSddl;
        const bool daclIntentBegun = BeginApoGlobalInstallJournalOperation(
            &daclJournal, 0, &error);
        const bool daclApplied = daclIntentBegun &&
            ApplyApoGlobalInstallOperationIfExpected(
                daclJournal.operations[0], daclTestDll, &error);
        if (!daclApplied) std::wcerr << L"DACL apply detail: " << error << L'\n';
        failures += !Expect(daclApplied,
            "write-ahead AudioDG DACL operation grants only the planned access");
        ApoGlobalInstallOperationSnapshot readableDll;
        const bool daclCaptured = CaptureApoGlobalInstallOperationSnapshot(
                daclJournal.operations[0], &readableDll, &error) &&
                readableDll.fileExists &&
                readableDll.fileSha256 == daclTestSha256 &&
                SameApoGlobalInstallFileDacl(readableDll.fileDaclSddl,
                    daclJournal.operations[0].desiredFileDaclSddl);
        if (!daclCaptured) {
            std::wcerr << L"DACL readback detail: " << error << L"\nexpected: "
                << daclJournal.operations[0].desiredFileDaclSddl
                << L"\nactual: " << readableDll.fileDaclSddl << L'\n';
        }
        failures += !Expect(daclCaptured &&
                CompleteApoGlobalInstallJournalOperation(
                    &daclJournal, 0, readableDll, &error),
            "AudioDG DACL and unchanged DLL digest read back exactly");

        ApoGlobalInstallJournal daclRestore = daclJournal;
        daclRestore.transactionId =
            L"{BBBBBBBB-2222-3333-4444-555555555555}";
        daclRestore.relatedTransactionId = daclJournal.transactionId;
        daclRestore.isRestore = true;
        daclRestore.phase = ApoGlobalInstallJournalPhase::RestorePending;
        daclRestore.revision = 1;
        daclRestore.operations.clear();
        auto inverse = daclJournal.operations[0];
        inverse.state = ApoGlobalInstallOperationState::Planned;
        std::swap(inverse.expectedFileDaclSddl,
            inverse.desiredFileDaclSddl);
        daclRestore.operations.push_back(inverse);
        const bool restoreValid = ValidateApoGlobalInstallJournal(
            daclRestore, &error);
        const bool restoreIntentBegun = restoreValid &&
            BeginApoGlobalInstallJournalOperation(&daclRestore, 0, &error);
        const bool daclRestored = restoreIntentBegun &&
            ApplyApoGlobalInstallOperationIfExpected(
                daclRestore.operations[0], daclTestDll, &error);
        if (!daclRestored) std::wcerr << L"DACL restore detail: " << error << L'\n';
        failures += !Expect(daclRestored,
            "restore journal can reverse the AudioDG DACL without replacing the DLL");
        ApoGlobalInstallOperationSnapshot restoredDll;
        const bool restoredCaptured = CaptureApoGlobalInstallOperationSnapshot(
                daclRestore.operations[0], &restoredDll, &error) &&
                restoredDll.fileExists &&
                restoredDll.fileSha256 == daclTestSha256 &&
                SameApoGlobalInstallFileDacl(restoredDll.fileDaclSddl,
                    originalDacl);
        if (!restoredCaptured) {
            std::wcerr << L"DACL restore readback detail: " << error
                << L"\nexpected: " << originalDacl
                << L"\nactual: " << restoredDll.fileDaclSddl << L'\n';
        }
        failures += !Expect(restoredCaptured &&
                CompleteApoGlobalInstallJournalOperation(
                    &daclRestore, 0, restoredDll, &error) &&
                daclRestore.phase == ApoGlobalInstallJournalPhase::Restored,
            "restore returns the temp DLL ACL exactly to its original state");
    } else {
        failures += !Expect(false,
            "test stages and hashes a temporary copy of the APO DLL");
    }
    DeleteFileW(daclTestDll.c_str());
    if (daclTestDirectoryCreated) RemoveDirectoryW(daclTestDirectory.c_str());

    auto legacyJournal = MakeJournal();
    legacyJournal.schemaVersion = 2;
    const std::wstring legacyJournalPath =
        MakeTempPath(legacyJournal.transactionId + L".legacy");
    failures += !Expect(!legacyJournalPath.empty() &&
            SaveApoGlobalInstallJournal(legacyJournalPath, legacyJournal, &error),
        "legacy schema 2 journals remain writable for recovery compatibility");
    ApoGlobalInstallJournal loadedLegacyJournal;
    failures += !Expect(LoadApoGlobalInstallJournal(
            legacyJournalPath, &loadedLegacyJournal, &error) &&
            loadedLegacyJournal.schemaVersion == 2 &&
            loadedLegacyJournal.operations.size() == legacyJournal.operations.size(),
        "schema 3 reader continues to load legacy schema 2 transactions");
    DeleteFileW(legacyJournalPath.c_str());
    DeleteFileW((legacyJournalPath + L".lock").c_str());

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
                loaded.originalFx.values.size() == 180 &&
                loaded.operations[0].state == ApoGlobalInstallOperationState::Applied,
            "global journal round-trips its transaction, full endpoint snapshot, and operation state");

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
        failures += !Expect(RecordApoGlobalInstallJournalOperationRecovered(
                &journal, 1, registered, &error) &&
                journal.phase == ApoGlobalInstallJournalPhase::AppliedPendingValidation,
            "installation completes only after the final exact registry readback");
        failures += !Expect(SaveApoGlobalInstallJournal(journalPath, journal, &error),
            "completed installation state persists before restoration planning");

        ApoGlobalInstallJournal restore = journal;
        restore.transactionId = L"{BBBBBBBB-1111-2222-3333-444444444444}";
        restore.relatedTransactionId = journal.transactionId;
        restore.isRestore = true;
        restore.phase = ApoGlobalInstallJournalPhase::RestorePending;
        restore.revision = 1;
        restore.operations.clear();
        for (auto iterator = journal.operations.rbegin();
             iterator != journal.operations.rend(); ++iterator) {
            auto inverse = *iterator;
            inverse.state = ApoGlobalInstallOperationState::Planned;
            std::swap(inverse.expectedKeyExists, inverse.desiredKeyExists);
            std::swap(inverse.expectedValue, inverse.desiredValue);
            std::swap(inverse.expectedFileExists, inverse.desiredFileExists);
            std::swap(inverse.expectedFileSha256, inverse.desiredFileSha256);
            restore.operations.push_back(std::move(inverse));
        }
        failures += !Expect(ValidateApoGlobalInstallJournal(restore, &error),
            "separate restore transaction validates against the original install");
        failures += !Expect(BeginApoGlobalInstallJournalOperation(&restore, 0, &error),
            "restore intent is written before the first reverse operation");
        ApoGlobalInstallOperationSnapshot removedRegistration;
        failures += !Expect(CompleteApoGlobalInstallJournalOperation(
                &restore, 0, removedRegistration, &error),
            "restore confirms removal of the transaction-created registration key");
        failures += !Expect(BeginApoGlobalInstallJournalOperation(&restore, 1, &error),
            "restore advances to the owned DLL only after registration removal");
        failures += !Expect(CompleteApoGlobalInstallJournalOperation(
                &restore, 1, missingFile, &error) &&
                restore.phase == ApoGlobalInstallJournalPhase::Restored,
            "restore completes only after the original missing-file state is read back");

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

    auto inheritedPolicy = MakeJournal();
    ApoGlobalInstallJournalOperation policySnapshot;
    policySnapshot.kind = ApoGlobalInstallOperationKind::RegistryValue;
    policySnapshot.objectPath = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
    policySnapshot.valueName = L"DisableProtectedAudioDG";
    policySnapshot.expectedKeyExists = true;
    policySnapshot.desiredKeyExists = true;
    ApoFxRegistryValue inheritedValue;
    inheritedValue.name = policySnapshot.valueName;
    inheritedValue.type = REG_DWORD;
    inheritedValue.data = {1, 0, 0, 0};
    policySnapshot.expectedValue = inheritedValue;
    policySnapshot.desiredValue = inheritedValue;
    inheritedPolicy.operations.push_back(std::move(policySnapshot));
    failures += !Expect(ValidateApoGlobalInstallJournal(inheritedPolicy, &error),
        "an unchanged inherited policy snapshot is allowed without claiming ownership");

    auto restoredKey = MakeJournal();
    restoredKey.isRestore = true;
    restoredKey.relatedTransactionId = restoredKey.transactionId;
    restoredKey.phase = ApoGlobalInstallJournalPhase::Restoring;
    restoredKey.operations.clear();
    const std::wstring audioEnginePath =
        L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}";
    ApoGlobalInstallJournalOperation earlierValue;
    earlierValue.kind = ApoGlobalInstallOperationKind::RegistryValue;
    earlierValue.state = ApoGlobalInstallOperationState::Applied;
    earlierValue.objectPath = audioEnginePath;
    earlierValue.valueName = L"APOInterface0";
    earlierValue.expectedKeyExists = true;
    earlierValue.expectedValue = ApoFxRegistryValue{L"APOInterface0", REG_SZ, {0, 0}};
    earlierValue.desiredKeyExists = true;
    ApoGlobalInstallJournalOperation finalValue;
    finalValue.kind = ApoGlobalInstallOperationKind::RegistryValue;
    finalValue.state = ApoGlobalInstallOperationState::Applied;
    finalValue.objectPath = audioEnginePath;
    finalValue.valueName = L"FriendlyName";
    finalValue.expectedKeyExists = true;
    finalValue.expectedValue = ApoFxRegistryValue{L"FriendlyName", REG_SZ, {0, 0}};
    finalValue.desiredKeyExists = false;
    restoredKey.operations.push_back(earlierValue);
    restoredKey.operations.push_back(finalValue);
    failures += !Expect(ValidateApoGlobalInstallJournal(restoredKey, &error),
        "a completed key removal may follow completed value restorations");
    failures += !Expect(IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
            restoredKey, 0),
        "a later applied empty-key removal supersedes earlier value-absent key state");
    restoredKey.operations[1].state = ApoGlobalInstallOperationState::Planned;
    failures += !Expect(!IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
            restoredKey, 0),
        "a planned key removal cannot mask an unexpected missing registry key");

    auto restoredDll = MakeJournal();
    restoredDll.isRestore = true;
    restoredDll.relatedTransactionId = restoredDll.transactionId;
    restoredDll.phase = ApoGlobalInstallJournalPhase::Conflict;
    restoredDll.operations.clear();
    restoredDll.lastError = L"file access snapshot changed after DLL removal";
    ApoGlobalInstallJournalOperation dllAccess;
    dllAccess.kind = ApoGlobalInstallOperationKind::ApoDllFileAccess;
    dllAccess.state = ApoGlobalInstallOperationState::Conflict;
    dllAccess.objectPath = restoredDll.targetDllPath;
    dllAccess.expectedFileExists = true;
    dllAccess.expectedFileSha256 = restoredDll.dllSha256;
    dllAccess.desiredFileExists = true;
    dllAccess.desiredFileSha256 = restoredDll.dllSha256;
    dllAccess.expectedFileDaclSddl = L"D:(A;;0x1200a9;;;LS)(A;ID;FA;;;SY)";
    dllAccess.desiredFileDaclSddl = L"D:(A;ID;FA;;;SY)";
    ApoGlobalInstallJournalOperation dllRemoval;
    dllRemoval.kind = ApoGlobalInstallOperationKind::ApoDllFile;
    dllRemoval.state = ApoGlobalInstallOperationState::Applied;
    dllRemoval.objectPath = restoredDll.targetDllPath;
    dllRemoval.expectedFileExists = true;
    dllRemoval.expectedFileSha256 = restoredDll.dllSha256;
    dllRemoval.desiredFileExists = false;
    restoredDll.operations.push_back(dllAccess);
    restoredDll.operations.push_back(dllRemoval);
    failures += !Expect(ValidateApoGlobalInstallJournal(restoredDll, &error) &&
            IsApoGlobalRestoreOperationSupersededByAppliedRemoval(restoredDll, 0),
        "an applied DLL removal supersedes a prior restore ACL operation on that file");
    const auto dllConflictRevision = restoredDll.revision;
    failures += !Expect(ResolveApoGlobalInstallJournalConflictAfterAppliedRemoval(
            &restoredDll, 0, &error) &&
            restoredDll.phase == ApoGlobalInstallJournalPhase::Restored &&
            restoredDll.operations[0].state == ApoGlobalInstallOperationState::Applied &&
            restoredDll.lastError.empty() &&
            restoredDll.revision == dllConflictRevision + 1,
        "a verified completed DLL removal resolves only its superseded restore conflict");

    auto unverifiedDllRemoval = MakeJournal();
    unverifiedDllRemoval.isRestore = true;
    unverifiedDllRemoval.relatedTransactionId = unverifiedDllRemoval.transactionId;
    unverifiedDllRemoval.phase = ApoGlobalInstallJournalPhase::Conflict;
    unverifiedDllRemoval.operations.clear();
    unverifiedDllRemoval.lastError = L"test conflict";
    dllAccess.state = ApoGlobalInstallOperationState::Conflict;
    dllRemoval.state = ApoGlobalInstallOperationState::Planned;
    unverifiedDllRemoval.operations.push_back(dllAccess);
    unverifiedDllRemoval.operations.push_back(dllRemoval);
    failures += !Expect(!IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
            unverifiedDllRemoval, 0) &&
            !ResolveApoGlobalInstallJournalConflictAfterAppliedRemoval(
                &unverifiedDllRemoval, 0, &error) &&
            unverifiedDllRemoval.phase == ApoGlobalInstallJournalPhase::Conflict,
        "a planned DLL removal cannot clear a restore conflict");

    if (failures == 0) {
        std::cout << "All global APO install-journal tests passed.\n";
    }
    if (comInitialized) CoUninitialize();
    return failures == 0 ? 0 : 1;
}
