#include "meeting_audio/apo_pnp_provision_journal.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kEndpointGuid[] = L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kEndpointId[] =
    L"{0.0.0.00000000}.{01234567-89AB-CDEF-0123-456789ABCDEF}";
constexpr wchar_t kParentInstanceId[] = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0662";
constexpr wchar_t kSecondEndpointGuid[] =
    L"{11223344-5566-7788-99AA-BBCCDDEEFF00}";
constexpr wchar_t kThirdEndpointGuid[] =
    L"{A1223344-5566-7788-99AA-BBCCDDEEFF00}";
constexpr wchar_t kOtherParentInstanceId[] =
    L"INTELAUDIO\\FUNC_01&VEN_8086&DEV_1234";

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

meeting_audio::ApoPnpDriverPackageIdentity MakeExtensionPackage() {
    return {
        L"AudioDeviceExtension.inf",
        L"MeetingAudioNormalizerAudioExtension.cat",
        std::wstring(64, L'A'),
        std::wstring(64, L'B'),
    };
}

meeting_audio::ApoPnpDriverPackageIdentity MakeComponentPackage() {
    return {
        L"MeetingAudioNormalizerSystemGainAPO.inf",
        L"MeetingAudioNormalizerSystemGainAPO.cat",
        std::wstring(64, L'C'),
        std::wstring(64, L'D'),
    };
}

meeting_audio::ApoPnpDriverPackageIdentity MakeParentBaseDriverPackage() {
    return {
        L"hdaudio.inf",
        L"hdaudio.cat",
        std::wstring(64, L'E'),
        std::wstring(64, L'F'),
    };
}

meeting_audio::ApoPnpProvisionTarget MakeTarget() {
    meeting_audio::ApoPnpProvisionTarget target;
    target.endpointId = kEndpointId;
    target.endpointGuid = kEndpointGuid;
    target.endpointInstanceId =
        L"SWD\\MMDEVAPI\\{01234567-89AB-CDEF-0123-456789ABCDEF}";
    target.parentInstanceId = kParentInstanceId;
    target.renderEndpoint = true;
    return target;
}

meeting_audio::ApoPnpProvisionTarget MakeTargetFor(
    std::wstring endpointGuid, std::wstring parentInstanceId,
    std::wstring endpointInstanceId) {
    meeting_audio::ApoPnpProvisionTarget target;
    target.endpointGuid = std::move(endpointGuid);
    target.endpointId =
        L"{0.0.0.00000000}." + target.endpointGuid;
    target.endpointInstanceId = std::move(endpointInstanceId);
    target.parentInstanceId = std::move(parentInstanceId);
    target.renderEndpoint = true;
    return target;
}

meeting_audio::ApoEndpointFxSnapshot MakeCleanEndpointFxSnapshot(
    const meeting_audio::ApoPnpProvisionTarget& target) {
    meeting_audio::ApoEndpointFxSnapshot snapshot;
    snapshot.endpointId = target.endpointId;
    snapshot.endpointGuid = target.endpointGuid;
    snapshot.keyExists = true;
    return snapshot;
}

meeting_audio::ApoFxRegistryValue MakeMultiStringValue(
    std::wstring name, std::initializer_list<std::wstring> strings) {
    meeting_audio::ApoFxRegistryValue value;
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

meeting_audio::ApoEndpointFxSnapshot MakeComponentizedEndpointFxSnapshot(
    const meeting_audio::ApoPnpProvisionTarget& target) {
    auto snapshot = MakeCleanEndpointFxSnapshot(target);
    snapshot.values.push_back(MakeMultiStringValue(
        meeting_audio::kCompositeEfxEndpointEffectValueName,
        {L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}",
         L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    return snapshot;
}

meeting_audio::ApoPnpProvisionSnapshot MakeMissingSnapshot() {
    meeting_audio::ApoPnpProvisionSnapshot snapshot;
    snapshot.parentInstanceId = kParentInstanceId;
    snapshot.parentPresent = true;
    snapshot.parentBaseDriverPackage =
        meeting_audio::ApoPnpPackageObservation::ExactTrusted;
    snapshot.observedParentBaseDriverPackage = MakeParentBaseDriverPackage();
    snapshot.extensionPackage = meeting_audio::ApoPnpPackageObservation::Missing;
    snapshot.componentPackage = meeting_audio::ApoPnpPackageObservation::Missing;
    snapshot.component = meeting_audio::ApoPnpComponentObservation::Missing;
    return snapshot;
}

void MarkExtensionTrusted(meeting_audio::ApoPnpProvisionSnapshot* snapshot) {
    snapshot->extensionPackage = meeting_audio::ApoPnpPackageObservation::ExactTrusted;
    snapshot->observedExtensionPackage = MakeExtensionPackage();
}

void MarkComponentPackageTrusted(meeting_audio::ApoPnpProvisionSnapshot* snapshot) {
    snapshot->componentPackage = meeting_audio::ApoPnpPackageObservation::ExactTrusted;
    snapshot->observedComponentPackage = MakeComponentPackage();
}

void MarkExtensionPackageCompatible(meeting_audio::ApoPnpProvisionSnapshot* snapshot) {
    snapshot->extensionPackage = meeting_audio::ApoPnpPackageObservation::Compatible;
    snapshot->observedExtensionPackage = MakeExtensionPackage();
    snapshot->observedExtensionPackage.infSha256[0] = L'F';
    snapshot->observedExtensionPackage.catalogSha256[0] = L'E';
}

void MarkComponentPackageCompatible(meeting_audio::ApoPnpProvisionSnapshot* snapshot) {
    snapshot->componentPackage = meeting_audio::ApoPnpPackageObservation::Compatible;
    snapshot->observedComponentPackage = MakeComponentPackage();
    snapshot->observedComponentPackage.infSha256[0] = L'G';
    snapshot->observedComponentPackage.catalogSha256[0] = L'H';
}

bool MakeJournal(const meeting_audio::ApoPnpProvisionSnapshot& snapshot,
    meeting_audio::ApoEndpointFxSnapshot endpointFx,
    meeting_audio::ApoPnpProvisionJournal* journal) {
    const auto target = MakeTarget();
    return meeting_audio::BuildApoPnpProvisionJournal(
        L"{AAAAAAAA-1111-2222-3333-444444444444}", L"windows-10-x64",
        kParentInstanceId, 19044, MakeExtensionPackage(), MakeComponentPackage(),
        {target}, {std::move(endpointFx)}, snapshot, journal);
}

bool MakeJournal(const meeting_audio::ApoPnpProvisionSnapshot& snapshot,
    meeting_audio::ApoPnpProvisionJournal* journal) {
    const auto target = MakeTarget();
    return MakeJournal(snapshot, MakeCleanEndpointFxSnapshot(target), journal);
}

bool AdvanceToComponentReady(meeting_audio::ApoPnpProvisionJournal* journal,
    meeting_audio::ApoPnpProvisionSnapshot* current) {
    using namespace meeting_audio;
    for (std::size_t index = 0; index < journal->operations.size(); ++index) {
        if (!BeginApoPnpProvisionOperation(journal, index, *current)) return false;
        if (journal->operations[index].kind ==
                ApoPnpProvisionOperationKind::StageExtensionPackage) {
            MarkExtensionTrusted(current);
        } else if (journal->operations[index].kind ==
                ApoPnpProvisionOperationKind::StageComponentPackage) {
            MarkComponentPackageTrusted(current);
        } else {
            current->component = ApoPnpComponentObservation::ExactReady;
        }
        if (!CompleteApoPnpProvisionOperation(journal, index, *current)) return false;
    }
    return journal->phase == ApoPnpProvisionPhase::ComponentReady;
}

class JournalFiles final {
public:
    JournalFiles() {
        const auto root = std::filesystem::temp_directory_path();
        static unsigned int sequence = 0;
        const auto name = L"MeetingAudioNormalizer-PnpJournal-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" +
            std::to_wstring(++sequence) + L".bin";
        path_ = (root / name).wstring();
        corruptPath_ = path_ + L".corrupt";
    }

    ~JournalFiles() {
        std::error_code ignored;
        std::filesystem::remove(std::filesystem::path(path_), ignored);
        ignored.clear();
        std::filesystem::remove(std::filesystem::path(path_ + L".lock"), ignored);
        ignored.clear();
        std::filesystem::remove(std::filesystem::path(corruptPath_), ignored);
    }

    const std::wstring& Path() const noexcept { return path_; }
    const std::wstring& CorruptPath() const noexcept { return corruptPath_; }

private:
    std::wstring path_;
    std::wstring corruptPath_;
};

void WriteU32Le(std::vector<char>* bytes, std::size_t offset,
    std::uint32_t value) {
    for (unsigned int index = 0; index < 4; ++index) {
        (*bytes)[offset + index] = static_cast<char>((value >> (index * 8)) & 0xff);
    }
}

std::uint32_t ComputeCrc32(const std::vector<char>& bytes,
    std::size_t offset) {
    std::uint32_t crc = 0xffffffff;
    for (std::size_t index = offset; index < bytes.size(); ++index) {
        crc ^= static_cast<std::uint8_t>(bytes[index]);
        for (unsigned int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

bool ReadU32Le(const std::vector<char>& bytes, std::size_t* offset,
    std::uint32_t* value) {
    if (offset == nullptr || value == nullptr || *offset > bytes.size() ||
        bytes.size() - *offset < 4) return false;
    *value = 0;
    for (unsigned int index = 0; index < 4; ++index) {
        *value |= static_cast<std::uint32_t>(
            static_cast<std::uint8_t>(bytes[*offset + index])) << (index * 8);
    }
    *offset += 4;
    return true;
}

bool SkipString(const std::vector<char>& bytes, std::size_t* offset) {
    std::uint32_t length = 0;
    if (!ReadU32Le(bytes, offset, &length) || *offset > bytes.size() ||
        static_cast<std::size_t>(length) > (bytes.size() - *offset) / 2) {
        return false;
    }
    *offset += static_cast<std::size_t>(length) * 2;
    return true;
}

bool FindV5OriginalBaselineExtension(const std::vector<char>& bytes,
    std::size_t* extensionOffset) {
    if (extensionOffset == nullptr || bytes.size() < 24) return false;
    std::size_t offset = 20;
    std::uint32_t count = 0;
    offset += 4 + 8;
    if (!SkipString(bytes, &offset) || !SkipString(bytes, &offset) ||
        !SkipString(bytes, &offset)) return false;
    offset += 4;
    for (unsigned int package = 0; package < 3; ++package) {
        for (unsigned int field = 0; field < 4; ++field) {
            if (!SkipString(bytes, &offset)) return false;
        }
    }
    if (!ReadU32Le(bytes, &offset, &count)) return false;
    for (std::uint32_t index = 0; index < count; ++index) {
        for (unsigned int field = 0; field < 4; ++field) {
            if (!SkipString(bytes, &offset)) return false;
        }
        if (offset >= bytes.size()) return false;
        ++offset;
    }
    if (!ReadU32Le(bytes, &offset, &count)) return false;
    for (std::uint32_t snapshot = 0; snapshot < count; ++snapshot) {
        if (!SkipString(bytes, &offset) || !SkipString(bytes, &offset) ||
            offset >= bytes.size()) return false;
        ++offset;
        std::uint32_t valueCount = 0;
        if (!ReadU32Le(bytes, &offset, &valueCount)) return false;
        for (std::uint32_t value = 0; value < valueCount; ++value) {
            if (!SkipString(bytes, &offset)) return false;
            offset += 4;
            std::uint32_t dataSize = 0;
            if (!ReadU32Le(bytes, &offset, &dataSize) || offset > bytes.size() ||
                dataSize > bytes.size() - offset) return false;
            offset += dataSize;
        }
    }
    if (!ReadU32Le(bytes, &offset, &count) || offset > bytes.size() ||
        count > (bytes.size() - offset) / 8) return false;
    offset += static_cast<std::size_t>(count) * 8 + 4;
    if (!SkipString(bytes, &offset) || offset + 4 > bytes.size()) return false;
    *extensionOffset = offset;
    return true;
}

bool MakeLegacyJournalBytes(std::vector<char>* bytes, char version) {
    if (bytes == nullptr || version < '3' || version > '4') return false;
    std::size_t extensionOffset = 0;
    if (!FindV5OriginalBaselineExtension(*bytes, &extensionOffset)) return false;
    bytes->resize(extensionOffset);
    (*bytes)[7] = version;
    WriteU32Le(bytes, 8, static_cast<std::uint32_t>(version - '0'));
    WriteU32Le(bytes, 12, static_cast<std::uint32_t>(bytes->size() - 20));
    WriteU32Le(bytes, 20, static_cast<std::uint32_t>(version - '0'));
    WriteU32Le(bytes, 16, ComputeCrc32(*bytes, 20));
    return true;
}

bool TestLegacyV3JournalMigration() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    JournalFiles files;
    if (!Expect(MakeJournal(current, &journal) &&
            SaveApoPnpProvisionJournal(files.Path(), journal),
            "write a v4 journal for legacy migration fixture")) return false;

    std::ifstream input(std::filesystem::path(files.Path()), std::ios::binary);
    std::vector<char> currentBytes((std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    input.close();
    if (!Expect(currentBytes.size() > 24,
            "migration fixture contains a v5 payload")) return false;
    auto bytes = currentBytes;
    if (!Expect(MakeLegacyJournalBytes(&bytes, '3'),
            "convert the fixture to the v3 layout without the v5 extension")) return false;
    std::ofstream legacyOutput(std::filesystem::path(files.Path()),
        std::ios::binary | std::ios::trunc);
    legacyOutput.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    legacyOutput.close();
    if (!Expect(legacyOutput.good(), "write the v3-format journal fixture")) return false;

    ApoPnpProvisionJournal loaded;
    std::wstring error;
    if (!Expect(LoadApoPnpProvisionJournal(files.Path(), &loaded, &error) &&
            loaded.schemaVersion == 5 &&
            loaded.originalTargets.size() == loaded.targets.size() &&
            loaded.originalEndpointFxBaselines.size() == loaded.targets.size(),
            "legacy v3 journal loads and upgrades in memory with its original baseline")) return false;
    const bool began = BeginApoPnpProvisionOperation(&loaded, 0, current, &error);
    const bool saved = began && SaveApoPnpProvisionJournal(
        files.Path(), loaded, &error);
    if (!saved) std::wcerr << L"Migration save detail: " << error << L'\n';
    if (!Expect(saved,
            "a migrated legacy journal can persist its next v5 revision")) return false;

    std::ifstream migratedInput(std::filesystem::path(files.Path()), std::ios::binary);
    std::vector<char> migrated((std::istreambuf_iterator<char>(migratedInput)),
        std::istreambuf_iterator<char>());
    if (!Expect(migrated.size() > 8 && migrated[7] == '5',
            "saving a migrated journal writes the v5 file identifier")) return false;

    JournalFiles v4Files;
    auto v4Bytes = currentBytes;
    if (!Expect(MakeLegacyJournalBytes(&v4Bytes, '4'),
            "convert the fixture to the v4 layout without the v5 extension")) return false;
    std::ofstream v4Output(std::filesystem::path(v4Files.Path()),
        std::ios::binary | std::ios::trunc);
    v4Output.write(v4Bytes.data(), static_cast<std::streamsize>(v4Bytes.size()));
    v4Output.close();
    ApoPnpProvisionJournal v4Loaded;
    return Expect(v4Output.good() && LoadApoPnpProvisionJournal(
                v4Files.Path(), &v4Loaded, &error) && v4Loaded.schemaVersion == 5 &&
                v4Loaded.originalTargets.size() == v4Loaded.targets.size(),
        "legacy v4 journal loads and upgrades with its available original baseline");
}

bool TestOrderedProvisioningAndCrashRecovery() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal), "build a new Windows 10 journal")) return false;
    if (!Expect(journal.operations.size() == 3 &&
            journal.operations[0].kind == ApoPnpProvisionOperationKind::StageExtensionPackage &&
            journal.operations[1].kind == ApoPnpProvisionOperationKind::StageComponentPackage &&
            journal.operations[2].kind == ApoPnpProvisionOperationKind::InstallParentExtension,
            "journal must use the fixed safe operation order")) return false;

    if (!Expect(PlanApoPnpProvisionRecovery(journal, 0, current).action ==
            ApoPnpProvisionRecoveryAction::Execute,
            "missing extension package should be executable")) return false;
    if (!Expect(BeginApoPnpProvisionOperation(&journal, 0, current),
            "persist intent state for extension staging")) return false;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 0, current).action ==
            ApoPnpProvisionRecoveryAction::RetryAfterCrash,
            "a durable intent with the before-state should be retryable")) return false;

    MarkExtensionTrusted(&current);
    if (!Expect(RecordApoPnpProvisionOperationRecovered(&journal, 0, current),
            "record exact extension package after restart")) return false;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 1, current).action ==
            ApoPnpProvisionRecoveryAction::Execute,
            "component staging waits for the exact extension package")) return false;
    if (!Expect(BeginApoPnpProvisionOperation(&journal, 1, current),
            "persist intent state for component staging")) return false;
    MarkComponentPackageTrusted(&current);
    if (!Expect(CompleteApoPnpProvisionOperation(&journal, 1, current),
            "complete component staging only after fresh exact readback")) return false;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::Execute,
            "parent installation follows both trusted packages")) return false;
    if (!Expect(BeginApoPnpProvisionOperation(&journal, 2, current),
            "persist intent state before parent installation")) return false;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::Conflict,
            "a parent install with no observed change must never be replayed automatically")) {
        return false;
    }
    current.component = ApoPnpComponentObservation::ExactReady;
    if (!Expect(CompleteApoPnpProvisionOperation(&journal, 2, current),
            "parent install completes only after exact component readback")) return false;
    return Expect(journal.phase == ApoPnpProvisionPhase::ComponentReady &&
            ValidateApoPnpProvisionJournal(journal),
        "all operations should leave a valid ComponentReady journal");
}

bool TestCompatibleOlderComponentUpgradeRecovery() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    MarkExtensionPackageCompatible(&current);
    MarkComponentPackageCompatible(&current);
    current.component = ApoPnpComponentObservation::TrustedOlderReady;

    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal),
            "trusted compatible packages and an older ready component should be journalable")) {
        return false;
    }
    if (!Expect(journal.operations[0].state == ApoPnpProvisionOperationState::Applied &&
            journal.operations[1].state == ApoPnpProvisionOperationState::Planned &&
            journal.operations[2].state == ApoPnpProvisionOperationState::Planned,
            "compatible extension is retained while the exact component package is staged")) {
        return false;
    }
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 1, current).action ==
            ApoPnpProvisionRecoveryAction::Execute,
            "a compatible older component package should allow exact package staging")) {
        return false;
    }
    if (!Expect(BeginApoPnpProvisionOperation(&journal, 1, current),
            "component package staging intent should be durable")) {
        return false;
    }
    MarkComponentPackageTrusted(&current);
    if (!Expect(CompleteApoPnpProvisionOperation(&journal, 1, current),
            "exact component package staging should complete while the old component remains bound")) {
        return false;
    }
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::Execute,
            "the older component should be eligible for a targeted instance update")) {
        return false;
    }
    if (!Expect(BeginApoPnpProvisionOperation(&journal, 2, current),
            "targeted component update intent should be durable")) {
        return false;
    }
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::RetryAfterCrash,
            "an interrupted targeted update may retry only while the same older component remains")) {
        return false;
    }
    current.component = ApoPnpComponentObservation::ExactReady;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash,
            "an exact ready component after interruption should be recorded without another update")) {
        return false;
    }
    if (!Expect(RecordApoPnpProvisionOperationRecovered(&journal, 2, current),
            "recovery should record the exact component update")) {
        return false;
    }
    return Expect(journal.phase == ApoPnpProvisionPhase::ComponentReady,
        "compatible package upgrade should reach ComponentReady after exact readback");
}

bool TestMicrosoftInboxFallbackComponentUpgradeRecovery() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    MarkExtensionTrusted(&current);
    MarkComponentPackageTrusted(&current);
    current.component =
        ApoPnpComponentObservation::MicrosoftInboxFallbackReady;
    current.componentInstanceId =
        L"SWD\\DRIVERENUM\\{58CA9A72-4A5A-4A5A-AF0E-47F580A7E729}#SYSTEMGAINAPO&6&2B5D940&0";
    current.componentPublishedInfPath = L"c_swcomponent.inf";

    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal),
            "the exact Windows 10 inbox fallback should enter a durable component update transaction")) {
        return false;
    }
    if (!Expect(journal.operations[0].state == ApoPnpProvisionOperationState::Applied &&
            journal.operations[1].state == ApoPnpProvisionOperationState::Applied &&
            journal.operations[2].state == ApoPnpProvisionOperationState::Planned &&
            PlanApoPnpProvisionRecovery(journal, 2, current).action ==
                ApoPnpProvisionRecoveryAction::Execute,
            "the already trusted packages allow only the targeted component update step")) {
        return false;
    }

    JournalFiles files;
    ApoPnpProvisionJournal loaded;
    std::wstring error;
    if (!Expect(SaveApoPnpProvisionJournal(files.Path(), journal, &error) &&
            LoadApoPnpProvisionJournal(files.Path(), &loaded, &error) &&
            PlanApoPnpProvisionRecovery(loaded, 2, current).action ==
                ApoPnpProvisionRecoveryAction::Execute,
            "a restarted manager can resume from the protected package transaction and fresh fallback observation")) {
        return false;
    }
    if (!Expect(BeginApoPnpProvisionOperation(&loaded, 2, current, &error) &&
            PlanApoPnpProvisionRecovery(loaded, 2, current).action ==
                ApoPnpProvisionRecoveryAction::RetryAfterCrash,
            "the exact-device inbox-to-product update is safely retryable after a durable intent")) {
        return false;
    }

    current.component = ApoPnpComponentObservation::ExactReady;
    current.componentPublishedInfPath = L"oem67.inf";
    if (!Expect(PlanApoPnpProvisionRecovery(loaded, 2, current).action ==
            ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash &&
            RecordApoPnpProvisionOperationRecovered(&loaded, 2, current, &error),
            "an exact product-package readback records the update without reinstalling")) {
        return false;
    }
    if (!Expect(loaded.phase == ApoPnpProvisionPhase::ComponentReady,
            "the verified inbox fallback migration reaches ComponentReady")) {
        return false;
    }

    auto wrongFallback = MakeMissingSnapshot();
    MarkExtensionTrusted(&wrongFallback);
    MarkComponentPackageTrusted(&wrongFallback);
    wrongFallback.component =
        ApoPnpComponentObservation::MicrosoftInboxFallbackReady;
    wrongFallback.componentInstanceId = current.componentInstanceId;
    wrongFallback.componentPublishedInfPath = L"oem999.inf";
    ApoPnpProvisionJournal rejected;
    return Expect(!MakeJournal(wrongFallback, &rejected),
        "a fallback label with a different installed INF is rejected before the journal can authorize migration");
}

bool TestExistingComponentizedEfxReferenceAllowsPackageRefresh() {
    using namespace meeting_audio;
    const auto target = MakeTarget();
    const auto endpointFx = MakeComponentizedEndpointFxSnapshot(target);
    auto current = MakeMissingSnapshot();
    MarkExtensionPackageCompatible(&current);
    MarkComponentPackageCompatible(&current);
    current.component = ApoPnpComponentObservation::TrustedOlderReady;
    current.componentInstanceId =
        L"SWC\\VEN_MAN&CID_SYSTEM_GAIN_APO&5&D0A51B8&0";
    current.componentPublishedInfPath = L"oem26.inf";

    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, endpointFx, &journal),
            "a unique componentized product EFX reference can enter the verified older-component refresh path")) {
        return false;
    }
    if (!Expect(journal.operations[0].state == ApoPnpProvisionOperationState::Applied &&
            journal.operations[1].state == ApoPnpProvisionOperationState::Planned &&
            journal.operations[2].state == ApoPnpProvisionOperationState::Planned,
            "refresh stages only the component package and binds the update to the existing parent")) {
        return false;
    }

    auto missingComponent = MakeMissingSnapshot();
    ApoPnpProvisionJournal rejected;
    if (!Expect(!MakeJournal(missingComponent, endpointFx, &rejected),
            "a componentized EFX reference without a ready PnP component remains blocked")) {
        return false;
    }

    if (!Expect(BeginApoPnpProvisionOperation(&journal, 1, current),
            "component refresh records its package-stage intent")) {
        return false;
    }
    MarkComponentPackageTrusted(&current);
    if (!Expect(CompleteApoPnpProvisionOperation(&journal, 1, current),
            "component refresh records the exact staged package")) {
        return false;
    }
    if (!Expect(BeginApoPnpProvisionOperation(&journal, 2, current),
            "component refresh records the parent-bound update intent")) {
        return false;
    }
    current.component = ApoPnpComponentObservation::ExactReady;
    if (!Expect(CompleteApoPnpProvisionOperation(&journal, 2, current),
            "component refresh reaches exact ready readback")) {
        return false;
    }
    const std::vector<ApoEndpointFxSnapshot> unchangedSnapshots{endpointFx};
    if (!Expect(AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
                journal, unchangedSnapshots),
            "the existing componentized EFX chain is preserved byte-for-byte through PnP refresh")) {
        return false;
    }

    auto classicFx = MakeCleanEndpointFxSnapshot(target);
    classicFx.values.push_back(MakeMultiStringValue(
        kCompositeEfxEndpointEffectValueName,
        {L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}",
         L"{5860E1C5-F95C-4A7A-8EC8-8AEF24F379A1}"}));
    ApoPnpProvisionJournal migrationParent;
    const bool globalBaselineAccepted = MakeJournal(
        current, classicFx, &migrationParent);
    const std::vector<ApoEndpointFxSnapshot> globalBaselineSnapshots{classicFx};
    return Expect(globalBaselineAccepted &&
            migrationParent.phase == ApoPnpProvisionPhase::ComponentReady &&
            std::all_of(migrationParent.operations.begin(),
                migrationParent.operations.end(), [](const auto& operation) {
                    return operation.state == ApoPnpProvisionOperationState::Applied;
                }) &&
            AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
                migrationParent, globalBaselineSnapshots),
        "a ready component parent can durably carry an unchanged ClassicGlobal baseline into the explicit migration workflow");
}

bool TestSnapshotIdentityAndWaitStates() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal), "build journal for snapshot checks")) return false;

    current.extensionPackage = ApoPnpPackageObservation::Unknown;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 0, current).action ==
            ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
            "unknown package status should wait for a fresh snapshot")) return false;

    current = MakeMissingSnapshot();
    current.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_1234&DEV_5678";
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 0, current).action ==
            ApoPnpProvisionRecoveryAction::ParentMismatch,
            "a different audio parent must be rejected")) return false;

    current = MakeMissingSnapshot();
    current.extensionPackage = ApoPnpPackageObservation::ExactTrusted;
    current.observedExtensionPackage = MakeExtensionPackage();
    current.observedExtensionPackage.infSha256[0] = L'F';
    if (!Expect(!MakeJournal(current, &journal),
            "journal creation must reject a trusted but different package hash")) return false;

    current = MakeMissingSnapshot();
    MarkExtensionTrusted(&current);
    MarkComponentPackageTrusted(&current);
    current.component = ApoPnpComponentObservation::ExactNotStarted;
    if (!Expect(MakeJournal(current, &journal),
            "an installed but not-started component may be journaled for observation")) return false;
    return Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::AwaitingDevice,
            "an exact component that has not started should wait for re-enumeration");
}

bool TestParentBaseDriverIdentity() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    MarkExtensionTrusted(&current);
    MarkComponentPackageTrusted(&current);
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal),
            "journal must capture the current parent base driver package")) return false;

    current.parentBaseDriverPackage = ApoPnpPackageObservation::Unknown;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
            "parent installation must wait when its base driver identity is unknown")) return false;

    current.parentBaseDriverPackage = ApoPnpPackageObservation::ExactTrusted;
    current.observedParentBaseDriverPackage.infSha256[0] = L'A';
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 2, current).action ==
            ApoPnpProvisionRecoveryAction::Conflict,
            "parent installation must reject a changed base driver package")) return false;

    current = MakeMissingSnapshot();
    current.parentBaseDriverPackage = ApoPnpPackageObservation::Unknown;
    if (!Expect(!MakeJournal(current, &journal),
            "journal creation must require a trusted current parent base driver")) return false;

    current = MakeMissingSnapshot();
    current.observedParentBaseDriverPackage.infName = L"..\\outside.inf";
    return Expect(!MakeJournal(current, &journal),
        "journal creation must reject path-bearing base driver INF names");
}

bool TestEndpointFxBaselineIsDurableAndCompared() {
    using namespace meeting_audio;
    auto currentPnp = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(currentPnp, &journal),
            "capture the clean endpoint FxProperties baseline before PnP changes")) {
        return false;
    }
    const auto baseline = journal.endpointFxBaselines;
    const std::vector<ApoEndpointFxSnapshot> beforeProvision{baseline.front()};
    if (!Expect(!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
                journal, beforeProvision),
            "baseline comparison must wait until the parent component is ready")) {
        return false;
    }
    if (!Expect(AdvanceToComponentReady(&journal, &currentPnp),
            "advance the fake parent transaction to ComponentReady")) return false;
    if (!Expect(AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
                journal, beforeProvision),
            "unchanged endpoint values must match the persisted pre-install baseline")) {
        return false;
    }

    ApoEndpointFxSnapshot changed = baseline.front();
    changed.values.push_back({L"UnrelatedDriverSetting", REG_BINARY, {0x01}});
    const std::vector<ApoEndpointFxSnapshot> afterProvision{changed};
    if (!Expect(!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
                journal, afterProvision),
            "a parent-driver change to FxProperties must block endpoint installation")) {
        return false;
    }
    const std::vector<ApoEndpointFxSnapshot> missing;
    return Expect(!AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
            journal, missing),
        "an incomplete post-provision endpoint snapshot must block installation");
}

bool TestEndpointRebindAfterPnpReenumeration() {
    using namespace meeting_audio;
    auto currentPnp = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(currentPnp, &journal),
            "build a parent transaction before endpoint re-enumeration")) {
        return false;
    }

    auto reboundTarget = MakeTargetFor(
        L"{9A223344-5566-7788-99AA-BBCCDDEEFF00}",
        kParentInstanceId,
        L"SWD\\MMDEVAPI\\{9A223344-5566-7788-99AA-BBCCDDEEFF00}");
    const std::vector<ApoPnpProvisionTarget> reboundTargets{reboundTarget};
    const std::vector<ApoEndpointFxSnapshot> reboundBaselines{
        MakeCleanEndpointFxSnapshot(reboundTarget)};

    const auto preparedJournal = journal;
    if (!Expect(!RebindApoPnpProvisionJournalTargets(&journal,
                reboundTargets, reboundBaselines),
            "endpoint rebind must wait until the parent component is ready") ||
        !Expect(journal.revision == preparedJournal.revision &&
                journal.targets.front().endpointId ==
                    preparedJournal.targets.front().endpointId,
            "a rejected early rebind must leave the durable journal unchanged")) {
        return false;
    }
    if (!Expect(AdvanceToComponentReady(&journal, &currentPnp),
            "advance the parent transaction before endpoint rebind")) {
        return false;
    }

    const auto originalRevision = journal.revision;
    if (!Expect(RebindApoPnpProvisionJournalTargets(&journal,
                reboundTargets, reboundBaselines),
            "a newly enumerated endpoint under the same parent can be rebound") ||
        !Expect(journal.revision == originalRevision + 1 &&
                journal.targets.front().endpointId == reboundTarget.endpointId &&
                journal.endpointFxBaselines.front().endpointId ==
                    reboundTarget.endpointId &&
                journal.originalTargets.front().endpointId ==
                    preparedJournal.originalTargets.front().endpointId &&
                AreApoEndpointFxSnapshotsEqual(
                    journal.originalEndpointFxBaselines.front(),
                    preparedJournal.originalEndpointFxBaselines.front()),
            "a rebind updates current state while preserving immutable original recovery evidence")) {
        return false;
    }
    if (!Expect(AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
                journal, reboundBaselines),
            "the rebound endpoint baseline must be checked before endpoint journaling")) {
        return false;
    }

    auto changedBaseline = reboundBaselines.front();
    changedBaseline.values.push_back(
        {L"UnrelatedDriverSetting", REG_BINARY, {0x01}});
    const std::vector<ApoEndpointFxSnapshot> changedBaselines{changedBaseline};
    if (!Expect(!RebindApoPnpProvisionJournalTargets(&journal,
                reboundTargets, changedBaselines),
            "an unchanged endpoint identity must not be used to reset its baseline")) {
        return false;
    }

    auto otherParentTarget = reboundTarget;
    otherParentTarget.parentInstanceId = kOtherParentInstanceId;
    const std::vector<ApoPnpProvisionTarget> otherParentTargets{otherParentTarget};
    const std::vector<ApoEndpointFxSnapshot> otherParentBaselines{
        MakeCleanEndpointFxSnapshot(otherParentTarget)};
    return Expect(!RebindApoPnpProvisionJournalTargets(&journal,
            otherParentTargets, otherParentBaselines),
        "endpoint rebind must reject a different audio parent");
}

bool TestConflictAndTargetValidation() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal), "build journal for conflict checks")) return false;
    current.extensionPackage = ApoPnpPackageObservation::Untrusted;
    if (!Expect(PlanApoPnpProvisionRecovery(journal, 0, current).action ==
            ApoPnpProvisionRecoveryAction::Conflict,
            "an untrusted package must stop recovery")) return false;

    current = MakeMissingSnapshot();
    auto target = MakeTarget();
    target.renderEndpoint = false;
    const auto endpointFx = MakeCleanEndpointFxSnapshot(target);
    return Expect(!BuildApoPnpProvisionJournal(
            L"{BBBBBBBB-1111-2222-3333-444444444444}", L"windows-10-x64",
            kParentInstanceId, 19044, MakeExtensionPackage(), MakeComponentPackage(),
            {target}, {endpointFx}, current, &journal),
        "capture targets cannot enter a provisioning journal");
}

bool TestSelectedTargetsGroupByAudioParent() {
    using namespace meeting_audio;
    const auto first = MakeTarget();
    const auto second = MakeTargetFor(kSecondEndpointGuid,
        L"hdaudio\\func_01&ven_10ec&dev_0662",
        L"SWD\\MMDEVAPI\\{11223344-5566-7788-99AA-BBCCDDEEFF00}");
    const auto third = MakeTargetFor(kThirdEndpointGuid,
        kOtherParentInstanceId,
        L"SWD\\MMDEVAPI\\{A1223344-5566-7788-99AA-BBCCDDEEFF00}");

    const std::vector<ApoPnpProvisionTarget> selected{first, second, third};
    std::vector<ApoPnpProvisionTargetGroup> groups;
    std::wstring error;
    if (!Expect(GroupApoPnpProvisionTargets(selected, &groups, &error),
            "group selected Render endpoints by their PnP parent")) return false;
    if (!Expect(groups.size() == 2 &&
            groups[0].targets.size() == 2 && groups[1].targets.size() == 1 &&
            groups[0].parentInstanceId == kParentInstanceId &&
            groups[0].targets[1].endpointGuid == kSecondEndpointGuid &&
            groups[1].parentInstanceId == kOtherParentInstanceId,
            "same-parent endpoints share one transaction group and other parents remain separate")) {
        return false;
    }

    auto captureEndpoint = third;
    captureEndpoint.renderEndpoint = false;
    const std::vector<ApoPnpProvisionTarget> withCapture{first, captureEndpoint};
    if (!Expect(!GroupApoPnpProvisionTargets(withCapture, &groups, &error),
            "capture endpoints must not enter render provisioning groups")) return false;

    auto duplicateEndpoint = second;
    duplicateEndpoint.parentInstanceId = kOtherParentInstanceId;
    const std::vector<ApoPnpProvisionTarget> duplicates{
        first, duplicateEndpoint, second};
    return Expect(!GroupApoPnpProvisionTargets(duplicates, &groups, &error),
        "duplicate endpoint identities must be rejected even across parent groups");
}

bool TestPersistenceChecksumAndRevision() {
    using namespace meeting_audio;
    auto current = MakeMissingSnapshot();
    ApoPnpProvisionJournal journal;
    if (!Expect(MakeJournal(current, &journal), "build journal for persistence tests")) return false;
    JournalFiles files;
    std::wstring error;
    if (!Expect(SaveApoPnpProvisionJournal(files.Path(), journal, &error),
            "save initial PnP journal")) return false;

    ApoPnpProvisionJournal loaded;
    if (!Expect(LoadApoPnpProvisionJournal(files.Path(), &loaded, &error),
            "load saved PnP journal")) return false;
    if (!Expect(loaded.transactionId == journal.transactionId &&
            loaded.extensionPackage.infSha256 == journal.extensionPackage.infSha256 &&
            loaded.parentBaseDriverPackage.infSha256 ==
                journal.parentBaseDriverPackage.infSha256 &&
            loaded.targets.size() == 1 && loaded.operations.size() == 3 &&
            loaded.endpointFxBaselines.size() == 1 &&
            loaded.originalTargets.size() == 1 &&
            loaded.originalEndpointFxBaselines.size() == 1 &&
            AreApoEndpointFxSnapshotsEqual(loaded.endpointFxBaselines.front(),
                journal.endpointFxBaselines.front()) &&
            AreApoEndpointFxSnapshotsEqual(
                loaded.originalEndpointFxBaselines.front(),
                journal.originalEndpointFxBaselines.front()),
            "serialized journal should round-trip current and immutable original FxProperties baselines")) return false;
    if (!Expect(!SaveApoPnpProvisionJournal(files.Path(), journal, &error),
            "same or older revision must not overwrite a journal")) return false;

    std::ifstream input(std::filesystem::path(files.Path()), std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    if (!Expect(bytes.size() > 20, "saved journal should contain a payload")) return false;
    bytes.back() ^= 0x01;
    std::ofstream output(std::filesystem::path(files.CorruptPath()),
        std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!Expect(output.good(), "write a corrupted journal copy")) return false;
    return Expect(!LoadApoPnpProvisionJournal(files.CorruptPath(), &loaded, &error),
        "CRC mismatch must reject a corrupted journal");
}

int RunTests() {
    int failures = 0;
    failures += TestOrderedProvisioningAndCrashRecovery() ? 0 : 1;
    failures += TestCompatibleOlderComponentUpgradeRecovery() ? 0 : 1;
    failures += TestMicrosoftInboxFallbackComponentUpgradeRecovery() ? 0 : 1;
    failures += TestExistingComponentizedEfxReferenceAllowsPackageRefresh() ? 0 : 1;
    failures += TestSnapshotIdentityAndWaitStates() ? 0 : 1;
    failures += TestParentBaseDriverIdentity() ? 0 : 1;
    failures += TestEndpointFxBaselineIsDurableAndCompared() ? 0 : 1;
    failures += TestEndpointRebindAfterPnpReenumeration() ? 0 : 1;
    failures += TestConflictAndTargetValidation() ? 0 : 1;
    failures += TestSelectedTargetsGroupByAudioParent() ? 0 : 1;
    failures += TestPersistenceChecksumAndRevision() ? 0 : 1;
    failures += TestLegacyV3JournalMigration() ? 0 : 1;
    if (failures == 0) std::cout << "All APO PnP provisioning journal tests passed.\n";
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main() {
    return RunTests();
}
