#include "meeting_audio/apo_global_install_journal.h"

#include "meeting_audio/system_gain_apo.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <utility>

namespace meeting_audio {
namespace {

constexpr std::array<std::uint8_t, 8> kFileMagic =
    {'M', 'N', 'A', 'G', 'L', 'J', '2', 0};
constexpr std::uint32_t kFileVersion = 2;
constexpr std::size_t kFileHeaderSize = kFileMagic.size() + 12;
constexpr std::size_t kMaxJournalSize = 1024 * 1024;
constexpr std::size_t kMaxRegistryValueSize = 64 * 1024;
constexpr std::size_t kMaxOperations = 128;
constexpr std::size_t kMaxFxSnapshotValues = 1024;
constexpr std::size_t kMaxStringLength = 32768;
constexpr wchar_t kLegacyClsid[] = L"{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}";
constexpr wchar_t kRenderEndpointRegistryPath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\";
constexpr wchar_t kComClsidPath[] = L"SOFTWARE\\Classes\\CLSID\\";
constexpr wchar_t kAudioEnginePath[] =
    L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\";
constexpr wchar_t kAudioPolicyPath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
constexpr wchar_t kDllFileName[] = L"MeetingAudioNormalizerSystemGainAPO.dll";

void SetError(std::wstring* errorMessage, std::wstring message) {
    if (errorMessage != nullptr) *errorMessage = std::move(message);
}

bool ValidString(std::wstring_view value, bool allowEmpty = true) {
    return (allowEmpty || !value.empty()) && value.size() <= kMaxStringLength &&
        std::find(value.begin(), value.end(), L'\0') == value.end();
}

bool SameName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.empty() || right.empty()) return left.empty() && right.empty();
    return left.size() == right.size() &&
        left.size() <= static_cast<std::size_t>((std::numeric_limits<int>::max)()) &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
            right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool SameValue(const std::optional<ApoFxRegistryValue>& left,
    const std::optional<ApoFxRegistryValue>& right) noexcept {
    if (left.has_value() != right.has_value()) return false;
    if (!left.has_value()) return true;
    return left->type == right->type && SameName(left->name, right->name) &&
        left->data == right->data;
}

bool IsSha256(std::wstring_view value, bool allowEmpty = false) {
    if (value.empty()) return allowEmpty;
    if (value.size() != 64) return false;
    return std::all_of(value.begin(), value.end(), [](wchar_t character) {
        return (character >= L'0' && character <= L'9') ||
            (character >= L'a' && character <= L'f') ||
            (character >= L'A' && character <= L'F');
    });
}

bool IsCanonicalGuid(std::wstring_view value) {
    if (value.size() != 38 || value.front() != L'{' || value.back() != L'}') {
        return false;
    }
    const std::wstring input(value);
    GUID parsed{};
    if (FAILED(CLSIDFromString(input.c_str(), &parsed))) return false;
    std::array<wchar_t, 40> formatted{};
    if (StringFromGUID2(parsed, formatted.data(),
            static_cast<int>(formatted.size())) == 0) {
        return false;
    }
    return SameName(value, formatted.data());
}

bool IsAllowedRegistryPath(std::wstring_view path,
    std::wstring_view endpointGuid, bool allowUnprotectedAudio) {
    const std::wstring classBase = std::wstring(kComClsidPath) + kLegacyClsid;
    if (SameName(path, classBase) ||
        SameName(path, classBase + L"\\InProcServer32") ||
        SameName(path, std::wstring(kAudioEnginePath) + kLegacyClsid)) {
        return true;
    }
    if (SameName(path, kAudioPolicyPath)) return allowUnprotectedAudio;
    return SameName(path, std::wstring(kRenderEndpointRegistryPath) +
        std::wstring(endpointGuid) + L"\\FxProperties");
}

std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) noexcept {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (unsigned int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

class ByteWriter final {
public:
    void PutU8(std::uint8_t value) { bytes_.push_back(value); }
    void PutU32(std::uint32_t value) {
        for (unsigned int shift = 0; shift < 32; shift += 8) {
            PutU8(static_cast<std::uint8_t>((value >> shift) & 0xff));
        }
    }
    void PutU64(std::uint64_t value) {
        for (unsigned int shift = 0; shift < 64; shift += 8) {
            PutU8(static_cast<std::uint8_t>((value >> shift) & 0xff));
        }
    }
    bool PutString(std::wstring_view value) {
        static_assert(sizeof(wchar_t) == sizeof(std::uint16_t));
        if (!ValidString(value) || value.size() >
                (std::numeric_limits<std::uint32_t>::max)()) {
            return false;
        }
        PutU32(static_cast<std::uint32_t>(value.size()));
        for (wchar_t character : value) {
            const auto code = static_cast<std::uint16_t>(character);
            PutU8(static_cast<std::uint8_t>(code & 0xff));
            PutU8(static_cast<std::uint8_t>((code >> 8) & 0xff));
        }
        return bytes_.size() <= kMaxJournalSize;
    }
    bool PutValue(const ApoFxRegistryValue& value) {
        if (!PutString(value.name) || value.data.size() > kMaxRegistryValueSize ||
            value.data.size() > (std::numeric_limits<std::uint32_t>::max)()) {
            return false;
        }
        PutU32(value.type);
        PutU32(static_cast<std::uint32_t>(value.data.size()));
        bytes_.insert(bytes_.end(), value.data.begin(), value.data.end());
        return bytes_.size() <= kMaxJournalSize;
    }
    bool PutOptionalValue(const std::optional<ApoFxRegistryValue>& value) {
        PutU8(value.has_value() ? 1 : 0);
        return !value.has_value() || PutValue(*value);
    }
    bool PutFxSnapshot(const ApoEndpointFxSnapshot& snapshot) {
        if (!PutString(snapshot.endpointId) || !PutString(snapshot.endpointGuid)) {
            return false;
        }
        PutU8(snapshot.keyExists ? 1 : 0);
        if (snapshot.values.size() > kMaxFxSnapshotValues) return false;
        PutU32(static_cast<std::uint32_t>(snapshot.values.size()));
        for (const auto& value : snapshot.values) {
            if (!PutValue(value)) return false;
        }
        return bytes_.size() <= kMaxJournalSize;
    }
    const std::vector<std::uint8_t>& Bytes() const noexcept { return bytes_; }
    std::vector<std::uint8_t> TakeBytes() noexcept { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

class ByteReader final {
public:
    ByteReader(const std::uint8_t* data, std::size_t size)
        : data_(data), size_(size) {}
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
            std::uint8_t lo = 0;
            std::uint8_t hi = 0;
            if (!GetU8(&lo) || !GetU8(&hi)) return false;
            const wchar_t character = static_cast<wchar_t>(
                static_cast<std::uint16_t>(lo) |
                (static_cast<std::uint16_t>(hi) << 8));
            if (character == L'\0') return false;
            decoded.push_back(character);
        }
        *value = std::move(decoded);
        return true;
    }
    bool GetValue(ApoFxRegistryValue* value) {
        if (value == nullptr) return false;
        ApoFxRegistryValue decoded;
        std::uint32_t type = 0;
        std::uint32_t dataSize = 0;
        if (!GetString(&decoded.name) || !GetU32(&type) || !GetU32(&dataSize) ||
            dataSize > kMaxRegistryValueSize || remaining() < dataSize) {
            return false;
        }
        decoded.type = static_cast<DWORD>(type);
        decoded.data.assign(data_ + offset_, data_ + offset_ + dataSize);
        offset_ += dataSize;
        *value = std::move(decoded);
        return true;
    }
    bool GetOptionalValue(std::optional<ApoFxRegistryValue>* value) {
        if (value == nullptr) return false;
        std::uint8_t present = 0;
        if (!GetU8(&present) || present > 1) return false;
        if (present == 0) {
            value->reset();
            return true;
        }
        ApoFxRegistryValue decoded;
        if (!GetValue(&decoded)) return false;
        *value = std::move(decoded);
        return true;
    }
    bool GetFxSnapshot(ApoEndpointFxSnapshot* snapshot) {
        if (snapshot == nullptr) return false;
        ApoEndpointFxSnapshot decoded;
        std::uint8_t exists = 0;
        std::uint32_t count = 0;
        if (!GetString(&decoded.endpointId) || !GetString(&decoded.endpointGuid) ||
            !GetU8(&exists) || exists > 1 || !GetU32(&count) ||
            count > kMaxFxSnapshotValues) {
            return false;
        }
        decoded.keyExists = exists != 0;
        decoded.values.reserve(count);
        for (std::uint32_t index = 0; index < count; ++index) {
            ApoFxRegistryValue value;
            if (!GetValue(&value)) return false;
            decoded.values.push_back(std::move(value));
        }
        *snapshot = std::move(decoded);
        return true;
    }
    std::size_t remaining() const noexcept { return size_ - offset_; }

private:
    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t offset_ = 0;
};

bool WriteExact(HANDLE file, const std::uint8_t* data, std::size_t size) {
    while (size != 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(file, data, chunk, &written, nullptr) || written == 0) return false;
        data += written;
        size -= written;
    }
    return true;
}

bool ReadExact(HANDLE file, std::uint8_t* data, std::size_t size) {
    while (size != 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 20));
        DWORD read = 0;
        if (!ReadFile(file, data, chunk, &read, nullptr) || read == 0) return false;
        data += read;
        size -= read;
    }
    return true;
}

class HandleGuard final {
public:
    explicit HandleGuard(HANDLE value) : value_(value) {}
    ~HandleGuard() { if (value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    HANDLE get() const noexcept { return value_; }
    bool Close() noexcept {
        if (value_ == INVALID_HANDLE_VALUE) return false;
        const HANDLE value = value_;
        value_ = INVALID_HANDLE_VALUE;
        return CloseHandle(value) != FALSE;
    }

private:
    HANDLE value_ = INVALID_HANDLE_VALUE;
};

bool SerializePayload(const ApoGlobalInstallJournal& journal,
    std::vector<std::uint8_t>* payload) {
    if (payload == nullptr) return false;
    ByteWriter writer;
    writer.PutU32(journal.schemaVersion);
    writer.PutU64(journal.revision);
    if (!writer.PutString(journal.transactionId) ||
        !writer.PutString(journal.relatedTransactionId)) return false;
    writer.PutU8(journal.isRestore ? 1 : 0);
    writer.PutU32(static_cast<std::uint32_t>(journal.phase));
    if (!writer.PutString(journal.endpointId) ||
        !writer.PutString(journal.endpointGuid)) return false;
    writer.PutU32(journal.osBuild);
    if (!writer.PutString(journal.sourceDllPath) ||
        !writer.PutString(journal.targetDllPath) ||
        !writer.PutString(journal.dllSha256) ||
        !writer.PutString(journal.managerSha256) ||
        !writer.PutString(journal.dllSignerName) ||
        !writer.PutString(journal.dllSignerThumbprint)) return false;
    writer.PutU64(journal.startedAtFileTime);
    writer.PutU8(journal.allowUnprotectedAudio ? 1 : 0);
    if (!writer.PutFxSnapshot(journal.originalFx) ||
        journal.operations.size() > kMaxOperations) return false;
    writer.PutU32(static_cast<std::uint32_t>(journal.operations.size()));
    for (const auto& operation : journal.operations) {
        writer.PutU32(static_cast<std::uint32_t>(operation.kind));
        writer.PutU32(static_cast<std::uint32_t>(operation.state));
        if (!writer.PutString(operation.objectPath) ||
            !writer.PutString(operation.valueName)) return false;
        writer.PutU8(operation.expectedKeyExists ? 1 : 0);
        if (!writer.PutOptionalValue(operation.expectedValue)) return false;
        writer.PutU8(operation.desiredKeyExists ? 1 : 0);
        if (!writer.PutOptionalValue(operation.desiredValue)) return false;
        writer.PutU8(operation.expectedFileExists ? 1 : 0);
        if (!writer.PutString(operation.expectedFileSha256)) return false;
        writer.PutU8(operation.desiredFileExists ? 1 : 0);
        if (!writer.PutString(operation.desiredFileSha256)) return false;
        if (journal.schemaVersion >= 3 &&
            (!writer.PutString(operation.expectedFileDaclSddl) ||
                !writer.PutString(operation.desiredFileDaclSddl))) return false;
    }
    if (!writer.PutString(journal.lastError) ||
        writer.Bytes().size() > kMaxJournalSize) return false;
    *payload = writer.TakeBytes();
    return true;
}

bool DeserializePayload(const std::uint8_t* payload, std::size_t size,
    ApoGlobalInstallJournal* journal) {
    if (payload == nullptr || journal == nullptr) return false;
    ByteReader reader(payload, size);
    ApoGlobalInstallJournal decoded;
    std::uint8_t isRestore = 0;
    std::uint32_t phase = 0;
    std::uint8_t allowUnprotectedAudio = 0;
    std::uint32_t operationCount = 0;
    if (!reader.GetU32(&decoded.schemaVersion) ||
        !reader.GetU64(&decoded.revision) ||
        !reader.GetString(&decoded.transactionId) ||
        !reader.GetString(&decoded.relatedTransactionId) ||
        !reader.GetU8(&isRestore) || isRestore > 1 ||
        !reader.GetU32(&phase) ||
        !reader.GetString(&decoded.endpointId) ||
        !reader.GetString(&decoded.endpointGuid) ||
        !reader.GetU32(&decoded.osBuild) ||
        !reader.GetString(&decoded.sourceDllPath) ||
        !reader.GetString(&decoded.targetDllPath) ||
        !reader.GetString(&decoded.dllSha256) ||
        !reader.GetString(&decoded.managerSha256) ||
        !reader.GetString(&decoded.dllSignerName) ||
        !reader.GetString(&decoded.dllSignerThumbprint) ||
        !reader.GetU64(&decoded.startedAtFileTime) ||
        !reader.GetU8(&allowUnprotectedAudio) || allowUnprotectedAudio > 1 ||
        !reader.GetFxSnapshot(&decoded.originalFx) ||
        !reader.GetU32(&operationCount) || operationCount > kMaxOperations) {
        return false;
    }
    decoded.isRestore = isRestore != 0;
    decoded.phase = static_cast<ApoGlobalInstallJournalPhase>(phase);
    decoded.allowUnprotectedAudio = allowUnprotectedAudio != 0;
    decoded.operations.reserve(operationCount);
    for (std::uint32_t index = 0; index < operationCount; ++index) {
        ApoGlobalInstallJournalOperation operation;
        std::uint32_t kind = 0;
        std::uint32_t state = 0;
        std::uint8_t expectedKeyExists = 0;
        std::uint8_t desiredKeyExists = 0;
        std::uint8_t expectedFileExists = 0;
        std::uint8_t desiredFileExists = 0;
        if (!reader.GetU32(&kind) || !reader.GetU32(&state) ||
            !reader.GetString(&operation.objectPath) ||
            !reader.GetString(&operation.valueName) ||
            !reader.GetU8(&expectedKeyExists) || expectedKeyExists > 1 ||
            !reader.GetOptionalValue(&operation.expectedValue) ||
            !reader.GetU8(&desiredKeyExists) || desiredKeyExists > 1 ||
            !reader.GetOptionalValue(&operation.desiredValue) ||
            !reader.GetU8(&expectedFileExists) || expectedFileExists > 1 ||
            !reader.GetString(&operation.expectedFileSha256) ||
            !reader.GetU8(&desiredFileExists) || desiredFileExists > 1 ||
            !reader.GetString(&operation.desiredFileSha256)) {
            return false;
        }
        if (decoded.schemaVersion >= 3 &&
            (!reader.GetString(&operation.expectedFileDaclSddl) ||
                !reader.GetString(&operation.desiredFileDaclSddl))) {
            return false;
        }
        operation.kind = static_cast<ApoGlobalInstallOperationKind>(kind);
        operation.state = static_cast<ApoGlobalInstallOperationState>(state);
        operation.expectedKeyExists = expectedKeyExists != 0;
        operation.desiredKeyExists = desiredKeyExists != 0;
        operation.expectedFileExists = expectedFileExists != 0;
        operation.desiredFileExists = desiredFileExists != 0;
        decoded.operations.push_back(std::move(operation));
    }
    if (!reader.GetString(&decoded.lastError) || reader.remaining() != 0) return false;
    *journal = std::move(decoded);
    return true;
}

bool MatchesExpected(const ApoGlobalInstallJournalOperation& operation,
    const ApoGlobalInstallOperationSnapshot& current) {
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        return operation.expectedKeyExists == current.keyExists &&
            SameValue(operation.expectedValue, current.registryValue);
    }
    if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) {
        return operation.expectedFileExists == current.fileExists &&
            (!current.fileExists ||
                (SameName(operation.expectedFileSha256, current.fileSha256) &&
                    SameApoGlobalInstallFileDacl(
                        operation.expectedFileDaclSddl, current.fileDaclSddl)));
    }
    return operation.expectedFileExists == current.fileExists &&
        (!current.fileExists || SameName(operation.expectedFileSha256,
            current.fileSha256));
}

bool MatchesDesired(const ApoGlobalInstallJournalOperation& operation,
    const ApoGlobalInstallOperationSnapshot& current) {
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
        return operation.desiredKeyExists == current.keyExists &&
            SameValue(operation.desiredValue, current.registryValue);
    }
    if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) {
        return operation.desiredFileExists == current.fileExists &&
            (!current.fileExists ||
                (SameName(operation.desiredFileSha256, current.fileSha256) &&
                    SameApoGlobalInstallFileDacl(
                        operation.desiredFileDaclSddl, current.fileDaclSddl)));
    }
    return operation.desiredFileExists == current.fileExists &&
        (!current.fileExists || SameName(operation.desiredFileSha256,
            current.fileSha256));
}

}  // namespace

bool SameApoGlobalInstallFileDacl(std::wstring_view left,
    std::wstring_view right) {
    if (left == right) return true;
    const auto leftDacl = left.find(L"D:");
    const auto rightDacl = right.find(L"D:");
    if (leftDacl == std::wstring_view::npos ||
        rightDacl == std::wstring_view::npos ||
        left.substr(0, leftDacl) != right.substr(0, rightDacl)) {
        return false;
    }
    const auto leftAceList = left.find(L'(', leftDacl + 2);
    const auto rightAceList = right.find(L'(', rightDacl + 2);
    if (leftAceList == std::wstring_view::npos ||
        rightAceList == std::wstring_view::npos ||
        left.substr(leftAceList) != right.substr(rightAceList)) {
        return false;
    }
    auto withoutAutoInherited = [](std::wstring_view flags, bool* valid) {
        std::wstring result;
        result.reserve(flags.size());
        bool removed = false;
        for (std::size_t index = 0; index < flags.size(); ++index) {
            const bool autoInherited = index + 1 < flags.size() &&
                (flags[index] == L'A' || flags[index] == L'a') &&
                (flags[index + 1] == L'I' || flags[index + 1] == L'i');
            if (autoInherited && !removed) {
                ++index;
                removed = true;
                continue;
            }
            if (autoInherited) {
                *valid = false;
                return std::wstring{};
            }
            result.push_back(flags[index]);
        }
        return result;
    };
    bool leftFlagsValid = true;
    bool rightFlagsValid = true;
    const auto leftFlags = withoutAutoInherited(
        left.substr(leftDacl + 2, leftAceList - leftDacl - 2), &leftFlagsValid);
    const auto rightFlags = withoutAutoInherited(
        right.substr(rightDacl + 2, rightAceList - rightDacl - 2), &rightFlagsValid);
    return leftFlagsValid && rightFlagsValid && leftFlags == rightFlags;
}

bool ValidateApoGlobalInstallJournal(const ApoGlobalInstallJournal& journal,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    const std::filesystem::path source(journal.sourceDllPath);
    const std::filesystem::path target(journal.targetDllPath);
    const std::wstring endpointSuffix = L"." + journal.endpointGuid;
    if ((journal.schemaVersion != 2 && journal.schemaVersion != 3) ||
        journal.revision == 0 ||
        !IsCanonicalGuid(journal.transactionId) ||
        (journal.isRestore && !IsCanonicalGuid(journal.relatedTransactionId)) ||
        (!journal.isRestore && !journal.relatedTransactionId.empty()) ||
        !ValidString(journal.endpointId, false) ||
        !IsCanonicalGuid(journal.endpointGuid) ||
        journal.endpointId.size() < endpointSuffix.size() ||
        !SameName(std::wstring_view(journal.endpointId).substr(
                journal.endpointId.size() - endpointSuffix.size()), endpointSuffix) ||
        journal.osBuild < 19041 || !source.is_absolute() || !target.is_absolute() ||
        !SameName(source.filename().native(), kDllFileName) ||
        !SameName(target.filename().native(), kDllFileName) ||
        !IsSha256(journal.dllSha256) || !IsSha256(journal.managerSha256) ||
        !ValidString(journal.dllSignerName, false) ||
        !IsSha256(journal.dllSignerThumbprint) || journal.startedAtFileTime == 0 ||
        journal.operations.empty() ||
        journal.operations.size() > kMaxOperations ||
        !ValidString(journal.lastError)) {
        SetError(errorMessage, L"传统 APO 事务日志的版本、身份、路径或长度字段无效。");
        return false;
    }
    if (!journal.originalFx.keyExists ||
        !SameName(journal.originalFx.endpointId, journal.endpointId) ||
        !SameName(journal.originalFx.endpointGuid, journal.endpointGuid) ||
        journal.originalFx.values.size() > kMaxFxSnapshotValues) {
        SetError(errorMessage, L"传统 APO 事务日志的原始端点 FxProperties 快照无效。");
        return false;
    }
    const auto phaseValue = static_cast<std::uint32_t>(journal.phase);
    if (phaseValue > static_cast<std::uint32_t>(ApoGlobalInstallJournalPhase::Conflict)) {
        SetError(errorMessage, L"传统 APO 事务日志阶段值无效。");
        return false;
    }
    bool sawUnapplied = false;
    bool sawConflict = false;
    bool sawPlannedAfterConflict = false;
    bool sawIntentAfterConflict = false;
    for (const auto& operation : journal.operations) {
        const auto kindValue = static_cast<std::uint32_t>(operation.kind);
        const auto stateValue = static_cast<std::uint32_t>(operation.state);
        if (kindValue > static_cast<std::uint32_t>(ApoGlobalInstallOperationKind::ApoDllFileAccess) ||
            (journal.schemaVersion == 2 &&
                operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) ||
            stateValue > static_cast<std::uint32_t>(ApoGlobalInstallOperationState::Conflict) ||
            !ValidString(operation.objectPath, false) ||
            !ValidString(operation.valueName) ||
            (operation.expectedValue.has_value() &&
                (!ValidString(operation.expectedValue->name) ||
                    !SameName(operation.expectedValue->name,
                        operation.valueName) ||
                    operation.expectedValue->data.size() > kMaxRegistryValueSize)) ||
            (operation.desiredValue.has_value() &&
                (!ValidString(operation.desiredValue->name) ||
                    !SameName(operation.desiredValue->name,
                        operation.valueName) ||
                    operation.desiredValue->data.size() > kMaxRegistryValueSize))) {
            SetError(errorMessage, L"传统 APO 事务日志包含无效操作字段。");
            return false;
        }
        if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue) {
            const bool policyReadOnly = SameName(operation.objectPath, kAudioPolicyPath) &&
                operation.expectedKeyExists == operation.desiredKeyExists &&
                SameValue(operation.expectedValue, operation.desiredValue);
            if ((!IsAllowedRegistryPath(operation.objectPath, journal.endpointGuid,
                    journal.allowUnprotectedAudio) && !policyReadOnly) ||
                (!operation.expectedKeyExists && operation.expectedValue.has_value()) ||
                (!operation.desiredKeyExists && operation.desiredValue.has_value()) ||
                operation.expectedFileExists || operation.desiredFileExists ||
                !operation.expectedFileSha256.empty() ||
                !operation.desiredFileSha256.empty() ||
                !operation.expectedFileDaclSddl.empty() ||
                !operation.desiredFileDaclSddl.empty()) {
                SetError(errorMessage, L"事务日志中的注册表路径或状态超出允许范围。");
                return false;
            }
        } else if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFile) {
            if (!SameName(operation.objectPath, journal.targetDllPath) ||
                operation.expectedValue.has_value() || operation.desiredValue.has_value() ||
                !operation.valueName.empty() ||
                (operation.expectedFileExists
                    ? !IsSha256(operation.expectedFileSha256)
                    : !operation.expectedFileSha256.empty()) ||
                (operation.desiredFileExists
                    ? !IsSha256(operation.desiredFileSha256)
                    : !operation.desiredFileSha256.empty()) ||
                (operation.desiredFileExists && !SameName(
                    operation.desiredFileSha256, journal.dllSha256)) ||
                !operation.expectedFileDaclSddl.empty() ||
                !operation.desiredFileDaclSddl.empty()) {
                SetError(errorMessage, L"事务日志中的 APO DLL 文件操作身份无效。");
                return false;
            }
        } else {
            const bool daclPrepared = !operation.expectedFileDaclSddl.empty() &&
                ValidString(operation.expectedFileDaclSddl, false) &&
                ValidString(operation.desiredFileDaclSddl, false);
            const bool daclPending = operation.expectedFileDaclSddl.empty() &&
                operation.desiredFileDaclSddl.empty() &&
                operation.state == ApoGlobalInstallOperationState::Planned;
            if (journal.schemaVersion != 3 ||
                !SameName(operation.objectPath, journal.targetDllPath) ||
                operation.expectedValue.has_value() || operation.desiredValue.has_value() ||
                !operation.valueName.empty() || !operation.expectedFileExists ||
                !operation.desiredFileExists ||
                !IsSha256(operation.expectedFileSha256) ||
                !IsSha256(operation.desiredFileSha256) ||
                !SameName(operation.expectedFileSha256, journal.dllSha256) ||
                !SameName(operation.desiredFileSha256, journal.dllSha256) ||
                (!daclPrepared && !daclPending) ||
                operation.expectedFileDaclSddl.size() > kMaxStringLength ||
                operation.desiredFileDaclSddl.size() > kMaxStringLength) {
                SetError(errorMessage, L"事务日志中的 APO DLL 服务访问权限操作无效。");
                return false;
            }
        }
        if (operation.state == ApoGlobalInstallOperationState::Conflict) {
            if (journal.phase != ApoGlobalInstallJournalPhase::Conflict ||
                sawConflict || sawUnapplied) {
                SetError(errorMessage,
                    L"事务日志冲突操作必须是唯一的首个未完成操作。");
                return false;
            }
            sawConflict = true;
            sawUnapplied = true;
        } else if (operation.state == ApoGlobalInstallOperationState::Applied) {
            if (sawUnapplied && (!sawConflict || sawPlannedAfterConflict ||
                    sawIntentAfterConflict)) {
                SetError(errorMessage,
                    L"事务日志操作顺序无效：未完成操作之后存在已完成操作。");
                return false;
            }
        } else if (sawConflict) {
            if (operation.state == ApoGlobalInstallOperationState::IntentDurable) {
                if (sawIntentAfterConflict || sawPlannedAfterConflict) {
                    SetError(errorMessage,
                        L"冲突后的持久化意图必须唯一且位于计划操作之前。");
                    return false;
                }
                sawIntentAfterConflict = true;
            } else {
                sawPlannedAfterConflict = true;
            }
        } else {
            if (operation.state ==
                    ApoGlobalInstallOperationState::IntentDurable && sawUnapplied) {
                SetError(errorMessage,
                    L"事务日志只能为首个未完成操作保留持久化意图。");
                return false;
            }
            sawUnapplied = true;
        }
    }
    return true;
}

bool IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
    const ApoGlobalInstallJournal& journal, std::size_t operationIndex) noexcept {
    if (!journal.isRestore || operationIndex >= journal.operations.size()) return false;
    const auto& operation = journal.operations[operationIndex];
    if (operation.state != ApoGlobalInstallOperationState::Applied &&
        operation.state != ApoGlobalInstallOperationState::Conflict) {
        return false;
    }
    const auto laterOperations = journal.operations.begin() +
        static_cast<std::ptrdiff_t>(operationIndex + 1);
    if (operation.kind == ApoGlobalInstallOperationKind::RegistryValue &&
        operation.desiredKeyExists && !operation.desiredValue.has_value()) {
        return std::any_of(laterOperations, journal.operations.end(),
            [&operation](const auto& candidate) {
                return candidate.kind == ApoGlobalInstallOperationKind::RegistryValue &&
                    candidate.state == ApoGlobalInstallOperationState::Applied &&
                    SameName(candidate.objectPath, operation.objectPath) &&
                    !candidate.desiredKeyExists && !candidate.desiredValue.has_value();
            });
    }
    if (operation.kind == ApoGlobalInstallOperationKind::ApoDllFileAccess) {
        return std::any_of(laterOperations, journal.operations.end(),
            [&operation](const auto& candidate) {
                return candidate.kind == ApoGlobalInstallOperationKind::ApoDllFile &&
                    candidate.state == ApoGlobalInstallOperationState::Applied &&
                    SameName(candidate.objectPath, operation.objectPath) &&
                    !candidate.desiredFileExists;
            });
    }
    return false;
}

ApoGlobalInstallRecoveryPlan PlanApoGlobalInstallJournalRecovery(
    const ApoGlobalInstallJournal& journal, std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current) {
    ApoGlobalInstallRecoveryPlan plan;
    if (!ValidateApoGlobalInstallJournal(journal, &plan.reason)) return plan;
    if (operationIndex >= journal.operations.size()) {
        plan.action = ApoGlobalInstallRecoveryAction::OutOfOrder;
        plan.reason = L"传统 APO 事务操作索引超出范围。";
        return plan;
    }
    for (std::size_t index = 0; index < operationIndex; ++index) {
        if (journal.operations[index].state != ApoGlobalInstallOperationState::Applied) {
            plan.action = ApoGlobalInstallRecoveryAction::OutOfOrder;
            plan.reason = L"前序传统 APO 事务操作尚未完成。";
            return plan;
        }
    }
    const auto& operation = journal.operations[operationIndex];
    if (operation.state == ApoGlobalInstallOperationState::Conflict) {
        plan.action = ApoGlobalInstallRecoveryAction::Conflict;
        plan.reason = L"该传统 APO 操作已记录冲突。";
        return plan;
    }
    if (operation.state == ApoGlobalInstallOperationState::Applied) {
        plan.action = MatchesDesired(operation, current)
            ? ApoGlobalInstallRecoveryAction::AlreadyApplied
            : ApoGlobalInstallRecoveryAction::Conflict;
        plan.reason = plan.action == ApoGlobalInstallRecoveryAction::AlreadyApplied
            ? L"操作已应用，当前状态与日志一致。"
            : L"已应用操作的系统状态发生变化，拒绝覆盖。";
        return plan;
    }
    if (operation.state == ApoGlobalInstallOperationState::Planned) {
        plan.action = MatchesExpected(operation, current)
            ? ApoGlobalInstallRecoveryAction::Execute
            : ApoGlobalInstallRecoveryAction::Conflict;
        plan.reason = plan.action == ApoGlobalInstallRecoveryAction::Execute
            ? L"当前状态匹配写前快照，可以先持久化执行意图。"
            : L"当前状态不匹配写前快照，拒绝覆盖。";
        return plan;
    }
    if (MatchesDesired(operation, current)) {
        plan.action = ApoGlobalInstallRecoveryAction::RecordAppliedAfterCrash;
        plan.reason = L"系统已达到目标状态，可将掉电前写入记录确认为完成。";
    } else if (MatchesExpected(operation, current)) {
        plan.action = ApoGlobalInstallRecoveryAction::RetryAfterCrash;
        plan.reason = L"系统仍处于写前状态，可安全重试持久化操作。";
    } else {
        plan.action = ApoGlobalInstallRecoveryAction::Conflict;
        plan.reason = L"当前状态既非写前状态也非目标状态，拒绝覆盖。";
    }
    return plan;
}

bool BeginApoGlobalInstallJournalOperation(ApoGlobalInstallJournal* journal,
    std::size_t operationIndex, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoGlobalInstallJournal(*journal, errorMessage) ||
        operationIndex >= journal->operations.size()) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 事务操作索引或日志无效。";
        }
        return false;
    }
    const auto phaseAllowed = journal->isRestore
        ? (journal->phase == ApoGlobalInstallJournalPhase::RestorePending ||
            journal->phase == ApoGlobalInstallJournalPhase::Restoring)
        : (journal->phase == ApoGlobalInstallJournalPhase::Prepared ||
            journal->phase == ApoGlobalInstallJournalPhase::Applying);
    if (!phaseAllowed || journal->operations[operationIndex].state !=
            ApoGlobalInstallOperationState::Planned ||
        std::any_of(journal->operations.begin(),
            journal->operations.begin() + static_cast<std::ptrdiff_t>(operationIndex),
            [](const auto& operation) {
                return operation.state != ApoGlobalInstallOperationState::Applied;
            })) {
        SetError(errorMessage, L"传统 APO 事务当前阶段或操作顺序不允许写入意图。");
        return false;
    }
    journal->operations[operationIndex].state =
        ApoGlobalInstallOperationState::IntentDurable;
    journal->phase = journal->isRestore
        ? ApoGlobalInstallJournalPhase::Restoring
        : ApoGlobalInstallJournalPhase::Applying;
    ++journal->revision;
    return true;
}

bool CompleteApoGlobalInstallJournalOperation(ApoGlobalInstallJournal* journal,
    std::size_t operationIndex, const ApoGlobalInstallOperationSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoGlobalInstallJournal(*journal, errorMessage) ||
        operationIndex >= journal->operations.size() ||
        journal->operations[operationIndex].state !=
            ApoGlobalInstallOperationState::IntentDurable ||
        !MatchesDesired(journal->operations[operationIndex], current)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 写入回读与持久化目标不一致。";
        }
        return false;
    }
    journal->operations[operationIndex].state = ApoGlobalInstallOperationState::Applied;
    journal->lastError.clear();
    const bool allApplied = std::all_of(journal->operations.begin(),
        journal->operations.end(), [](const auto& operation) {
            return operation.state == ApoGlobalInstallOperationState::Applied;
        });
    if (allApplied) {
        journal->phase = journal->isRestore
            ? ApoGlobalInstallJournalPhase::Restored
            : ApoGlobalInstallJournalPhase::AppliedPendingValidation;
    }
    ++journal->revision;
    return true;
}

bool RecordApoGlobalInstallJournalOperationRecovered(
    ApoGlobalInstallJournal* journal, std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoGlobalInstallJournal(*journal, errorMessage) ||
        operationIndex >= journal->operations.size() ||
        journal->operations[operationIndex].state !=
            ApoGlobalInstallOperationState::IntentDurable ||
        !MatchesDesired(journal->operations[operationIndex], current)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 恢复确认操作无效。";
        }
        return false;
    }
    journal->operations[operationIndex].state = ApoGlobalInstallOperationState::Applied;
    journal->lastError.clear();
    const bool allApplied = std::all_of(journal->operations.begin(),
        journal->operations.end(), [](const auto& operation) {
            return operation.state == ApoGlobalInstallOperationState::Applied;
        });
    if (allApplied) {
        journal->phase = journal->isRestore
            ? ApoGlobalInstallJournalPhase::Restored
            : ApoGlobalInstallJournalPhase::AppliedPendingValidation;
    }
    ++journal->revision;
    return true;
}

bool MarkApoGlobalInstallJournalConflict(ApoGlobalInstallJournal* journal,
    std::size_t operationIndex, std::wstring reason,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoGlobalInstallJournal(*journal, errorMessage) ||
        operationIndex >= journal->operations.size() || !ValidString(reason, false)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 冲突记录参数无效。";
        }
        return false;
    }
    ApoGlobalInstallJournal conflicted = *journal;
    conflicted.operations[operationIndex].state =
        ApoGlobalInstallOperationState::Conflict;
    conflicted.phase = ApoGlobalInstallJournalPhase::Conflict;
    conflicted.lastError = std::move(reason);
    ++conflicted.revision;
    if (!ValidateApoGlobalInstallJournal(conflicted, errorMessage)) return false;
    *journal = std::move(conflicted);
    return true;
}

bool ResolveApoGlobalInstallJournalConflict(ApoGlobalInstallJournal* journal,
    std::size_t operationIndex,
    const ApoGlobalInstallOperationSnapshot& current,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoGlobalInstallJournal(*journal,
            errorMessage) || operationIndex >= journal->operations.size()) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 冲突操作索引或事务日志无效。";
        }
        return false;
    }
    const auto suffixBegin = journal->operations.begin() +
        static_cast<std::ptrdiff_t>(operationIndex + 1);
    const bool suffixIsPlanned = std::all_of(suffixBegin,
        journal->operations.end(), [](const auto& operation) {
            return operation.state == ApoGlobalInstallOperationState::Planned;
        });
    if (journal->phase != ApoGlobalInstallJournalPhase::Conflict ||
        journal->operations[operationIndex].state !=
            ApoGlobalInstallOperationState::Conflict ||
        std::any_of(journal->operations.begin(),
            journal->operations.begin() + static_cast<std::ptrdiff_t>(operationIndex),
            [](const auto& operation) {
                return operation.state != ApoGlobalInstallOperationState::Applied;
            })) {
        SetError(errorMessage,
            L"冲突恢复只允许处理首个冲突操作，且其前序操作必须全部已完成。");
        return false;
    }
    const bool currentMatchesDesired = MatchesDesired(
        journal->operations[operationIndex], current);
    const bool currentMatchesExpected = MatchesExpected(
        journal->operations[operationIndex], current);
    if (!currentMatchesDesired && !currentMatchesExpected) {
        SetError(errorMessage,
            L"冲突对象当前状态仍不匹配已记录的写前快照或事务目标。");
        return false;
    }
    if (currentMatchesExpected && !suffixIsPlanned && suffixBegin !=
            journal->operations.end()) {
        SetError(errorMessage,
            L"冲突对象已回到写前状态，但后续操作已开始；不能安全自动续装。");
        return false;
    }

    ApoGlobalInstallJournal resolved = *journal;
    resolved.operations[operationIndex].state = currentMatchesDesired
        ? ApoGlobalInstallOperationState::Applied
        : ApoGlobalInstallOperationState::Planned;
    resolved.phase = resolved.isRestore
        ? ApoGlobalInstallJournalPhase::RestorePending
        : ApoGlobalInstallJournalPhase::Applying;
    resolved.lastError.clear();
    const bool allApplied = std::all_of(resolved.operations.begin(),
        resolved.operations.end(), [](const auto& operation) {
            return operation.state == ApoGlobalInstallOperationState::Applied;
        });
    if (allApplied) {
        resolved.phase = resolved.isRestore
            ? ApoGlobalInstallJournalPhase::Restored
            : ApoGlobalInstallJournalPhase::AppliedPendingValidation;
    }
    ++resolved.revision;
    if (!ValidateApoGlobalInstallJournal(resolved, errorMessage)) return false;
    *journal = std::move(resolved);
    return true;
}

bool ResolveApoGlobalInstallJournalConflictAfterAppliedRemoval(
    ApoGlobalInstallJournal* journal, std::size_t operationIndex,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoGlobalInstallJournal(*journal,
            errorMessage) || journal->phase != ApoGlobalInstallJournalPhase::Conflict ||
        operationIndex >= journal->operations.size() ||
        journal->operations[operationIndex].state !=
            ApoGlobalInstallOperationState::Conflict ||
        !IsApoGlobalRestoreOperationSupersededByAppliedRemoval(
            *journal, operationIndex)) {
        SetError(errorMessage,
            L"冲突操作不属于已完成删除所覆盖的全局 APO 恢复状态。");
        return false;
    }
    for (std::size_t index = 0; index < journal->operations.size(); ++index) {
        if (index != operationIndex &&
            journal->operations[index].state !=
                ApoGlobalInstallOperationState::Applied) {
            SetError(errorMessage,
                L"仅当冲突以外的恢复操作都已完成时，才能记录该删除结果。");
            return false;
        }
    }

    ApoGlobalInstallJournal resolved = *journal;
    resolved.operations[operationIndex].state =
        ApoGlobalInstallOperationState::Applied;
    resolved.phase = ApoGlobalInstallJournalPhase::Restored;
    resolved.lastError.clear();
    ++resolved.revision;
    if (!ValidateApoGlobalInstallJournal(resolved, errorMessage)) return false;
    *journal = std::move(resolved);
    return true;
}

bool SaveApoGlobalInstallJournal(const std::wstring& path,
    const ApoGlobalInstallJournal& journal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!ValidString(path, false) || !ValidateApoGlobalInstallJournal(journal, errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 事务日志路径无效。";
        }
        return false;
    }
    const std::wstring lockPath = path + L".lock";
    HANDLE lock = CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法独占传统 APO 事务日志锁。 ");
        return false;
    }
    HandleGuard lockGuard(lock);

    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            SetError(errorMessage, L"传统 APO 事务日志路径指向目录。");
            return false;
        }
        ApoGlobalInstallJournal previous;
        std::wstring loadError;
        if (!LoadApoGlobalInstallJournal(path, &previous, &loadError) ||
            !SameName(previous.transactionId, journal.transactionId) ||
            journal.revision <= previous.revision) {
            SetError(errorMessage, L"现有日志无效、事务标识不匹配或 revision 未递增，拒绝覆盖。");
            return false;
        }
    } else {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            SetError(errorMessage, L"无法检查现有传统 APO 事务日志。");
            return false;
        }
    }

    std::vector<std::uint8_t> payload;
    if (!SerializePayload(journal, &payload) || payload.size() > kMaxJournalSize ||
        payload.size() > (std::numeric_limits<std::uint32_t>::max)()) {
        SetError(errorMessage, L"传统 APO 事务日志超出编码限制。");
        return false;
    }
    ByteWriter header;
    for (const auto byte : kFileMagic) header.PutU8(byte);
    header.PutU32(kFileVersion);
    header.PutU32(static_cast<std::uint32_t>(payload.size()));
    header.PutU32(Crc32(payload.data(), payload.size()));
    auto fileBytes = header.TakeBytes();
    fileBytes.insert(fileBytes.end(), payload.begin(), payload.end());

    std::wstring temporaryPath;
    HANDLE temporary = INVALID_HANDLE_VALUE;
    DWORD createError = ERROR_SUCCESS;
    for (unsigned int attempt = 0; attempt < 16; ++attempt) {
        temporaryPath = path + L".tmp." + std::to_wstring(journal.revision) + L"." +
            std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(attempt);
        temporary = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        if (temporary != INVALID_HANDLE_VALUE) break;
        createError = GetLastError();
        if (createError != ERROR_FILE_EXISTS && createError != ERROR_ALREADY_EXISTS) break;
    }
    if (temporary == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法创建传统 APO 事务日志临时文件。");
        return false;
    }
    HandleGuard temporaryGuard(temporary);
    if (!WriteExact(temporaryGuard.get(), fileBytes.data(), fileBytes.size()) ||
        !FlushFileBuffers(temporaryGuard.get())) {
        SetError(errorMessage, L"传统 APO 事务日志写入或刷新失败。");
        return false;
    }
    if (!temporaryGuard.Close()) {
        SetError(errorMessage, L"关闭传统 APO 事务日志临时文件失败。");
        return false;
    }
    if (!MoveFileExW(temporaryPath.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        SetError(errorMessage, L"传统 APO 事务日志原子替换失败。");
        return false;
    }
    return true;
}

bool LoadApoGlobalInstallJournal(const std::wstring& path,
    ApoGlobalInstallJournal* journal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidString(path, false)) {
        SetError(errorMessage, L"传统 APO 事务日志读取参数无效。");
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法打开传统 APO 事务日志。");
        return false;
    }
    HandleGuard fileGuard(file);
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(fileGuard.get(), &fileSize) || fileSize.QuadPart <
            static_cast<LONGLONG>(kFileHeaderSize) ||
        fileSize.QuadPart > static_cast<LONGLONG>(kFileHeaderSize + kMaxJournalSize)) {
        SetError(errorMessage, L"传统 APO 事务日志长度无效或超出上限。");
        return false;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fileSize.QuadPart));
    if (!ReadExact(fileGuard.get(), bytes.data(), bytes.size()) ||
        !std::equal(kFileMagic.begin(), kFileMagic.end(), bytes.begin())) {
        SetError(errorMessage, L"传统 APO 事务日志读取失败或文件标识无效。");
        return false;
    }
    ByteReader header(bytes.data() + kFileMagic.size(),
        bytes.size() - kFileMagic.size());
    std::uint32_t version = 0;
    std::uint32_t payloadSize = 0;
    std::uint32_t expectedCrc = 0;
    if (!header.GetU32(&version) || !header.GetU32(&payloadSize) ||
        !header.GetU32(&expectedCrc) || version != kFileVersion ||
        payloadSize != header.remaining()) {
        SetError(errorMessage, L"传统 APO 事务日志版本或长度字段无效。");
        return false;
    }
    const auto* payload = bytes.data() + kFileHeaderSize;
    if (Crc32(payload, payloadSize) != expectedCrc) {
        SetError(errorMessage, L"传统 APO 事务日志校验和不匹配。");
        return false;
    }
    ApoGlobalInstallJournal decoded;
    if (!DeserializePayload(payload, payloadSize, &decoded) ||
        !ValidateApoGlobalInstallJournal(decoded, errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"传统 APO 事务日志编码无效。";
        }
        return false;
    }
    *journal = std::move(decoded);
    return true;
}

}  // namespace meeting_audio
