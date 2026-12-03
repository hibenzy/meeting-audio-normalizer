#include "meeting_audio/apo_install_workflow_store.h"

#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_manager_journal.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using namespace meeting_audio;

constexpr wchar_t kParentInstanceId[] = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
constexpr wchar_t kOtherParentInstanceId[] = L"USB\\VID_1234&PID_5678\\AUDIO";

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

ApoPnpProvisionTarget MakeTarget(unsigned int index, const wchar_t* parent) {
    const wchar_t* guid = index == 1
        ? L"{01234567-89AB-CDEF-0123-456789ABCDEF}"
        : L"{11234567-89AB-CDEF-0123-456789ABCDEF}";
    const wchar_t* endpointId = index == 1
        ? L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}"
        : L"{0.0.0.00000000}.{11234567-89AB-CDEF-0123-456789ABCDEF}";
    const wchar_t* instanceId = index == 1
        ? L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}"
        : L"SWD\\MMDEVAPI\\{11234567-89AB-CDEF-0123-456789ABCDEF}";
    return {endpointId, guid, instanceId, parent, true};
}

ApoPnpProvisionSnapshot MakeReadySnapshot(const wchar_t* parent) {
    ApoPnpProvisionSnapshot snapshot;
    snapshot.parentInstanceId = parent;
    snapshot.parentPresent = true;
    snapshot.parentBaseDriverPackage = ApoPnpPackageObservation::ExactTrusted;
    snapshot.observedParentBaseDriverPackage = MakeParentPackage();
    snapshot.extensionPackage = ApoPnpPackageObservation::ExactTrusted;
    snapshot.observedExtensionPackage = MakeExtensionPackage();
    snapshot.componentPackage = ApoPnpPackageObservation::ExactTrusted;
    snapshot.observedComponentPackage = MakeComponentPackage();
    snapshot.component = ApoPnpComponentObservation::ExactReady;
    return snapshot;
}

std::vector<ApoEndpointFxSnapshot> MakeCleanEndpointFxSnapshots(
    const std::vector<ApoPnpProvisionTarget>& targets) {
    std::vector<ApoEndpointFxSnapshot> snapshots;
    snapshots.reserve(targets.size());
    for (const auto& target : targets) {
        ApoEndpointFxSnapshot snapshot;
        snapshot.endpointId = target.endpointId;
        snapshot.endpointGuid = target.endpointGuid;
        snapshot.keyExists = true;
        snapshots.push_back(std::move(snapshot));
    }
    return snapshots;
}

bool BuildPnpJournal(const std::wstring& transactionId, const wchar_t* parent,
    std::vector<ApoPnpProvisionTarget> targets, bool componentReady,
    ApoPnpProvisionJournal* journal) {
    const auto current = componentReady
        ? MakeReadySnapshot(parent)
        : [&] {
            auto snapshot = MakeReadySnapshot(parent);
            snapshot.extensionPackage = ApoPnpPackageObservation::Missing;
            snapshot.observedExtensionPackage = {};
            snapshot.componentPackage = ApoPnpPackageObservation::Missing;
            snapshot.observedComponentPackage = {};
            snapshot.component = ApoPnpComponentObservation::Missing;
            return snapshot;
        }();
    auto endpointFxSnapshots = MakeCleanEndpointFxSnapshots(targets);
    std::wstring error;
    return BuildApoPnpProvisionJournal(transactionId, L"windows-10-x64",
        parent, 19044, MakeExtensionPackage(), MakeComponentPackage(),
        std::move(targets), std::move(endpointFxSnapshots), current,
        journal, &error);
}

ApoInstallJournalDeviceSnapshot MakeEndpointSnapshot(
    const ApoPnpProvisionTarget& target) {
    ApoInstallJournalDeviceSnapshot snapshot;
    snapshot.endpointFx.endpointId = target.endpointId;
    snapshot.endpointFx.endpointGuid = target.endpointGuid;
    snapshot.endpointFx.keyExists = true;
    snapshot.audioInterfaceFx.available = true;
    snapshot.audioInterfaceFx.interfaceId =
        L"\\\\?\\HDAUDIO#WORKFLOW#" + std::wstring(target.endpointGuid) +
        L"\\SingleLineOutTopo";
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
    snapshot.endpointInstanceId = target.endpointInstanceId;
    snapshot.parentInstanceId = target.parentInstanceId;
    snapshot.componentInstanceId = L"SWD\\SYSTEMGAINAPO\\0000";
    snapshot.componentHardwareId = kSystemGainApoComponentHardwareId;
    snapshot.publishedInfPath = L"oem55.inf";
    snapshot.driverVersion = kSystemGainApoComponentDriverVersion;
    snapshot.osBuild = 19044;
    return snapshot;
}

bool BuildEndpointJournal(const ApoPnpProvisionJournal& pnpJournal,
    const ApoPnpProvisionTarget& target, const wchar_t* transactionId,
    ApoInstallJournal* journal) {
    const auto snapshot = MakeEndpointSnapshot(target);
    std::wstring error;
    if (!BuildApoInstallJournalForEndpoint(snapshot, transactionId,
            pnpJournal.componentPackage.infSha256,
            pnpJournal.componentPackage.catalogSha256, journal, &error)) {
        return false;
    }
    journal->relatedTransactionId = pnpJournal.transactionId;
    return true;
}

class TempDirectory final {
public:
    TempDirectory() {
        static unsigned int sequence = 0;
        path_ = std::filesystem::temp_directory_path() /
            (L"MeetingAudioNormalizer-WorkflowStore-" +
                std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" +
                std::to_wstring(++sequence));
    }

    ~TempDirectory() {
        for (const auto& file : files_) {
            std::error_code ignored;
            std::filesystem::remove(file, ignored);
            ignored.clear();
            std::filesystem::remove(std::filesystem::path(file.wstring() + L".lock"),
                ignored);
        }
        for (const auto& childDirectory : childDirectories_) {
            std::error_code ignored;
            std::filesystem::remove(childDirectory, ignored);
        }
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    bool Create() {
        std::error_code error;
        return std::filesystem::create_directory(path_, error) && !error;
    }

    void Track(const std::filesystem::path& file) { files_.push_back(file); }
    void TrackDirectory(const std::filesystem::path& directory) {
        childDirectories_.push_back(directory);
    }
    const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
    std::vector<std::filesystem::path> files_;
    std::vector<std::filesystem::path> childDirectories_;
};

bool SaveReadyEndpointInstallation(TempDirectory& directory,
    const ApoPnpProvisionTarget& target, const wchar_t* parentTransactionId,
    const wchar_t* endpointTransactionId, ApoInstallJournal* installation,
    ApoInstallJournalDeviceSnapshot* appliedSnapshot) {
    ApoPnpProvisionJournal pnpJournal;
    std::wstring error;
    if (!BuildPnpJournal(parentTransactionId, target.parentInstanceId.c_str(),
            {target}, true, &pnpJournal)) return false;
    std::filesystem::path pnpPath;
    if (!SaveApoInstallWorkflowPnpJournal(directory.Path(), pnpJournal,
            &pnpPath, &error)) return false;
    directory.Track(pnpPath);

    if (!BuildEndpointJournal(pnpJournal, target, endpointTransactionId,
            installation)) return false;
    std::filesystem::path endpointPath;
    if (!SaveApoInstallWorkflowEndpointJournal(directory.Path(), pnpJournal,
            *installation, &endpointPath, &error)) return false;
    directory.Track(endpointPath);

    auto current = MakeEndpointSnapshot(target);
    for (std::size_t index = 0; index < installation->operations.size(); ++index) {
        if (!BeginApoInstallJournalOperation(installation, index, current, &error)) {
            return false;
        }
        const auto& operation = installation->operations[index];
        const bool interfaceStore = operation.storeKind ==
            ApoInstallJournalStoreKind::AudioInterfaceFx;
        auto& keyExists = interfaceStore
            ? current.audioInterfaceFx.keyExists : current.endpointFx.keyExists;
        auto& values = interfaceStore
            ? current.audioInterfaceFx.values : current.endpointFx.values;
        keyExists = operation.desiredKeyExists;
        if (operation.desiredValue.has_value()) {
            const auto existing = std::find_if(values.begin(), values.end(),
                [&operation](const auto& value) {
                    return value.name == operation.valueName;
                });
            if (existing == values.end()) {
                values.push_back(*operation.desiredValue);
            } else {
                *existing = *operation.desiredValue;
            }
        } else if (operation.kind == ApoInstallJournalOperationKind::DeleteFxValue) {
            values.erase(std::remove_if(values.begin(), values.end(),
                [&operation](const auto& value) {
                    return value.name == operation.valueName;
                }), values.end());
        }
        if (!CompleteApoInstallJournalOperation(installation, index, current,
                &error)) return false;
    }
    if (!SaveApoInstallJournal(endpointPath.wstring(), *installation, &error)) {
        return false;
    }
    if (appliedSnapshot != nullptr) *appliedSnapshot = std::move(current);
    return true;
}

bool SaveCompletedRestore(TempDirectory& directory,
    const ApoInstallJournal& installation,
    const ApoInstallJournalDeviceSnapshot& appliedSnapshot,
    const wchar_t* restoreTransactionId) {
    ApoInstallJournal restoreJournal;
    std::wstring error;
    if (!BuildApoInstallRestoreJournal(installation, appliedSnapshot,
            restoreTransactionId, &restoreJournal, &error)) return false;
    auto restoredSnapshot = appliedSnapshot;
    for (std::size_t index = 0; index < restoreJournal.operations.size(); ++index) {
        if (!BeginApoInstallJournalOperation(&restoreJournal, index,
                restoredSnapshot, &error)) return false;
        const auto& operation = restoreJournal.operations[index];
        const bool interfaceStore = operation.storeKind ==
            ApoInstallJournalStoreKind::AudioInterfaceFx;
        bool& keyExists = interfaceStore
            ? restoredSnapshot.audioInterfaceFx.keyExists
            : restoredSnapshot.endpointFx.keyExists;
        auto& values = interfaceStore
            ? restoredSnapshot.audioInterfaceFx.values
            : restoredSnapshot.endpointFx.values;
        keyExists = operation.desiredKeyExists;
        const auto found = std::find_if(values.begin(), values.end(),
            [&operation](const ApoFxRegistryValue& value) {
                return value.name == operation.valueName;
            });
        if (operation.desiredValue.has_value()) {
            if (found == values.end()) {
                values.push_back(*operation.desiredValue);
            } else {
                *found = *operation.desiredValue;
            }
        } else if (operation.kind == ApoInstallJournalOperationKind::DeleteFxValue &&
            found != values.end()) {
            values.erase(found);
        }
        if (!CompleteApoInstallJournalOperation(&restoreJournal, index,
                restoredSnapshot, &error)) return false;
    }
    const auto restorePath = directory.Path() /
        (L"restore-" + restoreJournal.transactionId + L".apo-journal");
    if (!SaveApoInstallJournal(restorePath.wstring(), restoreJournal, &error)) {
        return false;
    }
    directory.Track(restorePath);
    return true;
}

class ReadyPnpStore final : public ApoPnpProvisionDeviceStore {
public:
    explicit ReadyPnpStore(ApoPnpProvisionSnapshot snapshot)
        : snapshot_(std::move(snapshot)) {}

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
        const ApoPnpProvisionSnapshot&, std::wstring*) override { return true; }

    bool ApplyIfExpected(const ApoPnpProvisionJournal&,
        const ApoPnpProvisionSnapshot&, const ApoPnpProvisionOperation&,
        bool* rebootRequired,
        std::wstring* errorMessage) override {
        if (rebootRequired != nullptr) *rebootRequired = false;
        if (errorMessage != nullptr) *errorMessage = L"already-ready PnP store must not apply";
        return false;
    }

private:
    ApoPnpProvisionSnapshot snapshot_;
};

class FakeEndpointStore final : public ApoInstallJournalDeviceStore {
public:
    explicit FakeEndpointStore(ApoInstallJournalDeviceSnapshot snapshot)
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
        return true;
    }

    bool ApplyIfExpected(const ApoInstallJournal& journal,
        const ApoInstallJournalDeviceSnapshot& expected,
        const ApoInstallJournalOperation& operation,
        std::wstring* errorMessage) override {
        ++applyCalls;
        ApoInstallJournal durable;
        std::wstring loadError;
        durableIntentPresent = !journalPath_.empty() &&
            LoadApoInstallJournal(journalPath_, &durable, &loadError) &&
            durable.transactionId == journal.transactionId &&
            std::any_of(durable.operations.begin(), durable.operations.end(),
                [&operation](const ApoInstallJournalOperation& pending) {
                    return pending.storeKind == operation.storeKind &&
                        pending.valueName == operation.valueName &&
                        pending.state == ApoInstallJournalOperationState::IntentDurable;
                }) &&
            operation.state == ApoInstallJournalOperationState::IntentDurable;
        if (!durableIntentPresent ||
            expected.endpointFx.endpointId != snapshot_.endpointFx.endpointId ||
            expected.endpointInstanceId != snapshot_.endpointInstanceId ||
            expected.parentInstanceId != snapshot_.parentInstanceId ||
            !operation.desiredValue.has_value()) {
            if (errorMessage != nullptr) *errorMessage = L"identity or durable intent mismatch";
            return false;
        }
        const bool interfaceStore = operation.storeKind ==
            ApoInstallJournalStoreKind::AudioInterfaceFx;
        bool& keyExists = interfaceStore
            ? snapshot_.audioInterfaceFx.keyExists : snapshot_.endpointFx.keyExists;
        auto& values = interfaceStore
            ? snapshot_.audioInterfaceFx.values : snapshot_.endpointFx.values;
        keyExists = operation.desiredKeyExists;
        if (operation.desiredValue.has_value()) {
            const auto found = std::find_if(values.begin(), values.end(),
                [&operation](const ApoFxRegistryValue& value) {
                    return value.name == operation.valueName;
                });
            if (found == values.end()) {
                values.push_back(*operation.desiredValue);
            } else {
                *found = *operation.desiredValue;
            }
        } else if (operation.kind == ApoInstallJournalOperationKind::DeleteFxValue) {
            values.erase(std::remove_if(values.begin(), values.end(),
                [&operation](const ApoFxRegistryValue& value) {
                    return value.name == operation.valueName;
                }), values.end());
        }
        return true;
    }

    void SetJournalPath(std::wstring path) { journalPath_ = std::move(path); }
    unsigned int applyCalls = 0;
    bool durableIntentPresent = false;

private:
    std::wstring journalPath_;
    ApoInstallJournalDeviceSnapshot snapshot_;
};

bool TestMachineOnlyStorageDirectory() {
    TempDirectory parent;
    if (!Expect(parent.Create(), "create an isolated ACL test parent")) return false;
    const auto protectedPath = parent.Path() / L"protected";
    parent.TrackDirectory(protectedPath);
    std::wstring error;
    if (!Expect(CreateOrVerifyApoInstallWorkflowStorageDirectory(
            protectedPath, &error) &&
            CreateOrVerifyApoInstallWorkflowStorageDirectory(protectedPath, &error),
            "create and revalidate the protected machine-only storage directory")) {
        return false;
    }

    const auto broadPath = parent.Path() / L"broad";
    parent.TrackDirectory(broadPath);
    if (!Expect(CreateDirectoryW(broadPath.c_str(), nullptr),
            "create a deliberately unprotected test directory")) return false;
    return Expect(!CreateOrVerifyApoInstallWorkflowStorageDirectory(
            broadPath, &error),
        "an existing directory with a broader inherited DACL is rejected");
}

bool TestMultiParentJournalDiscoveryAndNoOverwrite() {
    TempDirectory directory;
    if (!Expect(directory.Create(), "create an isolated test journal directory")) return false;

    const std::vector<ApoPnpProvisionTarget> firstTargets{
        MakeTarget(1, kParentInstanceId), MakeTarget(2, kParentInstanceId)};
    ApoPnpProvisionJournal firstPnp;
    if (!Expect(BuildPnpJournal(L"{AAAAAAAA-1111-2222-3333-444444444444}",
            kParentInstanceId, firstTargets, true, &firstPnp),
            "build a completed parent transaction for two selected endpoints")) return false;

    std::filesystem::path firstPnpPath;
    std::wstring error;
    if (!Expect(SaveApoInstallWorkflowPnpJournal(directory.Path(), firstPnp,
            &firstPnpPath, &error), "persist the first parent journal") ||
        !Expect(firstPnpPath.filename().wstring().starts_with(L"pnp-"),
            "parent journal file name uses a validated GUID token")) return false;
    directory.Track(firstPnpPath);

    ApoInstallJournal firstEndpoint;
    ApoInstallJournal secondEndpoint;
    if (!Expect(BuildEndpointJournal(firstPnp, firstTargets[0],
                L"{BBBBBBBB-1111-2222-3333-444444444444}", &firstEndpoint) &&
            BuildEndpointJournal(firstPnp, firstTargets[1],
                L"{CCCCCCCC-1111-2222-3333-444444444444}", &secondEndpoint),
            "build endpoint logs bound to the same parent and package identity")) return false;

    std::filesystem::path firstEndpointPath;
    std::filesystem::path secondEndpointPath;
    if (!Expect(SaveApoInstallWorkflowEndpointJournal(directory.Path(), firstPnp,
                firstEndpoint, &firstEndpointPath, &error) &&
            SaveApoInstallWorkflowEndpointJournal(directory.Path(), firstPnp,
                secondEndpoint, &secondEndpointPath, &error),
            "persist endpoint journals after the parent component is ready")) return false;
    directory.Track(firstEndpointPath);
    directory.Track(secondEndpointPath);
    if (!Expect(firstEndpointPath != secondEndpointPath,
            "endpoint GUIDs map to separate endpoint journal files")) return false;

    ApoInstallWorkflowJournalSet loaded;
    if (!Expect(LoadApoInstallWorkflowJournalSet(directory.Path(),
            firstPnp.transactionId, &loaded, &error) &&
            loaded.pnpJournal.transactionId == firstPnp.transactionId &&
            loaded.endpointJournals.size() == 2,
            "loading one parent transaction discovers only its two endpoint journals")) {
        return false;
    }

    ApoPnpProvisionJournal otherParent;
    const std::vector<ApoPnpProvisionTarget> otherTargets{
        MakeTarget(1, kOtherParentInstanceId)};
    if (!Expect(BuildPnpJournal(L"{DDDDDDDD-1111-2222-3333-444444444444}",
            kOtherParentInstanceId, otherTargets, true, &otherParent),
            "build a separate parent transaction")) return false;
    std::filesystem::path otherParentPath;
    if (!Expect(SaveApoInstallWorkflowPnpJournal(directory.Path(), otherParent,
            &otherParentPath, &error) && otherParentPath != firstPnpPath,
            "different parent transactions receive different journal paths")) return false;
    directory.Track(otherParentPath);

    ApoInstallWorkflowJournalSet otherLoaded;
    if (!Expect(LoadApoInstallWorkflowJournalSet(directory.Path(),
            otherParent.transactionId, &otherLoaded, &error) &&
            otherLoaded.endpointJournals.empty(),
            "missing endpoint journals remain resumable without cross-parent leakage")) {
        return false;
    }

    ApoInstallWorkflowJournalSet duplicateLoad;
    if (!Expect(!SaveApoInstallWorkflowPnpJournal(directory.Path(), firstPnp,
                &firstPnpPath, &error) &&
            LoadApoInstallWorkflowJournalSet(directory.Path(),
                firstPnp.transactionId, &duplicateLoad, &error),
            "creation refuses to overwrite an existing journal and resume loads it")) {
        return false;
    }

    auto unrelatedEndpoint = firstEndpoint;
    unrelatedEndpoint.relatedTransactionId = otherParent.transactionId;
    std::filesystem::path unrelatedPath;
    const bool unrelatedSaved = SaveApoInstallWorkflowEndpointJournal(
        directory.Path(), firstPnp, unrelatedEndpoint, &unrelatedPath, &error);
    return Expect(!unrelatedSaved,
        "an endpoint journal linked to another parent transaction is rejected");
}

bool TestPendingParentAndInvalidGuid() {
    TempDirectory directory;
    if (!Expect(directory.Create(), "create a second isolated test journal directory")) {
        return false;
    }
    const std::vector<ApoPnpProvisionTarget> targets{MakeTarget(1, kParentInstanceId)};
    ApoPnpProvisionJournal pending;
    if (!Expect(BuildPnpJournal(L"{EEEEEEEE-1111-2222-3333-444444444444}",
            kParentInstanceId, targets, false, &pending),
            "build a parent transaction with pending package operations")) return false;
    std::filesystem::path pendingPath;
    std::wstring error;
    if (!Expect(SaveApoInstallWorkflowPnpJournal(directory.Path(), pending,
            &pendingPath, &error), "persist a pending parent transaction")) return false;
    directory.Track(pendingPath);

    ApoInstallJournal endpoint;
    if (!Expect(BuildEndpointJournal(pending, targets.front(),
            L"{FFFFFFFF-1111-2222-3333-444444444444}", &endpoint),
            "construct endpoint fixture for the ready-phase gate")) return false;
    std::filesystem::path endpointPath;
    const bool earlyEndpointSaved = SaveApoInstallWorkflowEndpointJournal(
        directory.Path(), pending, endpoint, &endpointPath, &error);
    if (!Expect(!earlyEndpointSaved,
            "endpoint journals cannot be created before the parent is ComponentReady")) {
        return false;
    }

    ApoInstallWorkflowJournalSet loaded;
    if (!Expect(LoadApoInstallWorkflowJournalSet(directory.Path(),
            pending.transactionId, &loaded, &error) &&
            loaded.endpointJournals.empty(),
            "pending parent recovery tolerates absent endpoint journals")) return false;

    std::filesystem::path invalidPath;
    return Expect(!BuildApoInstallWorkflowPnpJournalPath(directory.Path(),
            L"..\\outside", &invalidPath, &error),
        "path construction rejects transaction IDs that are not GUIDs");
}

bool TestLoadedJournalSetAdvancesThroughExecutor() {
    TempDirectory directory;
    if (!Expect(directory.Create(), "create an isolated execution test directory")) {
        return false;
    }
    const auto target = MakeTarget(1, kParentInstanceId);
    ApoPnpProvisionJournal pnpJournal;
    if (!Expect(BuildPnpJournal(L"{12121212-1111-2222-3333-444444444444}",
            kParentInstanceId, {target}, true, &pnpJournal),
            "build a ready parent journal for the persistent execution path")) return false;
    std::filesystem::path pnpPath;
    std::wstring error;
    if (!Expect(SaveApoInstallWorkflowPnpJournal(directory.Path(), pnpJournal,
            &pnpPath, &error), "save the ready parent transaction")) return false;
    directory.Track(pnpPath);

    ApoInstallJournal endpointJournal;
    if (!Expect(BuildEndpointJournal(pnpJournal, target,
            L"{13131313-1111-2222-3333-444444444444}", &endpointJournal),
            "build a linked endpoint transaction")) return false;
    std::filesystem::path endpointPath;
    if (!Expect(SaveApoInstallWorkflowEndpointJournal(directory.Path(), pnpJournal,
            endpointJournal, &endpointPath, &error), "save the endpoint transaction")) {
        return false;
    }
    directory.Track(endpointPath);

    ApoInstallWorkflowJournalSet set;
    if (!Expect(LoadApoInstallWorkflowJournalSet(directory.Path(),
            pnpJournal.transactionId, &set, &error),
            "load the journal set before advancing it")) return false;
    ReadyPnpStore pnpStore(MakeReadySnapshot(kParentInstanceId));
    FakeEndpointStore endpointStore(MakeEndpointSnapshot(target));

    const std::span<const ApoInstallWorkflowEndpointStoreBinding> noBindings;
    const auto pending = ExecuteNextApoInstallWorkflowJournalSetStep(
        &set, pnpStore, noBindings);
    if (!Expect(pending.status == ApoInstallWorkflowStatus::Pending &&
            endpointStore.applyCalls == 0,
            "missing endpoint adapter keeps the journal pending without a write")) {
        return false;
    }

    endpointStore.SetJournalPath(endpointPath.wstring());
    const ApoInstallWorkflowEndpointStoreBinding binding{
        target.endpointGuid, &endpointStore};
    const auto interfaceApplied = ExecuteNextApoInstallWorkflowJournalSetStep(
        &set, pnpStore, std::span(&binding, 1));
    if (!Expect(interfaceApplied.status == ApoInstallWorkflowStatus::EndpointOperationApplied &&
            endpointStore.applyCalls == 1 && endpointStore.durableIntentPresent,
            "loaded session persists and applies the interface-store operation")) return false;
    const auto endpointApplied = ExecuteNextApoInstallWorkflowJournalSetStep(
        &set, pnpStore, std::span(&binding, 1));
    if (!Expect(endpointApplied.status == ApoInstallWorkflowStatus::EndpointOperationApplied &&
            endpointStore.applyCalls == 2 && endpointStore.durableIntentPresent,
            "loaded session then applies the endpoint-store operation")) return false;

    ApoInstallWorkflowJournalSet resumed;
    if (!Expect(LoadApoInstallWorkflowJournalSet(directory.Path(),
            pnpJournal.transactionId, &resumed, &error) &&
            resumed.endpointJournals.size() == 1 &&
            resumed.endpointJournals.front().journal.phase ==
                ApoInstallJournalPhase::AppliedPendingValidation,
            "reloading observes the persisted endpoint completion")) return false;

    ReadyPnpStore resumedPnpStore(MakeReadySnapshot(kParentInstanceId));
    const auto ready = ExecuteNextApoInstallWorkflowJournalSetStep(
        &resumed, resumedPnpStore, std::span(&binding, 1));
    return Expect(ready.status == ApoInstallWorkflowStatus::ReadyForRuntimeValidation,
        "resumed workflow stops at runtime validation rather than claiming activation");
}

bool TestEndpointRestoreJournalSelection() {
    TempDirectory directory;
    if (!Expect(directory.Create(), "create an isolated restore selection directory")) {
        return false;
    }
    const auto target = MakeTarget(1, kParentInstanceId);
    ApoInstallJournal olderInstallation;
    ApoInstallJournalDeviceSnapshot olderAppliedSnapshot;
    if (!Expect(SaveReadyEndpointInstallation(directory, target,
                L"{21212121-1111-2222-3333-444444444444}",
                L"{22222222-1111-2222-3333-444444444444}",
                &olderInstallation, &olderAppliedSnapshot),
            "persist a completed endpoint install and its ready parent") ||
        !Expect(SaveCompletedRestore(directory, olderInstallation,
                olderAppliedSnapshot,
                L"{23232323-1111-2222-3333-444444444444}"),
            "persist a completed restore linked to the older install")) return false;

    ApoInstallJournal selected;
    bool alreadyRestored = false;
    std::wstring error;
    const bool alreadyRestoredResult = FindCompletedApoInstallForEndpoint(
        directory.Path(), target.endpointGuid, &selected, &alreadyRestored, &error);
    if (!Expect(alreadyRestoredResult && alreadyRestored,
            "a sole completed restore is reported as already restored")) {
        std::wcerr << L"  selection result=" << alreadyRestoredResult
            << L", alreadyRestored=" << alreadyRestored
            << L", error=" << error << L'\n';
        return false;
    }
    if (!Expect(selected.transactionId == olderInstallation.transactionId,
            "already-restored selection returns the installation needed for a safe reapply")) {
        return false;
    }
    bool noInstallationFound = false;
    if (!Expect(!FindCompletedApoInstallForEndpoint(directory.Path(),
                L"{AAAAAAAA-1111-2222-3333-444444444444}", &selected,
                &alreadyRestored, &error, &noInstallationFound) &&
            noInstallationFound && !alreadyRestored,
            "a valid endpoint without a journal is distinguished from journal errors")) {
        return false;
    }
    noInstallationFound = true;
    alreadyRestored = false;
    if (!Expect(!FindCompletedApoInstallForEndpoint(directory.Path(),
                L"{ZZZZZZZZ-1111-2222-3333-444444444444}", &selected,
                &alreadyRestored, &error, &noInstallationFound) &&
            !alreadyRestored && !noInstallationFound,
            "restore selection rejects a malformed endpoint GUID")) return false;

    ApoInstallJournal newerCompletedInstallation;
    ApoInstallJournalDeviceSnapshot newerCompletedAppliedSnapshot;
    if (!Expect(SaveReadyEndpointInstallation(directory, target,
                L"{24242424-1111-2222-3333-444444444444}",
                L"{25252525-1111-2222-3333-444444444444}",
                &newerCompletedInstallation, &newerCompletedAppliedSnapshot),
            "persist a later completed-install candidate") ||
        !Expect(SaveCompletedRestore(directory, newerCompletedInstallation,
                newerCompletedAppliedSnapshot,
                L"{26262626-1111-2222-3333-444444444444}"),
            "persist the later completed restore")) return false;
    const auto olderRestorePath = directory.Path() /
        L"restore-{23232323-1111-2222-3333-444444444444}.apo-journal";
    const auto newerRestorePath = directory.Path() /
        L"restore-{26262626-1111-2222-3333-444444444444}.apo-journal";
    std::error_code timestampError;
    const auto oldCompletion = std::filesystem::file_time_type::clock::now() -
        std::chrono::seconds(10);
    std::filesystem::last_write_time(olderRestorePath, oldCompletion,
        timestampError);
    if (!Expect(!timestampError, "set an earlier completion time for the older restore")) {
        return false;
    }
    std::filesystem::last_write_time(newerRestorePath,
        std::filesystem::file_time_type::clock::now(), timestampError);
    if (!Expect(!timestampError, "set a later completion time for the newer restore")) {
        return false;
    }
    alreadyRestored = false;
    if (!Expect(FindCompletedApoInstallForEndpoint(directory.Path(),
                target.endpointGuid, &selected, &alreadyRestored, &error) &&
            alreadyRestored && selected.transactionId ==
                newerCompletedInstallation.transactionId,
            "reapply selection uses the most recently completed restore")) return false;

    ApoInstallJournal newerInstallation;
    ApoInstallJournalDeviceSnapshot newerAppliedSnapshot;
    if (!Expect(SaveReadyEndpointInstallation(directory, target,
                L"{27272727-1111-2222-3333-444444444444}",
                L"{28282828-1111-2222-3333-444444444444}",
                &newerInstallation, &newerAppliedSnapshot),
            "persist a later active install for the same endpoint")) return false;
    alreadyRestored = true;
    if (!Expect(FindCompletedApoInstallForEndpoint(directory.Path(),
                target.endpointGuid, &selected, &alreadyRestored, &error) &&
            !alreadyRestored &&
            selected.transactionId == newerInstallation.transactionId,
            "a later active install remains the unique restore target")) return false;

    ApoInstallJournal pendingRestore;
    if (!Expect(BuildApoInstallRestoreJournal(newerInstallation,
                newerAppliedSnapshot,
                L"{29292929-1111-2222-3333-444444444444}",
                &pendingRestore, &error),
            "build a pending restore journal for the active install")) return false;
    const auto pendingRestorePath = directory.Path() /
        (L"restore-" + pendingRestore.transactionId + L".apo-journal");
    if (!Expect(SaveApoInstallJournal(pendingRestorePath.wstring(),
                pendingRestore, &error),
            "persist the pending restore journal")) return false;
    directory.Track(pendingRestorePath);
    ApoInstallJournal existingRestore;
    bool restoreFound = false;
    if (!Expect(FindExistingApoInstallRestoreJournal(directory.Path(),
                newerInstallation.transactionId, target.endpointGuid,
                &existingRestore, &restoreFound, &error) && restoreFound &&
            existingRestore.phase == ApoInstallJournalPhase::RestorePending,
            "an interrupted pending restore is found for exact install and endpoint")) {
        return false;
    }

    ApoInstallJournal duplicateRestore = pendingRestore;
    duplicateRestore.transactionId = L"{27272727-1111-2222-3333-444444444444}";
    duplicateRestore.revision = 1;
    const auto duplicateRestorePath = directory.Path() /
        (L"restore-" + duplicateRestore.transactionId + L".apo-journal");
    if (!Expect(SaveApoInstallJournal(duplicateRestorePath.wstring(),
                duplicateRestore, &error),
            "persist a second restore journal for the same install")) return false;
    directory.Track(duplicateRestorePath);
    return Expect(!FindExistingApoInstallRestoreJournal(directory.Path(),
            newerInstallation.transactionId, target.endpointGuid,
            &existingRestore, &restoreFound, &error),
        "duplicate restore journals fail closed");
}

bool TestRestoreSelectionSkipsPreparedAndRejectsApplyingEndpointInstall() {
    TempDirectory directory;
    if (!Expect(directory.Create(), "create an isolated pending endpoint directory")) {
        return false;
    }
    const auto target = MakeTarget(1, kParentInstanceId);
    ApoPnpProvisionJournal pnpJournal;
    if (!Expect(BuildPnpJournal(L"{28282828-1111-2222-3333-444444444444}",
                target.parentInstanceId.c_str(), {target}, true, &pnpJournal),
            "build a ready parent for a pending endpoint journal")) return false;
    std::wstring error;
    std::filesystem::path pnpPath;
    if (!Expect(SaveApoInstallWorkflowPnpJournal(directory.Path(), pnpJournal,
                &pnpPath, &error),
            "persist the ready parent for a pending endpoint journal")) return false;
    directory.Track(pnpPath);
    ApoInstallJournal pendingInstallation;
    if (!Expect(BuildEndpointJournal(pnpJournal, target,
                L"{29292929-1111-2222-3333-444444444444}",
                &pendingInstallation),
            "build an endpoint journal that has not completed installation")) return false;
    std::filesystem::path endpointPath;
    if (!Expect(SaveApoInstallWorkflowEndpointJournal(directory.Path(), pnpJournal,
                pendingInstallation, &endpointPath, &error),
            "persist the pending endpoint journal")) return false;
    directory.Track(endpointPath);
    ApoInstallJournal selected;
    bool alreadyRestored = false;
    bool noInstallationFound = false;
    if (!Expect(!FindCompletedApoInstallForEndpoint(directory.Path(),
            target.endpointGuid, &selected, &alreadyRestored, &error,
            &noInstallationFound) &&
        !alreadyRestored && noInstallationFound,
        "restore selection skips a Prepared endpoint journal whose operations are all Planned")) {
        return false;
    }

    pendingInstallation.phase = ApoInstallJournalPhase::Applying;
    ++pendingInstallation.revision;
    if (!Expect(SaveApoInstallJournal(endpointPath.wstring(), pendingInstallation,
                &error),
            "persist an Applying endpoint transaction after the abandoned Prepared plan")) {
        return false;
    }
    noInstallationFound = true;
    alreadyRestored = false;
    const bool applyingSelectionSucceeded = FindCompletedApoInstallForEndpoint(
        directory.Path(), target.endpointGuid, &selected, &alreadyRestored,
        &error, &noInstallationFound);
    return Expect(!applyingSelectionSucceeded && !alreadyRestored &&
        !noInstallationFound &&
        error.find(pnpJournal.transactionId) != std::wstring::npos,
        "restore still refuses Applying endpoint transactions and identifies their parent");
}

}  // namespace

int main() {
    return TestMachineOnlyStorageDirectory() &&
        TestMultiParentJournalDiscoveryAndNoOverwrite() &&
        TestPendingParentAndInvalidGuid() &&
        TestLoadedJournalSetAdvancesThroughExecutor() &&
        TestEndpointRestoreJournalSelection() &&
        TestRestoreSelectionSkipsPreparedAndRejectsApplyingEndpointInstall() ? 0 : 1;
}
