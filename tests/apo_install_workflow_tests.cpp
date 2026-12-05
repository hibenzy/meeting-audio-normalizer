#include "meeting_audio/apo_install_workflow.h"
#include "meeting_audio/apo_component_preflight.h"

#include <Windows.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using namespace meeting_audio;

constexpr wchar_t kEndpointId[] =
    L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kEndpointGuid[] = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kEndpointInstanceId[] =
    L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kParentInstanceId[] = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
constexpr wchar_t kPnpTransactionId[] =
    L"{AAAAAAAA-1111-2222-3333-444444444444}";

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

ApoPnpDriverPackageIdentity MakeParentPackage() {
    return {L"hdaudio.inf", L"hdaudio.cat", std::wstring(64, L'E'),
        std::wstring(64, L'F')};
}

ApoPnpDriverPackageIdentity MakeExtensionPackage() {
    return {L"AudioDeviceExtension.inf",
        L"MeetingAudioNormalizerAudioExtension.cat", std::wstring(64, L'A'),
        std::wstring(64, L'B')};
}

ApoPnpDriverPackageIdentity MakeComponentPackage() {
    return {L"MeetingAudioNormalizerSystemGainAPO.inf",
        L"MeetingAudioNormalizerSystemGainAPO.cat", std::wstring(64, L'C'),
        std::wstring(64, L'D')};
}

ApoPnpProvisionSnapshot MakeInitialPnpSnapshot() {
    ApoPnpProvisionSnapshot snapshot;
    snapshot.parentInstanceId = kParentInstanceId;
    snapshot.parentPresent = true;
    snapshot.parentBaseDriverPackage = ApoPnpPackageObservation::ExactTrusted;
    snapshot.observedParentBaseDriverPackage = MakeParentPackage();
    snapshot.extensionPackage = ApoPnpPackageObservation::Missing;
    snapshot.componentPackage = ApoPnpPackageObservation::Missing;
    snapshot.component = ApoPnpComponentObservation::Missing;
    return snapshot;
}

bool BuildPnpJournal(ApoPnpProvisionJournal* journal) {
    const ApoPnpProvisionTarget target{
        kEndpointId, kEndpointGuid, kEndpointInstanceId, kParentInstanceId, true};
    ApoEndpointFxSnapshot endpointFx;
    endpointFx.endpointId = target.endpointId;
    endpointFx.endpointGuid = target.endpointGuid;
    endpointFx.keyExists = true;
    std::wstring error;
    return BuildApoPnpProvisionJournal(kPnpTransactionId, L"windows-10-x64",
        kParentInstanceId, 19044, MakeExtensionPackage(), MakeComponentPackage(),
        {target}, {endpointFx}, MakeInitialPnpSnapshot(), journal, &error);
}

class TempJournalFile final {
public:
    explicit TempJournalFile(const wchar_t* label) {
        static unsigned int sequence = 0;
        path_ = (std::filesystem::temp_directory_path() /
            (std::wstring(L"MeetingAudioNormalizer-") + label + L"-" +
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
        std::cerr << "FAIL: PnP journal save error length " << error.size() << '\n';
        return false;
    }

    bool Save(const ApoInstallJournal& journal) const {
        std::wstring error;
        if (SaveApoInstallJournal(path_, journal, &error)) return true;
        std::cerr << "FAIL: endpoint journal save error length " << error.size() << '\n';
        return false;
    }

private:
    std::wstring path_;
};

class FakePnpDeviceStore final : public ApoPnpProvisionDeviceStore {
public:
    FakePnpDeviceStore(std::wstring journalPath, ApoPnpProvisionSnapshot snapshot)
        : journalPath_(std::move(journalPath)), snapshot_(std::move(snapshot)) {}

    bool Capture(ApoPnpProvisionSnapshot* snapshot,
        std::wstring* errorMessage) override {
        if (snapshot == nullptr) {
            if (errorMessage != nullptr) *errorMessage = L"null snapshot";
            return false;
        }
        *snapshot = snapshot_;
        return true;
    }

    bool VerifyPackagesForOperation(const ApoPnpProvisionJournal&, std::size_t,
        const ApoPnpProvisionSnapshot&, std::wstring*) override {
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
        const bool intentDurable =
            LoadApoPnpProvisionJournal(journalPath_, &durable, &loadError) &&
            durable.transactionId == journal.transactionId &&
            durable.revision == journal.revision &&
            operation.state == ApoPnpProvisionOperationState::IntentDurable;
        if (!intentDurable || expected.parentInstanceId != snapshot_.parentInstanceId) {
            if (errorMessage != nullptr) *errorMessage = L"durable intent or parent mismatch";
            return false;
        }
        intentWasDurableBeforeApply = true;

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
            snapshot_.component = ApoPnpComponentObservation::ExactReady;
            break;
        }
        return true;
    }

    unsigned int applyCalls = 0;
    bool intentWasDurableBeforeApply = false;

private:
    std::wstring journalPath_;
    ApoPnpProvisionSnapshot snapshot_;
};

class FakeEndpointDeviceStore final : public ApoInstallJournalDeviceStore {
public:
    explicit FakeEndpointDeviceStore(ApoInstallJournalDeviceSnapshot snapshot)
        : snapshot_(std::move(snapshot)) {}

    bool Capture(ApoInstallJournalDeviceSnapshot* snapshot,
        std::wstring* errorMessage) override {
        if (snapshot == nullptr) {
            if (errorMessage != nullptr) *errorMessage = L"null snapshot";
            return false;
        }
        *snapshot = snapshot_;
        return true;
    }

    bool VerifyPackage(const ApoInstallJournal&,
        const ApoInstallJournalDeviceSnapshot&, std::wstring*) override {
        ++verifyCalls;
        return true;
    }

    bool ApplyIfExpected(const ApoInstallJournal& journal,
        const ApoInstallJournalDeviceSnapshot& expected,
        const ApoInstallJournalOperation& operation,
        std::wstring* errorMessage) override {
        ++applyCalls;
        ApoInstallJournal durable;
        std::wstring loadError;
        durableIntentWasPresent =
            !journalPath_.empty() &&
            LoadApoInstallJournal(journalPath_, &durable, &loadError) &&
            durable.transactionId == journal.transactionId &&
            durable.revision == journal.revision &&
            std::any_of(durable.operations.begin(), durable.operations.end(),
                [&operation](const ApoInstallJournalOperation& pending) {
                    return pending.storeKind == operation.storeKind &&
                        pending.valueName == operation.valueName &&
                        pending.state == ApoInstallJournalOperationState::IntentDurable;
                });
        if (!durableIntentWasPresent ||
            expected.endpointFx.endpointId != snapshot_.endpointFx.endpointId ||
            expected.endpointInstanceId != snapshot_.endpointInstanceId ||
            expected.parentInstanceId != snapshot_.parentInstanceId ||
            operation.state != ApoInstallJournalOperationState::IntentDurable ||
            !operation.desiredValue.has_value()) {
            if (errorMessage != nullptr) *errorMessage = L"endpoint identity or intent mismatch";
            return false;
        }

        auto& values = operation.storeKind == ApoInstallJournalStoreKind::AudioInterfaceFx
            ? snapshot_.audioInterfaceFx.values : snapshot_.endpointFx.values;
        const auto found = std::find_if(values.begin(), values.end(),
            [&operation](const ApoFxRegistryValue& value) {
                return CompareStringOrdinal(value.name.data(),
                    static_cast<int>(value.name.size()), operation.valueName.data(),
                    static_cast<int>(operation.valueName.size()), TRUE) == CSTR_EQUAL;
            });
        if (found == values.end()) values.push_back(*operation.desiredValue);
        else *found = *operation.desiredValue;
        return true;
    }

    void SetJournalPath(std::wstring path) { journalPath_ = std::move(path); }

    unsigned int verifyCalls = 0;
    unsigned int applyCalls = 0;
    bool durableIntentWasPresent = false;

private:
    std::wstring journalPath_;
    ApoInstallJournalDeviceSnapshot snapshot_;
};

ApoInstallJournalDeviceSnapshot MakeEndpointSnapshot() {
    ApoInstallJournalDeviceSnapshot snapshot;
    snapshot.endpointFx.endpointId = kEndpointId;
    snapshot.endpointFx.endpointGuid = kEndpointGuid;
    snapshot.endpointFx.keyExists = true;
    snapshot.audioInterfaceFx.available = true;
    snapshot.audioInterfaceFx.interfaceId =
        L"\\\\?\\hdaudio#func_01&ven_10ec&dev_0662#workflow#{6994ad04-93ef-11d0-a3cc-00a0c9223196}\\singlelineouttopo";
    snapshot.audioInterfaceFx.pinCategoryGuid =
        L"{DFF21CE1-F70F-11D0-B917-00A0C9223196}";
    snapshot.audioInterfaceFx.keyExists = true;
    ApoFxRegistryValue association;
    association.name = L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},0";
    association.type = REG_SZ;
    const std::wstring associationText =
        L"{00000000-0000-0000-0000-000000000000}";
    association.data.assign(
        reinterpret_cast<const std::uint8_t*>(associationText.c_str()),
        reinterpret_cast<const std::uint8_t*>(associationText.c_str()) +
            (associationText.size() + 1) * sizeof(wchar_t));
    snapshot.audioInterfaceFx.values.push_back(std::move(association));
    snapshot.endpointInstanceId = kEndpointInstanceId;
    snapshot.parentInstanceId = kParentInstanceId;
    snapshot.componentInstanceId = L"SWD\\SYSTEMGAINAPO\\0000";
    snapshot.componentHardwareId = kSystemGainApoComponentHardwareId;
    snapshot.publishedInfPath = L"oem42.inf";
    snapshot.driverVersion = kSystemGainApoComponentDriverVersion;
    snapshot.osBuild = 19044;
    return snapshot;
}

bool ApplyDesiredOperation(ApoInstallJournalDeviceSnapshot* snapshot,
    const ApoInstallJournalOperation& operation) {
    if (snapshot == nullptr) return false;
    auto* keyExists = operation.storeKind == ApoInstallJournalStoreKind::AudioInterfaceFx
        ? &snapshot->audioInterfaceFx.keyExists : &snapshot->endpointFx.keyExists;
    auto* values = operation.storeKind == ApoInstallJournalStoreKind::AudioInterfaceFx
        ? &snapshot->audioInterfaceFx.values : &snapshot->endpointFx.values;
    const auto found = std::find_if(values->begin(), values->end(),
        [&operation](const ApoFxRegistryValue& value) {
            return CompareStringOrdinal(value.name.data(),
                static_cast<int>(value.name.size()), operation.valueName.data(),
                static_cast<int>(operation.valueName.size()), TRUE) == CSTR_EQUAL;
        });

    switch (operation.kind) {
    case ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
        *keyExists = true;
        return true;
    case ApoInstallJournalOperationKind::SetFxValue:
        if (!operation.desiredValue.has_value()) return false;
        if (found == values->end()) values->push_back(*operation.desiredValue);
        else *found = *operation.desiredValue;
        return true;
    case ApoInstallJournalOperationKind::DeleteFxValue:
        if (found != values->end()) values->erase(found);
        return true;
    case ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
        if (!values->empty()) return false;
        *keyExists = false;
        return true;
    }
    return false;
}

bool TestPnpBeforeEndpointAndIdentityGate() {
    ApoPnpProvisionJournal pnpJournal;
    if (!Expect(BuildPnpJournal(&pnpJournal), "build the selected-parent PnP journal")) {
        return false;
    }
    TempJournalFile pnpFile(L"Workflow-Pnp");
    if (!Expect(pnpFile.Save(pnpJournal), "persist the initial PnP journal")) return false;

    FakePnpDeviceStore pnpStore(pnpFile.Path(), MakeInitialPnpSnapshot());
    auto endpointSnapshot = MakeEndpointSnapshot();
    FakeEndpointDeviceStore endpointStore(endpointSnapshot);
    TempJournalFile endpointFile(L"Workflow-Endpoint");

    const std::span<const ApoInstallWorkflowEndpointTransaction> noEndpoints;
    for (std::size_t index = 0; index < pnpJournal.operations.size(); ++index) {
        const auto result = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(),
            &pnpJournal, pnpStore, noEndpoints);
        if (!Expect(result.status == ApoInstallWorkflowStatus::PnpOperationApplied,
                "each PnP operation advances before endpoint transactions") ||
            !Expect(endpointStore.applyCalls == 0,
                "endpoint store is untouched while PnP is incomplete")) return false;
    }
    if (!Expect(pnpStore.intentWasDurableBeforeApply &&
            pnpJournal.phase == ApoPnpProvisionPhase::ComponentReady,
            "PnP provisioning reaches ComponentReady after durable ordered steps")) {
        return false;
    }

    auto waiting = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(), &pnpJournal,
        pnpStore, noEndpoints);
    if (!Expect(waiting.status == ApoInstallWorkflowStatus::AwaitingEndpointJournals &&
            endpointStore.applyCalls == 0,
            "ComponentReady alone does not permit endpoint mutation")) return false;

    auto endpointJournal = ApoInstallJournal{};
    std::wstring error;
    const auto componentPackage = pnpJournal.componentPackage;
    if (!Expect(BuildApoInstallJournalForEndpoint(endpointSnapshot,
            L"{BBBBBBBB-1111-2222-3333-444444444444}",
            componentPackage.infSha256, componentPackage.catalogSha256,
            &endpointJournal, &error),
            "prepare the endpoint journal from the exact installed component identity")) {
        return false;
    }
    endpointJournal.relatedTransactionId = pnpJournal.transactionId;
    if (!Expect(endpointFile.Save(endpointJournal), "persist the endpoint write-ahead journal")) {
        return false;
    }
    endpointStore.SetJournalPath(endpointFile.Path());

    auto unrelatedJournal = endpointJournal;
    unrelatedJournal.relatedTransactionId = L"{CCCCCCCC-1111-2222-3333-444444444444}";
    TempJournalFile unrelatedFile(L"Workflow-Unrelated");
    if (!Expect(unrelatedFile.Save(unrelatedJournal), "persist the deliberately unrelated journal")) {
        return false;
    }
    const ApoInstallWorkflowEndpointTransaction unrelatedTransaction{
        unrelatedFile.Path(), &unrelatedJournal, &endpointStore};
    const auto rejected = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(),
        &pnpJournal, pnpStore, std::span(&unrelatedTransaction, 1));
    if (!Expect(rejected.status == ApoInstallWorkflowStatus::Blocked &&
            rejected.reason.find(L"ID") != std::wstring::npos &&
            endpointStore.applyCalls == 0,
            "a journal linked to another PnP transaction reports the mismatched field and is rejected before write")) {
        return false;
    }

    auto changedBaselineJournal = endpointJournal;
    changedBaselineJournal.originalFx.values.push_back(
        {L"UnrelatedDriverSetting", REG_BINARY, {0x01}});
    TempJournalFile changedBaselineFile(L"Workflow-Changed-Baseline");
    if (!Expect(changedBaselineFile.Save(changedBaselineJournal),
            "persist a valid endpoint journal with a changed baseline")) return false;
    const ApoInstallWorkflowEndpointTransaction changedBaselineTransaction{
        changedBaselineFile.Path(), &changedBaselineJournal, &endpointStore};
    const auto baselineRejected = ExecuteNextApoInstallWorkflowStep(
        pnpFile.Path(), &pnpJournal, pnpStore,
        std::span(&changedBaselineTransaction, 1));
    if (!Expect(baselineRejected.status == ApoInstallWorkflowStatus::Blocked &&
            endpointStore.applyCalls == 0,
            "an endpoint journal with a different pre-install FxProperties baseline is rejected before write")) {
        return false;
    }

    auto restorePhaseJournal = endpointJournal;
    restorePhaseJournal.phase = ApoInstallJournalPhase::RestorePending;
    TempJournalFile restorePhaseFile(L"Workflow-Restore-Phase");
    if (!Expect(restorePhaseFile.Save(restorePhaseJournal),
            "persist an endpoint journal in the restore phase")) return false;
    const ApoInstallWorkflowEndpointTransaction restorePhaseTransaction{
        restorePhaseFile.Path(), &restorePhaseJournal, &endpointStore};
    const auto restorePhaseRejected = ExecuteNextApoInstallWorkflowStep(
        pnpFile.Path(), &pnpJournal, pnpStore,
        std::span(&restorePhaseTransaction, 1));
    if (!Expect(restorePhaseRejected.status == ApoInstallWorkflowStatus::Blocked &&
            restorePhaseRejected.reason.find(L"RestorePending") != std::wstring::npos &&
            endpointStore.applyCalls == 0,
            "an install resume reports an endpoint restore phase and does not modify the device")) {
        return false;
    }

    auto alreadyAppliedJournal = endpointJournal;
    auto alreadyAppliedSnapshot = endpointSnapshot;
    for (const auto& operation : alreadyAppliedJournal.operations) {
        if (!ApplyDesiredOperation(&alreadyAppliedSnapshot, operation)) {
            return Expect(false, "apply endpoint journal targets to the fake snapshot");
        }
    }
    if (!Expect(MarkApoInstallJournalConflict(&alreadyAppliedJournal, 0,
            L"simulated stale conflict marker", &error),
            "mark an install journal as conflicted after an interrupted write")) {
        return false;
    }
    TempJournalFile alreadyAppliedFile(L"Workflow-Already-Applied-Conflict");
    if (!Expect(alreadyAppliedFile.Save(alreadyAppliedJournal),
            "persist the already-applied conflict journal")) return false;
    FakeEndpointDeviceStore alreadyAppliedStore(alreadyAppliedSnapshot);
    const ApoInstallWorkflowEndpointTransaction alreadyAppliedTransaction{
        alreadyAppliedFile.Path(), &alreadyAppliedJournal, &alreadyAppliedStore};
    const auto reconciled = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(),
        &pnpJournal, pnpStore, std::span(&alreadyAppliedTransaction, 1));
    ApoInstallJournal durableReconciled;
    if (!Expect(reconciled.status == ApoInstallWorkflowStatus::EndpointOperationApplied &&
            alreadyAppliedJournal.phase == ApoInstallJournalPhase::AppliedPendingValidation &&
            alreadyAppliedStore.verifyCalls == 1 && alreadyAppliedStore.applyCalls == 0 &&
            LoadApoInstallJournal(alreadyAppliedFile.Path(), &durableReconciled, &error) &&
            durableReconciled.phase == ApoInstallJournalPhase::AppliedPendingValidation,
            "an install conflict already at its exact target is reconciled by journal-only update")) {
        return false;
    }

    auto partialConflictJournal = endpointJournal;
    auto partialConflictSnapshot = endpointSnapshot;
    if (!partialConflictJournal.operations.empty() &&
        !ApplyDesiredOperation(&partialConflictSnapshot,
            partialConflictJournal.operations.front())) {
        return Expect(false, "apply only the first operation to the fake partial snapshot");
    }
    if (!Expect(MarkApoInstallJournalConflict(&partialConflictJournal, 0,
            L"simulated partial conflict", &error),
            "mark a partially-applied install journal as conflicted")) {
        return false;
    }
    TempJournalFile partialConflictFile(L"Workflow-Partial-Conflict");
    if (!Expect(partialConflictFile.Save(partialConflictJournal),
            "persist the partially-applied conflict journal")) return false;
    FakeEndpointDeviceStore partialConflictStore(partialConflictSnapshot);
    const ApoInstallWorkflowEndpointTransaction partialConflictTransaction{
        partialConflictFile.Path(), &partialConflictJournal, &partialConflictStore};
    const auto partialRejected = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(),
        &pnpJournal, pnpStore, std::span(&partialConflictTransaction, 1));
    if (!Expect(partialRejected.status == ApoInstallWorkflowStatus::Blocked &&
            partialConflictJournal.phase == ApoInstallJournalPhase::Conflict &&
            partialConflictStore.verifyCalls == 1 && partialConflictStore.applyCalls == 0,
            "a partial conflict remains blocked and never writes the endpoint")) {
        return false;
    }

    const ApoInstallWorkflowEndpointTransaction endpointTransaction{
        endpointFile.Path(), &endpointJournal, &endpointStore};
    for (std::size_t index = 0; index < endpointJournal.operations.size(); ++index) {
        const auto applied = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(),
            &pnpJournal, pnpStore, std::span(&endpointTransaction, 1));
        if (!Expect(applied.status == ApoInstallWorkflowStatus::EndpointOperationApplied &&
                endpointStore.applyCalls == index + 1 && endpointStore.durableIntentWasPresent,
                "each selected endpoint effect-store write follows durable intent")) {
            return false;
        }
    }

    const auto complete = ExecuteNextApoInstallWorkflowStep(pnpFile.Path(),
        &pnpJournal, pnpStore, std::span(&endpointTransaction, 1));
    return Expect(complete.status == ApoInstallWorkflowStatus::ReadyForRuntimeValidation &&
            endpointJournal.phase == ApoInstallJournalPhase::AppliedPendingValidation,
        "all endpoint writes finish at the separate runtime-validation gate");
}

}  // namespace

int main() {
    return TestPnpBeforeEndpointAndIdentityGate() ? 0 : 1;
}
