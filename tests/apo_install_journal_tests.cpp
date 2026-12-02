#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_journal.h"
#include "meeting_audio/apo_install_journal_executor.h"
#include "meeting_audio/win32_apo_install_journal_device_store.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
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

meeting_audio::ApoFxRegistryValue MakeMultiStringValue(
    std::wstring name, const std::wstring& item) {
    meeting_audio::ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = REG_MULTI_SZ;
    std::wstring data = item;
    data.push_back(L'\0');
    data.push_back(L'\0');
    value.data.resize(data.size() * sizeof(wchar_t));
    std::memcpy(value.data.data(), data.data(), value.data.size());
    return value;
}

meeting_audio::ApoFxRegistryValue MakeMultiStringListValue(
    std::wstring name, std::initializer_list<std::wstring_view> items) {
    meeting_audio::ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = REG_MULTI_SZ;
    std::wstring data;
    for (const auto item : items) {
        data.append(item);
        data.push_back(L'\0');
    }
    data.push_back(L'\0');
    if (items.size() == 0) data.push_back(L'\0');
    value.data.resize(data.size() * sizeof(wchar_t));
    std::memcpy(value.data.data(), data.data(), value.data.size());
    return value;
}

meeting_audio::ApoFxRegistryValue MakeStringRegistryValue(
    std::wstring name, const std::wstring& text) {
    meeting_audio::ApoFxRegistryValue value;
    value.name = std::move(name);
    value.type = REG_SZ;
    std::wstring data = text;
    data.push_back(L'\0');
    value.data.resize(data.size() * sizeof(wchar_t));
    std::memcpy(value.data.data(), data.data(), value.data.size());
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

std::optional<meeting_audio::ApoFxRegistryValue> FindValue(
    const meeting_audio::ApoEndpointFxSnapshot& snapshot,
    std::wstring_view name) {
    const auto found = std::find_if(snapshot.values.begin(), snapshot.values.end(),
        [name](const meeting_audio::ApoFxRegistryValue& value) {
            return CompareStringOrdinal(value.name.data(),
                static_cast<int>(value.name.size()), name.data(),
                static_cast<int>(name.size()), TRUE) == CSTR_EQUAL;
        });
    if (found == snapshot.values.end()) return std::nullopt;
    return *found;
}

bool SameValue(const std::optional<meeting_audio::ApoFxRegistryValue>& left,
    const std::optional<meeting_audio::ApoFxRegistryValue>& right) {
    if (left.has_value() != right.has_value()) return false;
    if (!left.has_value()) return true;
    return CompareStringOrdinal(left->name.data(),
            static_cast<int>(left->name.size()), right->name.data(),
            static_cast<int>(right->name.size()), TRUE) == CSTR_EQUAL &&
        left->type == right->type && left->data == right->data;
}

class FakeJournalDeviceStore final :
    public meeting_audio::ApoInstallJournalDeviceStore {
public:
    explicit FakeJournalDeviceStore(
        meeting_audio::ApoInstallJournalDeviceSnapshot snapshot)
        : current_(std::move(snapshot)) {}

    bool Capture(meeting_audio::ApoInstallJournalDeviceSnapshot* snapshot,
        std::wstring* errorMessage) override {
        if (snapshot == nullptr) {
            if (errorMessage != nullptr) *errorMessage = L"null snapshot";
            return false;
        }
        *snapshot = current_;
        return true;
    }

    bool VerifyPackage(const meeting_audio::ApoInstallJournal&,
        const meeting_audio::ApoInstallJournalDeviceSnapshot&,
        std::wstring* errorMessage) override {
        ++verifyCalls;
        if (packageValid) return true;
        if (errorMessage != nullptr) *errorMessage = L"fake signature mismatch";
        return false;
    }

    bool ApplyIfExpected(const meeting_audio::ApoInstallJournal&,
        const meeting_audio::ApoInstallJournalDeviceSnapshot& expected,
        const meeting_audio::ApoInstallJournalOperation& operation,
        std::wstring* errorMessage) override {
        ++applyCalls;
        if (!durableIntentPath.empty()) {
            meeting_audio::ApoInstallJournal durable;
            std::wstring loadError;
            durableIntentObserved =
                meeting_audio::LoadApoInstallJournal(durableIntentPath,
                    &durable, &loadError) &&
                !durable.operations.empty() &&
                durable.operations[0].state ==
                    meeting_audio::ApoInstallJournalOperationState::IntentDurable;
        }
        if (!SameDevice(expected)) {
            if (errorMessage != nullptr) *errorMessage = L"device identity changed";
            return false;
        }
        auto& fx = current_.endpointFx;
        if (fx.keyExists != operation.expectedKeyExists) {
            if (errorMessage != nullptr) *errorMessage = L"FxProperties key changed";
            return false;
        }
        const auto existing = operation.valueName.empty()
            ? std::nullopt : FindValue(fx, operation.valueName);
        if (operation.kind == meeting_audio::ApoInstallJournalOperationKind::SetFxValue ||
            operation.kind == meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue) {
            if (!SameValue(existing, operation.expectedCurrent)) {
                if (errorMessage != nullptr) *errorMessage = L"value changed";
                return false;
            }
        } else if (operation.kind ==
                meeting_audio::ApoInstallJournalOperationKind::EnsureFxPropertiesKey) {
            if (fx.keyExists || !fx.values.empty()) return false;
        } else if (operation.kind ==
                meeting_audio::ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty) {
            if (!fx.keyExists || !fx.values.empty()) return false;
        }
        if (!allowApply) {
            if (errorMessage != nullptr) *errorMessage = L"fake write failure";
            return false;
        }

        switch (operation.kind) {
        case meeting_audio::ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
            fx.keyExists = true;
            break;
        case meeting_audio::ApoInstallJournalOperationKind::SetFxValue: {
            const auto found = std::find_if(fx.values.begin(), fx.values.end(),
                [&operation](const meeting_audio::ApoFxRegistryValue& value) {
                    return CompareStringOrdinal(value.name.data(),
                        static_cast<int>(value.name.size()),
                        operation.valueName.data(),
                        static_cast<int>(operation.valueName.size()), TRUE) == CSTR_EQUAL;
                });
            if (found == fx.values.end()) fx.values.push_back(*operation.desiredValue);
            else *found = *operation.desiredValue;
            break;
        }
        case meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue: {
            const auto found = std::find_if(fx.values.begin(), fx.values.end(),
                [&operation](const meeting_audio::ApoFxRegistryValue& value) {
                    return CompareStringOrdinal(value.name.data(),
                        static_cast<int>(value.name.size()),
                        operation.valueName.data(),
                        static_cast<int>(operation.valueName.size()), TRUE) == CSTR_EQUAL;
                });
            if (found != fx.values.end()) fx.values.erase(found);
            break;
        }
        case meeting_audio::ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
            fx.keyExists = false;
            break;
        }
        return true;
    }

    int applyCalls = 0;
    int verifyCalls = 0;
    bool packageValid = true;
    bool allowApply = true;
    bool durableIntentObserved = false;
    std::wstring durableIntentPath;

    void SetCurrentValue(const meeting_audio::ApoFxRegistryValue& value) {
        const auto found = std::find_if(current_.endpointFx.values.begin(),
            current_.endpointFx.values.end(), [&value](const auto& existing) {
                return CompareStringOrdinal(existing.name.data(),
                    static_cast<int>(existing.name.size()), value.name.data(),
                    static_cast<int>(value.name.size()), TRUE) == CSTR_EQUAL;
            });
        if (found == current_.endpointFx.values.end()) {
            current_.endpointFx.values.push_back(value);
        } else {
            *found = value;
        }
    }

private:
    bool SameDevice(const meeting_audio::ApoInstallJournalDeviceSnapshot& expected) const {
        return current_.endpointFx.endpointId == expected.endpointFx.endpointId &&
            current_.endpointFx.endpointGuid == expected.endpointFx.endpointGuid &&
            current_.endpointInstanceId == expected.endpointInstanceId &&
            current_.parentInstanceId == expected.parentInstanceId &&
            current_.componentInstanceId == expected.componentInstanceId &&
            current_.componentHardwareId == expected.componentHardwareId &&
            current_.publishedInfPath == expected.publishedInfPath &&
            current_.driverVersion == expected.driverVersion &&
            current_.osBuild == expected.osBuild;
    }

    meeting_audio::ApoInstallJournalDeviceSnapshot current_;
};

class JournalFiles final {
public:
    JournalFiles() {
        const auto root = std::filesystem::temp_directory_path();
        static unsigned int sequence = 0;
        const auto name = L"MeetingAudioNormalizer-ApoJournal-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" +
            std::to_wstring(++sequence) + L".bin";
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
    using meeting_audio::BuildApoInstallJournalForEndpoint;
    using meeting_audio::BuildApoComponentizedMigrationJournalForEndpoint;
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

    auto installFx = journal.originalFx;
    installFx.values.clear();
    const auto installDevice = MakeDeviceSnapshot(installFx);
    ApoInstallJournal preparedInstall;
    const auto installBuilt = BuildApoInstallJournalForEndpoint(installDevice,
        L"{CCCCCCCC-1111-2222-3333-444444444444}", std::wstring(64, L'A'),
        std::wstring(64, L'B'), &preparedInstall, &error);
    const auto expectedCompositeValue = MakeMultiStringValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}");
    failures += !Expect(installBuilt &&
        preparedInstall.phase == ApoInstallJournalPhase::Prepared &&
        preparedInstall.operations.size() == 1 &&
        preparedInstall.operations[0].kind ==
            meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
        preparedInstall.operations[0].expectedKeyExists &&
        !preparedInstall.operations[0].expectedCurrent.has_value() &&
        preparedInstall.operations[0].desiredValue.has_value() &&
        SameValue(preparedInstall.operations[0].desiredValue,
            expectedCompositeValue) &&
        ValidateApoInstallJournal(preparedInstall, &error),
        "an eligible endpoint produces one prepared componentized Composite EFX write");

    constexpr wchar_t kFirstExistingEfx[] =
        L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}";
    constexpr wchar_t kSecondExistingEfx[] =
        L"{11111111-2222-3333-4444-555555555555}";
    constexpr wchar_t kComponentizedApo[] =
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}";
    auto existingCompositeFx = installFx;
    const auto existingComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kSecondExistingEfx});
    const auto existingOffloadMode = MakeMultiStringListValue(
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},20",
        {L"{22222222-3333-4444-5555-666666666666}"});
    existingCompositeFx.values.push_back(existingComposite);
    existingCompositeFx.values.push_back(existingOffloadMode);
    ApoInstallJournal appendComposite;
    const auto appendCompositeBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(existingCompositeFx),
        L"{ABABABAB-1111-2222-3333-444444444444}", std::wstring(64, L'C'),
        std::wstring(64, L'D'), &appendComposite, &error);
    const auto appendedComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kSecondExistingEfx, kComponentizedApo});
    failures += !Expect(appendCompositeBuilt &&
        appendComposite.operations.size() == 1 &&
        SameValue(appendComposite.operations[0].expectedCurrent,
            existingComposite) &&
        SameValue(appendComposite.operations[0].desiredValue,
            appendedComposite) && appendComposite.operations[0].valueName ==
            meeting_audio::kCompositeEfxEndpointEffectValueName &&
        std::any_of(appendComposite.originalFx.values.begin(),
            appendComposite.originalFx.values.end(),
            [&](const auto& value) { return SameValue(value, existingOffloadMode); }) &&
        ValidateApoInstallJournal(appendComposite, &error),
        "composite EFX is the only write while the known offload mode slot remains byte-for-byte in the journal snapshot");

    auto parallelEfx = installFx;
    const auto parallelLegacy = MakeStringRegistryValue(
        meeting_audio::kLegacyEfxEndpointEffectValueName,
        L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}");
    const auto parallelComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kSecondExistingEfx});
    parallelEfx.values.push_back(parallelLegacy);
    parallelEfx.values.push_back(parallelComposite);
    ApoInstallJournal preserveParallelLegacy;
    const auto preserveParallelBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(parallelEfx),
        L"{ABACABAC-1111-2222-3333-444444444444}", std::wstring(64, L'E'),
        std::wstring(64, L'F'), &preserveParallelLegacy, &error);
    const auto parallelCompositeWithProduct = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kSecondExistingEfx,
            L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}", kComponentizedApo});
    failures += !Expect(preserveParallelBuilt &&
        preserveParallelLegacy.operations.size() == 2 &&
        preserveParallelLegacy.operations[0].kind ==
            meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue &&
        preserveParallelLegacy.operations[0].valueName ==
            meeting_audio::kLegacyEfxEndpointEffectValueName &&
        SameValue(preserveParallelLegacy.operations[0].expectedCurrent,
            parallelLegacy) &&
        preserveParallelLegacy.operations[1].kind ==
            meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
        preserveParallelLegacy.operations[1].valueName ==
            meeting_audio::kCompositeEfxEndpointEffectValueName &&
        SameValue(preserveParallelLegacy.operations[1].expectedCurrent,
            parallelComposite) &&
        SameValue(preserveParallelLegacy.operations[1].desiredValue,
            parallelCompositeWithProduct) &&
        SameValue(FindValue(preserveParallelLegacy.originalFx,
            meeting_audio::kLegacyEfxEndpointEffectValueName), parallelLegacy) &&
        ValidateApoInstallJournal(preserveParallelLegacy, &error),
        "when both EFX properties exist, install merges legacy EFX into Composite EFX and journals removal of the duplicate legacy slot");

    auto existingProductFx = installFx;
    const auto existingProductComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kComponentizedApo});
    existingProductFx.values.push_back(existingProductComposite);
    ApoInstallJournal refreshExistingComponent;
    const auto refreshExistingComponentBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(existingProductFx),
        L"{ABACABAD-1111-2222-3333-444444444444}", std::wstring(64, L'E'),
        std::wstring(64, L'F'), &refreshExistingComponent, &error);
    failures += !Expect(refreshExistingComponentBuilt &&
        refreshExistingComponent.operations.empty() &&
        refreshExistingComponent.phase == ApoInstallJournalPhase::Prepared &&
        refreshExistingComponent.originalFx.values.size() ==
            existingProductFx.values.size() &&
        SameValue(FindValue(refreshExistingComponent.originalFx,
            meeting_audio::kCompositeEfxEndpointEffectValueName),
            existingProductComposite) &&
        ValidateApoInstallJournal(refreshExistingComponent, &error),
        "an existing unique componentized EFX reference creates a package-refresh journal without rewriting the effect chain");

    auto existingProductWithLegacyFx = existingProductFx;
    existingProductWithLegacyFx.values.push_back(parallelLegacy);
    ApoInstallJournal migrateExistingProductLegacy;
    const auto migrateExistingProductLegacyBuilt =
        BuildApoInstallJournalForEndpoint(
            MakeDeviceSnapshot(existingProductWithLegacyFx),
            L"{ABADABAD-1111-2222-3333-444444444445}",
            std::wstring(64, L'E'), std::wstring(64, L'F'),
            &migrateExistingProductLegacy, &error);
    const auto existingProductCompositeWithLegacy = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}",
            kComponentizedApo});
    failures += !Expect(migrateExistingProductLegacyBuilt &&
        migrateExistingProductLegacy.operations.size() == 2 &&
        migrateExistingProductLegacy.operations[0].kind ==
            meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue &&
        migrateExistingProductLegacy.operations[0].valueName ==
            meeting_audio::kLegacyEfxEndpointEffectValueName &&
        migrateExistingProductLegacy.operations[1].kind ==
            meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
        SameValue(migrateExistingProductLegacy.operations[1].desiredValue,
            existingProductCompositeWithLegacy) &&
        ValidateApoInstallJournal(migrateExistingProductLegacy, &error),
        "reapply promotes a legacy EFX reference into the composite chain before the existing product APO");

    auto existingLegacyProductFx = installFx;
    const auto legacyProductComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx,
            L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}"});
    existingLegacyProductFx.values.push_back(legacyProductComposite);
    ApoInstallJournal rejectedLegacyRefresh;
    failures += !Expect(!BuildApoInstallJournalForEndpoint(
            MakeDeviceSnapshot(existingLegacyProductFx),
            L"{ABACABAE-1111-2222-3333-444444444444}", std::wstring(64, L'A'),
            std::wstring(64, L'B'), &rejectedLegacyRefresh, &error),
        "an existing classic global APO reference must not be mistaken for a component refresh");

    constexpr wchar_t kClassicGlobalApo[] =
        L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}";
    auto classicGlobalFx = installFx;
    const auto classicGlobalComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kClassicGlobalApo, kSecondExistingEfx});
    classicGlobalFx.values.push_back(classicGlobalComposite);
    const auto migrationSnapshot = MakeDeviceSnapshot(classicGlobalFx);
    ApoInstallJournal migrationJournal;
    const auto migrationBuilt =
        BuildApoComponentizedMigrationJournalForEndpoint(
            migrationSnapshot,
            L"{ABACABAF-1111-2222-3333-444444444444}", std::wstring(64, L'C'),
            std::wstring(64, L'D'), &migrationJournal, &error);
    const auto migratedComposite = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kComponentizedApo, kSecondExistingEfx});
    failures += !Expect(migrationBuilt &&
        migrationJournal.phase == ApoInstallJournalPhase::Prepared &&
        migrationJournal.operations.size() == 1 &&
        migrationJournal.originalFx.values.size() == classicGlobalFx.values.size() &&
        SameValue(migrationJournal.originalFx.values.back(),
            classicGlobalComposite) &&
        migrationJournal.operations[0].kind ==
            meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
        SameValue(migrationJournal.operations[0].expectedCurrent,
            classicGlobalComposite) &&
        SameValue(migrationJournal.operations[0].desiredValue,
            migratedComposite) &&
        ValidateApoInstallJournal(migrationJournal, &error),
        "ClassicGlobal migration journals one in-place Composite EFX replacement and preserves the exact original snapshot");

    bool migrationRestoreBuilt = false;
    ApoInstallJournal migrationRestore;
    if (migrationBuilt && migrationJournal.operations.size() == 1) {
        auto migratedFx = classicGlobalFx;
        migratedFx.values.back() = migratedComposite;
        auto appliedMigration = migrationJournal;
        appliedMigration.phase = ApoInstallJournalPhase::AppliedPendingValidation;
        appliedMigration.operations[0].state =
            meeting_audio::ApoInstallJournalOperationState::Applied;
        migrationRestoreBuilt = BuildApoInstallRestoreJournal(
            appliedMigration, MakeDeviceSnapshot(migratedFx),
            L"{ABACABB0-1111-2222-3333-444444444444}",
            &migrationRestore, &error);
    }
    failures += !Expect(migrationRestoreBuilt &&
        migrationRestore.phase == ApoInstallJournalPhase::RestorePending &&
        !migrationRestore.operations.empty() &&
        SameValue(migrationRestore.operations.front().desiredValue,
            classicGlobalComposite) &&
        ValidateApoInstallJournal(migrationRestore, &error),
        "the migration journal can restore the exact pre-migration ClassicGlobal EFX value");

    constexpr wchar_t kComponentizedProductApo[] =
        L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}";
    constexpr wchar_t kClassicGlobalProductApo[] =
        L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}";
    constexpr wchar_t kEqualizerApo[] =
        L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}";
    auto cleanupCurrentFx = installFx;
    cleanupCurrentFx.values.clear();
    const auto productAndOtherEfX = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kComponentizedProductApo, kSecondExistingEfx});
    const auto equalizerLegacyFx = MakeStringRegistryValue(
        meeting_audio::kLegacyEfxEndpointEffectValueName, kEqualizerApo);
    const auto unrelatedCleanupValue = MakeValue(
        L"{22222222-3333-4444-5555-666666666666},0", {0x11, 0x22, 0x33});
    cleanupCurrentFx.values = {
        productAndOtherEfX, equalizerLegacyFx, unrelatedCleanupValue};
    ApoInstallJournal cleanupJournal;
    const bool cleanupBuilt =
        meeting_audio::BuildApoProductReferenceRemovalJournalForEndpoint(
            MakeDeviceSnapshot(cleanupCurrentFx),
            L"{ABACABAF-1111-2222-3333-444444444444}",
            L"{ABACABB1-1111-2222-3333-444444444444}",
            &cleanupJournal, &error);
    const auto productAndOtherEfXExpected = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kComponentizedProductApo, kSecondExistingEfx});
    const auto productAndOtherEfXCleaned = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kSecondExistingEfx});
    failures += !Expect(cleanupBuilt &&
        cleanupJournal.phase == ApoInstallJournalPhase::RestorePending &&
        cleanupJournal.relatedTransactionId ==
            L"{ABACABAF-1111-2222-3333-444444444444}" &&
        cleanupJournal.originalFx.values.size() == cleanupCurrentFx.values.size() &&
        cleanupJournal.operations.size() == 1 &&
        cleanupJournal.operations.front().kind ==
            meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
        cleanupJournal.operations.front().valueName ==
            meeting_audio::kCompositeEfxEndpointEffectValueName &&
        SameValue(cleanupJournal.operations.front().expectedCurrent,
            productAndOtherEfXExpected) &&
        SameValue(cleanupJournal.operations.front().desiredValue,
            productAndOtherEfXCleaned) &&
        SameValue(FindValue(cleanupJournal.originalFx,
            meeting_audio::kLegacyEfxEndpointEffectValueName), equalizerLegacyFx) &&
        SameValue(FindValue(cleanupJournal.originalFx,
            unrelatedCleanupValue.name), unrelatedCleanupValue) &&
        ValidateApoInstallJournal(cleanupJournal, &error),
        "product-reference cleanup journals only the product CLSID removal and preserves Equalizer APO and unrelated FxProperties");

    auto legacyProductFx = installFx;
    legacyProductFx.values.clear();
    const auto legacyClassicGlobal = MakeStringRegistryValue(
        meeting_audio::kLegacyEfxEndpointEffectValueName,
        kClassicGlobalProductApo);
    legacyProductFx.values.push_back(legacyClassicGlobal);
    legacyProductFx.values.push_back(unrelatedCleanupValue);
    ApoInstallJournal legacyProductRemoval;
    const bool legacyProductRemovalBuilt =
        meeting_audio::BuildApoProductReferenceRemovalJournalForEndpoint(
            MakeDeviceSnapshot(legacyProductFx),
            L"{ABACABAF-1111-2222-3333-444444444444}",
            L"{ABACABB2-1111-2222-3333-444444444444}",
            &legacyProductRemoval, &error);
    failures += !Expect(legacyProductRemovalBuilt &&
        legacyProductRemoval.operations.size() == 1 &&
        legacyProductRemoval.operations.front().kind ==
            meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue &&
        legacyProductRemoval.operations.front().valueName ==
            meeting_audio::kLegacyEfxEndpointEffectValueName &&
        SameValue(legacyProductRemoval.operations.front().expectedCurrent,
            legacyClassicGlobal) &&
        !legacyProductRemoval.operations.front().desiredValue.has_value() &&
        SameValue(FindValue(legacyProductRemoval.originalFx,
            unrelatedCleanupValue.name), unrelatedCleanupValue) &&
        ValidateApoInstallJournal(legacyProductRemoval, &error),
        "product-reference cleanup can remove a lone ClassicGlobal EFX value while preserving other endpoint values");

    auto nonEndpointProductFx = cleanupCurrentFx;
    const auto productInStreamFx = MakeStringRegistryValue(
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5",
        kComponentizedProductApo);
    nonEndpointProductFx.values.push_back(productInStreamFx);
    ApoInstallJournal rejectedNonEndpointCleanup;
    failures += !Expect(!meeting_audio::BuildApoProductReferenceRemovalJournalForEndpoint(
            MakeDeviceSnapshot(nonEndpointProductFx),
            L"{ABACABAF-1111-2222-3333-444444444444}",
            L"{ABACABB3-1111-2222-3333-444444444444}",
            &rejectedNonEndpointCleanup, &error),
        "product-reference cleanup refuses to change a product CLSID in a non-endpoint effect slot");

    auto duplicateClassicGlobalFx = classicGlobalFx;
    duplicateClassicGlobalFx.values.push_back(MakeStringRegistryValue(
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7",
        kClassicGlobalApo));
    ApoInstallJournal rejectedDuplicateMigration;
    failures += !Expect(!BuildApoComponentizedMigrationJournalForEndpoint(
            MakeDeviceSnapshot(duplicateClassicGlobalFx),
            L"{ABACABB1-1111-2222-3333-444444444444}", std::wstring(64, L'G'),
            std::wstring(64, L'H'), &rejectedDuplicateMigration, &error),
        "migration rejects duplicate ClassicGlobal references across EFX values");

    if (preserveParallelBuilt) {
        auto installedParallelFx = parallelEfx;
        const auto compositeValue = std::find_if(installedParallelFx.values.begin(),
            installedParallelFx.values.end(), [](const auto& value) {
                return value.name ==
                    meeting_audio::kCompositeEfxEndpointEffectValueName;
            });
        if (compositeValue != installedParallelFx.values.end()) {
            *compositeValue = parallelCompositeWithProduct;
        }
        installedParallelFx.values.erase(std::remove_if(
            installedParallelFx.values.begin(), installedParallelFx.values.end(),
            [](const auto& value) {
                return value.name ==
                    meeting_audio::kLegacyEfxEndpointEffectValueName;
            }), installedParallelFx.values.end());
        preserveParallelLegacy.phase =
            meeting_audio::ApoInstallJournalPhase::AppliedPendingValidation;
        for (auto& operation : preserveParallelLegacy.operations) {
            operation.state =
                meeting_audio::ApoInstallJournalOperationState::Applied;
        }
        ApoInstallJournal restoreParallel;
        const auto restoreParallelBuilt = BuildApoInstallRestoreJournal(
            preserveParallelLegacy, MakeDeviceSnapshot(installedParallelFx),
            L"{ABADABAD-1111-2222-3333-444444444444}", &restoreParallel,
            &error);
        const auto restoredParallelComposite = std::find_if(
            restoreParallel.operations.begin(), restoreParallel.operations.end(),
            [](const auto& operation) {
                return operation.valueName ==
                    meeting_audio::kCompositeEfxEndpointEffectValueName;
            });
        const auto restoredParallelLegacy = std::find_if(
            restoreParallel.operations.begin(), restoreParallel.operations.end(),
            [](const auto& operation) {
                return operation.valueName ==
                    meeting_audio::kLegacyEfxEndpointEffectValueName;
            });
        failures += !Expect(restoreParallelBuilt &&
            restoreParallel.operations.size() == 2 &&
            restoredParallelComposite != restoreParallel.operations.end() &&
            restoredParallelComposite->kind ==
                meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
            SameValue(restoredParallelComposite->desiredValue,
                parallelComposite) &&
            restoredParallelLegacy != restoreParallel.operations.end() &&
            restoredParallelLegacy->kind ==
                meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
            SameValue(restoredParallelLegacy->desiredValue, parallelLegacy) &&
            SameValue(FindValue(preserveParallelLegacy.originalFx,
                meeting_audio::kLegacyEfxEndpointEffectValueName),
                parallelLegacy),
            "rollback restores both Composite EFX and the exact original legacy EFX property");
    }

    constexpr wchar_t kLegacyEfxName[] =
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7";
    constexpr wchar_t kLegacySfxName[] =
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5";
    constexpr wchar_t kLegacyMfxName[] =
        L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},6";
    auto existingLegacyFx = installFx;
    const auto existingLegacy = MakeStringRegistryValue(kLegacyEfxName,
        kFirstExistingEfx);
    const auto existingStream = MakeStringRegistryValue(kLegacySfxName,
        L"{22222222-3333-4444-5555-666666666666}");
    const auto existingMode = MakeStringRegistryValue(kLegacyMfxName,
        L"{33333333-4444-5555-6666-777777777777}");
    existingLegacyFx.values.push_back(existingLegacy);
    existingLegacyFx.values.push_back(existingStream);
    existingLegacyFx.values.push_back(existingMode);
    ApoInstallJournal convertLegacy;
    const auto convertLegacyBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(existingLegacyFx),
        L"{ACACACAC-1111-2222-3333-444444444444}", std::wstring(64, L'E'),
        std::wstring(64, L'F'), &convertLegacy, &error);
    const auto convertedLegacyChain = MakeMultiStringListValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {kFirstExistingEfx, kComponentizedApo});
    failures += !Expect(convertLegacyBuilt && convertLegacy.operations.size() == 2 &&
        convertLegacy.operations[0].kind ==
            meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue &&
        convertLegacy.operations[0].valueName == kLegacyEfxName &&
        SameValue(convertLegacy.operations[0].expectedCurrent, existingLegacy) &&
        convertLegacy.operations[1].kind ==
            meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
        SameValue(convertLegacy.operations[1].desiredValue,
            convertedLegacyChain) &&
        convertLegacy.originalFx.values.size() == 3 &&
        std::any_of(convertLegacy.originalFx.values.begin(),
            convertLegacy.originalFx.values.end(), [&](const auto& value) {
                return value.name == existingStream.name &&
                    value.type == existingStream.type &&
                    value.data == existingStream.data;
            }) &&
        std::any_of(convertLegacy.originalFx.values.begin(),
            convertLegacy.originalFx.values.end(), [&](const auto& value) {
                return value.name == existingMode.name &&
                    value.type == existingMode.type &&
                    value.data == existingMode.data;
            }) && ValidateApoInstallJournal(convertLegacy, &error),
        "legacy EFX migration changes only endpoint EFX while journaling the untouched stream and mode values");

    if (convertLegacyBuilt) {
        auto installedLegacyFx = existingLegacyFx;
        installedLegacyFx.values.erase(std::remove_if(
            installedLegacyFx.values.begin(), installedLegacyFx.values.end(),
            [&](const meeting_audio::ApoFxRegistryValue& value) {
                return value.name == kLegacyEfxName;
            }), installedLegacyFx.values.end());
        installedLegacyFx.values.push_back(convertedLegacyChain);
        convertLegacy.phase = ApoInstallJournalPhase::AppliedPendingValidation;
        for (auto& operation : convertLegacy.operations) {
            operation.state = meeting_audio::ApoInstallJournalOperationState::Applied;
        }
        ApoInstallJournal restoreLegacy;
        const auto restoreLegacyBuilt = BuildApoInstallRestoreJournal(convertLegacy,
            MakeDeviceSnapshot(installedLegacyFx),
            L"{ADADADAD-1111-2222-3333-444444444444}", &restoreLegacy, &error);
        const auto restoredLegacy = std::find_if(restoreLegacy.operations.begin(),
            restoreLegacy.operations.end(), [&](const meeting_audio::ApoInstallJournalOperation& operation) {
                return operation.valueName == kLegacyEfxName;
            });
        const auto removedComposite = std::find_if(restoreLegacy.operations.begin(),
            restoreLegacy.operations.end(), [](const meeting_audio::ApoInstallJournalOperation& operation) {
                return operation.valueName == meeting_audio::kCompositeEfxEndpointEffectValueName;
            });
        failures += !Expect(restoreLegacyBuilt &&
            restoreLegacy.operations.size() == 2 &&
            restoredLegacy != restoreLegacy.operations.end() &&
            restoredLegacy->kind ==
                meeting_audio::ApoInstallJournalOperationKind::SetFxValue &&
            SameValue(restoredLegacy->desiredValue, existingLegacy) &&
            removedComposite != restoreLegacy.operations.end() &&
            removedComposite->kind ==
                meeting_audio::ApoInstallJournalOperationKind::DeleteFxValue,
            "rollback restores the exact legacy EFX value and removes the converted composite value");
    }

    auto emptyCompositeFx = installFx;
    const auto emptyComposite = MakeMultiStringValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName, L"");
    emptyCompositeFx.values.push_back(emptyComposite);
    ApoInstallJournal replaceEmptyComposite;
    const auto emptyCompositeBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(emptyCompositeFx),
        L"{EEEEEEEE-1111-2222-3333-444444444444}", std::wstring(64, L'C'),
        std::wstring(64, L'D'), &replaceEmptyComposite, &error);
    failures += !Expect(emptyCompositeBuilt &&
        replaceEmptyComposite.operations.size() == 1 &&
        SameValue(replaceEmptyComposite.operations[0].expectedCurrent,
            emptyComposite),
        "the install journal records the exact empty Composite EFX value as its compare-before-write precondition");

    auto unsafeFx = installFx;
    unsafeFx.values.push_back(MakeMultiStringValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        meeting_audio::kLegacyR6SystemGainApoClsid));
    ApoInstallJournal rejectedInstall;
    rejectedInstall.transactionId = L"leave-output-unchanged";
    const auto unsafeBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(unsafeFx),
        L"{DDDDDDDD-1111-2222-3333-444444444444}", std::wstring(64, L'E'),
        std::wstring(64, L'F'), &rejectedInstall, &error);
    failures += !Expect(!unsafeBuilt &&
        rejectedInstall.transactionId == L"leave-output-unchanged",
        "an unresolved legacy R6 endpoint is rejected without replacing the output journal");

    auto missingFx = installFx;
    missingFx.keyExists = false;
    ApoInstallJournal missingFxJournal;
    const auto missingFxBuilt = BuildApoInstallJournalForEndpoint(
        MakeDeviceSnapshot(missingFx),
        L"{FFFFFFFF-1111-2222-3333-444444444444}", std::wstring(64, L'1'),
        std::wstring(64, L'2'), &missingFxJournal, &error);
    failures += !Expect(!missingFxBuilt,
        "an endpoint without FxProperties is rejected instead of creating an unverified effect slot");

    meeting_audio::Win32ApoInstallJournalDeviceStore wrongEndpointStore(
        L"{0.0.0.00000000}.{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}");
    const bool wrongEndpointPackageAccepted = wrongEndpointStore.VerifyPackage(
        journal, current, &error);
    const bool wrongEndpointWriteAccepted = wrongEndpointStore.ApplyIfExpected(
        journal, current, journal.operations.front(), &error);
    meeting_audio::ApoInstallJournalDeviceSnapshot emptySnapshot;
    meeting_audio::Win32ApoInstallJournalDeviceStore emptyEndpointStore(L"");
    const bool emptyEndpointCaptured = emptyEndpointStore.Capture(&emptySnapshot, &error);
    failures += !Expect(!wrongEndpointPackageAccepted &&
        !wrongEndpointWriteAccepted && !emptyEndpointCaptured,
        "the Win32 store rejects mismatched endpoint identities before device access");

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

    auto executeJournal = MakeJournal();
    auto executeDevice = MakeDeviceSnapshot(executeJournal.originalFx);
    JournalFiles executeFiles;
    FakeJournalDeviceStore executeStore(executeDevice);
    executeStore.durableIntentPath = executeFiles.Path();
    failures += !Expect(SaveApoInstallJournal(executeFiles.Path(),
            executeJournal, &error),
        "an executable transaction starts from a durable prepared journal");
    const auto executeResult = meeting_audio::ExecuteNextApoInstallJournalOperation(
        executeFiles.Path(), &executeJournal, executeStore);
    meeting_audio::ApoInstallJournalDeviceSnapshot executeAfter;
    const bool executeCaptured = executeStore.Capture(&executeAfter, &error);
    const auto executeFinalValue = executeCaptured
        ? FindValue(executeAfter.endpointFx, kEffectValueName) : std::nullopt;
    failures += !Expect(executeResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::Applied &&
        executeCaptured && executeStore.durableIntentObserved && executeStore.applyCalls == 1 &&
        executeStore.verifyCalls == 1 && executeFinalValue.has_value() &&
        executeFinalValue->data == std::vector<std::uint8_t>({0x30, 0x40}) &&
        executeJournal.phase == ApoInstallJournalPhase::AppliedPendingValidation,
        "the executor durably records intent before one write and confirms readback");

    ApoInstallJournal restoreExecutionJournal;
    JournalFiles restoreExecutionFiles;
    const bool restoreExecutionPrepared = executeCaptured &&
        meeting_audio::BuildApoInstallRestoreJournal(executeJournal, executeAfter,
            L"{DDDDDDDD-1111-2222-3333-444444444444}",
            &restoreExecutionJournal, &error) &&
        SaveApoInstallJournal(restoreExecutionFiles.Path(),
            restoreExecutionJournal, &error);
    FakeJournalDeviceStore restoreExecutionStore(executeAfter);
    const auto restoreExecutionResult = restoreExecutionPrepared
        ? meeting_audio::ExecuteNextApoInstallJournalOperation(
            restoreExecutionFiles.Path(), &restoreExecutionJournal,
            restoreExecutionStore)
        : meeting_audio::ApoInstallJournalExecutionResult{};
    meeting_audio::ApoInstallJournalDeviceSnapshot restoreExecutionAfter;
    const bool restoreExecutionCaptured = restoreExecutionStore.Capture(
        &restoreExecutionAfter, &error);
    const auto restoredValue = restoreExecutionCaptured
        ? FindValue(restoreExecutionAfter.endpointFx, kEffectValueName)
        : std::nullopt;
    failures += !Expect(restoreExecutionPrepared &&
        restoreExecutionResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::Applied &&
        restoreExecutionStore.verifyCalls == 0 && restoreExecutionStore.applyCalls == 1 &&
        restoreExecutionCaptured && restoredValue.has_value() &&
        restoredValue->data == std::vector<std::uint8_t>({0x10, 0x20}) &&
        restoreExecutionJournal.phase == ApoInstallJournalPhase::Restored,
        "restore execution compare-writes the saved value without requiring the package");

    auto retryJournal = MakeJournal();
    const auto retryDevice = MakeDeviceSnapshot(retryJournal.originalFx);
    JournalFiles retryFiles;
    failures += !Expect(SaveApoInstallJournal(retryFiles.Path(), retryJournal, &error) &&
        BeginApoInstallJournalOperation(&retryJournal, 0, retryDevice, &error) &&
        SaveApoInstallJournal(retryFiles.Path(), retryJournal, &error),
        "a simulated crash can leave a durable intent before the write");
    FakeJournalDeviceStore retryStore(retryDevice);
    retryStore.durableIntentPath = retryFiles.Path();
    const auto retryResult = meeting_audio::ExecuteNextApoInstallJournalOperation(
        retryFiles.Path(), &retryJournal, retryStore);
    failures += !Expect(retryResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::Applied &&
        retryStore.applyCalls == 1 && retryStore.durableIntentObserved,
        "restart retries an intent only while the exact before value remains current");

    auto recoveredJournal = MakeJournal();
    const auto recoveredDevice = MakeDeviceSnapshot(recoveredJournal.originalFx);
    JournalFiles recoveredFiles;
    failures += !Expect(SaveApoInstallJournal(recoveredFiles.Path(),
            recoveredJournal, &error) &&
        BeginApoInstallJournalOperation(&recoveredJournal, 0,
            recoveredDevice, &error) &&
        SaveApoInstallJournal(recoveredFiles.Path(), recoveredJournal, &error),
        "a second simulated crash leaves the same durable intent");
    FakeJournalDeviceStore recoveredStore(recoveredDevice);
    recoveredStore.SetCurrentValue(*recoveredJournal.operations[0].desiredValue);
    const auto recoveredResult = meeting_audio::ExecuteNextApoInstallJournalOperation(
        recoveredFiles.Path(), &recoveredJournal, recoveredStore);
    failures += !Expect(recoveredResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::RecoveredApplied &&
        recoveredStore.applyCalls == 0 &&
        recoveredJournal.phase == ApoInstallJournalPhase::AppliedPendingValidation,
        "restart records an already-applied value without repeating the write");

    auto rejectedJournal = MakeJournal();
    JournalFiles rejectedFiles;
    failures += !Expect(SaveApoInstallJournal(rejectedFiles.Path(),
            rejectedJournal, &error),
        "a package rejection case starts from a durable journal");
    FakeJournalDeviceStore rejectedStore(
        MakeDeviceSnapshot(rejectedJournal.originalFx));
    rejectedStore.packageValid = false;
    const auto rejectedResult = meeting_audio::ExecuteNextApoInstallJournalOperation(
        rejectedFiles.Path(), &rejectedJournal, rejectedStore);
    ApoInstallJournal rejectedDurable;
    failures += !Expect(rejectedResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::PackageRejected &&
        rejectedStore.applyCalls == 0 &&
        LoadApoInstallJournal(rejectedFiles.Path(), &rejectedDurable, &error) &&
        rejectedDurable.phase == ApoInstallJournalPhase::Conflict,
        "a rejected package creates a durable conflict and performs no write");

    auto changedValueJournal = MakeJournal();
    JournalFiles changedValueFiles;
    failures += !Expect(SaveApoInstallJournal(changedValueFiles.Path(),
            changedValueJournal, &error),
        "an external edit case starts from a durable journal");
    FakeJournalDeviceStore changedValueStore(
        MakeDeviceSnapshot(changedValueJournal.originalFx));
    changedValueStore.SetCurrentValue(MakeValue(kEffectValueName, {0x77}));
    const auto changedValueResult =
        meeting_audio::ExecuteNextApoInstallJournalOperation(
            changedValueFiles.Path(), &changedValueJournal, changedValueStore);
    ApoInstallJournal changedValueDurable;
    failures += !Expect(changedValueResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::Conflict &&
        changedValueStore.applyCalls == 0 &&
        LoadApoInstallJournal(changedValueFiles.Path(), &changedValueDurable, &error) &&
        changedValueDurable.phase == ApoInstallJournalPhase::Conflict,
        "an external value edit becomes a durable conflict without overwrite");

    auto failedWriteJournal = MakeJournal();
    JournalFiles failedWriteFiles;
    failures += !Expect(SaveApoInstallJournal(failedWriteFiles.Path(),
            failedWriteJournal, &error),
        "a failed write case starts from a durable journal");
    FakeJournalDeviceStore failedWriteStore(
        MakeDeviceSnapshot(failedWriteJournal.originalFx));
    failedWriteStore.allowApply = false;
    const auto failedWriteResult = meeting_audio::ExecuteNextApoInstallJournalOperation(
        failedWriteFiles.Path(), &failedWriteJournal, failedWriteStore);
    ApoInstallJournal failedWriteDurable;
    failures += !Expect(failedWriteResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::PendingRetry &&
        failedWriteStore.applyCalls == 1 && failedWriteJournal.phase ==
            ApoInstallJournalPhase::Applying &&
        failedWriteJournal.operations[0].state ==
            meeting_audio::ApoInstallJournalOperationState::IntentDurable &&
        LoadApoInstallJournal(failedWriteFiles.Path(), &failedWriteDurable, &error) &&
        failedWriteDurable.operations[0].state ==
            meeting_audio::ApoInstallJournalOperationState::IntentDurable,
        "an unsuccessful write retains its durable intent for a safe retry");

    auto missingParentJournal = MakeJournal();
    JournalFiles missingParentFiles;
    const auto missingParentPath = missingParentFiles.Path() + L"\\missing\\journal.bin";
    FakeJournalDeviceStore missingParentStore(
        MakeDeviceSnapshot(missingParentJournal.originalFx));
    const auto persistenceResult =
        meeting_audio::ExecuteNextApoInstallJournalOperation(
            missingParentPath, &missingParentJournal, missingParentStore);
    failures += !Expect(persistenceResult.status ==
            meeting_audio::ApoInstallJournalExecutionStatus::PersistenceFailure &&
        missingParentStore.applyCalls == 0 &&
        missingParentJournal.phase == ApoInstallJournalPhase::Prepared &&
        missingParentJournal.operations[0].state ==
            meeting_audio::ApoInstallJournalOperationState::Planned,
        "a failed intent flush prevents every device mutation");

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
