#include "meeting_audio/apo_pnp_provision_journal.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>

namespace meeting_audio {
namespace {

constexpr std::array<std::uint8_t, 8> kFileMagic = {
    'M', 'A', 'N', 'A', 'P', 'N', 'P', '5'};
constexpr std::array<std::uint8_t, 8> kV4FileMagic = {
    'M', 'A', 'N', 'A', 'P', 'N', 'P', '4'};
constexpr std::array<std::uint8_t, 8> kV3FileMagic = {
    'M', 'A', 'N', 'A', 'P', 'N', 'P', '3'};
constexpr std::uint32_t kFileVersion = 5;
constexpr std::uint32_t kV4FileVersion = 4;
constexpr std::uint32_t kV3FileVersion = 3;
constexpr std::uint32_t kOriginalBaselineExtension = 0x3547524f;
constexpr std::size_t kFileHeaderSize = 20;
constexpr std::size_t kMaxJournalSize = 16 * 1024 * 1024;
constexpr std::size_t kMaxStringLength = 32767;
constexpr std::size_t kMaxTargets = 128;
constexpr std::size_t kMaxFxValues = 1024;
constexpr std::size_t kMaxFxValueBytes = 1024 * 1024;

void SetError(std::wstring* errorMessage, const std::wstring& message) {
    if (errorMessage != nullptr) *errorMessage = message;
}

bool ValidString(std::wstring_view value, bool mayBeEmpty = true) {
    return (mayBeEmpty || !value.empty()) && value.size() <= kMaxStringLength &&
        value.find(L'\0') == std::wstring_view::npos;
}

bool SameName(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) return false;
    if (left.empty()) return true;
    if (left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
        right.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool IsSha256(std::wstring_view value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(),
        [](wchar_t character) {
            return (character >= L'0' && character <= L'9') ||
                (character >= L'a' && character <= L'f') ||
                (character >= L'A' && character <= L'F');
        });
}

bool HasValidEndpointGuidIdentity(const ApoPnpProvisionTarget& target) {
    if (!ValidString(target.endpointId, false) ||
        !ValidString(target.endpointGuid, false) ||
        target.endpointId.back() != L'}') {
        return false;
    }
    const std::size_t guidStart = target.endpointId.rfind(L".{");
    if (guidStart == std::wstring::npos) return false;
    const std::wstring guidText = target.endpointId.substr(guidStart + 1);
    GUID parsedGuid{};
    if (FAILED(CLSIDFromString(guidText.c_str(), &parsedGuid))) return false;
    std::array<wchar_t, 40> canonicalGuid{};
    if (StringFromGUID2(parsedGuid, canonicalGuid.data(),
            static_cast<int>(canonicalGuid.size())) == 0) {
        return false;
    }
    return SameName(canonicalGuid.data(), target.endpointGuid);
}

bool ValidProfile(const ApoPnpProvisionJournal& journal) {
    if (SameName(journal.profile, L"windows-10-x64")) {
        return journal.osBuild >= 19041 && journal.osBuild < 22000;
    }
    if (SameName(journal.profile, L"windows-11-x64")) {
        return journal.osBuild >= 22000;
    }
    return false;
}

bool ValidPackage(const ApoPnpDriverPackageIdentity& package,
    std::wstring_view expectedInf, std::wstring_view expectedCatalog) {
    return SameName(package.infName, expectedInf) &&
        SameName(package.catalogName, expectedCatalog) &&
        IsSha256(package.infSha256) && IsSha256(package.catalogSha256);
}

bool HasSimpleExtension(std::wstring_view fileName, std::wstring_view extension) {
    return ValidString(fileName, false) &&
        fileName.find_first_of(L"\\/:") == std::wstring_view::npos &&
        fileName.size() > extension.size() &&
        SameName(fileName.substr(fileName.size() - extension.size()), extension);
}

bool ValidBaseDriverPackage(const ApoPnpDriverPackageIdentity& package) {
    return HasSimpleExtension(package.infName, L".inf") &&
        HasSimpleExtension(package.catalogName, L".cat") &&
        IsSha256(package.infSha256) && IsSha256(package.catalogSha256);
}

bool CanProvisionWithApoEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& snapshot) {
    const auto status = ClassifyApoEndpointFxSnapshot(snapshot).status;
    return CanAppendApoToEndpointEfxChain(status) ||
        CanPreserveExistingApoComponentizedEfxReference(snapshot) ||
        CanPreserveExistingApoClassicGlobalEfxReference(snapshot);
}

bool SamePackageIdentity(const ApoPnpDriverPackageIdentity& left,
    const ApoPnpDriverPackageIdentity& right) {
    return SameName(left.infName, right.infName) &&
        SameName(left.catalogName, right.catalogName) &&
        SameName(left.infSha256, right.infSha256) &&
        SameName(left.catalogSha256, right.catalogSha256);
}

std::size_t FirstIncompleteOperation(const ApoPnpProvisionJournal& journal) {
    const auto found = std::find_if(journal.operations.begin(), journal.operations.end(),
        [](const ApoPnpProvisionOperation& operation) {
            return operation.state != ApoPnpProvisionOperationState::Applied;
        });
    return static_cast<std::size_t>(found - journal.operations.begin());
}

bool IncrementRevision(ApoPnpProvisionJournal* journal,
    std::wstring* errorMessage) {
    if (journal->revision == (std::numeric_limits<std::uint64_t>::max)()) {
        SetError(errorMessage, L"PnP 事务日志版本号已耗尽");
        return false;
    }
    ++journal->revision;
    return true;
}

class ByteWriter {
public:
    void PutU8(std::uint8_t value) { bytes_.push_back(value); }

    void PutU32(std::uint32_t value) {
        for (unsigned int shift = 0; shift != 32; shift += 8) {
            bytes_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xff));
        }
    }

    void PutU64(std::uint64_t value) {
        for (unsigned int shift = 0; shift != 64; shift += 8) {
            bytes_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xff));
        }
    }

    bool PutString(std::wstring_view value) {
        static_assert(sizeof(wchar_t) == sizeof(std::uint16_t));
        if (!ValidString(value) ||
            value.size() > (std::numeric_limits<std::uint32_t>::max)()) {
            return false;
        }
        PutU32(static_cast<std::uint32_t>(value.size()));
        for (const wchar_t character : value) {
            const auto value16 = static_cast<std::uint16_t>(character);
            bytes_.push_back(static_cast<std::uint8_t>(value16 & 0xff));
            bytes_.push_back(static_cast<std::uint8_t>((value16 >> 8) & 0xff));
        }
        return bytes_.size() <= kMaxJournalSize;
    }

    bool PutBlob(std::span<const std::uint8_t> value) {
        if (value.size() > kMaxFxValueBytes ||
            value.size() > (std::numeric_limits<std::uint32_t>::max)() ||
            bytes_.size() > kMaxJournalSize - value.size() - sizeof(std::uint32_t)) {
            return false;
        }
        PutU32(static_cast<std::uint32_t>(value.size()));
        bytes_.insert(bytes_.end(), value.begin(), value.end());
        return true;
    }

    const std::vector<std::uint8_t>& Bytes() const noexcept { return bytes_; }
    std::vector<std::uint8_t> TakeBytes() noexcept { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

class ByteReader {
public:
    ByteReader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    bool GetU8(std::uint8_t* value) {
        if (value == nullptr || remaining() < 1) return false;
        *value = data_[offset_++];
        return true;
    }

    bool GetU32(std::uint32_t* value) {
        if (value == nullptr || remaining() < 4) return false;
        *value = 0;
        for (unsigned int index = 0; index < 4; ++index) {
            *value |= static_cast<std::uint32_t>(data_[offset_ + index]) << (index * 8);
        }
        offset_ += 4;
        return true;
    }

    bool GetU64(std::uint64_t* value) {
        if (value == nullptr || remaining() < 8) return false;
        *value = 0;
        for (unsigned int index = 0; index < 8; ++index) {
            *value |= static_cast<std::uint64_t>(data_[offset_ + index]) << (index * 8);
        }
        offset_ += 8;
        return true;
    }

    bool GetString(std::wstring* value) {
        if (value == nullptr) return false;
        std::uint32_t length = 0;
        if (!GetU32(&length) || length > kMaxStringLength ||
            static_cast<std::size_t>(length) > remaining() / 2) {
            return false;
        }
        std::wstring decoded;
        decoded.reserve(length);
        for (std::uint32_t index = 0; index < length; ++index) {
            const std::uint16_t character =
                static_cast<std::uint16_t>(data_[offset_]) |
                static_cast<std::uint16_t>(data_[offset_ + 1] << 8);
            offset_ += 2;
            if (character == 0) return false;
            decoded.push_back(static_cast<wchar_t>(character));
        }
        *value = std::move(decoded);
        return true;
    }

    bool GetBlob(std::vector<std::uint8_t>* value) {
        if (value == nullptr) return false;
        std::uint32_t length = 0;
        if (!GetU32(&length) || length > kMaxFxValueBytes ||
            static_cast<std::size_t>(length) > remaining()) {
            return false;
        }
        value->assign(data_ + offset_, data_ + offset_ + length);
        offset_ += length;
        return true;
    }

    std::size_t remaining() const noexcept { return size_ - offset_; }
    bool AtEnd() const noexcept { return offset_ == size_; }

private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t offset_ = 0;
};

std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffff;
    for (std::size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (unsigned int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

bool SerializePackage(ByteWriter* writer, const ApoPnpDriverPackageIdentity& package) {
    return writer->PutString(package.infName) &&
        writer->PutString(package.catalogName) &&
        writer->PutString(package.infSha256) &&
        writer->PutString(package.catalogSha256);
}

bool DeserializePackage(ByteReader* reader, ApoPnpDriverPackageIdentity* package) {
    return reader->GetString(&package->infName) &&
        reader->GetString(&package->catalogName) &&
        reader->GetString(&package->infSha256) &&
        reader->GetString(&package->catalogSha256);
}

bool SerializeFxSnapshot(ByteWriter* writer,
    const ApoEndpointFxSnapshot& snapshot) {
    if (writer == nullptr || snapshot.values.size() > kMaxFxValues ||
        !writer->PutString(snapshot.endpointId) ||
        !writer->PutString(snapshot.endpointGuid)) {
        return false;
    }
    writer->PutU8(snapshot.keyExists ? 1 : 0);
    writer->PutU32(static_cast<std::uint32_t>(snapshot.values.size()));
    for (const auto& value : snapshot.values) {
        if (!writer->PutString(value.name)) return false;
        writer->PutU32(value.type);
        if (!writer->PutBlob(value.data)) return false;
    }
    return true;
}

bool DeserializeFxSnapshot(ByteReader* reader,
    ApoEndpointFxSnapshot* snapshot) {
    if (reader == nullptr || snapshot == nullptr) return false;
    std::uint8_t keyExists = 0;
    std::uint32_t valueCount = 0;
    if (!reader->GetString(&snapshot->endpointId) ||
        !reader->GetString(&snapshot->endpointGuid) ||
        !reader->GetU8(&keyExists) || keyExists > 1 ||
        !reader->GetU32(&valueCount) || valueCount > kMaxFxValues) {
        return false;
    }
    snapshot->keyExists = keyExists != 0;
    snapshot->values.reserve(valueCount);
    for (std::uint32_t index = 0; index < valueCount; ++index) {
        ApoFxRegistryValue value;
        std::uint32_t valueType = 0;
        if (!reader->GetString(&value.name) ||
            !reader->GetU32(&valueType) ||
            !reader->GetBlob(&value.data)) {
            return false;
        }
        value.type = static_cast<DWORD>(valueType);
        snapshot->values.push_back(std::move(value));
    }
    return true;
}

bool SerializePayload(const ApoPnpProvisionJournal& journal,
    std::vector<std::uint8_t>* payload) {
    if (payload == nullptr || journal.targets.size() > kMaxTargets ||
        journal.originalTargets.size() > kMaxTargets ||
        journal.operations.size() > 3) {
        return false;
    }
    ByteWriter writer;
    writer.PutU32(journal.schemaVersion);
    writer.PutU64(journal.revision);
    if (!writer.PutString(journal.transactionId) ||
        !writer.PutString(journal.profile) ||
        !writer.PutString(journal.parentInstanceId)) {
        return false;
    }
    writer.PutU32(journal.osBuild);
    if (!SerializePackage(&writer, journal.parentBaseDriverPackage) ||
        !SerializePackage(&writer, journal.extensionPackage) ||
        !SerializePackage(&writer, journal.componentPackage)) {
        return false;
    }
    writer.PutU32(static_cast<std::uint32_t>(journal.targets.size()));
    for (const auto& target : journal.targets) {
        if (!writer.PutString(target.endpointId) ||
            !writer.PutString(target.endpointGuid) ||
            !writer.PutString(target.endpointInstanceId) ||
            !writer.PutString(target.parentInstanceId)) {
            return false;
        }
        writer.PutU8(target.renderEndpoint ? 1 : 0);
    }
    writer.PutU32(static_cast<std::uint32_t>(journal.endpointFxBaselines.size()));
    for (const auto& baseline : journal.endpointFxBaselines) {
        if (!SerializeFxSnapshot(&writer, baseline)) return false;
    }
    writer.PutU32(static_cast<std::uint32_t>(journal.operations.size()));
    for (const auto& operation : journal.operations) {
        writer.PutU32(static_cast<std::uint32_t>(operation.kind));
        writer.PutU32(static_cast<std::uint32_t>(operation.state));
    }
    writer.PutU32(static_cast<std::uint32_t>(journal.phase));
    if (!writer.PutString(journal.lastError) ||
        writer.Bytes().size() > kMaxJournalSize) {
        return false;
    }
    writer.PutU32(kOriginalBaselineExtension);
    writer.PutU32(static_cast<std::uint32_t>(journal.originalTargets.size()));
    for (const auto& target : journal.originalTargets) {
        if (!writer.PutString(target.endpointId) ||
            !writer.PutString(target.endpointGuid) ||
            !writer.PutString(target.endpointInstanceId) ||
            !writer.PutString(target.parentInstanceId)) {
            return false;
        }
        writer.PutU8(target.renderEndpoint ? 1 : 0);
    }
    writer.PutU32(static_cast<std::uint32_t>(
        journal.originalEndpointFxBaselines.size()));
    for (const auto& baseline : journal.originalEndpointFxBaselines) {
        if (!SerializeFxSnapshot(&writer, baseline)) return false;
    }
    if (writer.Bytes().size() > kMaxJournalSize) return false;
    *payload = writer.TakeBytes();
    return true;
}

bool DeserializePayload(const std::uint8_t* data, std::size_t size,
    ApoPnpProvisionJournal* journal) {
    if (journal == nullptr) return false;
    ByteReader reader(data, size);
    ApoPnpProvisionJournal decoded;
    std::uint32_t targetCount = 0;
    std::uint32_t baselineCount = 0;
    std::uint32_t operationCount = 0;
    std::uint32_t phase = 0;
    if (!reader.GetU32(&decoded.schemaVersion) ||
        !reader.GetU64(&decoded.revision) ||
        !reader.GetString(&decoded.transactionId) ||
        !reader.GetString(&decoded.profile) ||
        !reader.GetString(&decoded.parentInstanceId) ||
        !reader.GetU32(&decoded.osBuild) ||
        !DeserializePackage(&reader, &decoded.parentBaseDriverPackage) ||
        !DeserializePackage(&reader, &decoded.extensionPackage) ||
        !DeserializePackage(&reader, &decoded.componentPackage) ||
        !reader.GetU32(&targetCount) || targetCount == 0 || targetCount > kMaxTargets) {
        return false;
    }
    decoded.targets.reserve(targetCount);
    for (std::uint32_t index = 0; index < targetCount; ++index) {
        ApoPnpProvisionTarget target;
        std::uint8_t renderEndpoint = 0;
        if (!reader.GetString(&target.endpointId) ||
            !reader.GetString(&target.endpointGuid) ||
            !reader.GetString(&target.endpointInstanceId) ||
            !reader.GetString(&target.parentInstanceId) ||
            !reader.GetU8(&renderEndpoint) || renderEndpoint > 1) {
            return false;
        }
        target.renderEndpoint = renderEndpoint != 0;
        decoded.targets.push_back(std::move(target));
    }
    if (!reader.GetU32(&baselineCount) || baselineCount != targetCount) return false;
    decoded.endpointFxBaselines.reserve(baselineCount);
    for (std::uint32_t index = 0; index < baselineCount; ++index) {
        ApoEndpointFxSnapshot baseline;
        if (!DeserializeFxSnapshot(&reader, &baseline)) return false;
        decoded.endpointFxBaselines.push_back(std::move(baseline));
    }
    if (!reader.GetU32(&operationCount) || operationCount > 3) return false;
    decoded.operations.reserve(operationCount);
    for (std::uint32_t index = 0; index < operationCount; ++index) {
        ApoPnpProvisionOperation operation;
        std::uint32_t kind = 0;
        std::uint32_t state = 0;
        if (!reader.GetU32(&kind) || !reader.GetU32(&state)) return false;
        operation.kind = static_cast<ApoPnpProvisionOperationKind>(kind);
        operation.state = static_cast<ApoPnpProvisionOperationState>(state);
        decoded.operations.push_back(operation);
    }
    if (!reader.GetU32(&phase) || !reader.GetString(&decoded.lastError)) {
        return false;
    }
    decoded.phase = static_cast<ApoPnpProvisionPhase>(phase);
    if (!reader.AtEnd()) {
        std::uint32_t extensionMarker = 0;
        std::uint32_t originalTargetCount = 0;
        std::uint32_t originalBaselineCount = 0;
        if (!reader.GetU32(&extensionMarker) ||
            extensionMarker != kOriginalBaselineExtension ||
            !reader.GetU32(&originalTargetCount) || originalTargetCount == 0 ||
            originalTargetCount > kMaxTargets) {
            return false;
        }
        decoded.originalTargets.reserve(originalTargetCount);
        for (std::uint32_t index = 0; index < originalTargetCount; ++index) {
            ApoPnpProvisionTarget target;
            std::uint8_t renderEndpoint = 0;
            if (!reader.GetString(&target.endpointId) ||
                !reader.GetString(&target.endpointGuid) ||
                !reader.GetString(&target.endpointInstanceId) ||
                !reader.GetString(&target.parentInstanceId) ||
                !reader.GetU8(&renderEndpoint) || renderEndpoint > 1) {
                return false;
            }
            target.renderEndpoint = renderEndpoint != 0;
            decoded.originalTargets.push_back(std::move(target));
        }
        if (!reader.GetU32(&originalBaselineCount) ||
            originalBaselineCount != originalTargetCount) {
            return false;
        }
        decoded.originalEndpointFxBaselines.reserve(originalBaselineCount);
        for (std::uint32_t index = 0; index < originalBaselineCount; ++index) {
            ApoEndpointFxSnapshot baseline;
            if (!DeserializeFxSnapshot(&reader, &baseline)) return false;
            decoded.originalEndpointFxBaselines.push_back(std::move(baseline));
        }
        if (!reader.AtEnd()) return false;
    } else {
        // v3/v4 journals did not carry a distinct immutable baseline. Preserve
        // the evidence present in those files as the original state on upgrade.
        decoded.originalTargets = decoded.targets;
        decoded.originalEndpointFxBaselines = decoded.endpointFxBaselines;
    }
    *journal = std::move(decoded);
    return true;
}

std::wstring Win32ErrorText(DWORD error) {
    return L"Win32 error " + std::to_wstring(error);
}

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
    ~ScopedHandle() {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) CloseHandle(handle_);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    HANDLE Get() const noexcept { return handle_; }
    HANDLE Release() noexcept {
        const HANDLE result = handle_;
        handle_ = INVALID_HANDLE_VALUE;
        return result;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

bool ReadExact(HANDLE file, std::uint8_t* data, std::size_t size) {
    std::size_t offset = 0;
    while (offset < size) {
        const DWORD requested = static_cast<DWORD>((std::min)(
            size - offset, static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD read = 0;
        if (!ReadFile(file, data + offset, requested, &read, nullptr) || read == 0) {
            return false;
        }
        offset += read;
    }
    return true;
}

bool WriteExact(HANDLE file, const std::uint8_t* data, std::size_t size) {
    std::size_t offset = 0;
    while (offset < size) {
        const DWORD requested = static_cast<DWORD>((std::min)(
            size - offset, static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD written = 0;
        if (!WriteFile(file, data + offset, requested, &written, nullptr) || written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}

}  // namespace

bool ValidateApoPnpProvisionJournal(const ApoPnpProvisionJournal& journal,
    std::wstring* errorMessage) {
    const auto fail = [errorMessage](const wchar_t* message) {
        SetError(errorMessage, message);
        return false;
    };
    if ((journal.schemaVersion < 3 || journal.schemaVersion > 5) ||
        journal.revision == 0 ||
        !ValidString(journal.transactionId, false) ||
        !ValidString(journal.profile, false) ||
        !ValidString(journal.parentInstanceId, false) ||
        !ValidString(journal.lastError) || !ValidProfile(journal) ||
        !ValidBaseDriverPackage(journal.parentBaseDriverPackage) ||
        !ValidPackage(journal.extensionPackage,
            L"AudioDeviceExtension.inf", L"MeetingAudioNormalizerAudioExtension.cat") ||
        !ValidPackage(journal.componentPackage,
            L"MeetingAudioNormalizerSystemGainAPO.inf",
            L"MeetingAudioNormalizerSystemGainAPO.cat") ||
        journal.targets.empty() || journal.targets.size() > kMaxTargets ||
        journal.endpointFxBaselines.size() != journal.targets.size() ||
        journal.originalTargets.size() != journal.targets.size() ||
        journal.originalEndpointFxBaselines.size() != journal.originalTargets.size() ||
        journal.operations.size() != 3) {
        return fail(L"PnP 事务日志身份、操作系统、软件包或边界字段无效");
    }

    for (std::size_t index = 0; index < journal.targets.size(); ++index) {
        const auto& target = journal.targets[index];
        const auto& baseline = journal.endpointFxBaselines[index];
        if (!HasValidEndpointGuidIdentity(target) ||
            !ValidString(target.endpointInstanceId, false) ||
            !ValidString(target.parentInstanceId, false) || !target.renderEndpoint ||
            !SameName(target.parentInstanceId, journal.parentInstanceId)) {
            return fail(L"PnP 事务日志包含无效或不属于所选父设备的 Render 端点");
        }
        if (!SameName(baseline.endpointId, target.endpointId) ||
            !SameName(baseline.endpointGuid, target.endpointGuid)) {
            return fail(L"PnP 事务日志中的 FxProperties 基线没有绑定到对应端点");
        }
        if (baseline.values.size() > kMaxFxValues ||
            std::any_of(baseline.values.begin(), baseline.values.end(),
                [](const ApoFxRegistryValue& value) {
                    return !ValidString(value.name, false) ||
                        value.data.size() > kMaxFxValueBytes;
                }) ||
            !CanProvisionWithApoEndpointFxSnapshot(baseline)) {
            return fail(L"PnP 事务日志中的安装前 FxProperties 基线无效或不能安全扩展");
        }
        for (std::size_t prior = 0; prior < index; ++prior) {
            const auto& previous = journal.targets[prior];
            if (SameName(previous.endpointId, target.endpointId) ||
                SameName(previous.endpointGuid, target.endpointGuid) ||
                SameName(previous.endpointInstanceId, target.endpointInstanceId)) {
                return fail(L"PnP 事务日志包含重复端点");
            }
        }
    }

    for (std::size_t index = 0; index < journal.originalTargets.size(); ++index) {
        const auto& target = journal.originalTargets[index];
        const auto& baseline = journal.originalEndpointFxBaselines[index];
        if (!HasValidEndpointGuidIdentity(target) ||
            !ValidString(target.endpointInstanceId, false) ||
            !ValidString(target.parentInstanceId, false) || !target.renderEndpoint ||
            !SameName(target.parentInstanceId, journal.parentInstanceId) ||
            !SameName(baseline.endpointId, target.endpointId) ||
            !SameName(baseline.endpointGuid, target.endpointGuid) ||
            baseline.values.size() > kMaxFxValues ||
            std::any_of(baseline.values.begin(), baseline.values.end(),
                [](const ApoFxRegistryValue& value) {
                    return !ValidString(value.name, false) ||
                        value.data.size() > kMaxFxValueBytes;
                }) ||
            !CanProvisionWithApoEndpointFxSnapshot(baseline)) {
            return fail(L"PnP 事务日志中的不可变原始端点或 FxProperties 基线无效");
        }
        for (std::size_t prior = 0; prior < index; ++prior) {
            const auto& previous = journal.originalTargets[prior];
            if (SameName(previous.endpointId, target.endpointId) ||
                SameName(previous.endpointGuid, target.endpointGuid) ||
                SameName(previous.endpointInstanceId, target.endpointInstanceId)) {
                return fail(L"PnP 事务日志包含重复的不可变原始端点");
            }
        }
    }

    constexpr std::array<ApoPnpProvisionOperationKind, 3> expectedKinds = {
        ApoPnpProvisionOperationKind::StageExtensionPackage,
        ApoPnpProvisionOperationKind::StageComponentPackage,
        ApoPnpProvisionOperationKind::InstallParentExtension};
    std::size_t intentCount = 0;
    std::size_t conflictCount = 0;
    bool sawIncomplete = false;
    for (std::size_t index = 0; index < journal.operations.size(); ++index) {
        const auto& operation = journal.operations[index];
        if (operation.kind != expectedKinds[index] ||
            static_cast<std::uint32_t>(operation.state) >
                static_cast<std::uint32_t>(ApoPnpProvisionOperationState::AwaitingReboot) ||
            (journal.schemaVersion < 4 &&
                operation.state == ApoPnpProvisionOperationState::AwaitingReboot)) {
            return fail(L"PnP 事务日志的固定操作顺序或操作状态无效");
        }
        if (operation.state == ApoPnpProvisionOperationState::Applied) {
            if (sawIncomplete) return fail(L"PnP 事务日志越过未完成操作");
        } else {
            sawIncomplete = true;
        }
        if (operation.state == ApoPnpProvisionOperationState::IntentDurable) {
            ++intentCount;
            if (index != FirstIncompleteOperation(journal)) {
                return fail(L"持久化意图必须属于第一条未完成操作");
            }
        }
        if (operation.state == ApoPnpProvisionOperationState::Conflict) {
            ++conflictCount;
            if (index != FirstIncompleteOperation(journal)) {
                return fail(L"冲突必须属于第一条未完成操作");
            }
        }
        if (operation.state == ApoPnpProvisionOperationState::AwaitingReboot &&
            (index != FirstIncompleteOperation(journal) ||
                operation.kind != ApoPnpProvisionOperationKind::InstallParentExtension)) {
            return fail(L"等待重启状态只能属于第一条父设备 Extension 安装操作");
        }
    }
    if (intentCount > 1 || conflictCount > 1) {
        return fail(L"PnP 事务日志包含多个活动意图或冲突");
    }
    switch (journal.phase) {
    case ApoPnpProvisionPhase::Prepared:
        if (intentCount != 0 || conflictCount != 0 ||
            !journal.lastError.empty() || FirstIncompleteOperation(journal) ==
                journal.operations.size() ||
            std::any_of(journal.operations.begin(), journal.operations.end(),
                [](const ApoPnpProvisionOperation& operation) {
                    return operation.state == ApoPnpProvisionOperationState::AwaitingReboot;
                })) {
            return fail(L"Prepared 阶段包含活动意图或冲突记录");
        }
        break;
    case ApoPnpProvisionPhase::Applying:
        if (conflictCount != 0 || FirstIncompleteOperation(journal) ==
                journal.operations.size() || !journal.lastError.empty()) {
            return fail(L"Applying 阶段状态不一致");
        }
        break;
    case ApoPnpProvisionPhase::ComponentReady:
        if (FirstIncompleteOperation(journal) != journal.operations.size() ||
            intentCount != 0 || conflictCount != 0 || !journal.lastError.empty()) {
            return fail(L"ComponentReady 阶段仍有未完成操作");
        }
        break;
    case ApoPnpProvisionPhase::Conflict:
        if (conflictCount != 1 || intentCount != 0 || journal.lastError.empty()) {
            return fail(L"Conflict 阶段必须记录一条冲突操作和原因");
        }
        break;
    default:
        return fail(L"PnP 事务日志阶段值无效");
    }
    return true;
}

bool GroupApoPnpProvisionTargets(
    std::span<const ApoPnpProvisionTarget> targets,
    std::vector<ApoPnpProvisionTargetGroup>* groups,
    std::wstring* errorMessage) {
    const auto fail = [errorMessage](const wchar_t* message) {
        SetError(errorMessage, message);
        return false;
    };
    if (groups == nullptr || targets.empty() || targets.size() > kMaxTargets) {
        return fail(L"设备分组需要有效输出和 1 到 128 个目标端点");
    }

    std::vector<ApoPnpProvisionTargetGroup> candidate;
    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto& target = targets[index];
        if (!HasValidEndpointGuidIdentity(target) ||
            !ValidString(target.endpointInstanceId, false) ||
            !ValidString(target.parentInstanceId, false) ||
            !target.renderEndpoint) {
            return fail(L"只能分组身份完整、具有父设备的 Render 端点");
        }
        for (std::size_t prior = 0; prior < index; ++prior) {
            const auto& previous = targets[prior];
            if (SameName(previous.endpointId, target.endpointId) ||
                SameName(previous.endpointGuid, target.endpointGuid) ||
                SameName(previous.endpointInstanceId, target.endpointInstanceId)) {
                return fail(L"选择列表包含重复播放端点");
            }
        }

        auto group = std::find_if(candidate.begin(), candidate.end(),
            [&target](const ApoPnpProvisionTargetGroup& value) {
                return SameName(value.parentInstanceId, target.parentInstanceId);
            });
        if (group == candidate.end()) {
            candidate.push_back({target.parentInstanceId, {}});
            group = std::prev(candidate.end());
        }
        group->targets.push_back(target);
    }

    *groups = std::move(candidate);
    if (errorMessage != nullptr) errorMessage->clear();
    return true;
}

bool BuildApoPnpProvisionJournal(std::wstring transactionId,
    std::wstring profile, std::wstring parentInstanceId, std::uint32_t osBuild,
    ApoPnpDriverPackageIdentity extensionPackage,
    ApoPnpDriverPackageIdentity componentPackage,
    std::vector<ApoPnpProvisionTarget> targets,
    std::vector<ApoEndpointFxSnapshot> endpointFxBaselines,
    const ApoPnpProvisionSnapshot& current, ApoPnpProvisionJournal* journal,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    const auto fail = [errorMessage](const wchar_t* message) {
        SetError(errorMessage, message);
        return false;
    };
    if (journal == nullptr) return fail(L"PnP 事务日志输出为空");
    ApoPnpProvisionJournal candidate;
    candidate.transactionId = std::move(transactionId);
    candidate.profile = std::move(profile);
    candidate.parentInstanceId = std::move(parentInstanceId);
    candidate.osBuild = osBuild;
    if (current.parentBaseDriverPackage != ApoPnpPackageObservation::ExactTrusted ||
        !ValidBaseDriverPackage(current.observedParentBaseDriverPackage)) {
        return fail(L"创建 PnP 事务前必须核实所选父设备当前基础驱动包及其签名身份");
    }
    candidate.parentBaseDriverPackage = current.observedParentBaseDriverPackage;
    candidate.extensionPackage = std::move(extensionPackage);
    candidate.componentPackage = std::move(componentPackage);
    candidate.targets = std::move(targets);
    candidate.endpointFxBaselines = std::move(endpointFxBaselines);
    candidate.originalTargets = candidate.targets;
    candidate.originalEndpointFxBaselines = candidate.endpointFxBaselines;
    if (!ValidString(current.parentInstanceId, false) || !current.parentPresent ||
        !SameName(candidate.parentInstanceId, current.parentInstanceId)) {
        return fail(L"创建 PnP 事务前必须重新确认选中父设备存在且身份匹配");
    }
    if (current.extensionPackage != ApoPnpPackageObservation::Missing &&
        current.extensionPackage != ApoPnpPackageObservation::ExactTrusted &&
        current.extensionPackage != ApoPnpPackageObservation::Compatible) {
        switch (current.extensionPackage) {
        case ApoPnpPackageObservation::Unknown:
            return fail(L"Extension 包状态无法读取；请先检查 Driver Store 枚举错误和系统权限");
        case ApoPnpPackageObservation::Untrusted:
            return fail(L"Driver Store 中发现同名 Extension INF，但其目录签名或包信任校验失败");
        case ApoPnpPackageObservation::Different:
            return fail(L"Driver Store 中发现可信 Extension 包，但 INF/CAT 哈希与本次目标包不同");
        default:
            return fail(L"Extension 包观测状态无效");
        }
    }
    if (current.componentPackage != ApoPnpPackageObservation::Missing &&
        current.componentPackage != ApoPnpPackageObservation::ExactTrusted &&
        current.componentPackage != ApoPnpPackageObservation::Compatible) {
        switch (current.componentPackage) {
        case ApoPnpPackageObservation::Unknown:
            return fail(L"APO 组件包状态无法读取；请先检查 Driver Store 枚举错误和系统权限");
        case ApoPnpPackageObservation::Untrusted:
            return fail(L"Driver Store 中发现同名 APO 组件 INF，但其目录签名或包信任校验失败");
        case ApoPnpPackageObservation::Different:
            return fail(L"Driver Store 中发现可信 APO 组件包，但 INF/CAT 哈希与本次目标包不同");
        default:
            return fail(L"APO 组件包观测状态无效");
        }
    }
    if ((current.extensionPackage == ApoPnpPackageObservation::ExactTrusted &&
            !SamePackageIdentity(current.observedExtensionPackage,
                candidate.extensionPackage)) ||
        (current.componentPackage == ApoPnpPackageObservation::ExactTrusted &&
            !SamePackageIdentity(current.observedComponentPackage,
                candidate.componentPackage))) {
        return fail(L"Driver Store 中的可信包身份与事务记录的 INF/CAT 哈希不一致");
    }
    if (current.component != ApoPnpComponentObservation::Missing &&
        current.component != ApoPnpComponentObservation::ExactNotStarted &&
        current.component != ApoPnpComponentObservation::ExactReady &&
        current.component != ApoPnpComponentObservation::TrustedOlderReady &&
        current.component != ApoPnpComponentObservation::MicrosoftInboxFallbackReady) {
        return fail(L"父设备上的组件状态未知、冲突或有歧义");
    }
    if (current.component == ApoPnpComponentObservation::MicrosoftInboxFallbackReady &&
        (candidate.osBuild >= 22000 || current.componentInstanceId.empty() ||
            !SameName(current.componentPublishedInfPath,
                L"c_swcomponent.inf"))) {
        return fail(L"Microsoft inbox 回退组件身份无效或不属于 Windows 10");
    }
    if (current.component != ApoPnpComponentObservation::Missing &&
        current.componentPackage != ApoPnpPackageObservation::ExactTrusted &&
        current.componentPackage != ApoPnpPackageObservation::Compatible) {
        return fail(L"父设备报告组件存在，但组件驱动包未被确认可信");
    }
    const bool hasExistingComponentizedReference = std::any_of(
        candidate.endpointFxBaselines.begin(),
        candidate.endpointFxBaselines.end(),
        CanPreserveExistingApoComponentizedEfxReference);
    if (hasExistingComponentizedReference &&
        current.component != ApoPnpComponentObservation::ExactReady &&
        current.component != ApoPnpComponentObservation::TrustedOlderReady) {
        return fail(L"现有组件化 APO 效果引用要求在所选父设备上核实到已就绪的可信组件");
    }
    if (current.component == ApoPnpComponentObservation::ExactReady &&
        current.extensionPackage != ApoPnpPackageObservation::ExactTrusted &&
        current.extensionPackage != ApoPnpPackageObservation::Compatible) {
        return fail(L"父设备已就绪，但目标 Extension 包未被确认可信");
    }
    if (current.extensionPackage == ApoPnpPackageObservation::Missing &&
        (current.componentPackage == ApoPnpPackageObservation::ExactTrusted ||
            current.componentPackage == ApoPnpPackageObservation::Compatible)) {
        return fail(L"组件包已存在而 Extension 包缺失，需先调查现有 Driver Store 状态");
    }

    candidate.operations = {
        {ApoPnpProvisionOperationKind::StageExtensionPackage,
            current.extensionPackage != ApoPnpPackageObservation::Missing
                ? ApoPnpProvisionOperationState::Applied
                : ApoPnpProvisionOperationState::Planned},
        {ApoPnpProvisionOperationKind::StageComponentPackage,
            current.componentPackage == ApoPnpPackageObservation::ExactTrusted
                ? ApoPnpProvisionOperationState::Applied
                : ApoPnpProvisionOperationState::Planned},
        {ApoPnpProvisionOperationKind::InstallParentExtension,
            current.component == ApoPnpComponentObservation::ExactReady
                ? ApoPnpProvisionOperationState::Applied
                : ApoPnpProvisionOperationState::Planned},
    };
    if (FirstIncompleteOperation(candidate) == candidate.operations.size()) {
        candidate.phase = ApoPnpProvisionPhase::ComponentReady;
    }
    if (!ValidateApoPnpProvisionJournal(candidate, errorMessage)) return false;
    *journal = std::move(candidate);
    return true;
}

bool AreApoPnpProvisionEndpointFxSnapshotsUnchanged(
    const ApoPnpProvisionJournal& journal,
    std::span<const ApoEndpointFxSnapshot> currentSnapshots,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!ValidateApoPnpProvisionJournal(journal, errorMessage)) return false;
    if (journal.phase != ApoPnpProvisionPhase::ComponentReady ||
        currentSnapshots.size() != journal.targets.size()) {
        SetError(errorMessage,
            L"端点 FxProperties 只能在 PnP 组件就绪后与完整基线集合比较");
        return false;
    }

    for (std::size_t index = 0; index < journal.targets.size(); ++index) {
        const auto& target = journal.targets[index];
        const ApoEndpointFxSnapshot* current = nullptr;
        for (const auto& snapshot : currentSnapshots) {
            if (!SameName(snapshot.endpointGuid, target.endpointGuid)) continue;
            if (current != nullptr) {
                SetError(errorMessage, L"当前 FxProperties 快照集合包含重复端点 GUID");
                return false;
            }
            current = &snapshot;
        }
        if (current == nullptr ||
            !SameName(current->endpointId, target.endpointId) ||
            !SameName(current->endpointGuid, target.endpointGuid) ||
            !CanProvisionWithApoEndpointFxSnapshot(*current) ||
            !AreApoEndpointFxSnapshotsEqual(
                journal.endpointFxBaselines[index], *current)) {
            SetError(errorMessage,
                L"PnP 安装期间所选端点的 FxProperties 身份或值发生变化");
            return false;
        }
    }
    return true;
}

bool RebindApoPnpProvisionJournalTargets(
    ApoPnpProvisionJournal* journal,
    std::span<const ApoPnpProvisionTarget> targets,
    std::span<const ApoEndpointFxSnapshot> endpointFxBaselines,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoPnpProvisionJournal(*journal,
            errorMessage)) {
        if (journal == nullptr) SetError(errorMessage, L"PnP 事务日志为空");
        return false;
    }
    if (journal->phase != ApoPnpProvisionPhase::ComponentReady ||
        FirstIncompleteOperation(*journal) != journal->operations.size() ||
        targets.size() != journal->targets.size() ||
        endpointFxBaselines.size() != journal->targets.size()) {
        SetError(errorMessage,
            L"只有 PnP 组件就绪且端点操作尚未创建时才能重绑定端点");
        return false;
    }

    bool identityChanged = false;
    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto& target = targets[index];
        const auto& baseline = endpointFxBaselines[index];
        const auto& previousTarget = journal->targets[index];
        const bool sameIdentity =
            SameName(target.endpointId, previousTarget.endpointId) &&
            SameName(target.endpointGuid, previousTarget.endpointGuid) &&
            SameName(target.endpointInstanceId,
                previousTarget.endpointInstanceId) &&
            SameName(target.parentInstanceId,
                previousTarget.parentInstanceId) &&
            target.renderEndpoint == previousTarget.renderEndpoint;
        if (!HasValidEndpointGuidIdentity(target) ||
            !ValidString(target.endpointInstanceId, false) ||
            !ValidString(target.parentInstanceId, false) ||
            !target.renderEndpoint ||
            !SameName(target.parentInstanceId, journal->parentInstanceId) ||
            !SameName(baseline.endpointId, target.endpointId) ||
            !SameName(baseline.endpointGuid, target.endpointGuid) ||
            !CanProvisionWithApoEndpointFxSnapshot(baseline)) {
            SetError(errorMessage,
                L"重绑定端点未通过同一父设备和安全 FxProperties 基线核验");
            return false;
        }
        if (sameIdentity) {
            if (!AreApoEndpointFxSnapshotsEqual(
                    journal->endpointFxBaselines[index], baseline)) {
                SetError(errorMessage,
                    L"端点身份未变化但 FxProperties 基线已改变，拒绝重置基线");
                return false;
            }
        } else {
            identityChanged = true;
        }
    }

    if (!identityChanged) return true;

    ApoPnpProvisionJournal candidate = *journal;
    candidate.targets.assign(targets.begin(), targets.end());
    candidate.endpointFxBaselines.assign(
        endpointFxBaselines.begin(), endpointFxBaselines.end());
    if (!IncrementRevision(&candidate, errorMessage) ||
        !ValidateApoPnpProvisionJournal(candidate, errorMessage)) {
        return false;
    }
    *journal = std::move(candidate);
    return true;
}

ApoPnpProvisionRecoveryPlan PlanApoPnpProvisionRecovery(
    const ApoPnpProvisionJournal& journal, std::size_t operationIndex,
    const ApoPnpProvisionSnapshot& current) {
    const auto result = [](ApoPnpProvisionRecoveryAction action,
                           const wchar_t* reason) {
        return ApoPnpProvisionRecoveryPlan{action, reason};
    };
    if (!ValidateApoPnpProvisionJournal(journal)) {
        return result(ApoPnpProvisionRecoveryAction::InvalidJournal,
            L"PnP 事务日志无效");
    }
    if (journal.phase == ApoPnpProvisionPhase::Conflict) {
        return result(ApoPnpProvisionRecoveryAction::Conflict,
            L"事务已记录冲突，需人工复核");
    }
    if (operationIndex >= journal.operations.size()) {
        return journal.phase == ApoPnpProvisionPhase::ComponentReady
            ? result(ApoPnpProvisionRecoveryAction::AlreadyComplete, L"组件已就绪")
            : result(ApoPnpProvisionRecoveryAction::InvalidJournal,
                L"操作索引超出事务范围");
    }
    const std::size_t firstIncomplete = FirstIncompleteOperation(journal);
    if (operationIndex < firstIncomplete) {
        return result(ApoPnpProvisionRecoveryAction::AlreadyComplete,
            L"该操作已记录完成");
    }
    if (operationIndex > firstIncomplete) {
        return result(ApoPnpProvisionRecoveryAction::OutOfOrder,
            L"必须先完成前序操作");
    }
    const auto& operation = journal.operations[operationIndex];
    if (operation.state == ApoPnpProvisionOperationState::Conflict) {
        return result(ApoPnpProvisionRecoveryAction::Conflict,
            L"当前操作已记录冲突");
    }
    if (!current.parentInstanceId.empty() &&
        !SameName(current.parentInstanceId, journal.parentInstanceId)) {
        return result(ApoPnpProvisionRecoveryAction::ParentMismatch,
            L"当前快照解析到不同的音频父设备");
    }
    if (current.parentPresent && !ValidString(current.parentInstanceId, false)) {
        return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
            L"父设备存在但实例身份尚未读取完整");
    }

    bool before = false;
    bool after = false;
    switch (operation.kind) {
    case ApoPnpProvisionOperationKind::StageExtensionPackage:
        before = current.extensionPackage == ApoPnpPackageObservation::Missing;
        after = current.extensionPackage == ApoPnpPackageObservation::Compatible ||
            (current.extensionPackage == ApoPnpPackageObservation::ExactTrusted &&
                SamePackageIdentity(current.observedExtensionPackage,
                    journal.extensionPackage));
        if (current.extensionPackage == ApoPnpPackageObservation::Unknown) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
                L"需要重新读取 Extension 包状态");
        }
        if (!before && !after) {
            return result(ApoPnpProvisionRecoveryAction::Conflict,
                L"Extension 包现状与日志目标不同或不可信");
        }
        break;
    case ApoPnpProvisionOperationKind::StageComponentPackage:
        if (current.extensionPackage == ApoPnpPackageObservation::Unknown) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
                L"需要重新读取 Extension 包状态");
        }
        if (current.extensionPackage != ApoPnpPackageObservation::ExactTrusted &&
            current.extensionPackage != ApoPnpPackageObservation::Compatible) {
            if (current.extensionPackage == ApoPnpPackageObservation::ExactTrusted) {
                return result(ApoPnpProvisionRecoveryAction::Conflict,
                    L"已暂存的 Extension 包哈希与日志不一致");
            }
            return result(ApoPnpProvisionRecoveryAction::Conflict,
                L"前序 Extension 包状态与事务记录不一致或不可信");
        }
        before = current.componentPackage == ApoPnpPackageObservation::Missing ||
            current.componentPackage == ApoPnpPackageObservation::Compatible;
        after = current.componentPackage == ApoPnpPackageObservation::ExactTrusted &&
            SamePackageIdentity(current.observedComponentPackage,
                journal.componentPackage);
        if (current.componentPackage == ApoPnpPackageObservation::Unknown) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
                L"需要重新读取 APO 组件包状态");
        }
        if (!before && !after) {
            return result(ApoPnpProvisionRecoveryAction::Conflict,
                L"APO 组件包现状与日志目标不同或不可信");
        }
        break;
    case ApoPnpProvisionOperationKind::InstallParentExtension:
        if (!current.parentPresent) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingDevice,
                L"所选音频父设备当前不存在，等待重新枚举");
        }
        if (current.parentBaseDriverPackage == ApoPnpPackageObservation::Unknown) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
                L"需要重新读取所选父设备当前基础驱动包");
        }
        if (current.parentBaseDriverPackage != ApoPnpPackageObservation::ExactTrusted ||
            !SamePackageIdentity(current.observedParentBaseDriverPackage,
                journal.parentBaseDriverPackage)) {
            return result(ApoPnpProvisionRecoveryAction::Conflict,
                L"所选父设备的基础驱动包与事务记录不一致或不可信");
        }
        if ((current.extensionPackage != ApoPnpPackageObservation::ExactTrusted &&
                current.extensionPackage != ApoPnpPackageObservation::Compatible) ||
            current.componentPackage != ApoPnpPackageObservation::ExactTrusted ||
            (current.extensionPackage == ApoPnpPackageObservation::ExactTrusted &&
                !SamePackageIdentity(current.observedExtensionPackage,
                    journal.extensionPackage)) ||
            !SamePackageIdentity(current.observedComponentPackage,
                journal.componentPackage)) {
            if (current.extensionPackage == ApoPnpPackageObservation::Unknown ||
                current.componentPackage == ApoPnpPackageObservation::Unknown) {
                return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
                    L"需要重新读取两个驱动包的信任和身份");
            }
            return result(ApoPnpProvisionRecoveryAction::Conflict,
                L"父设备安装前两个精确可信的驱动包必须均已暂存");
        }
        if (current.component == ApoPnpComponentObservation::Unknown) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingSnapshot,
                L"需要重新读取父设备子组件状态");
        }
        if (current.component == ApoPnpComponentObservation::ExactNotStarted) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingDevice,
                L"组件已安装但尚未完成启动，等待设备重新枚举");
        }
        before = current.component == ApoPnpComponentObservation::Missing ||
            current.component == ApoPnpComponentObservation::TrustedOlderReady ||
            current.component ==
                ApoPnpComponentObservation::MicrosoftInboxFallbackReady;
        after = current.component == ApoPnpComponentObservation::ExactReady;
        if (!before && !after) {
            return result(ApoPnpProvisionRecoveryAction::Conflict,
                L"父设备组件现状与日志目标不同或有歧义");
        }
        break;
    default:
        return result(ApoPnpProvisionRecoveryAction::InvalidJournal,
            L"未知的 PnP 操作类型");
    }

    if (after) {
        return operation.state == ApoPnpProvisionOperationState::Planned ||
                operation.state == ApoPnpProvisionOperationState::IntentDurable ||
                operation.state == ApoPnpProvisionOperationState::AwaitingReboot
            ? result(ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash,
                L"新快照已确认操作目标状态")
            : result(ApoPnpProvisionRecoveryAction::Conflict,
                L"日志操作状态与当前设备状态不一致");
    }
    if (before) {
        if (operation.state == ApoPnpProvisionOperationState::Planned) {
            return result(ApoPnpProvisionRecoveryAction::Execute,
                L"当前状态符合下一步操作的前置条件");
        }
        if (operation.state == ApoPnpProvisionOperationState::AwaitingReboot) {
            return result(ApoPnpProvisionRecoveryAction::AwaitingDevice,
                L"Windows 已报告父设备安装需要重启；组件尚未就绪，等待重启和设备重新枚举");
        }
        if (operation.state == ApoPnpProvisionOperationState::IntentDurable) {
            if (operation.kind ==
                    ApoPnpProvisionOperationKind::InstallParentExtension &&
                current.component == ApoPnpComponentObservation::Missing) {
                return result(ApoPnpProvisionRecoveryAction::Conflict,
                    L"父设备 Extension 安装意图已持久化但组件状态未变化；上次 API 调用结果可能未知，为避免重复重装基础驱动，已禁止自动重放");
            }
            return result(ApoPnpProvisionRecoveryAction::RetryAfterCrash,
                L"上次中断前已持久化意图，当前仍为操作前状态");
        }
    }
    return result(ApoPnpProvisionRecoveryAction::Conflict,
        L"操作状态无法与当前 PnP 快照对应");
}

bool BeginApoPnpProvisionOperation(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex, const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoPnpProvisionJournal(*journal, errorMessage)) {
        if (journal == nullptr) SetError(errorMessage, L"PnP 事务日志为空");
        return false;
    }
    if (operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal) ||
        journal->operations[operationIndex].state !=
            ApoPnpProvisionOperationState::Planned ||
        PlanApoPnpProvisionRecovery(*journal, operationIndex, current).action !=
            ApoPnpProvisionRecoveryAction::Execute) {
        SetError(errorMessage, L"只有快照确认可执行的下一条操作才能写入持久化意图");
        return false;
    }
    auto updated = *journal;
    updated.schemaVersion = 5;
    updated.operations[operationIndex].state =
        ApoPnpProvisionOperationState::IntentDurable;
    updated.phase = ApoPnpProvisionPhase::Applying;
    if (!IncrementRevision(&updated, errorMessage) ||
        !ValidateApoPnpProvisionJournal(updated, errorMessage)) {
        return false;
    }
    *journal = std::move(updated);
    return true;
}

bool MarkApoPnpProvisionOperationAwaitingReboot(
    ApoPnpProvisionJournal* journal,
    std::size_t operationIndex,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoPnpProvisionJournal(*journal,
            errorMessage)) {
        if (journal == nullptr) SetError(errorMessage, L"PnP 事务日志为空");
        return false;
    }
    if (operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal) ||
        journal->phase != ApoPnpProvisionPhase::Applying ||
        journal->operations[operationIndex].kind !=
            ApoPnpProvisionOperationKind::InstallParentExtension ||
        journal->operations[operationIndex].state !=
            ApoPnpProvisionOperationState::IntentDurable) {
        SetError(errorMessage,
            L"只有处于持久化意图状态的父设备安装操作才能记录等待重启");
        return false;
    }
    auto updated = *journal;
    updated.schemaVersion = 5;
    updated.operations[operationIndex].state =
        ApoPnpProvisionOperationState::AwaitingReboot;
    if (!IncrementRevision(&updated, errorMessage) ||
        !ValidateApoPnpProvisionJournal(updated, errorMessage)) {
        return false;
    }
    *journal = std::move(updated);
    return true;
}

bool CompleteApoPnpProvisionOperation(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex, const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoPnpProvisionJournal(*journal, errorMessage)) {
        if (journal == nullptr) SetError(errorMessage, L"PnP 事务日志为空");
        return false;
    }
    if (operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal) ||
        journal->operations[operationIndex].state !=
            ApoPnpProvisionOperationState::IntentDurable ||
        PlanApoPnpProvisionRecovery(*journal, operationIndex, current).action !=
            ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash) {
        SetError(errorMessage, L"完成操作前必须从新快照确认目标状态");
        return false;
    }
    auto updated = *journal;
    updated.schemaVersion = 5;
    updated.operations[operationIndex].state = ApoPnpProvisionOperationState::Applied;
    if (!IncrementRevision(&updated, errorMessage)) return false;
    if (FirstIncompleteOperation(updated) == updated.operations.size()) {
        updated.phase = ApoPnpProvisionPhase::ComponentReady;
    }
    if (!ValidateApoPnpProvisionJournal(updated, errorMessage)) return false;
    *journal = std::move(updated);
    return true;
}

bool RecordApoPnpProvisionOperationRecovered(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex, const ApoPnpProvisionSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoPnpProvisionJournal(*journal, errorMessage)) {
        if (journal == nullptr) SetError(errorMessage, L"PnP 事务日志为空");
        return false;
    }
    if (operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal) ||
        (journal->operations[operationIndex].state !=
                ApoPnpProvisionOperationState::Planned &&
            journal->operations[operationIndex].state !=
                ApoPnpProvisionOperationState::IntentDurable &&
            journal->operations[operationIndex].state !=
                ApoPnpProvisionOperationState::AwaitingReboot) ||
        PlanApoPnpProvisionRecovery(*journal, operationIndex, current).action !=
            ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash) {
        SetError(errorMessage, L"只有新快照已确认目标状态时才能记录恢复完成");
        return false;
    }
    auto updated = *journal;
    updated.schemaVersion = 5;
    updated.operations[operationIndex].state = ApoPnpProvisionOperationState::Applied;
    if (!IncrementRevision(&updated, errorMessage)) return false;
    if (FirstIncompleteOperation(updated) == updated.operations.size()) {
        updated.phase = ApoPnpProvisionPhase::ComponentReady;
    } else if (journal->phase == ApoPnpProvisionPhase::Prepared) {
        updated.phase = ApoPnpProvisionPhase::Prepared;
    }
    if (!ValidateApoPnpProvisionJournal(updated, errorMessage)) return false;
    *journal = std::move(updated);
    return true;
}

bool MarkApoPnpProvisionConflict(ApoPnpProvisionJournal* journal,
    std::size_t operationIndex, std::wstring reason,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoPnpProvisionJournal(*journal, errorMessage)) {
        if (journal == nullptr) SetError(errorMessage, L"PnP 事务日志为空");
        return false;
    }
    if (!ValidString(reason, false) ||
        operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal) ||
        journal->phase == ApoPnpProvisionPhase::Conflict) {
        SetError(errorMessage, L"冲突原因无效或索引不是第一条未完成操作");
        return false;
    }
    auto updated = *journal;
    updated.schemaVersion = 5;
    updated.operations[operationIndex].state = ApoPnpProvisionOperationState::Conflict;
    updated.phase = ApoPnpProvisionPhase::Conflict;
    updated.lastError = std::move(reason);
    if (!IncrementRevision(&updated, errorMessage) ||
        !ValidateApoPnpProvisionJournal(updated, errorMessage)) {
        return false;
    }
    *journal = std::move(updated);
    return true;
}

bool SaveApoPnpProvisionJournal(const std::wstring& path,
    const ApoPnpProvisionJournal& journal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!ValidString(path, false) ||
        !ValidateApoPnpProvisionJournal(journal, errorMessage)) {
        if (!ValidString(path, false)) SetError(errorMessage, L"PnP 事务日志路径无效");
        return false;
    }
    const std::wstring lockPath = path + L".lock";
    if (!ValidString(lockPath, false)) {
        SetError(errorMessage, L"PnP 事务日志锁文件路径过长");
        return false;
    }
    ScopedHandle lock(CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE,
        0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (lock.Get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法独占 PnP 事务日志锁: " +
            Win32ErrorText(GetLastError()));
        return false;
    }

    const DWORD destinationAttributes = GetFileAttributesW(path.c_str());
    if (destinationAttributes != INVALID_FILE_ATTRIBUTES) {
        if ((destinationAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            SetError(errorMessage, L"PnP 事务日志路径指向目录");
            return false;
        }
        ApoPnpProvisionJournal previous;
        std::wstring loadError;
        if (!LoadApoPnpProvisionJournal(path, &previous, &loadError)) {
            SetError(errorMessage, L"现有 PnP 事务日志无法解析，拒绝覆盖: " + loadError);
            return false;
        }
        if (previous.transactionId != journal.transactionId ||
            journal.revision <= previous.revision) {
            SetError(errorMessage, L"PnP 事务标识不匹配或日志版本未递增，拒绝覆盖");
            return false;
        }
    } else {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            SetError(errorMessage, L"无法检查现有 PnP 事务日志: " + Win32ErrorText(error));
            return false;
        }
    }

    ApoPnpProvisionJournal serializedJournal = journal;
    serializedJournal.schemaVersion = 5;
    if (!ValidateApoPnpProvisionJournal(serializedJournal, errorMessage)) {
        return false;
    }
    std::vector<std::uint8_t> payload;
    if (!SerializePayload(serializedJournal, &payload) || payload.size() > kMaxJournalSize ||
        payload.size() > (std::numeric_limits<std::uint32_t>::max)()) {
        SetError(errorMessage, L"PnP 事务日志内容超出格式限制");
        return false;
    }
    ByteWriter fileWriter;
    for (const auto byte : kFileMagic) fileWriter.PutU8(byte);
    fileWriter.PutU32(kFileVersion);
    fileWriter.PutU32(static_cast<std::uint32_t>(payload.size()));
    fileWriter.PutU32(Crc32(payload.data(), payload.size()));
    for (const auto byte : payload) fileWriter.PutU8(byte);
    auto fileBytes = fileWriter.TakeBytes();

    HANDLE temporaryHandle = INVALID_HANDLE_VALUE;
    DWORD createError = ERROR_SUCCESS;
    std::wstring temporaryPath;
    for (unsigned int attempt = 0; attempt < 16; ++attempt) {
        temporaryPath = path + L".tmp." + std::to_wstring(serializedJournal.revision) + L"." +
            std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(attempt);
        if (!ValidString(temporaryPath, false)) {
            SetError(errorMessage, L"PnP 事务日志临时文件路径过长");
            return false;
        }
        temporaryHandle = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
            nullptr);
        if (temporaryHandle != INVALID_HANDLE_VALUE) break;
        createError = GetLastError();
        if (createError != ERROR_FILE_EXISTS && createError != ERROR_ALREADY_EXISTS) break;
    }
    if (temporaryHandle == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法创建 PnP 事务临时文件: " +
            Win32ErrorText(createError));
        return false;
    }
    ScopedHandle file(temporaryHandle);
    if (!WriteExact(file.Get(), fileBytes.data(), fileBytes.size()) ||
        !FlushFileBuffers(file.Get())) {
        SetError(errorMessage, L"PnP 事务日志写入或刷新失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    const HANDLE rawFile = file.Release();
    if (!CloseHandle(rawFile)) {
        SetError(errorMessage, L"关闭 PnP 事务临时文件失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    if (!MoveFileExW(temporaryPath.c_str(), path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        SetError(errorMessage, L"原子替换 PnP 事务日志失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    return true;
}

bool LoadApoPnpProvisionJournal(const std::wstring& path,
    ApoPnpProvisionJournal* journal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr) {
        SetError(errorMessage, L"PnP 事务日志输出为空");
        return false;
    }
    if (!ValidString(path, false)) {
        SetError(errorMessage, L"PnP 事务日志路径无效");
        return false;
    }
    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (file.Get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法打开 PnP 事务日志: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file.Get(), &fileSize) ||
        fileSize.QuadPart < static_cast<LONGLONG>(kFileHeaderSize) ||
        fileSize.QuadPart > static_cast<LONGLONG>(kFileHeaderSize + kMaxJournalSize)) {
        SetError(errorMessage, L"PnP 事务日志长度无效或超出上限");
        return false;
    }
    std::vector<std::uint8_t> fileBytes(static_cast<std::size_t>(fileSize.QuadPart));
    if (!ReadExact(file.Get(), fileBytes.data(), fileBytes.size())) {
        SetError(errorMessage, L"读取 PnP 事务日志失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    const bool currentMagic = std::equal(kFileMagic.begin(), kFileMagic.end(),
        fileBytes.begin());
    const bool v4Magic = std::equal(kV4FileMagic.begin(), kV4FileMagic.end(),
        fileBytes.begin());
    const bool v3Magic = std::equal(kV3FileMagic.begin(), kV3FileMagic.end(),
        fileBytes.begin());
    if (!currentMagic && !v4Magic && !v3Magic) {
        SetError(errorMessage, L"PnP 事务日志文件标识无效");
        return false;
    }
    ByteReader header(fileBytes.data() + kFileMagic.size(),
        fileBytes.size() - kFileMagic.size());
    std::uint32_t version = 0;
    std::uint32_t payloadSize = 0;
    std::uint32_t expectedCrc = 0;
    if (!header.GetU32(&version) || !header.GetU32(&payloadSize) ||
        !header.GetU32(&expectedCrc) ||
        (currentMagic && version != kFileVersion) ||
        (v4Magic && version != kV4FileVersion) ||
        (v3Magic && version != kV3FileVersion) ||
        payloadSize != header.remaining()) {
        SetError(errorMessage, L"PnP 事务日志版本或长度字段无效");
        return false;
    }
    const auto* payload = fileBytes.data() + kFileHeaderSize;
    if (Crc32(payload, payloadSize) != expectedCrc) {
        SetError(errorMessage, L"PnP 事务日志校验和不匹配");
        return false;
    }
    ApoPnpProvisionJournal decoded;
    if (!DeserializePayload(payload, payloadSize, &decoded) ||
        !ValidateApoPnpProvisionJournal(decoded, errorMessage)) {
        if (errorMessage == nullptr || errorMessage->empty()) {
            SetError(errorMessage, L"PnP 事务日志内容无效");
        }
        return false;
    }
    if (v3Magic) {
        if (decoded.schemaVersion != 3) {
            SetError(errorMessage, L"旧版 PnP 事务日志的 schema 版本无效");
            return false;
        }
    } else if (v4Magic && decoded.schemaVersion != 4) {
        SetError(errorMessage, L"v4 PnP 事务日志文件与 payload schema 版本不匹配");
        return false;
    } else if (currentMagic && decoded.schemaVersion != 5) {
        SetError(errorMessage, L"PnP 事务日志文件与 payload schema 版本不匹配");
        return false;
    }
    // Any successful v3/v4 read is upgraded in memory. All subsequent writes
    // use v5 and preserve the original identity/baseline as captured on load.
    decoded.schemaVersion = 5;
    if (!ValidateApoPnpProvisionJournal(decoded, errorMessage)) return false;
    *journal = std::move(decoded);
    return true;
}

const wchar_t* ToString(ApoPnpProvisionPhase phase) noexcept {
    switch (phase) {
    case ApoPnpProvisionPhase::Prepared: return L"Prepared";
    case ApoPnpProvisionPhase::Applying: return L"Applying";
    case ApoPnpProvisionPhase::ComponentReady: return L"ComponentReady";
    case ApoPnpProvisionPhase::Conflict: return L"Conflict";
    }
    return L"Unknown";
}

const wchar_t* ToString(ApoPnpProvisionOperationKind kind) noexcept {
    switch (kind) {
    case ApoPnpProvisionOperationKind::StageExtensionPackage: return L"StageExtensionPackage";
    case ApoPnpProvisionOperationKind::StageComponentPackage: return L"StageComponentPackage";
    case ApoPnpProvisionOperationKind::InstallParentExtension: return L"InstallParentExtension";
    }
    return L"Unknown";
}

const wchar_t* ToString(ApoPnpProvisionOperationState state) noexcept {
    switch (state) {
    case ApoPnpProvisionOperationState::Planned: return L"Planned";
    case ApoPnpProvisionOperationState::IntentDurable: return L"IntentDurable";
    case ApoPnpProvisionOperationState::Applied: return L"Applied";
    case ApoPnpProvisionOperationState::Conflict: return L"Conflict";
    case ApoPnpProvisionOperationState::AwaitingReboot: return L"AwaitingReboot";
    }
    return L"Unknown";
}

const wchar_t* ToString(ApoPnpProvisionRecoveryAction action) noexcept {
    switch (action) {
    case ApoPnpProvisionRecoveryAction::Execute: return L"Execute";
    case ApoPnpProvisionRecoveryAction::RetryAfterCrash: return L"RetryAfterCrash";
    case ApoPnpProvisionRecoveryAction::RecordAppliedAfterCrash:
        return L"RecordAppliedAfterCrash";
    case ApoPnpProvisionRecoveryAction::AwaitingDevice: return L"AwaitingDevice";
    case ApoPnpProvisionRecoveryAction::AwaitingSnapshot: return L"AwaitingSnapshot";
    case ApoPnpProvisionRecoveryAction::AlreadyComplete: return L"AlreadyComplete";
    case ApoPnpProvisionRecoveryAction::Conflict: return L"Conflict";
    case ApoPnpProvisionRecoveryAction::InvalidJournal: return L"InvalidJournal";
    case ApoPnpProvisionRecoveryAction::ParentMismatch: return L"ParentMismatch";
    case ApoPnpProvisionRecoveryAction::OutOfOrder: return L"OutOfOrder";
    }
    return L"Unknown";
}

}  // namespace meeting_audio
