#include "meeting_audio/apo_pnp_provision_executor.h"
#include "meeting_audio/win32_apo_driver_package.h"
#include "meeting_audio/win32_apo_pnp_package_stager.h"
#include "meeting_audio/win32_apo_pnp_provision_device_store.h"

#include <Windows.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

namespace {

using namespace meeting_audio;

constexpr wchar_t kParentInstanceId[] = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
constexpr wchar_t kEndpointId[] =
    L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kEndpointGuid[] = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

ApoPnpDriverPackageIdentity MakeParentDriverPackage() {
    return {L"hdaudio.inf", L"hdaudio.cat",
        std::wstring(64, L'E'), std::wstring(64, L'F')};
}

ApoPnpDriverPackageIdentity MakeExtensionPackage() {
    return {L"AudioDeviceExtension.inf", L"MeetingAudioNormalizerAudioExtension.cat",
        std::wstring(64, L'A'), std::wstring(64, L'B')};
}

ApoPnpDriverPackageIdentity MakeComponentPackage() {
    return {L"MeetingAudioNormalizerSystemGainAPO.inf",
        L"MeetingAudioNormalizerSystemGainAPO.cat",
        std::wstring(64, L'C'), std::wstring(64, L'D')};
}

ApoPnpProvisionSnapshot MakeInitialSnapshot() {
    ApoPnpProvisionSnapshot snapshot;
    snapshot.parentInstanceId = kParentInstanceId;
    snapshot.parentPresent = true;
    snapshot.parentBaseDriverPackage = ApoPnpPackageObservation::ExactTrusted;
    snapshot.observedParentBaseDriverPackage = MakeParentDriverPackage();
    snapshot.extensionPackage = ApoPnpPackageObservation::Missing;
    snapshot.componentPackage = ApoPnpPackageObservation::Missing;
    snapshot.component = ApoPnpComponentObservation::Missing;
    return snapshot;
}

ApoPnpProvisionJournal MakeJournal(const ApoPnpProvisionSnapshot& current) {
    ApoPnpProvisionJournal journal;
    const ApoPnpProvisionTarget target{
        kEndpointId,
        kEndpointGuid,
        L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}",
        kParentInstanceId,
        true};
    ApoEndpointFxSnapshot endpointFx;
    endpointFx.endpointId = target.endpointId;
    endpointFx.endpointGuid = target.endpointGuid;
    endpointFx.keyExists = true;
    std::wstring error;
    if (!BuildApoPnpProvisionJournal(
            L"{AAAAAAAA-1111-2222-3333-444444444444}",
            L"windows-10-x64", kParentInstanceId, 19044,
            MakeExtensionPackage(), MakeComponentPackage(), {target},
            {endpointFx},
            current, &journal, &error)) {
        std::cerr << "FAIL: journal creation failed: " << error.size() << '\n';
    }
    return journal;
}

ApoFxRegistryValue MakeFxMultiStringValue(
    std::wstring name, std::initializer_list<std::wstring> strings) {
    ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = REG_MULTI_SZ;
    std::vector<wchar_t> buffer;
    for (const auto& string : strings) {
        buffer.insert(buffer.end(), string.begin(), string.end());
        buffer.push_back(L'\0');
    }
    buffer.push_back(L'\0');
    value.data.resize(buffer.size() * sizeof(wchar_t));
    std::memcpy(value.data.data(), buffer.data(), value.data.size());
    return value;
}

ApoEndpointFxSnapshot MakeCompositeEfxSnapshot(
    std::initializer_list<std::wstring> clsids) {
    ApoEndpointFxSnapshot snapshot;
    snapshot.endpointId = kEndpointId;
    snapshot.endpointGuid = kEndpointGuid;
    snapshot.keyExists = true;
    snapshot.values.push_back(MakeFxMultiStringValue(
        kCompositeEfxEndpointEffectValueName, clsids));
    return snapshot;
}

class TempJournalFile final {
public:
    TempJournalFile() {
        static unsigned int sequence = 0;
        path_ = (std::filesystem::temp_directory_path() /
            (L"MeetingAudioNormalizer-PnpExecutor-" +
             std::to_wstring(GetCurrentProcessId()) + L"-" +
             std::to_wstring(GetTickCount64()) + L"-" +
             std::to_wstring(++sequence) + L".bin")).wstring();
    }

    ~TempJournalFile() {
        std::error_code ignored;
        std::filesystem::remove(std::filesystem::path(path_), ignored);
        ignored.clear();
        std::filesystem::remove(std::filesystem::path(path_ + L".lock"), ignored);
    }

    const std::wstring& Path() const noexcept { return path_; }

    bool Save(const ApoPnpProvisionJournal& journal) const {
        std::wstring error;
        if (SaveApoPnpProvisionJournal(path_, journal, &error)) return true;
        std::cerr << "FAIL: journal save failed: " << error.size() << '\n';
        return false;
    }

private:
    std::wstring path_;
};

class FakeDeviceStore final : public ApoPnpProvisionDeviceStore {
public:
    explicit FakeDeviceStore(std::wstring journalPath,
        ApoPnpProvisionSnapshot snapshot)
        : journalPath_(std::move(journalPath)), snapshot_(std::move(snapshot)) {}

    bool Capture(ApoPnpProvisionSnapshot* snapshot,
        std::wstring* errorMessage) override {
        ++captureCalls;
        if (snapshot == nullptr) {
            if (errorMessage != nullptr) *errorMessage = L"null snapshot";
            return false;
        }
        *snapshot = snapshot_;
        return true;
    }

    bool VerifyPackagesForOperation(const ApoPnpProvisionJournal&,
        std::size_t, const ApoPnpProvisionSnapshot&,
        std::wstring* errorMessage) override {
        ++verifyCalls;
        if (rejectPackage) {
            if (errorMessage != nullptr) *errorMessage = L"fake signature mismatch";
            return false;
        }
        return true;
    }

    bool ApplyIfExpected(const ApoPnpProvisionJournal& journal,
        const ApoPnpProvisionSnapshot& expected,
        const ApoPnpProvisionOperation& operation,
        bool* rebootRequired,
        std::wstring* errorMessage) override {
        if (rebootRequired != nullptr) *rebootRequired = false;
        ++applyCalls;
        ApoPnpProvisionJournal durable;
        std::wstring loadError;
        if (!LoadApoPnpProvisionJournal(journalPath_, &durable, &loadError) ||
            durable.transactionId != journal.transactionId ||
            durable.revision != journal.revision ||
            durable.parentInstanceId != expected.parentInstanceId ||
            operation.state != ApoPnpProvisionOperationState::IntentDurable) {
            intentWasDurableBeforeApply = false;
            if (errorMessage != nullptr) *errorMessage = L"intent not durable";
            return false;
        }
        intentWasDurableBeforeApply = true;
        if (failBeforeMutation) {
            failBeforeMutation = false;
            if (errorMessage != nullptr) *errorMessage = L"simulated transient error";
            return false;
        }

        switch (operation.kind) {
        case ApoPnpProvisionOperationKind::StageExtensionPackage:
            snapshot_.extensionPackage = ApoPnpPackageObservation::ExactTrusted;
            snapshot_.observedExtensionPackage = MakeExtensionPackage();
            break;
        case ApoPnpProvisionOperationKind::StageComponentPackage:
            snapshot_.componentPackage = ApoPnpPackageObservation::ExactTrusted;
            snapshot_.observedComponentPackage = MakeComponentPackage();
            break;
        case ApoPnpProvisionOperationKind::InstallParentExtension:
            if (requestReboot) {
                requestReboot = false;
                if (rebootRequired != nullptr) *rebootRequired = true;
                return true;
            }
            snapshot_.component = componentUnknownAfterInstall
                ? ApoPnpComponentObservation::Unknown
                : ApoPnpComponentObservation::ExactReady;
            break;
        }
        if (reportFailureAfterMutation) {
            reportFailureAfterMutation = false;
            if (errorMessage != nullptr) *errorMessage = L"simulated lost completion";
            return false;
        }
        return true;
    }

    bool rejectPackage = false;
    bool failBeforeMutation = false;
    bool reportFailureAfterMutation = false;
    bool requestReboot = false;
    bool componentUnknownAfterInstall = false;
    bool intentWasDurableBeforeApply = false;
    unsigned int captureCalls = 0;
    unsigned int verifyCalls = 0;
    unsigned int applyCalls = 0;

    void MarkComponentReady() {
        snapshot_.component = ApoPnpComponentObservation::ExactReady;
    }

private:
    std::wstring journalPath_;
    ApoPnpProvisionSnapshot snapshot_;
};

class TempPackageDirectory final {
public:
    TempPackageDirectory() {
        static unsigned int sequence = 0;
        path_ = std::filesystem::temp_directory_path() /
            (L"MeetingAudioNormalizer-PnpPackage-" +
             std::to_wstring(GetCurrentProcessId()) + L"-" +
             std::to_wstring(GetTickCount64()) + L"-" +
             std::to_wstring(++sequence));
    }

    ~TempPackageDirectory() {
        std::error_code ignored;
        std::filesystem::remove(path_ / L"AudioDeviceExtension.inf", ignored);
        ignored.clear();
        std::filesystem::remove(path_ / L"MeetingAudioNormalizerAudioExtension.cat", ignored);
        ignored.clear();
        std::filesystem::remove(path_ / L"MeetingAudioNormalizerSystemGainAPO.inf", ignored);
        ignored.clear();
        std::filesystem::remove(path_, ignored);
    }

    bool Create() {
        std::error_code error;
        if (!std::filesystem::create_directory(path_, error) || error) return false;
        std::ofstream inf(path_ / L"AudioDeviceExtension.inf", std::ios::binary);
        std::ofstream cat(path_ / L"MeetingAudioNormalizerAudioExtension.cat",
            std::ios::binary);
        inf << "[Version]\r\nCatalogFile=MeetingAudioNormalizerAudioExtension.cat\r\n";
        cat << "unsigned fixture";
        return inf.good() && cat.good();
    }

    bool WriteComponentInf(const char* componentClass, const char* classGuid) const {
        std::ofstream inf(path_ / L"MeetingAudioNormalizerSystemGainAPO.inf",
            std::ios::binary);
        inf << "[Version]\r\n"
            << "Signature = \"$WINDOWS NT$\"\r\n"
            << "Class = " << componentClass << "\r\n"
            << "ClassGuid = " << classGuid << "\r\n";
        return inf.good();
    }

    const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

bool TestOrderedExecutionAndDurableIntent() {
    auto current = MakeInitialSnapshot();
    auto journal = MakeJournal(current);
    TempJournalFile file;
    if (!Expect(ValidateApoPnpProvisionJournal(journal),
            "executor test should start from a valid journal") ||
        !Expect(file.Save(journal), "save the initial journal")) return false;

    FakeDeviceStore store(file.Path(), current);
    for (std::size_t index = 0; index < journal.operations.size(); ++index) {
        const auto result = ExecuteNextApoPnpProvisionOperation(
            file.Path(), &journal, store);
        if (!Expect(result.status == ApoPnpProvisionExecutionStatus::Applied,
                "each provisioning operation should complete after readback") ||
            !Expect(store.intentWasDurableBeforeApply,
                "adapter must only run after the intent is durable") ||
            !Expect(journal.operations[index].state ==
                    ApoPnpProvisionOperationState::Applied,
                "completed operation should be recorded in memory")) return false;
    }
    const auto finished = ExecuteNextApoPnpProvisionOperation(
        file.Path(), &journal, store);
    return Expect(finished.status == ApoPnpProvisionExecutionStatus::AlreadyComplete &&
            store.applyCalls == 3 && store.verifyCalls == 3,
        "executor should apply operations once and stop at ComponentReady");
}

bool TestRetryAndRecoveryAfterLostCompletion() {
    auto current = MakeInitialSnapshot();
    auto journal = MakeJournal(current);
    TempJournalFile file;
    if (!Expect(file.Save(journal), "save retry test journal")) return false;
    FakeDeviceStore store(file.Path(), current);
    store.failBeforeMutation = true;

    auto result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    if (!Expect(result.status == ApoPnpProvisionExecutionStatus::PendingRetry &&
            journal.operations[0].state == ApoPnpProvisionOperationState::IntentDurable,
            "transient staging failure must retain its durable intent")) return false;

    result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    if (!Expect(result.status == ApoPnpProvisionExecutionStatus::Applied,
            "retry should complete the still-missing package")) return false;

    store.reportFailureAfterMutation = true;
    result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    return Expect(result.status == ApoPnpProvisionExecutionStatus::RecoveredApplied &&
            journal.operations[1].state == ApoPnpProvisionOperationState::Applied,
        "readback should recover a package staged before a lost completion report");
}

bool TestParentInstallWaitsForRebootAndNeverAutoReplays() {
    auto current = MakeInitialSnapshot();
    auto journal = MakeJournal(current);
    TempJournalFile file;
    if (!Expect(file.Save(journal), "save parent install reboot test journal")) return false;
    FakeDeviceStore store(file.Path(), current);

    auto result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    if (!Expect(result.status == ApoPnpProvisionExecutionStatus::Applied,
            "stage extension package before reboot test")) return false;
    result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    if (!Expect(result.status == ApoPnpProvisionExecutionStatus::Applied,
            "stage component package before reboot test")) return false;

    store.requestReboot = true;
    result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    if (!Expect(result.status == ApoPnpProvisionExecutionStatus::AwaitingDevice &&
            journal.operations[2].state == ApoPnpProvisionOperationState::AwaitingReboot,
            "persist the selected-parent installer's reboot request")) return false;

    result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    if (!Expect(result.status == ApoPnpProvisionExecutionStatus::AwaitingDevice &&
            store.applyCalls == 3,
            "a resume before device re-enumeration must not reinstall the base driver")) {
        return false;
    }

    store.MarkComponentReady();
    result = ExecuteNextApoPnpProvisionOperation(file.Path(), &journal, store);
    return Expect(result.status == ApoPnpProvisionExecutionStatus::RecoveredApplied &&
            journal.phase == ApoPnpProvisionPhase::ComponentReady &&
            store.applyCalls == 3,
        "after re-enumeration, record the installed component without replaying PnP");
}

bool TestParentInstallWaitsForTransientComponentSnapshot() {
    auto current = MakeInitialSnapshot();
    auto journal = MakeJournal(current);
    TempJournalFile file;
    if (!Expect(file.Save(journal), "save transient enumeration test journal")) return false;
    FakeDeviceStore store(file.Path(), current);
    ApoPnpProvisionWaitPolicy waitPolicy;
    waitPolicy.maxWaits = 2;
    unsigned int waitCalls = 0;
    waitPolicy.wait = [&store, &waitCalls](std::chrono::milliseconds) {
        ++waitCalls;
        store.MarkComponentReady();
    };

    for (unsigned int index = 0; index < 2; ++index) {
        const auto result = ExecuteNextApoPnpProvisionOperation(
            file.Path(), &journal, store);
        if (!Expect(result.status == ApoPnpProvisionExecutionStatus::Applied,
                "stage exact packages before selected-parent re-enumeration")) return false;
    }
    store.componentUnknownAfterInstall = true;
    const auto result = ExecuteNextApoPnpProvisionOperation(
        file.Path(), &journal, store, waitPolicy);
    return Expect(result.status == ApoPnpProvisionExecutionStatus::Applied &&
            waitCalls == 1 && store.applyCalls == 3 &&
            journal.phase == ApoPnpProvisionPhase::ComponentReady,
        "a transient unknown child-component snapshot should be polled read-only until ready without replaying PnP");
}

bool TestParentInstallWaitTimeoutRetainsIntentWithoutReplay() {
    auto current = MakeInitialSnapshot();
    auto journal = MakeJournal(current);
    TempJournalFile file;
    if (!Expect(file.Save(journal), "save bounded wait timeout journal")) return false;
    FakeDeviceStore store(file.Path(), current);
    ApoPnpProvisionWaitPolicy waitPolicy;
    waitPolicy.maxWaits = 2;
    unsigned int waitCalls = 0;
    waitPolicy.wait = [&waitCalls](std::chrono::milliseconds) { ++waitCalls; };

    for (unsigned int index = 0; index < 2; ++index) {
        const auto result = ExecuteNextApoPnpProvisionOperation(
            file.Path(), &journal, store);
        if (!Expect(result.status == ApoPnpProvisionExecutionStatus::Applied,
                "stage exact packages before bounded wait timeout")) return false;
    }
    store.componentUnknownAfterInstall = true;
    const auto pending = ExecuteNextApoPnpProvisionOperation(
        file.Path(), &journal, store, waitPolicy);
    if (!Expect(pending.status == ApoPnpProvisionExecutionStatus::AwaitingSnapshot &&
            waitCalls == 2 && store.applyCalls == 3 &&
            journal.operations[2].state ==
                ApoPnpProvisionOperationState::IntentDurable,
            "timeout must retain the durable intent and must not repeat parent installation")) {
        return false;
    }

    store.MarkComponentReady();
    const auto recovered = ExecuteNextApoPnpProvisionOperation(
        file.Path(), &journal, store, waitPolicy);
    return Expect(recovered.status == ApoPnpProvisionExecutionStatus::RecoveredApplied &&
            store.applyCalls == 3 && journal.phase == ApoPnpProvisionPhase::ComponentReady,
        "a later resume should record the ready component without repeating PnP installation");
}

bool TestUntrustedPackageStopsBeforeApply() {
    auto current = MakeInitialSnapshot();
    auto journal = MakeJournal(current);
    TempJournalFile file;
    if (!Expect(file.Save(journal), "save package rejection test journal")) return false;
    FakeDeviceStore store(file.Path(), current);
    store.rejectPackage = true;

    const auto result = ExecuteNextApoPnpProvisionOperation(
        file.Path(), &journal, store);
    ApoPnpProvisionJournal durable;
    std::wstring error;
    if (!Expect(LoadApoPnpProvisionJournal(file.Path(), &durable, &error),
            "load conflict journal")) return false;
    return Expect(result.status == ApoPnpProvisionExecutionStatus::PackageRejected &&
            store.applyCalls == 0 &&
            durable.phase == ApoPnpProvisionPhase::Conflict &&
            durable.operations[0].state == ApoPnpProvisionOperationState::Conflict,
        "untrusted package must be persisted as a conflict without applying it");
}

bool TestPackageStagerRejectsMismatchedSourceHash() {
    TempPackageDirectory directory;
    if (!Expect(directory.Create(), "create package fixture files")) return false;
    Win32ApoPnpPackageStager stager(directory.Path());
    auto package = MakeExtensionPackage();
    package.infSha256 = std::wstring(64, L'0');
    std::wstring error;
    const bool accepted = stager.VerifySourcePackage(package, &error);
    return Expect(!accepted && !error.empty(),
        "source INF hash mismatch must stop before SetupCopyOEMInf");
}

bool TestPublishedOemInfPathIsValidatedBeforeUsingItsFileName() {
    std::wstring fileName;
    if (!Expect(detail::ExtractPublishedOemInfName(
            L"C:\\Windows\\INF\\oem42.inf", L"C:\\Windows", &fileName),
            "SetupAPI's fully qualified published INF path is accepted")) {
        return false;
    }
    if (!Expect(fileName == L"oem42.inf",
            "the extracted name is the published OEM INF basename")) {
        return false;
    }
    if (!Expect(!detail::ExtractPublishedOemInfName(
            L"C:\\Windows\\System32\\drivers\\oem42.inf",
            L"C:\\Windows", &fileName),
            "an OEM-named INF outside the Windows INF directory is rejected")) {
        return false;
    }
    if (!Expect(!detail::ExtractPublishedOemInfName(
            L"oem42.inf", L"C:\\Windows", &fileName),
            "a relative OEM INF name is rejected")) {
        return false;
    }
    return Expect(!detail::ExtractPublishedOemInfName(
            L"C:\\Windows\\INF\\oemsetup.inf",
            L"C:\\Windows", &fileName),
        "an invalid published OEM INF basename is rejected");
}

bool TestExtensionInstallTargetIsExactAndUnique() {
    const std::vector<std::wstring> deviceHardwareIds{
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774",
        L"HDAUDIO\\FUNC_01"};
    const std::vector<std::wstring> extensionModelHardwareIds{
        L"hdaudio\\func_01",
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774"};
    std::wstring selectedHardwareId;
    if (!Expect(detail::SelectMostSpecificApoExtensionHardwareId(
                deviceHardwareIds, extensionModelHardwareIds,
                &selectedHardwareId),
            "the extension hardware ID is selected") ||
        !Expect(selectedHardwareId == deviceHardwareIds.front(),
            "the most specific matching hardware ID is preferred")) {
        return false;
    }
    const std::vector<std::wstring> unrelatedModelHardwareIds{
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0295"};
    if (!Expect(!detail::SelectMostSpecificApoExtensionHardwareId(
                deviceHardwareIds, unrelatedModelHardwareIds,
                &selectedHardwareId),
            "a nonmatching extension hardware ID is rejected") ||
        !Expect(!detail::SelectMostSpecificApoExtensionHardwareId(
                deviceHardwareIds, extensionModelHardwareIds, nullptr),
            "a missing hardware ID output is rejected")) {
        return false;
    }

    const std::wstring targetParent =
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774\\4&ABCD&0&0001";
    const std::vector<std::wstring> onlyTarget{targetParent};
    const std::vector<std::wstring> siblingAlsoMatches{
        targetParent,
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774\\4&EFGH&0&0001"};
    const std::vector<std::wstring> differentDevice{
        L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774\\4&EFGH&0&0001"};
    return Expect(detail::IsUniqueApoPnpHardwareIdTarget(onlyTarget,
                targetParent),
            "a single matching hardware-ID device is accepted") &&
        Expect(!detail::IsUniqueApoPnpHardwareIdTarget(siblingAlsoMatches,
                targetParent),
            "duplicate matching devices are rejected") &&
        Expect(!detail::IsUniqueApoPnpHardwareIdTarget(differentDevice,
                targetParent),
            "a different matching device is rejected") &&
        Expect(!detail::IsUniqueApoPnpHardwareIdTarget({}, targetParent),
            "a missing hardware-ID match is rejected");
}

bool TestPreflightTargetsMustBeBoundToOneParent() {
    ApoPnpProvisionTarget target{
        kEndpointId,
        kEndpointGuid,
        L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}",
        kParentInstanceId,
        true};
    std::vector<ApoPnpProvisionTarget> targets{target};
    if (!Expect(detail::AreApoPnpProvisionTargetsBound(kParentInstanceId, targets),
            "selected render endpoint is bound to its parent")) {
        return false;
    }

    targets.front().renderEndpoint = false;
    if (!Expect(!detail::AreApoPnpProvisionTargetsBound(kParentInstanceId, targets),
            "capture endpoints cannot enter the provisioning preflight")) {
        return false;
    }
    targets.front() = target;
    targets.front().parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_1234";
    if (!Expect(!detail::AreApoPnpProvisionTargetsBound(kParentInstanceId, targets),
            "endpoint from another parent is rejected")) {
        return false;
    }
    targets.front() = target;
    targets.push_back(target);
    return Expect(!detail::AreApoPnpProvisionTargetsBound(kParentInstanceId, targets),
        "duplicate endpoint identities are rejected");
}

bool TestInitialPreflightRejectsUnsignedPackage() {
    TempPackageDirectory directory;
    if (!Expect(directory.Create(), "create unsigned package fixture")) return false;
    const ApoPnpProvisionTarget target{
        kEndpointId,
        kEndpointGuid,
        L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}",
        kParentInstanceId,
        true};
    ApoPnpProvisionPreflightResult result;
    std::wstring error;
    const bool accepted = CaptureApoPnpProvisionPreflight(kParentInstanceId,
        19044, std::span<const ApoPnpProvisionTarget>(&target, 1),
        directory.Path(), &result, &error);
    return Expect(!accepted && !error.empty(),
        "initial preflight rejects unsigned INF before device enumeration");
}

bool TestSetupVerifyInfSignatureResultClassification() {
    if (!Expect(ClassifyApoInfSignatureResult(true, ERROR_SUCCESS) ==
            ApoInfSignatureStatus::AcceptedBySetupApi,
            "SetupAPI success is accepted")) {
        return false;
    }
    if (!Expect(ClassifyApoInfSignatureResult(false,
                kApoErrorAuthenticodeTrustedPublisher) ==
            ApoInfSignatureStatus::TrustedPublisherAuthenticode,
            "0xE0000241 is a trusted Authenticode publisher result, not rejection")) {
        return false;
    }
    if (!Expect(ClassifyApoInfSignatureResult(false,
                kApoErrorAuthenticodeTrustNotEstablished) ==
            ApoInfSignatureStatus::Rejected,
            "unestablished publisher trust remains rejected")) {
        return false;
    }
    return Expect(ClassifyApoInfSignatureResult(false, ERROR_ACCESS_DENIED) ==
            ApoInfSignatureStatus::Rejected,
        "other SetupAPI failures remain rejected");
}

bool TestComponentInfProfileMustMatchOsBuild() {
    TempPackageDirectory directory;
    if (!Expect(directory.Create(), "create INF profile fixture") ||
        !Expect(directory.WriteComponentInf("SoftwareComponent",
            "{5c4c3332-344d-483c-8739-259e934c9cc8}"),
            "write Windows 10 component profile")) {
        return false;
    }
    const auto componentInf = directory.Path() /
        L"MeetingAudioNormalizerSystemGainAPO.inf";
    if (!Expect(detail::MatchesApoComponentInfProfile(componentInf, 19044),
            "Windows 10 build accepts the SoftwareComponent INF")) {
        return false;
    }
    if (!Expect(!detail::MatchesApoComponentInfProfile(componentInf, 22621),
            "Windows 11 build rejects the Windows 10 component INF")) {
        return false;
    }
    if (!Expect(directory.WriteComponentInf("AudioProcessingObject",
            "{5989fce8-9cd0-467d-8a6a-5419e31529d4}"),
            "write Windows 11 component profile")) {
        return false;
    }
    return Expect(detail::MatchesApoComponentInfProfile(componentInf, 22621),
        "Windows 11 build accepts the AudioProcessingObject INF");
}

bool TestPnpProvisionRequiresCleanEndpointEffectChains() {
    ApoEndpointFxSnapshot cleanSnapshot;
    cleanSnapshot.endpointId = kEndpointId;
    cleanSnapshot.endpointGuid = kEndpointGuid;
    cleanSnapshot.keyExists = true;
    auto snapshot = cleanSnapshot;
    std::vector<ApoEndpointFxSnapshot> snapshots{snapshot};
    if (!Expect(detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, false),
            "clean endpoint effect chains permit a first-install preflight")) {
        return false;
    }
    snapshots.front() = MakeCompositeEfxSnapshot(
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"});
    if (!Expect(detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, false),
            "a sole existing endpoint EFX chain can pass the append-only preflight")) {
        return false;
    }
    snapshots.front() = MakeCompositeEfxSnapshot(
        {kLegacyR6SystemGainApoClsid});
    if (!Expect(!detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, false),
            "legacy R6 reference blocks PnP provisioning")) {
        return false;
    }

    snapshots.front() = MakeCompositeEfxSnapshot({
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}",
        L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"});
    if (!Expect(!detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, false),
            "an existing componentized reference is blocked until its PnP component is verified")) {
        return false;
    }
    if (!Expect(detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, true),
            "a unique componentized reference can be retained for a ready-component package refresh")) {
        return false;
    }

    snapshots.front() = MakeCompositeEfxSnapshot({
        L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}",
        L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"});
    if (!Expect(!detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, true),
            "a classic global product reference cannot enter ordinary component refresh")) {
        return false;
    }
    if (!Expect(detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, false, true) &&
            detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, true, true),
            "an explicit migration request may retain one ClassicGlobal baseline while provisioning or refreshing the component")) {
        return false;
    }

    snapshots.front().values.push_back(MakeFxMultiStringValue(
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7",
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"}));
    if (!Expect(!detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, true, true),
            "explicit migration still rejects duplicate ClassicGlobal references across endpoint effect slots")) {
        return false;
    }

    snapshots.front() = MakeCompositeEfxSnapshot({
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}"});
    snapshots.front().values.push_back(MakeFxMultiStringValue(
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},1",
        {L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    if (!Expect(!detail::AreApoPnpProvisionEndpointFxSnapshotsReady(
                snapshots, true),
            "unvalidated third-party effect chain blocks PnP provisioning")) {
        return false;
    }
    return Expect(!detail::AreApoPnpProvisionEndpointFxSnapshotsReady({}, false),
        "empty endpoint effect-chain set is not accepted");
}

bool TestCompatibleWin10ComponentInfUpgradeProfile() {
    const std::string previousInf =
        "[Version]\n"
        "Class=SoftwareComponent\n"
        "[Manufacturer]\n"
        "%MfgName% = ApoComponents,NTamd64.10.0...19041\n"
        "[ApoComponents.NTamd64.10.0...19041]\n"
        "%Apo.ComponentDesc% = ApoComponent_Install,SWC\\VEN_MAN&CID_SYSTEM_GAIN_APO\n"
        "[ApoComponent_Install]\n"
        "CopyFiles = Apo_CopyFiles\n";
    const std::string targetInfWithWin11Guard =
        "[Version]\n"
        "Class=SoftwareComponent\n"
        "[Manufacturer]\n"
        "%MfgName% = ApoComponents,NTamd64.10.0...19041,NTamd64.10.0...22000\n"
        "; Win10 SoftwareComponent must not match Win11.\n"
        "[ApoComponents.NTamd64.10.0...22000]\n"
        "; Intentionally empty to exclude this package on Windows 11 and later.\n"
        "[ApoComponents.NTamd64.10.0...19041]\n"
        "%Apo.ComponentDesc% = ApoComponent_Install,SWC\\VEN_MAN&CID_SYSTEM_GAIN_APO\n"
        "[ApoComponent_Install]\n"
        "CopyFiles = Apo_CopyFiles\n";
    if (!Expect(detail::AreApoComponentInfContentsCompatibleForUpgrade(
                previousInf, targetInfWithWin11Guard),
            "an empty Win11 exclusion section is compatible with the prior Win10 INF")) {
        return false;
    }

    std::string targetInfWithInstallChange = targetInfWithWin11Guard;
    const auto installDirective = targetInfWithInstallChange.find(
        "CopyFiles = Apo_CopyFiles");
    targetInfWithInstallChange.replace(installDirective,
        std::string("CopyFiles = Apo_CopyFiles").size(),
        "CopyFiles = UnexpectedFiles");
    if (!Expect(!detail::AreApoComponentInfContentsCompatibleForUpgrade(
                previousInf, targetInfWithInstallChange),
            "other INF installation changes remain incompatible")) {
        return false;
    }

    std::string targetInfWithNonemptyWin11Section = targetInfWithWin11Guard;
    const auto emptySection = targetInfWithNonemptyWin11Section.find(
        "[ApoComponents.NTamd64.10.0...22000]\n");
    const std::string emptySectionHeader =
        "[ApoComponents.NTamd64.10.0...22000]\n";
    targetInfWithNonemptyWin11Section.insert(
        emptySection + emptySectionHeader.size(), "CopyFiles = UnexpectedFiles\n");
    return Expect(!detail::AreApoComponentInfContentsCompatibleForUpgrade(
            previousInf, targetInfWithNonemptyWin11Section),
        "a nonempty Win11 exclusion section must not be ignored as a profile guard");
}

bool TestDriverStoreDirectoryNameIncludesInfExtension() {
    if (!Expect(IsApoDriverStoreDirectoryNameForInf(
            L"audiodeviceextension.inf_amd64_f98eb7d64d6059ce",
            L"AudioDeviceExtension.inf"),
            "Driver Store directory matches the complete INF filename")) {
        return false;
    }
    if (!Expect(!IsApoDriverStoreDirectoryNameForInf(
            L"audiodeviceextension_amd64_f98eb7d64d6059ce",
            L"AudioDeviceExtension.inf"),
            "Driver Store directory without the INF extension does not match")) {
        return false;
    }
    return Expect(!IsApoDriverStoreDirectoryNameForInf(
            L"other.inf_amd64_f98eb7d64d6059ce",
            L"AudioDeviceExtension.inf"),
        "different Driver Store package is not mistaken for the expected INF");
}

int VerifySignedInfReadOnly(const char* infPath) {
    if (infPath == nullptr || *infPath == '\0') return 2;
    ApoPnpDriverPackageIdentity identity;
    std::filesystem::path catalogPath;
    std::wstring error;
    if (!ReadSignedApoDriverPackageIdentity(std::filesystem::path(infPath),
            &identity, &catalogPath, &error)) {
        std::wcerr << L"FAIL: " << error << L'\n';
        return 1;
    }
    std::wcout << L"Verified signed INF: " << identity.infName << L'\n'
               << L"Catalog: " << catalogPath.native() << L'\n'
               << L"INF SHA-256: " << identity.infSha256 << L'\n'
               << L"CAT SHA-256: " << identity.catalogSha256 << L'\n';
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc == 3 && std::string(argv[1]) == "--verify-signed-inf") {
        return VerifySignedInfReadOnly(argv[2]);
    }
    if (argc != 1) {
        std::cerr << "Usage: apo_pnp_provision_executor_tests [--verify-signed-inf <path>]\n";
        return 2;
    }
    const bool passed = TestSetupVerifyInfSignatureResultClassification() &&
        TestOrderedExecutionAndDurableIntent() &&
        TestRetryAndRecoveryAfterLostCompletion() &&
        TestParentInstallWaitsForRebootAndNeverAutoReplays() &&
        TestParentInstallWaitsForTransientComponentSnapshot() &&
        TestParentInstallWaitTimeoutRetainsIntentWithoutReplay() &&
        TestUntrustedPackageStopsBeforeApply() &&
        TestPackageStagerRejectsMismatchedSourceHash() &&
        TestPublishedOemInfPathIsValidatedBeforeUsingItsFileName() &&
        TestExtensionInstallTargetIsExactAndUnique() &&
        TestPreflightTargetsMustBeBoundToOneParent() &&
        TestInitialPreflightRejectsUnsignedPackage() &&
        TestComponentInfProfileMustMatchOsBuild() &&
        TestPnpProvisionRequiresCleanEndpointEffectChains() &&
        TestCompatibleWin10ComponentInfUpgradeProfile() &&
        TestDriverStoreDirectoryNameIncludesInfExtension();
    if (passed) std::cout << "All APO PnP provisioning executor tests passed.\n";
    return passed ? 0 : 1;
}
