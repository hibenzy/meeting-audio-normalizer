#include "meeting_audio/apo_install_journal.h"

#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/system_gain_apo.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace meeting_audio {
namespace {

constexpr std::array<std::uint8_t, 8> kFileMagic = {
    'M', 'A', 'N', 'A', 'P', 'O', 'J', '1'};
constexpr std::uint32_t kFileVersion = 1;
constexpr std::size_t kFileHeaderSize = 20;
constexpr std::size_t kMaxJournalSize = 16 * 1024 * 1024;
constexpr std::size_t kMaxStringLength = 32767;
constexpr std::size_t kMaxRegistryValueSize = 1024 * 1024;
constexpr std::size_t kMaxRegistryValues = 4096;
constexpr std::size_t kMaxOperations = 512;
constexpr wchar_t kFxAssociationValueName[] =
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},0";

void SetError(std::wstring* errorMessage, const std::wstring& message) {
    if (errorMessage != nullptr) *errorMessage = message;
}

bool SameName(std::wstring_view left, std::wstring_view right) {
    if (left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
        right.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool ValidString(std::wstring_view value, bool mayBeEmpty = true) {
    return (mayBeEmpty || !value.empty()) && value.size() <= kMaxStringLength &&
        value.find(L'\0') == std::wstring_view::npos;
}

bool ValidValue(const ApoFxRegistryValue& value) {
    return ValidString(value.name, false) &&
        value.data.size() <= kMaxRegistryValueSize;
}

bool SameFxValue(const std::optional<ApoFxRegistryValue>& left,
    const std::optional<ApoFxRegistryValue>& right) {
    if (left.has_value() != right.has_value()) return false;
    if (!left.has_value()) return true;
    return SameName(left->name, right->name) && left->type == right->type &&
        left->data == right->data;
}

const ApoFxRegistryValue* FindValue(const ApoEndpointFxSnapshot& snapshot,
    std::wstring_view name) {
    const auto found = std::find_if(snapshot.values.begin(), snapshot.values.end(),
        [name](const ApoFxRegistryValue& value) {
            return SameName(value.name, name);
        });
    return found == snapshot.values.end() ? nullptr : &*found;
}

std::optional<ApoFxRegistryValue> FindOptionalValue(
    const ApoEndpointFxSnapshot& snapshot, std::wstring_view name) {
    const auto* found = FindValue(snapshot, name);
    if (found == nullptr) return std::nullopt;
    return *found;
}

bool HasValidEndpointGuidIdentity(const ApoEndpointFxSnapshot& snapshot) {
    if (!ValidString(snapshot.endpointId, false) ||
        !ValidString(snapshot.endpointGuid, false) ||
        snapshot.endpointId.back() != L'}') {
        return false;
    }
    const std::size_t guidStart = snapshot.endpointId.rfind(L".{");
    if (guidStart == std::wstring::npos) return false;
    const std::wstring endpointGuid = snapshot.endpointId.substr(guidStart + 1);
    GUID parsedGuid{};
    if (FAILED(CLSIDFromString(endpointGuid.c_str(), &parsedGuid))) return false;
    std::array<wchar_t, 40> canonicalGuid{};
    if (StringFromGUID2(parsedGuid, canonicalGuid.data(),
            static_cast<int>(canonicalGuid.size())) == 0) {
        return false;
    }
    return SameName(canonicalGuid.data(), snapshot.endpointGuid);
}

ApoFxRegistryValue MakeEfxMultiString(
    const std::vector<std::wstring>& chain) {
    ApoFxRegistryValue value;
    value.name = kCompositeEfxEndpointEffectValueName;
    value.type = REG_MULTI_SZ;
    std::wstring multiString;
    for (const auto& clsid : chain) {
        if (clsid.empty() || clsid.find(L'\0') != std::wstring::npos) return {};
        multiString.append(clsid);
        multiString.push_back(L'\0');
    }
    multiString.push_back(L'\0');
    if (chain.empty()) multiString.push_back(L'\0');
    value.data.resize(multiString.size() * sizeof(wchar_t));
    std::memcpy(value.data.data(), multiString.data(), value.data.size());
    return value;
}

bool ValidAudioInterfaceSnapshot(const ApoAudioInterfaceFxSnapshot& snapshot);

ApoEndpointFxSnapshot AsEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& endpoint,
    const ApoAudioInterfaceFxSnapshot& interfaceFx) {
    ApoEndpointFxSnapshot result;
    result.endpointId = endpoint.endpointId;
    result.endpointGuid = endpoint.endpointGuid;
    result.keyExists = interfaceFx.keyExists;
    result.values = interfaceFx.values;
    return result;
}

bool BuildAudioInterfaceCompositeOperation(
    const ApoInstallJournalDeviceSnapshot& current,
    const std::vector<std::wstring>& targetChain,
    ApoInstallJournalOperation* operation,
    bool* needed,
    std::wstring* errorMessage) {
    if (operation == nullptr || needed == nullptr ||
        !ValidAudioInterfaceSnapshot(current.audioInterfaceFx) ||
        !current.audioInterfaceFx.available ||
        !current.audioInterfaceFx.keyExists) {
        SetError(errorMessage,
            L"所选端点未解析到带有效 FX\0 关联属性的音频接口");
        return false;
    }
    const auto interfaceFx = AsEndpointFxSnapshot(current.endpointFx,
        current.audioInterfaceFx);
    std::vector<std::wstring> existingChain;
    if (!ExtractApoEndpointEfxChain(interfaceFx, &existingChain)) {
        SetError(errorMessage,
            L"无法安全解析所选音频接口的 EFX 效果顺序");
        return false;
    }
    std::size_t targetIndex = 0;
    for (const auto& clsid : existingChain) {
        while (targetIndex < targetChain.size() &&
            !SameName(targetChain[targetIndex], clsid)) {
            ++targetIndex;
        }
        if (targetIndex == targetChain.size()) {
            SetError(errorMessage,
                L"接口级 Composite EFX 含端点效果链以外的 APO；为保留 OEM 顺序拒绝覆盖");
            return false;
        }
        ++targetIndex;
    }
    const auto* existingComposite = FindValue(interfaceFx,
        kCompositeEfxEndpointEffectValueName);
    const auto desired = MakeEfxMultiString(targetChain);
    if (!ValidValue(desired) || desired.data.empty()) {
        SetError(errorMessage, L"无法构造接口级 Composite EFX 值");
        return false;
    }
    *needed = existingComposite == nullptr ||
        !SameFxValue(std::optional<ApoFxRegistryValue>(*existingComposite), desired);
    if (!*needed) return true;
    ApoInstallJournalOperation result;
    result.kind = ApoInstallJournalOperationKind::SetFxValue;
    result.storeKind = ApoInstallJournalStoreKind::AudioInterfaceFx;
    result.valueName = kCompositeEfxEndpointEffectValueName;
    result.expectedKeyExists = true;
    if (existingComposite != nullptr) result.expectedCurrent = *existingComposite;
    result.desiredKeyExists = true;
    result.desiredValue = desired;
    *operation = std::move(result);
    return true;
}

bool ValidSnapshot(const ApoEndpointFxSnapshot& snapshot) {
    if (!ValidString(snapshot.endpointId, false) ||
        !ValidString(snapshot.endpointGuid, false) ||
        snapshot.values.size() > kMaxRegistryValues ||
        (!snapshot.keyExists && !snapshot.values.empty())) {
        return false;
    }
    for (std::size_t index = 0; index < snapshot.values.size(); ++index) {
        const auto& value = snapshot.values[index];
        if (!ValidValue(value)) return false;
        for (std::size_t prior = 0; prior < index; ++prior) {
            if (SameName(snapshot.values[prior].name, value.name)) return false;
        }
    }
    return true;
}

bool ValidAudioInterfaceSnapshot(const ApoAudioInterfaceFxSnapshot& snapshot) {
    if (!snapshot.available) {
        return snapshot.interfaceId.empty() && snapshot.pinCategoryGuid.empty() &&
            !snapshot.keyExists && snapshot.values.empty();
    }
    if (!ValidString(snapshot.interfaceId, false) ||
        !ValidString(snapshot.pinCategoryGuid, false) ||
        snapshot.values.size() > kMaxRegistryValues ||
        (!snapshot.keyExists && !snapshot.values.empty())) {
        return false;
    }
    GUID pinCategory{};
    if (FAILED(CLSIDFromString(snapshot.pinCategoryGuid.c_str(), &pinCategory))) {
        return false;
    }
    for (std::size_t index = 0; index < snapshot.values.size(); ++index) {
        if (!ValidValue(snapshot.values[index])) return false;
        for (std::size_t prior = 0; prior < index; ++prior) {
            if (SameName(snapshot.values[prior].name, snapshot.values[index].name)) {
                return false;
            }
        }
    }
    const auto association = std::find_if(snapshot.values.begin(),
        snapshot.values.end(), [](const ApoFxRegistryValue& value) {
            return SameName(value.name, kFxAssociationValueName);
        });
    if (association == snapshot.values.end() || association->type != REG_SZ ||
        association->data.size() < sizeof(wchar_t) ||
        association->data.size() % sizeof(wchar_t) != 0) {
        return false;
    }
    const auto* associationText = reinterpret_cast<const wchar_t*>(
        association->data.data());
    const std::size_t associationLength = association->data.size() / sizeof(wchar_t);
    if (associationText[associationLength - 1] != L'\0' ||
        std::find(associationText, associationText + associationLength - 1,
            L'\0') != associationText + associationLength - 1) {
        return false;
    }
    GUID associationGuid{};
    if (FAILED(CLSIDFromString(associationText, &associationGuid)) ||
        FAILED(CLSIDFromString(snapshot.pinCategoryGuid.c_str(), &pinCategory))) {
        return false;
    }
    return InlineIsEqualGUID(associationGuid, GUID_NULL) ||
        InlineIsEqualGUID(associationGuid, pinCategory);
}

bool MatchesDeviceIdentity(const ApoInstallJournal& journal,
    const ApoInstallJournalDeviceSnapshot& current) {
    return ValidSnapshot(current.endpointFx) &&
        ValidString(current.endpointInstanceId, false) &&
        ValidString(current.parentInstanceId, false) &&
        ValidString(current.componentInstanceId) &&
        ValidString(current.componentHardwareId) &&
        ValidString(current.publishedInfPath) &&
        ValidString(current.driverVersion) &&
        current.osBuild == journal.osBuild &&
        SameName(journal.endpointId, current.endpointFx.endpointId) &&
        SameName(journal.endpointGuid, current.endpointFx.endpointGuid) &&
        SameName(journal.endpointInstanceId, current.endpointInstanceId) &&
        SameName(journal.parentInstanceId, current.parentInstanceId) &&
        SameName(journal.componentInstanceId, current.componentInstanceId) &&
        SameName(journal.componentHardwareId, current.componentHardwareId) &&
        SameName(journal.publishedInfPath, current.publishedInfPath) &&
        SameName(journal.driverVersion, current.driverVersion) &&
        (!journal.originalAudioInterfaceFx.available ||
            (current.audioInterfaceFx.available &&
                SameName(journal.originalAudioInterfaceFx.interfaceId,
                    current.audioInterfaceFx.interfaceId) &&
                SameName(journal.originalAudioInterfaceFx.pinCategoryGuid,
                    current.audioInterfaceFx.pinCategoryGuid)));
}

bool MatchesExpected(const ApoInstallJournalOperation& operation,
    bool keyExists, const std::vector<ApoFxRegistryValue>& values);
bool MatchesDesired(const ApoInstallJournalOperation& operation,
    bool keyExists, const std::vector<ApoFxRegistryValue>& values);

bool GetOperationValues(const ApoInstallJournalDeviceSnapshot& snapshot,
    ApoInstallJournalStoreKind storeKind, bool* keyExists,
    const std::vector<ApoFxRegistryValue>** values) {
    if (keyExists == nullptr || values == nullptr) return false;
    if (storeKind == ApoInstallJournalStoreKind::EndpointFx) {
        *keyExists = snapshot.endpointFx.keyExists;
        *values = &snapshot.endpointFx.values;
        return true;
    }
    if (storeKind == ApoInstallJournalStoreKind::AudioInterfaceFx &&
        snapshot.audioInterfaceFx.available) {
        *keyExists = snapshot.audioInterfaceFx.keyExists;
        *values = &snapshot.audioInterfaceFx.values;
        return true;
    }
    return false;
}

bool IsSha256(std::wstring_view value) {
    if (value.empty()) return true;
    if (value.size() != 64) return false;
    return std::all_of(value.begin(), value.end(), [](wchar_t character) {
        return (character >= L'0' && character <= L'9') ||
            (character >= L'a' && character <= L'f') ||
            (character >= L'A' && character <= L'F');
    });
}

class ByteWriter {
public:
    void PutU8(std::uint8_t value) { bytes_.push_back(value); }

    void PutU16(std::uint16_t value) {
        bytes_.push_back(static_cast<std::uint8_t>(value & 0xff));
        bytes_.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
    }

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
        if (!ValidString(value) || value.size() > (std::numeric_limits<std::uint32_t>::max)()) {
            return false;
        }
        PutU32(static_cast<std::uint32_t>(value.size()));
        for (const wchar_t character : value) {
            PutU16(static_cast<std::uint16_t>(character));
        }
        return bytes_.size() <= kMaxJournalSize;
    }

    bool PutValue(const ApoFxRegistryValue& value) {
        if (!PutString(value.name) ||
            value.data.size() > kMaxRegistryValueSize ||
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

    bool PutSnapshot(const ApoEndpointFxSnapshot& snapshot) {
        if (!PutString(snapshot.endpointId) || !PutString(snapshot.endpointGuid)) {
            return false;
        }
        PutU8(snapshot.keyExists ? 1 : 0);
        PutU32(static_cast<std::uint32_t>(snapshot.values.size()));
        for (const auto& value : snapshot.values) {
            if (!PutValue(value)) return false;
        }
        return bytes_.size() <= kMaxJournalSize;
    }

    bool PutAudioInterfaceSnapshot(const ApoAudioInterfaceFxSnapshot& snapshot) {
        PutU8(snapshot.available ? 1 : 0);
        if (!PutString(snapshot.interfaceId) ||
            !PutString(snapshot.pinCategoryGuid)) return false;
        PutU8(snapshot.keyExists ? 1 : 0);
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

class ByteReader {
public:
    ByteReader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    bool GetU8(std::uint8_t* value) {
        if (value == nullptr || remaining() < 1) return false;
        *value = data_[offset_++];
        return true;
    }

    bool GetU16(std::uint16_t* value) {
        if (value == nullptr || remaining() < 2) return false;
        *value = static_cast<std::uint16_t>(data_[offset_]) |
            static_cast<std::uint16_t>(data_[offset_ + 1] << 8);
        offset_ += 2;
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
        std::wstring result;
        result.reserve(length);
        for (std::uint32_t index = 0; index < length; ++index) {
            std::uint16_t character = 0;
            if (!GetU16(&character) || character == 0) return false;
            result.push_back(static_cast<wchar_t>(character));
        }
        *value = std::move(result);
        return true;
    }

    bool GetValue(ApoFxRegistryValue* value) {
        if (value == nullptr) return false;
        ApoFxRegistryValue result;
        std::uint32_t type = 0;
        std::uint32_t dataSize = 0;
        if (!GetString(&result.name) || result.name.empty() ||
            !GetU32(&type) || !GetU32(&dataSize) ||
            dataSize > kMaxRegistryValueSize || remaining() < dataSize) {
            return false;
        }
        result.type = static_cast<DWORD>(type);
        result.data.assign(data_ + offset_, data_ + offset_ + dataSize);
        offset_ += dataSize;
        *value = std::move(result);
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

    bool GetSnapshot(ApoEndpointFxSnapshot* snapshot) {
        if (snapshot == nullptr) return false;
        ApoEndpointFxSnapshot result;
        std::uint8_t keyExists = 0;
        std::uint32_t valueCount = 0;
        if (!GetString(&result.endpointId) || !GetString(&result.endpointGuid) ||
            !GetU8(&keyExists) || keyExists > 1 || !GetU32(&valueCount) ||
            valueCount > kMaxRegistryValues) {
            return false;
        }
        result.keyExists = keyExists != 0;
        result.values.reserve(valueCount);
        for (std::uint32_t index = 0; index < valueCount; ++index) {
            ApoFxRegistryValue value;
            if (!GetValue(&value)) return false;
            result.values.push_back(std::move(value));
        }
        *snapshot = std::move(result);
        return true;
    }

    bool GetAudioInterfaceSnapshot(ApoAudioInterfaceFxSnapshot* snapshot) {
        if (snapshot == nullptr) return false;
        ApoAudioInterfaceFxSnapshot result;
        std::uint8_t available = 0;
        std::uint8_t keyExists = 0;
        std::uint32_t valueCount = 0;
        if (!GetU8(&available) || available > 1 ||
            !GetString(&result.interfaceId) ||
            !GetString(&result.pinCategoryGuid) ||
            !GetU8(&keyExists) || keyExists > 1 || !GetU32(&valueCount) ||
            valueCount > kMaxRegistryValues) {
            return false;
        }
        result.available = available != 0;
        result.keyExists = keyExists != 0;
        result.values.reserve(valueCount);
        for (std::uint32_t index = 0; index < valueCount; ++index) {
            ApoFxRegistryValue value;
            if (!GetValue(&value)) return false;
            result.values.push_back(std::move(value));
        }
        *snapshot = std::move(result);
        return true;
    }

    bool AtEnd() const noexcept { return offset_ == size_; }
    std::size_t remaining() const noexcept { return size_ - offset_; }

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

bool SerializePayload(const ApoInstallJournal& journal,
    std::vector<std::uint8_t>* payload) {
    if (payload == nullptr) return false;
    ByteWriter writer;
    writer.PutU32(journal.schemaVersion);
    writer.PutU64(journal.revision);
    writer.PutString(journal.transactionId);
    writer.PutString(journal.relatedTransactionId);
    writer.PutU32(static_cast<std::uint32_t>(journal.phase));
    writer.PutString(journal.endpointId);
    writer.PutString(journal.endpointGuid);
    writer.PutString(journal.endpointInstanceId);
    writer.PutString(journal.parentInstanceId);
    writer.PutU32(journal.osBuild);
    writer.PutString(journal.componentInstanceId);
    writer.PutString(journal.componentHardwareId);
    writer.PutString(journal.publishedInfPath);
    writer.PutString(journal.driverVersion);
    writer.PutString(journal.packageInfName);
    writer.PutString(journal.packageSha256);
    writer.PutString(journal.catalogSha256);
    if (!writer.PutSnapshot(journal.originalFx) ||
        (journal.schemaVersion >= 2 &&
            !writer.PutAudioInterfaceSnapshot(journal.originalAudioInterfaceFx)) ||
        journal.operations.size() > kMaxOperations) {
        return false;
    }
    writer.PutU32(static_cast<std::uint32_t>(journal.operations.size()));
    for (const auto& operation : journal.operations) {
        writer.PutU32(static_cast<std::uint32_t>(operation.kind));
        writer.PutU32(static_cast<std::uint32_t>(operation.state));
        if (journal.schemaVersion >= 2) {
            writer.PutU32(static_cast<std::uint32_t>(operation.storeKind));
        }
        if (!writer.PutString(operation.valueName)) return false;
        writer.PutU8(operation.expectedKeyExists ? 1 : 0);
        if (!writer.PutOptionalValue(operation.expectedCurrent)) return false;
        writer.PutU8(operation.desiredKeyExists ? 1 : 0);
        if (!writer.PutOptionalValue(operation.desiredValue)) return false;
    }
    if (!writer.PutString(journal.lastError) ||
        writer.Bytes().size() > kMaxJournalSize) {
        return false;
    }
    *payload = writer.TakeBytes();
    return true;
}

bool DeserializePayload(const std::uint8_t* data, std::size_t size,
    ApoInstallJournal* journal) {
    if (journal == nullptr) return false;
    ByteReader reader(data, size);
    ApoInstallJournal decoded;
    std::uint32_t phase = 0;
    std::uint32_t operationCount = 0;
    if (!reader.GetU32(&decoded.schemaVersion) ||
        !reader.GetU64(&decoded.revision) ||
        !reader.GetString(&decoded.transactionId) ||
        !reader.GetString(&decoded.relatedTransactionId) ||
        !reader.GetU32(&phase) ||
        !reader.GetString(&decoded.endpointId) ||
        !reader.GetString(&decoded.endpointGuid) ||
        !reader.GetString(&decoded.endpointInstanceId) ||
        !reader.GetString(&decoded.parentInstanceId) ||
        !reader.GetU32(&decoded.osBuild) ||
        !reader.GetString(&decoded.componentInstanceId) ||
        !reader.GetString(&decoded.componentHardwareId) ||
        !reader.GetString(&decoded.publishedInfPath) ||
        !reader.GetString(&decoded.driverVersion) ||
        !reader.GetString(&decoded.packageInfName) ||
        !reader.GetString(&decoded.packageSha256) ||
        !reader.GetString(&decoded.catalogSha256) ||
        !reader.GetSnapshot(&decoded.originalFx) ||
        (decoded.schemaVersion >= 2 &&
            !reader.GetAudioInterfaceSnapshot(&decoded.originalAudioInterfaceFx)) ||
        !reader.GetU32(&operationCount) || operationCount > kMaxOperations) {
        return false;
    }
    decoded.phase = static_cast<ApoInstallJournalPhase>(phase);
    decoded.operations.reserve(operationCount);
    for (std::uint32_t index = 0; index < operationCount; ++index) {
        ApoInstallJournalOperation operation;
        std::uint32_t kind = 0;
        std::uint32_t state = 0;
        std::uint32_t storeKind = 0;
        std::uint8_t expectedKeyExists = 0;
        std::uint8_t desiredKeyExists = 0;
        if (!reader.GetU32(&kind) || !reader.GetU32(&state) ||
            (decoded.schemaVersion >= 2 && !reader.GetU32(&storeKind)) ||
            !reader.GetString(&operation.valueName) ||
            !reader.GetU8(&expectedKeyExists) || expectedKeyExists > 1 ||
            !reader.GetOptionalValue(&operation.expectedCurrent) ||
            !reader.GetU8(&desiredKeyExists) || desiredKeyExists > 1 ||
            !reader.GetOptionalValue(&operation.desiredValue)) {
            return false;
        }
        operation.kind = static_cast<ApoInstallJournalOperationKind>(kind);
        operation.storeKind = static_cast<ApoInstallJournalStoreKind>(storeKind);
        operation.state = static_cast<ApoInstallJournalOperationState>(state);
        operation.expectedKeyExists = expectedKeyExists != 0;
        operation.desiredKeyExists = desiredKeyExists != 0;
        decoded.operations.push_back(std::move(operation));
    }
    if (!reader.GetString(&decoded.lastError) || !reader.AtEnd()) return false;
    *journal = std::move(decoded);
    return true;
}

bool IsOptionalValueEqual(const std::vector<ApoFxRegistryValue>& values,
    std::wstring_view name, const std::optional<ApoFxRegistryValue>& expected) {
    const auto found = std::find_if(values.begin(), values.end(),
        [name](const ApoFxRegistryValue& value) {
            return SameName(value.name, name);
        });
    return SameFxValue(found == values.end()
            ? std::optional<ApoFxRegistryValue>{}
            : std::optional<ApoFxRegistryValue>{*found}, expected);
}

bool MatchesExpected(const ApoInstallJournalOperation& operation,
    bool keyExists, const std::vector<ApoFxRegistryValue>& values) {
    if (keyExists != operation.expectedKeyExists) return false;
    switch (operation.kind) {
    case ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
        return !keyExists && values.empty();
    case ApoInstallJournalOperationKind::SetFxValue:
    case ApoInstallJournalOperationKind::DeleteFxValue:
        return keyExists && IsOptionalValueEqual(values,
            operation.valueName, operation.expectedCurrent);
    case ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
        return keyExists && values.empty();
    }
    return false;
}

bool MatchesDesired(const ApoInstallJournalOperation& operation,
    bool keyExists, const std::vector<ApoFxRegistryValue>& values) {
    if (keyExists != operation.desiredKeyExists) return false;
    switch (operation.kind) {
    case ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
        return keyExists;
    case ApoInstallJournalOperationKind::SetFxValue:
        return keyExists && IsOptionalValueEqual(values,
            operation.valueName, operation.desiredValue);
    case ApoInstallJournalOperationKind::DeleteFxValue: {
        const auto found = std::find_if(values.begin(), values.end(),
            [&operation](const ApoFxRegistryValue& value) {
                return SameName(value.name, operation.valueName);
            });
        return keyExists && found == values.end();
    }
    case ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
        return !keyExists && values.empty();
    }
    return false;
}

std::size_t FirstIncompleteOperation(const ApoInstallJournal& journal) {
    const auto found = std::find_if(journal.operations.begin(), journal.operations.end(),
        [](const ApoInstallJournalOperation& operation) {
            return operation.state != ApoInstallJournalOperationState::Applied;
        });
    return static_cast<std::size_t>(found - journal.operations.begin());
}

bool IncrementRevision(ApoInstallJournal* journal, std::wstring* errorMessage) {
    if (journal->revision == (std::numeric_limits<std::uint64_t>::max)()) {
        SetError(errorMessage, L"事务日志版本号已耗尽");
        return false;
    }
    ++journal->revision;
    return true;
}

bool AdvanceOperation(ApoInstallJournal* journal, std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current, bool recovered,
    std::wstring* errorMessage) {
    if (journal == nullptr) {
        SetError(errorMessage, L"事务日志为空");
        return false;
    }
    if (!ValidateApoInstallJournal(*journal, errorMessage)) return false;
    if (!MatchesDeviceIdentity(*journal, current)) {
        SetError(errorMessage, L"完成操作时的端点快照无效或身份不匹配");
        return false;
    }
    if (operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal)) {
        SetError(errorMessage, L"只能按顺序推进下一条未完成操作");
        return false;
    }
    auto updated = *journal;
    auto& operation = updated.operations[operationIndex];
    if (operation.state != ApoInstallJournalOperationState::IntentDurable ||
        (updated.phase != ApoInstallJournalPhase::Applying &&
            updated.phase != ApoInstallJournalPhase::Restoring)) {
        SetError(errorMessage, recovered
            ? L"只有已持久化意图的操作才能从重启状态标记完成"
            : L"只有已持久化意图的操作才能标记完成");
        return false;
    }
    bool keyExists = false;
    const std::vector<ApoFxRegistryValue>* values = nullptr;
    if (!GetOperationValues(current, operation.storeKind, &keyExists, &values) ||
        !MatchesDesired(operation, keyExists, *values)) {
        SetError(errorMessage, L"当前效果存储尚未达到日志记录的目标状态");
        return false;
    }
    operation.state = ApoInstallJournalOperationState::Applied;
    if (!IncrementRevision(&updated, errorMessage)) return false;
    if (FirstIncompleteOperation(updated) == updated.operations.size()) {
        updated.phase = updated.phase == ApoInstallJournalPhase::Restoring
            ? ApoInstallJournalPhase::Restored
            : ApoInstallJournalPhase::AppliedPendingValidation;
    }
    if (!ValidateApoInstallJournal(updated, errorMessage)) return false;
    *journal = std::move(updated);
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

bool ValidateApoInstallJournal(const ApoInstallJournal& journal,
    std::wstring* errorMessage) {
    const auto fail = [errorMessage](const wchar_t* message) {
        SetError(errorMessage, message);
        return false;
    };
    if ((journal.schemaVersion != 1 && journal.schemaVersion != 2) ||
        journal.revision == 0 ||
        !ValidString(journal.transactionId, false) ||
        !ValidString(journal.relatedTransactionId) ||
        !ValidString(journal.endpointId, false) ||
        !ValidString(journal.endpointGuid, false) ||
        !ValidString(journal.endpointInstanceId, false) ||
        !ValidString(journal.parentInstanceId, false) ||
        !ValidString(journal.componentInstanceId) ||
        !ValidString(journal.componentHardwareId) ||
        !ValidString(journal.publishedInfPath) ||
        !ValidString(journal.driverVersion) ||
        !ValidString(journal.packageInfName) ||
        !ValidString(journal.packageSha256) ||
        !ValidString(journal.catalogSha256) ||
        !ValidString(journal.lastError) ||
        !IsSha256(journal.packageSha256) || !IsSha256(journal.catalogSha256) ||
        !ValidSnapshot(journal.originalFx) ||
        (journal.schemaVersion == 1 &&
            (journal.originalAudioInterfaceFx.available ||
                !journal.originalAudioInterfaceFx.interfaceId.empty() ||
                !journal.originalAudioInterfaceFx.values.empty())) ||
        (journal.schemaVersion >= 2 &&
            !ValidAudioInterfaceSnapshot(journal.originalAudioInterfaceFx)) ||
        journal.osBuild < 19041 ||
        journal.operations.size() > kMaxOperations) {
        return fail(L"事务日志身份、版本、摘要或快照字段无效");
    }
    if (!SameName(journal.endpointId, journal.originalFx.endpointId) ||
        !SameName(journal.endpointGuid, journal.originalFx.endpointGuid)) {
        return fail(L"原始 FxProperties 快照与事务端点身份不一致");
    }

    struct SimulatedStore {
        bool keyExists = false;
        std::vector<ApoFxRegistryValue> values;
    } endpointStore{journal.originalFx.keyExists, journal.originalFx.values},
      interfaceStore{journal.originalAudioInterfaceFx.keyExists,
          journal.originalAudioInterfaceFx.values};
    std::size_t intentCount = 0;
    bool sawUnapplied = false;
    bool sawConflict = false;
    for (std::size_t index = 0; index < journal.operations.size(); ++index) {
        const auto& operation = journal.operations[index];
        if (operation.storeKind > ApoInstallJournalStoreKind::AudioInterfaceFx ||
            (journal.schemaVersion == 1 &&
                operation.storeKind != ApoInstallJournalStoreKind::EndpointFx) ||
            (operation.storeKind == ApoInstallJournalStoreKind::AudioInterfaceFx &&
                (!journal.originalAudioInterfaceFx.available ||
                    (!SameName(operation.valueName,
                            kCompositeEfxEndpointEffectValueName) &&
                        !SameName(operation.valueName,
                            kLegacyEfxEndpointEffectValueName))))) {
            return fail(L"操作目标效果存储无效或未包含在原始快照中");
        }
        auto& store = operation.storeKind == ApoInstallJournalStoreKind::EndpointFx
            ? endpointStore : interfaceStore;
        if (operation.expectedKeyExists != store.keyExists) {
            return fail(L"操作序列中的 FxProperties 键状态不连续");
        }
        if (operation.state == ApoInstallJournalOperationState::IntentDurable) {
            ++intentCount;
        }
        if (operation.state != ApoInstallJournalOperationState::Applied) {
            sawUnapplied = true;
        } else if (sawUnapplied) {
            return fail(L"事务日志包含越过未完成步骤的已完成操作");
        }
        if (operation.state == ApoInstallJournalOperationState::Conflict) {
            sawConflict = true;
        } else if (sawConflict && operation.state != ApoInstallJournalOperationState::Planned) {
            return fail(L"冲突步骤之后存在非待执行操作");
        }

        switch (operation.kind) {
        case ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
            if (operation.expectedKeyExists || operation.desiredKeyExists != true ||
                !operation.valueName.empty() || operation.expectedCurrent.has_value() ||
                operation.desiredValue.has_value() || store.keyExists ||
                !store.values.empty()) {
                return fail(L"创建 FxProperties 键的操作字段无效");
            }
            store.keyExists = true;
            break;
        case ApoInstallJournalOperationKind::SetFxValue: {
            if (!store.keyExists || !operation.desiredKeyExists ||
                !ValidString(operation.valueName, false) ||
                !operation.desiredValue.has_value() ||
                !ValidValue(*operation.desiredValue) ||
                (operation.expectedCurrent.has_value() &&
                    !ValidValue(*operation.expectedCurrent)) ||
                !SameName(operation.desiredValue->name, operation.valueName) ||
                (operation.expectedCurrent.has_value() &&
                    !SameName(operation.expectedCurrent->name, operation.valueName)) ||
                SameFxValue(operation.expectedCurrent, operation.desiredValue)) {
                return fail(L"设置 FxProperties 值的操作字段无效");
            }
            const auto current = std::find_if(store.values.begin(), store.values.end(),
                [&operation](const ApoFxRegistryValue& value) {
                    return SameName(value.name, operation.valueName);
                });
            std::optional<ApoFxRegistryValue> currentValue;
            if (current != store.values.end()) currentValue = *current;
            if (!SameFxValue(currentValue, operation.expectedCurrent)) {
                return fail(L"设置 FxProperties 值的前置值与原始快照不一致");
            }
            if (current == store.values.end()) {
                store.values.push_back(*operation.desiredValue);
            } else {
                *current = *operation.desiredValue;
            }
            break;
        }
        case ApoInstallJournalOperationKind::DeleteFxValue: {
            if (!store.keyExists || !operation.desiredKeyExists ||
                !ValidString(operation.valueName, false) ||
                !operation.expectedCurrent.has_value() ||
                !ValidValue(*operation.expectedCurrent) ||
                !SameName(operation.expectedCurrent->name, operation.valueName) ||
                operation.desiredValue.has_value()) {
                return fail(L"删除 FxProperties 值的操作字段无效");
            }
            const auto current = std::find_if(store.values.begin(), store.values.end(),
                [&operation](const ApoFxRegistryValue& value) {
                    return SameName(value.name, operation.valueName);
                });
            if (current == store.values.end() ||
                !SameFxValue(std::optional<ApoFxRegistryValue>(*current),
                    operation.expectedCurrent)) {
                return fail(L"删除 FxProperties 值的前置值与原始快照不一致");
            }
            store.values.erase(current);
            break;
        }
        case ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
            if (!store.keyExists || operation.desiredKeyExists ||
                !operation.valueName.empty() || operation.expectedCurrent.has_value() ||
                operation.desiredValue.has_value() || !store.values.empty() ||
                std::any_of(journal.operations.begin() + index + 1,
                    journal.operations.end(), [&operation](const auto& later) {
                        return later.storeKind == operation.storeKind;
                    })) {
                return fail(L"删除空 FxProperties 键的操作字段或位置无效");
            }
            store.keyExists = false;
            break;
        default:
            return fail(L"事务日志包含未知的操作类型");
        }
        if (operation.state > ApoInstallJournalOperationState::Conflict) {
            return fail(L"事务日志包含未知的操作状态");
        }
    }
    if (intentCount > 1) return fail(L"事务日志同时包含多个未决写入意图");
    if (journal.phase > ApoInstallJournalPhase::Conflict) {
        return fail(L"事务日志包含未知阶段");
    }
    const bool allApplied = FirstIncompleteOperation(journal) == journal.operations.size();
    const bool allPlanned = std::all_of(journal.operations.begin(), journal.operations.end(),
        [](const ApoInstallJournalOperation& operation) {
            return operation.state == ApoInstallJournalOperationState::Planned;
        });
    if ((journal.phase == ApoInstallJournalPhase::Prepared && !allPlanned) ||
        (journal.phase == ApoInstallJournalPhase::RestorePending &&
            (!allPlanned || journal.relatedTransactionId.empty())) ||
        ((journal.phase == ApoInstallJournalPhase::Restoring ||
            journal.phase == ApoInstallJournalPhase::Restored) &&
            journal.relatedTransactionId.empty()) ||
        (journal.phase == ApoInstallJournalPhase::AppliedPendingValidation && !allApplied) ||
        (journal.phase == ApoInstallJournalPhase::Restored && !allApplied) ||
        (journal.phase == ApoInstallJournalPhase::Conflict && journal.lastError.empty())) {
        return fail(L"事务日志阶段与逐步执行状态不一致");
    }
    if (sawConflict && journal.phase != ApoInstallJournalPhase::Conflict) {
        return fail(L"包含冲突操作的日志必须处于 Conflict 阶段");
    }
    return true;
}

bool BuildApoInstallJournalForEndpoint(
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring transactionId,
    std::wstring packageSha256,
    std::wstring catalogSha256,
    ApoInstallJournal* journal,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidString(transactionId, false) ||
        !ValidString(packageSha256, false) || !IsSha256(packageSha256) ||
        !ValidString(catalogSha256, false) || !IsSha256(catalogSha256) ||
        !ValidSnapshot(current.endpointFx) ||
        !ValidAudioInterfaceSnapshot(current.audioInterfaceFx) ||
        !current.audioInterfaceFx.available ||
        !HasValidEndpointGuidIdentity(current.endpointFx) ||
        !ValidString(current.endpointInstanceId, false) ||
        !ValidString(current.parentInstanceId, false) ||
        !ValidString(current.componentInstanceId, false) ||
        !SameName(current.componentHardwareId,
            kSystemGainApoComponentHardwareId) ||
        !ValidString(current.publishedInfPath, false) ||
        current.driverVersion != kSystemGainApoComponentDriverVersion ||
        current.osBuild < 19041) {
        SetError(errorMessage, L"安装事务的端点、组件或包身份无效");
        return false;
    }

    const auto endpointStatus =
        ClassifyApoEndpointFxSnapshot(current.endpointFx).status;
    const bool existingProductReference = endpointStatus ==
        ApoInstallPreflightStatus::ProductApoReferenceFound;
    if (!existingProductReference &&
        !CanAppendApoToEndpointEfxChain(endpointStatus)) {
        SetError(errorMessage,
            L"端点效果链状态不允许追加组件化 APO，拒绝生成安装日志");
        return false;
    }

    std::vector<std::wstring> existingEfxChain;
    if (!ExtractApoEndpointEfxChain(current.endpointFx, &existingEfxChain)) {
        SetError(errorMessage, L"无法从端点快照安全读取原有 EFX 顺序");
        return false;
    }

    const auto* compositeEfx = FindValue(current.endpointFx,
        kCompositeEfxEndpointEffectValueName);
    const auto* legacyEfx = FindValue(current.endpointFx,
        kLegacyEfxEndpointEffectValueName);
    const auto appendLegacyEfx = [&]() {
        if (legacyEfx == nullptr) return true;
        ApoEndpointFxSnapshot legacySnapshot = current.endpointFx;
        legacySnapshot.values.assign(1, *legacyEfx);
        std::vector<std::wstring> legacyChain;
        if (!ExtractApoEndpointEfxChain(legacySnapshot, &legacyChain)) {
            return false;
        }

        std::array<wchar_t, 40> componentizedClsidBuffer{};
        if (existingProductReference &&
            StringFromGUID2(CLSID_SystemGainApoComponentized,
                componentizedClsidBuffer.data(),
                static_cast<int>(componentizedClsidBuffer.size())) == 0) {
            return false;
        }
        for (const auto& clsid : legacyChain) {
            const auto alreadyPresent = std::find_if(existingEfxChain.begin(),
                existingEfxChain.end(), [&clsid](const std::wstring& existing) {
                    return SameName(existing, clsid);
                });
            if (alreadyPresent != existingEfxChain.end()) continue;

            auto insertionPoint = existingEfxChain.end();
            if (existingProductReference) {
                insertionPoint = std::find_if(existingEfxChain.begin(),
                    existingEfxChain.end(), [&componentizedClsidBuffer](
                        const std::wstring& existing) {
                        return SameName(existing,
                            componentizedClsidBuffer.data());
                    });
            }
            existingEfxChain.insert(insertionPoint, clsid);
        }
        return true;
    };
    if (!appendLegacyEfx()) {
        SetError(errorMessage,
            L"无法安全解析并合并旧式 EFX 属性中的 APO 引用");
        return false;
    }

    ApoInstallJournal prepared;
    prepared.transactionId = std::move(transactionId);
    prepared.endpointId = current.endpointFx.endpointId;
    prepared.endpointGuid = current.endpointFx.endpointGuid;
    prepared.endpointInstanceId = current.endpointInstanceId;
    prepared.parentInstanceId = current.parentInstanceId;
    prepared.osBuild = current.osBuild;
    prepared.componentInstanceId = current.componentInstanceId;
    prepared.componentHardwareId = current.componentHardwareId;
    prepared.publishedInfPath = current.publishedInfPath;
    prepared.driverVersion = current.driverVersion;
    prepared.packageInfName = kSystemGainApoComponentInfName;
    prepared.packageSha256 = std::move(packageSha256);
    prepared.catalogSha256 = std::move(catalogSha256);
    prepared.originalFx = current.endpointFx;
    prepared.originalAudioInterfaceFx = current.audioInterfaceFx;

    if (existingProductReference) {
        std::array<wchar_t, 40> componentizedClsidBuffer{};
        std::array<wchar_t, 40> legacyClsidBuffer{};
        if (StringFromGUID2(CLSID_SystemGainApoComponentized,
                componentizedClsidBuffer.data(),
                static_cast<int>(componentizedClsidBuffer.size())) == 0 ||
            StringFromGUID2(CLSID_SystemGainApo, legacyClsidBuffer.data(),
                static_cast<int>(legacyClsidBuffer.size())) == 0) {
            SetError(errorMessage, L"无法读取现有 APO CLSID 身份");
            return false;
        }
        const auto countClsid = [](const std::vector<std::wstring>& clsids,
                                    std::wstring_view expected) {
            return static_cast<std::size_t>(std::count_if(clsids.begin(),
                clsids.end(), [expected](const std::wstring& clsid) {
                    return SameName(clsid, expected);
                }));
        };
        if (countClsid(existingEfxChain, componentizedClsidBuffer.data()) != 1 ||
            countClsid(existingEfxChain, legacyClsidBuffer.data()) != 0) {
            SetError(errorMessage,
                L"现有产品 EFX 引用不是唯一的组件化 APO；拒绝把经典全局 APO 当作已安装组件");
            return false;
        }
        if (legacyEfx != nullptr) {
            ApoInstallJournalOperation removeLegacy;
            removeLegacy.kind = ApoInstallJournalOperationKind::DeleteFxValue;
            removeLegacy.valueName = kLegacyEfxEndpointEffectValueName;
            removeLegacy.expectedKeyExists = current.endpointFx.keyExists;
            removeLegacy.expectedCurrent = *legacyEfx;
            removeLegacy.desiredKeyExists = true;
            prepared.operations.push_back(std::move(removeLegacy));

            const auto migratedComposite = MakeEfxMultiString(existingEfxChain);
            if (!ValidValue(migratedComposite) ||
                migratedComposite.data.empty()) {
                SetError(errorMessage,
                    L"无法构造合并旧式 EFX 属性的 Composite EFX 值");
                return false;
            }
            if (compositeEfx == nullptr ||
                !SameFxValue(FindOptionalValue(current.endpointFx,
                    kCompositeEfxEndpointEffectValueName), migratedComposite)) {
                ApoInstallJournalOperation setComposite;
                setComposite.kind = ApoInstallJournalOperationKind::SetFxValue;
                setComposite.valueName = kCompositeEfxEndpointEffectValueName;
                setComposite.expectedKeyExists = current.endpointFx.keyExists;
                setComposite.expectedCurrent = FindOptionalValue(
                    current.endpointFx, setComposite.valueName);
                setComposite.desiredKeyExists = true;
                setComposite.desiredValue = migratedComposite;
                prepared.operations.push_back(std::move(setComposite));
            }
        }
        ApoInstallJournalOperation interfaceComposite;
        bool addInterfaceComposite = false;
        if (!BuildAudioInterfaceCompositeOperation(current, existingEfxChain,
                &interfaceComposite, &addInterfaceComposite, errorMessage)) {
            return false;
        }
        if (addInterfaceComposite) {
            prepared.operations.insert(prepared.operations.begin(),
                std::move(interfaceComposite));
        }
        if (!ValidateApoInstallJournal(prepared, errorMessage)) return false;
        *journal = std::move(prepared);
        return true;
    }

    if (legacyEfx != nullptr) {
        ApoInstallJournalOperation removeLegacy;
        removeLegacy.kind = ApoInstallJournalOperationKind::DeleteFxValue;
        removeLegacy.valueName = kLegacyEfxEndpointEffectValueName;
        removeLegacy.expectedKeyExists = current.endpointFx.keyExists;
        removeLegacy.expectedCurrent = *legacyEfx;
        removeLegacy.desiredKeyExists = true;
        prepared.operations.push_back(std::move(removeLegacy));
    }

    ApoInstallJournalOperation setComposite;
    setComposite.kind = ApoInstallJournalOperationKind::SetFxValue;
    setComposite.valueName = kCompositeEfxEndpointEffectValueName;
    setComposite.expectedKeyExists = true;
    setComposite.expectedCurrent = FindOptionalValue(current.endpointFx,
        setComposite.valueName);
    setComposite.desiredKeyExists = true;
    std::array<wchar_t, 40> componentizedClsidBuffer{};
    if (StringFromGUID2(CLSID_SystemGainApoComponentized,
            componentizedClsidBuffer.data(),
            static_cast<int>(componentizedClsidBuffer.size())) == 0) {
        SetError(errorMessage, L"无法读取组件化 APO CLSID 身份");
        return false;
    }
    existingEfxChain.emplace_back(componentizedClsidBuffer.data());
    setComposite.desiredValue = MakeEfxMultiString(existingEfxChain);
    if (!setComposite.desiredValue.has_value() ||
        !ValidValue(*setComposite.desiredValue) ||
        setComposite.desiredValue->data.empty()) {
        SetError(errorMessage, L"无法构造组件化 APO 的 Composite EFX 值");
        return false;
    }
    prepared.operations.push_back(std::move(setComposite));
    ApoInstallJournalOperation interfaceComposite;
    bool addInterfaceComposite = false;
    if (!BuildAudioInterfaceCompositeOperation(current, existingEfxChain,
            &interfaceComposite, &addInterfaceComposite, errorMessage)) {
        return false;
    }
    if (addInterfaceComposite) {
        prepared.operations.insert(prepared.operations.begin(),
            std::move(interfaceComposite));
    }
    if (!ValidateApoInstallJournal(prepared, errorMessage)) return false;
    *journal = std::move(prepared);
    return true;
}

bool BuildApoComponentizedMigrationJournalForEndpoint(
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring transactionId,
    std::wstring packageSha256,
    std::wstring catalogSha256,
    ApoInstallJournal* journal,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr) {
        SetError(errorMessage, L"组件化迁移的日志目标为空");
        return false;
    }
    if (!ValidString(transactionId, false)) {
        SetError(errorMessage, L"组件化迁移的事务标识无效");
        return false;
    }
    if (!ValidString(packageSha256, false) || !IsSha256(packageSha256) ||
        !ValidString(catalogSha256, false) || !IsSha256(catalogSha256)) {
        SetError(errorMessage, L"组件化迁移的包或目录摘要无效");
        return false;
    }
    if (!ValidSnapshot(current.endpointFx) ||
        !ValidAudioInterfaceSnapshot(current.audioInterfaceFx) ||
        !HasValidEndpointGuidIdentity(current.endpointFx)) {
        SetError(errorMessage, L"组件化迁移的端点 FxProperties 快照或 GUID 无效");
        return false;
    }
    if (!ValidString(current.endpointInstanceId, false) ||
        !ValidString(current.parentInstanceId, false) ||
        !ValidString(current.componentInstanceId, false)) {
        SetError(errorMessage, L"组件化迁移的端点、父设备或组件实例标识无效");
        return false;
    }
    if (!SameName(current.componentHardwareId,
            kSystemGainApoComponentHardwareId)) {
        SetError(errorMessage, L"组件化迁移的硬件 ID 与本产品组件不匹配");
        return false;
    }
    if (!ValidString(current.publishedInfPath, false) ||
        current.driverVersion != kSystemGainApoComponentDriverVersion ||
        current.osBuild < 19041) {
        SetError(errorMessage, L"组件化迁移的驱动包或 Windows 版本不受支持");
        return false;
    }
    if (!CanPreserveExistingApoClassicGlobalEfxReference(current.endpointFx)) {
        SetError(errorMessage,
            L"迁移要求 Composite EFX 中存在且仅存在一个 ClassicGlobal 产品引用");
        return false;
    }

    const auto* composite = FindValue(current.endpointFx,
        kCompositeEfxEndpointEffectValueName);
    if (composite == nullptr || composite->type != REG_MULTI_SZ) {
        SetError(errorMessage,
            L"迁移只支持已核验的 Composite EFX REG_MULTI_SZ 值");
        return false;
    }
    std::vector<std::wstring> currentChain;
    std::vector<std::wstring> migratedChain;
    if (!ExtractApoEndpointEfxChain(current.endpointFx, &currentChain) ||
        !BuildComponentizedApoMigrationChain(currentChain, &migratedChain) ||
        migratedChain.size() != currentChain.size()) {
        SetError(errorMessage,
            L"无法保留当前 EFX 顺序并唯一替换 ClassicGlobal 产品引用");
        return false;
    }
    const auto desired = MakeEfxMultiString(migratedChain);
    if (!ValidValue(desired) || desired.data.empty()) {
        SetError(errorMessage, L"无法构造组件化 Composite EFX 值");
        return false;
    }

    ApoInstallJournal prepared;
    prepared.transactionId = std::move(transactionId);
    prepared.endpointId = current.endpointFx.endpointId;
    prepared.endpointGuid = current.endpointFx.endpointGuid;
    prepared.endpointInstanceId = current.endpointInstanceId;
    prepared.parentInstanceId = current.parentInstanceId;
    prepared.osBuild = current.osBuild;
    prepared.componentInstanceId = current.componentInstanceId;
    prepared.componentHardwareId = current.componentHardwareId;
    prepared.publishedInfPath = current.publishedInfPath;
    prepared.driverVersion = current.driverVersion;
    prepared.packageInfName = kSystemGainApoComponentInfName;
    prepared.packageSha256 = std::move(packageSha256);
    prepared.catalogSha256 = std::move(catalogSha256);
    prepared.originalFx = current.endpointFx;
    prepared.originalAudioInterfaceFx = current.audioInterfaceFx;

    ApoInstallJournalOperation interfaceComposite;
    bool addInterfaceComposite = false;
    if (!BuildAudioInterfaceCompositeOperation(current, migratedChain,
            &interfaceComposite, &addInterfaceComposite, errorMessage)) {
        return false;
    }
    if (addInterfaceComposite) {
        prepared.operations.push_back(std::move(interfaceComposite));
    }
    ApoInstallJournalOperation replaceComposite;
    replaceComposite.kind = ApoInstallJournalOperationKind::SetFxValue;
    replaceComposite.valueName = kCompositeEfxEndpointEffectValueName;
    replaceComposite.expectedKeyExists = true;
    replaceComposite.expectedCurrent = *composite;
    replaceComposite.desiredKeyExists = true;
    replaceComposite.desiredValue = desired;
    prepared.operations.push_back(std::move(replaceComposite));
    if (!ValidateApoInstallJournal(prepared, errorMessage)) return false;
    *journal = std::move(prepared);
    return true;
}

ApoInstallJournalRecoveryPlan PlanApoInstallJournalRecovery(
    const ApoInstallJournal& journal, std::size_t operationIndex,
    const ApoInstallJournalDeviceSnapshot& current) {
    ApoInstallJournalRecoveryPlan plan;
    if (!ValidateApoInstallJournal(journal, &plan.reason)) {
        plan.action = ApoInstallJournalRecoveryAction::InvalidJournal;
        return plan;
    }
    if (!ValidSnapshot(current.endpointFx) ||
        (journal.originalAudioInterfaceFx.available &&
            !ValidAudioInterfaceSnapshot(current.audioInterfaceFx)) ||
        !ValidString(current.endpointInstanceId, false) ||
        !ValidString(current.parentInstanceId, false) ||
        !ValidString(current.componentInstanceId) ||
        !ValidString(current.componentHardwareId) ||
        !ValidString(current.publishedInfPath) ||
        !ValidString(current.driverVersion) || current.osBuild < 19041) {
        plan.action = ApoInstallJournalRecoveryAction::InvalidSnapshot;
        plan.reason = L"当前设备身份或端点快照无效";
        return plan;
    }
    if (!MatchesDeviceIdentity(journal, current)) {
        plan.action = ApoInstallJournalRecoveryAction::EndpointMismatch;
        plan.reason = L"端点、PnP 父链、组件实例或系统版本与持久事务记录不一致";
        return plan;
    }
    if (journal.phase == ApoInstallJournalPhase::Conflict) {
        plan.action = ApoInstallJournalRecoveryAction::Conflict;
        plan.reason = L"该事务已标记为冲突，禁止自动续作";
        return plan;
    }
    if (operationIndex >= journal.operations.size()) {
        plan.action = ApoInstallJournalRecoveryAction::OutOfOrder;
        plan.reason = L"事务操作索引超出记录范围";
        return plan;
    }
    const std::size_t next = FirstIncompleteOperation(journal);
    if (operationIndex < next) {
        plan.action = ApoInstallJournalRecoveryAction::AlreadyApplied;
        plan.reason = L"此前步骤已在日志中确认完成";
        return plan;
    }
    if (operationIndex != next) {
        plan.action = ApoInstallJournalRecoveryAction::OutOfOrder;
        plan.reason = L"必须先处理前面的未完成操作";
        return plan;
    }

    const auto& operation = journal.operations[operationIndex];
    bool operationKeyExists = false;
    const std::vector<ApoFxRegistryValue>* operationValues = nullptr;
    if (!GetOperationValues(current, operation.storeKind,
            &operationKeyExists, &operationValues)) {
        plan.action = ApoInstallJournalRecoveryAction::InvalidSnapshot;
        plan.reason = L"事务目标效果存储当前不可用";
        return plan;
    }
    if (operation.state == ApoInstallJournalOperationState::Conflict) {
        plan.action = ApoInstallJournalRecoveryAction::Conflict;
        plan.reason = L"该事务操作已被标记为冲突，需要人工核对";
        return plan;
    }
    const bool matchesExpected = MatchesExpected(operation,
        operationKeyExists, *operationValues);
    const bool matchesDesired = MatchesDesired(operation,
        operationKeyExists, *operationValues);
    if (operation.state == ApoInstallJournalOperationState::Planned && matchesExpected) {
        plan.action = ApoInstallJournalRecoveryAction::Execute;
        plan.reason = L"当前值仍匹配操作前状态；执行前必须先持久化写入意图";
    } else if (operation.state == ApoInstallJournalOperationState::IntentDurable &&
        matchesDesired) {
        plan.action = ApoInstallJournalRecoveryAction::RecordAppliedAfterCrash;
        plan.reason = L"当前值匹配持久化意图的目标状态，可记录完成而无需重写";
    } else if (operation.state == ApoInstallJournalOperationState::IntentDurable &&
        matchesExpected) {
        plan.action = ApoInstallJournalRecoveryAction::RetryAfterCrash;
        plan.reason = L"当前值仍匹配操作前状态，可在重新确认预检后重试";
    } else if (operation.state == ApoInstallJournalOperationState::Applied && matchesDesired) {
        plan.action = ApoInstallJournalRecoveryAction::AlreadyApplied;
        plan.reason = L"当前值匹配已完成操作的目标状态";
    } else {
        plan.action = ApoInstallJournalRecoveryAction::Conflict;
        plan.reason = L"当前值与操作前状态和目标状态均不匹配，禁止自动覆盖";
    }
    return plan;
}

bool BuildApoInstallRestoreJournal(const ApoInstallJournal& installation,
    const ApoInstallJournalDeviceSnapshot& current, std::wstring restoreTransactionId,
    ApoInstallJournal* restoreJournal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (restoreJournal == nullptr || !ValidString(restoreTransactionId, false) ||
        restoreTransactionId == installation.transactionId ||
        !ValidateApoInstallJournal(installation, errorMessage) ||
        !ValidSnapshot(current.endpointFx)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"恢复事务参数或当前端点快照无效";
        }
        return false;
    }
    if (installation.phase != ApoInstallJournalPhase::AppliedPendingValidation ||
        !MatchesDeviceIdentity(installation, current)) {
        SetError(errorMessage, L"只有端点身份匹配且已完成写入的安装事务才能生成恢复计划");
        return false;
    }

    ApoEndpointFxSnapshot installedEndpoint = installation.originalFx;
    ApoAudioInterfaceFxSnapshot installedInterface =
        installation.originalAudioInterfaceFx;
    for (const auto& operation : installation.operations) {
        bool* keyExists = operation.storeKind == ApoInstallJournalStoreKind::EndpointFx
            ? &installedEndpoint.keyExists : &installedInterface.keyExists;
        auto* values = operation.storeKind == ApoInstallJournalStoreKind::EndpointFx
            ? &installedEndpoint.values : &installedInterface.values;
        switch (operation.kind) {
        case ApoInstallJournalOperationKind::EnsureFxPropertiesKey:
            *keyExists = true;
            break;
        case ApoInstallJournalOperationKind::SetFxValue: {
            const auto found = std::find_if(values->begin(), values->end(),
                [&operation](const ApoFxRegistryValue& value) {
                    return SameName(value.name, operation.valueName);
                });
            if (found == values->end()) {
                values->push_back(*operation.desiredValue);
            } else {
                *found = *operation.desiredValue;
            }
            break;
        }
        case ApoInstallJournalOperationKind::DeleteFxValue: {
            const auto found = std::find_if(values->begin(), values->end(),
                [&operation](const ApoFxRegistryValue& value) {
                    return SameName(value.name, operation.valueName);
                });
            if (found != values->end()) values->erase(found);
            break;
        }
        case ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty:
            if (!values->empty()) {
                SetError(errorMessage, L"安装日志中的空键删除操作无法按记录重放");
                return false;
            }
            *keyExists = false;
            break;
        }
    }

    const auto restorePlan = PlanApoEndpointFxRestore(
        installation.originalFx, installedEndpoint, current.endpointFx);
    if (restorePlan.status != ApoEndpointFxRestorePlanStatus::Ready &&
        restorePlan.status != ApoEndpointFxRestorePlanStatus::NoChanges) {
        SetError(errorMessage, restorePlan.reason);
        return false;
    }
    ApoEndpointFxRestorePlan interfaceRestorePlan;
    if (installation.originalAudioInterfaceFx.available) {
        const auto originalInterface = AsEndpointFxSnapshot(
            current.endpointFx, installation.originalAudioInterfaceFx);
        const auto installedInterfaceFx = AsEndpointFxSnapshot(
            current.endpointFx, installedInterface);
        const auto currentInterfaceFx = AsEndpointFxSnapshot(
            current.endpointFx, current.audioInterfaceFx);
        interfaceRestorePlan = PlanApoEndpointFxRestore(originalInterface,
            installedInterfaceFx, currentInterfaceFx);
        if (interfaceRestorePlan.status != ApoEndpointFxRestorePlanStatus::Ready &&
            interfaceRestorePlan.status != ApoEndpointFxRestorePlanStatus::NoChanges) {
            SetError(errorMessage, interfaceRestorePlan.reason);
            return false;
        }
    }
    const bool hasRestoreOperations =
        restorePlan.status == ApoEndpointFxRestorePlanStatus::Ready ||
        interfaceRestorePlan.status == ApoEndpointFxRestorePlanStatus::Ready;

    ApoInstallJournal restore;
    restore.transactionId = std::move(restoreTransactionId);
    restore.relatedTransactionId = installation.transactionId;
    restore.phase = hasRestoreOperations ? ApoInstallJournalPhase::RestorePending
        : ApoInstallJournalPhase::Restored;
    restore.endpointId = installation.endpointId;
    restore.endpointGuid = installation.endpointGuid;
    restore.endpointInstanceId = installation.endpointInstanceId;
    restore.parentInstanceId = installation.parentInstanceId;
    restore.osBuild = installation.osBuild;
    restore.componentInstanceId = installation.componentInstanceId;
    restore.componentHardwareId = installation.componentHardwareId;
    restore.publishedInfPath = installation.publishedInfPath;
    restore.driverVersion = installation.driverVersion;
    restore.packageInfName = installation.packageInfName;
    restore.packageSha256 = installation.packageSha256;
    restore.catalogSha256 = installation.catalogSha256;
    restore.originalFx = current.endpointFx;
    restore.originalAudioInterfaceFx = current.audioInterfaceFx;

    const auto appendRestoreOperations = [&restore](
            const ApoEndpointFxRestorePlan& plan,
            ApoInstallJournalStoreKind storeKind,
            const std::vector<ApoFxRegistryValue>& currentValues) {
        for (const auto& valueRestore : plan.values) {
            ApoInstallJournalOperation operation;
            operation.storeKind = storeKind;
            operation.valueName = valueRestore.name;
            operation.expectedKeyExists = plan.expectedKeyExists;
            operation.expectedCurrent = valueRestore.expectedCurrent;
            operation.desiredKeyExists = plan.restoreKeyExists;
            if (valueRestore.restoreTo.has_value()) {
                operation.kind = ApoInstallJournalOperationKind::SetFxValue;
                operation.desiredValue = valueRestore.restoreTo;
            } else {
                operation.kind = ApoInstallJournalOperationKind::DeleteFxValue;
            }
            restore.operations.push_back(std::move(operation));
        }

        if (plan.removeKeyIfEmpty) {
            auto finalValues = currentValues;
            for (const auto& valueRestore : plan.values) {
                const auto found = std::find_if(finalValues.begin(), finalValues.end(),
                    [&valueRestore](const ApoFxRegistryValue& value) {
                        return SameName(value.name, valueRestore.name);
                    });
                if (valueRestore.restoreTo.has_value()) {
                    if (found == finalValues.end()) {
                        finalValues.push_back(*valueRestore.restoreTo);
                    } else {
                        *found = *valueRestore.restoreTo;
                    }
                } else if (found != finalValues.end()) {
                    finalValues.erase(found);
                }
            }
            if (finalValues.empty()) {
                ApoInstallJournalOperation operation;
                operation.kind = ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty;
                operation.storeKind = storeKind;
                operation.expectedKeyExists = plan.expectedKeyExists;
                operation.desiredKeyExists = plan.restoreKeyExists;
                restore.operations.push_back(std::move(operation));
            }
        }
    };
    appendRestoreOperations(restorePlan, ApoInstallJournalStoreKind::EndpointFx,
        current.endpointFx.values);
    appendRestoreOperations(interfaceRestorePlan,
        ApoInstallJournalStoreKind::AudioInterfaceFx,
        current.audioInterfaceFx.values);
    if (!ValidateApoInstallJournal(restore, errorMessage)) return false;
    *restoreJournal = std::move(restore);
    return true;
}

bool BuildApoProductReferenceRemovalJournalForEndpoint(
    const ApoInstallJournalDeviceSnapshot& current,
    std::wstring relatedTransactionId,
    std::wstring removalTransactionId,
    ApoInstallJournal* removalJournal,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (removalJournal == nullptr ||
        !ValidString(relatedTransactionId, false) ||
        !ValidString(removalTransactionId, false) ||
        !ValidSnapshot(current.endpointFx) ||
        !HasValidEndpointGuidIdentity(current.endpointFx) ||
        !ValidString(current.endpointInstanceId, false) ||
        !ValidString(current.parentInstanceId, false) ||
        !ValidString(current.componentInstanceId) ||
        !ValidString(current.componentHardwareId) ||
        !ValidString(current.publishedInfPath) ||
        !ValidString(current.driverVersion) || current.osBuild < 19041) {
        SetError(errorMessage, L"产品 APO 引用清理事务的端点身份或事务参数无效");
        return false;
    }

    ApoEndpointFxSnapshot cleanedEndpointFx;
    if (!RemoveApoProductReferencesFromEndpointFxSnapshot(
            current.endpointFx, &cleanedEndpointFx, errorMessage)) {
        return false;
    }
    const auto restorePlan = PlanApoEndpointFxRestore(
        cleanedEndpointFx, current.endpointFx, current.endpointFx);
    if (restorePlan.status != ApoEndpointFxRestorePlanStatus::Ready) {
        SetError(errorMessage, restorePlan.reason);
        return false;
    }
    ApoEndpointFxRestorePlan interfaceRestorePlan;
    if (current.audioInterfaceFx.available) {
        const auto interfaceFx = AsEndpointFxSnapshot(current.endpointFx,
            current.audioInterfaceFx);
        const auto interfaceStatus =
            ClassifyApoEndpointFxSnapshot(interfaceFx).status;
        if (interfaceStatus == ApoInstallPreflightStatus::ProductApoReferenceFound) {
            ApoEndpointFxSnapshot cleanedInterfaceFx;
            if (!RemoveApoProductReferencesFromEndpointFxSnapshot(
                    interfaceFx, &cleanedInterfaceFx, errorMessage)) {
                return false;
            }
            interfaceRestorePlan = PlanApoEndpointFxRestore(
                cleanedInterfaceFx, interfaceFx, interfaceFx);
            if (interfaceRestorePlan.status != ApoEndpointFxRestorePlanStatus::Ready &&
                interfaceRestorePlan.status != ApoEndpointFxRestorePlanStatus::NoChanges) {
                SetError(errorMessage, interfaceRestorePlan.reason);
                return false;
            }
        } else if (!IsApoProductReferenceDefinitelyAbsent(interfaceStatus)) {
            SetError(errorMessage,
                L"音频接口效果链无法判断是否包含产品 APO，拒绝继续清理");
            return false;
        } else {
            interfaceRestorePlan.status = ApoEndpointFxRestorePlanStatus::NoChanges;
        }
    } else if (ClassifyApoEndpointFxSnapshot(current.endpointFx).status ==
            ApoInstallPreflightStatus::ProductApoReferenceFound) {
        SetError(errorMessage,
            L"无法核验所选端点对应的音频接口，拒绝只清理端点层 APO 引用");
        return false;
    }

    ApoInstallJournal removal;
    removal.transactionId = std::move(removalTransactionId);
    removal.relatedTransactionId = std::move(relatedTransactionId);
    removal.phase = ApoInstallJournalPhase::RestorePending;
    removal.endpointId = current.endpointFx.endpointId;
    removal.endpointGuid = current.endpointFx.endpointGuid;
    removal.endpointInstanceId = current.endpointInstanceId;
    removal.parentInstanceId = current.parentInstanceId;
    removal.osBuild = current.osBuild;
    removal.componentInstanceId = current.componentInstanceId;
    removal.componentHardwareId = current.componentHardwareId;
    removal.publishedInfPath = current.publishedInfPath;
    removal.driverVersion = current.driverVersion;
    removal.originalFx = current.endpointFx;
    removal.originalAudioInterfaceFx = current.audioInterfaceFx;

    const auto appendRemovalOperations = [&removal](
            const ApoEndpointFxRestorePlan& plan,
            ApoInstallJournalStoreKind storeKind,
            const std::vector<ApoFxRegistryValue>& currentValues) {
        for (const auto& valueRestore : plan.values) {
            ApoInstallJournalOperation operation;
            operation.storeKind = storeKind;
            operation.valueName = valueRestore.name;
            operation.expectedKeyExists = plan.expectedKeyExists;
            operation.expectedCurrent = valueRestore.expectedCurrent;
            operation.desiredKeyExists = plan.restoreKeyExists;
            if (valueRestore.restoreTo.has_value()) {
                operation.kind = ApoInstallJournalOperationKind::SetFxValue;
                operation.desiredValue = valueRestore.restoreTo;
            } else {
                operation.kind = ApoInstallJournalOperationKind::DeleteFxValue;
            }
            removal.operations.push_back(std::move(operation));
        }

        if (plan.removeKeyIfEmpty) {
            auto finalValues = currentValues;
            for (const auto& valueRestore : plan.values) {
                const auto found = std::find_if(finalValues.begin(), finalValues.end(),
                    [&valueRestore](const ApoFxRegistryValue& value) {
                        return SameName(value.name, valueRestore.name);
                    });
                if (valueRestore.restoreTo.has_value()) {
                    if (found == finalValues.end()) {
                        finalValues.push_back(*valueRestore.restoreTo);
                    } else {
                        *found = *valueRestore.restoreTo;
                    }
                } else if (found != finalValues.end()) {
                    finalValues.erase(found);
                }
            }
            if (finalValues.empty()) {
                ApoInstallJournalOperation operation;
                operation.kind =
                    ApoInstallJournalOperationKind::RemoveFxPropertiesKeyIfEmpty;
                operation.storeKind = storeKind;
                operation.expectedKeyExists = plan.expectedKeyExists;
                operation.desiredKeyExists = plan.restoreKeyExists;
                removal.operations.push_back(std::move(operation));
            }
        }
    };
    appendRemovalOperations(restorePlan,
        ApoInstallJournalStoreKind::EndpointFx, current.endpointFx.values);
    if (current.audioInterfaceFx.available) {
        appendRemovalOperations(interfaceRestorePlan,
            ApoInstallJournalStoreKind::AudioInterfaceFx,
            current.audioInterfaceFx.values);
    }

    if (!ValidateApoInstallJournal(removal, errorMessage)) return false;
    *removalJournal = std::move(removal);
    return true;
}

bool BeginApoInstallJournalOperation(ApoInstallJournal* journal,
    std::size_t operationIndex, const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage) {
    if (journal == nullptr) {
        SetError(errorMessage, L"事务日志为空");
        return false;
    }
    if (!ValidateApoInstallJournal(*journal, errorMessage)) return false;
    const auto recoveryPlan = PlanApoInstallJournalRecovery(
        *journal, operationIndex, current);
    if (recoveryPlan.action != ApoInstallJournalRecoveryAction::Execute) {
        SetError(errorMessage, recoveryPlan.reason);
        return false;
    }
    if (journal->phase == ApoInstallJournalPhase::Prepared &&
        (journal->packageInfName.empty() || journal->packageSha256.empty() ||
            journal->catalogSha256.empty())) {
        SetError(errorMessage, L"首次系统写入前必须记录 INF 与目录文件的 SHA-256");
        return false;
    }
    if (operationIndex >= journal->operations.size() ||
        operationIndex != FirstIncompleteOperation(*journal) ||
        journal->operations[operationIndex].state != ApoInstallJournalOperationState::Planned) {
        SetError(errorMessage, L"只能为下一条待执行操作创建写入意图");
        return false;
    }
    auto updated = *journal;
    if (updated.phase == ApoInstallJournalPhase::Prepared) {
        updated.phase = ApoInstallJournalPhase::Applying;
    } else if (updated.phase == ApoInstallJournalPhase::RestorePending) {
        updated.phase = ApoInstallJournalPhase::Restoring;
    }
    if (updated.phase != ApoInstallJournalPhase::Applying &&
        updated.phase != ApoInstallJournalPhase::Restoring) {
        SetError(errorMessage, L"当前事务阶段不允许启动写入");
        return false;
    }
    updated.operations[operationIndex].state =
        ApoInstallJournalOperationState::IntentDurable;
    if (!IncrementRevision(&updated, errorMessage) ||
        !ValidateApoInstallJournal(updated, errorMessage)) {
        return false;
    }
    *journal = std::move(updated);
    return true;
}

bool CompleteApoInstallJournalOperation(ApoInstallJournal* journal,
    std::size_t operationIndex, const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage) {
    return AdvanceOperation(journal, operationIndex, current, false, errorMessage);
}

bool RecordApoInstallJournalOperationRecovered(ApoInstallJournal* journal,
    std::size_t operationIndex, const ApoInstallJournalDeviceSnapshot& current,
    std::wstring* errorMessage) {
    return AdvanceOperation(journal, operationIndex, current, true, errorMessage);
}

bool ResolveApoInstallJournalConflictIfAlreadyApplied(
    ApoInstallJournal* journal,
    const ApoInstallJournalDeviceSnapshot& current,
    bool restoreSide,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr || !ValidateApoInstallJournal(*journal, errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"冲突恢复日志为空或无效";
        }
        return false;
    }
    if (journal->phase != ApoInstallJournalPhase::Conflict ||
        !MatchesDeviceIdentity(*journal, current)) {
        SetError(errorMessage, L"冲突恢复要求阶段为 Conflict 且设备身份与事务完全匹配");
        return false;
    }

    const std::size_t firstIncomplete = FirstIncompleteOperation(*journal);
    if (firstIncomplete >= journal->operations.size() ||
        journal->operations[firstIncomplete].state !=
            ApoInstallJournalOperationState::Conflict) {
        SetError(errorMessage, L"事务没有唯一的首个冲突操作");
        return false;
    }
    for (std::size_t index = 0; index < journal->operations.size(); ++index) {
        const auto& operation = journal->operations[index];
        if (index < firstIncomplete) {
            if (operation.state != ApoInstallJournalOperationState::Applied) {
                SetError(errorMessage, L"冲突前的操作并非全部已完成");
                return false;
            }
        } else if (index == firstIncomplete) {
            if (operation.state != ApoInstallJournalOperationState::Conflict) {
                SetError(errorMessage, L"首个未完成操作没有记录为冲突");
                return false;
            }
        } else if (operation.state != ApoInstallJournalOperationState::Planned) {
            SetError(errorMessage, L"冲突后的操作并非全部处于未执行状态");
            return false;
        }
    }

    for (std::size_t index = 0; index < journal->operations.size(); ++index) {
        const auto& operation = journal->operations[index];
        bool keyExists = false;
        const std::vector<ApoFxRegistryValue>* values = nullptr;
        if (!GetOperationValues(current, operation.storeKind,
                &keyExists, &values)) {
            SetError(errorMessage, L"冲突目标效果存储当前不可用");
            return false;
        }

        std::size_t lastStoreOperation = index;
        std::size_t lastValueOperation = index;
        if (operation.kind == ApoInstallJournalOperationKind::SetFxValue ||
            operation.kind == ApoInstallJournalOperationKind::DeleteFxValue) {
            for (std::size_t later = index + 1;
                later < journal->operations.size(); ++later) {
                const auto& candidate = journal->operations[later];
                if (candidate.storeKind == operation.storeKind &&
                    (candidate.kind == ApoInstallJournalOperationKind::SetFxValue ||
                        candidate.kind == ApoInstallJournalOperationKind::DeleteFxValue) &&
                    SameName(candidate.valueName, operation.valueName)) {
                    lastValueOperation = later;
                }
            }
        }
        for (std::size_t later = index + 1;
            later < journal->operations.size(); ++later) {
            if (journal->operations[later].storeKind == operation.storeKind) {
                lastStoreOperation = later;
            }
        }

        if (lastStoreOperation == index &&
            !MatchesDesired(operation, keyExists, *values)) {
            SetError(errorMessage, L"当前效果存储键状态与事务最终目标不一致");
            return false;
        }
        if ((operation.kind == ApoInstallJournalOperationKind::SetFxValue ||
                operation.kind == ApoInstallJournalOperationKind::DeleteFxValue) &&
            lastValueOperation == index) {
            const auto desired = operation.kind ==
                    ApoInstallJournalOperationKind::SetFxValue
                ? operation.desiredValue
                : std::optional<ApoFxRegistryValue>{};
            if (!IsOptionalValueEqual(*values, operation.valueName, desired)) {
                SetError(errorMessage,
                    L"当前值与事务最终目标不一致，保留冲突且不覆盖设备");
                return false;
            }
        }
    }

    auto updated = *journal;
    for (std::size_t index = firstIncomplete;
        index < updated.operations.size(); ++index) {
        updated.operations[index].state = ApoInstallJournalOperationState::Applied;
    }
    updated.phase = restoreSide
        ? ApoInstallJournalPhase::Restored
        : ApoInstallJournalPhase::AppliedPendingValidation;
    updated.lastError.clear();
    if (!IncrementRevision(&updated, errorMessage) ||
        !ValidateApoInstallJournal(updated, errorMessage)) {
        return false;
    }
    *journal = std::move(updated);
    return true;
}

bool MarkApoInstallJournalConflict(ApoInstallJournal* journal,
    std::optional<std::size_t> operationIndex, std::wstring reason,
    std::wstring* errorMessage) {
    if (journal == nullptr) {
        SetError(errorMessage, L"事务日志为空");
        return false;
    }
    if (!ValidateApoInstallJournal(*journal, errorMessage) ||
        !ValidString(reason, false)) {
        if (!ValidString(reason, false)) SetError(errorMessage, L"冲突原因不能为空或过长");
        return false;
    }
    if (journal->phase == ApoInstallJournalPhase::Conflict) {
        SetError(errorMessage, L"事务已经处于 Conflict 阶段");
        return false;
    }
    if (operationIndex.has_value() &&
        (*operationIndex >= journal->operations.size() ||
            *operationIndex != FirstIncompleteOperation(*journal) ||
            journal->operations[*operationIndex].state ==
                ApoInstallJournalOperationState::Applied)) {
        SetError(errorMessage, L"冲突索引必须指向第一条未完成操作");
        return false;
    }
    auto updated = *journal;
    if (operationIndex.has_value()) {
        updated.operations[*operationIndex].state =
            ApoInstallJournalOperationState::Conflict;
    }
    updated.phase = ApoInstallJournalPhase::Conflict;
    updated.lastError = std::move(reason);
    if (!IncrementRevision(&updated, errorMessage) ||
        !ValidateApoInstallJournal(updated, errorMessage)) {
        return false;
    }
    *journal = std::move(updated);
    return true;
}

bool SaveApoInstallJournal(const std::wstring& path,
    const ApoInstallJournal& journal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!ValidString(path, false) || !ValidateApoInstallJournal(journal, errorMessage)) {
        if (!ValidString(path, false)) SetError(errorMessage, L"事务日志路径无效");
        return false;
    }
    const std::wstring lockPath = path + L".lock";
    if (!ValidString(lockPath, false)) {
        SetError(errorMessage, L"事务日志锁文件路径过长");
        return false;
    }
    ScopedHandle lock(CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE,
        0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (lock.Get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法独占事务日志锁: " +
            Win32ErrorText(GetLastError()));
        return false;
    }

    const DWORD destinationAttributes = GetFileAttributesW(path.c_str());
    if (destinationAttributes != INVALID_FILE_ATTRIBUTES) {
        if ((destinationAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            SetError(errorMessage, L"事务日志路径指向目录");
            return false;
        }
        ApoInstallJournal previous;
        std::wstring loadError;
        if (!LoadApoInstallJournal(path, &previous, &loadError)) {
            SetError(errorMessage, L"现有事务日志无法解析，拒绝覆盖: " + loadError);
            return false;
        }
        if (previous.transactionId != journal.transactionId ||
            journal.revision <= previous.revision) {
            SetError(errorMessage, L"事务标识不匹配或日志版本未递增，拒绝覆盖");
            return false;
        }
    } else {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            SetError(errorMessage, L"无法检查现有事务日志: " + Win32ErrorText(error));
            return false;
        }
    }

    std::vector<std::uint8_t> payload;
    if (!SerializePayload(journal, &payload) || payload.size() > kMaxJournalSize ||
        payload.size() > (std::numeric_limits<std::uint32_t>::max)()) {
        SetError(errorMessage, L"事务日志内容超出格式限制");
        return false;
    }
    ByteWriter fileWriter;
    for (const auto byte : kFileMagic) fileWriter.PutU8(byte);
    fileWriter.PutU32(kFileVersion);
    fileWriter.PutU32(static_cast<std::uint32_t>(payload.size()));
    fileWriter.PutU32(Crc32(payload.data(), payload.size()));
    for (const auto byte : payload) fileWriter.PutU8(byte);
    auto fileBytes = fileWriter.TakeBytes();

    std::wstring temporaryPath;
    HANDLE temporaryHandle = INVALID_HANDLE_VALUE;
    DWORD createError = ERROR_SUCCESS;
    for (unsigned int attempt = 0; attempt < 16; ++attempt) {
        temporaryPath = path + L".tmp." + std::to_wstring(journal.revision) + L"." +
            std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(attempt);
        if (!ValidString(temporaryPath, false)) {
            SetError(errorMessage, L"事务日志临时文件路径过长");
            return false;
        }
        temporaryHandle = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
            nullptr);
        if (temporaryHandle != INVALID_HANDLE_VALUE) break;
        createError = GetLastError();
        if (createError != ERROR_FILE_EXISTS && createError != ERROR_ALREADY_EXISTS) {
            break;
        }
    }
    if (temporaryHandle == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法创建事务日志临时文件: " +
            Win32ErrorText(createError));
        return false;
    }
    ScopedHandle file(temporaryHandle);
    if (!WriteExact(file.Get(), fileBytes.data(), fileBytes.size()) ||
        !FlushFileBuffers(file.Get())) {
        const DWORD error = GetLastError();
        SetError(errorMessage, L"事务日志写入或刷新失败: " + Win32ErrorText(error));
        return false;
    }
    const HANDLE rawFile = file.Release();
    if (!CloseHandle(rawFile)) {
        SetError(errorMessage, L"关闭事务日志临时文件失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    if (!MoveFileExW(temporaryPath.c_str(), path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        SetError(errorMessage, L"原子替换事务日志失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    return true;
}

bool LoadApoInstallJournal(const std::wstring& path,
    ApoInstallJournal* journal, std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (journal == nullptr) {
        SetError(errorMessage, L"事务日志输出为空");
        return false;
    }
    if (!ValidString(path, false)) {
        SetError(errorMessage, L"事务日志路径无效");
        return false;
    }
    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr));
    if (file.Get() == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法打开事务日志: " + Win32ErrorText(GetLastError()));
        return false;
    }
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file.Get(), &fileSize) || fileSize.QuadPart <
        static_cast<LONGLONG>(kFileHeaderSize) ||
        fileSize.QuadPart > static_cast<LONGLONG>(kFileHeaderSize + kMaxJournalSize)) {
        SetError(errorMessage, L"事务日志文件长度无效或超出上限");
        return false;
    }
    std::vector<std::uint8_t> fileBytes(static_cast<std::size_t>(fileSize.QuadPart));
    if (!ReadExact(file.Get(), fileBytes.data(), fileBytes.size())) {
        SetError(errorMessage, L"读取事务日志失败: " + Win32ErrorText(GetLastError()));
        return false;
    }
    if (!std::equal(kFileMagic.begin(), kFileMagic.end(), fileBytes.begin())) {
        SetError(errorMessage, L"事务日志文件标识无效");
        return false;
    }
    ByteReader header(fileBytes.data() + kFileMagic.size(),
        fileBytes.size() - kFileMagic.size());
    std::uint32_t version = 0;
    std::uint32_t payloadSize = 0;
    std::uint32_t expectedCrc = 0;
    if (!header.GetU32(&version) || !header.GetU32(&payloadSize) ||
        !header.GetU32(&expectedCrc) || version != kFileVersion ||
        payloadSize != header.remaining()) {
        SetError(errorMessage, L"事务日志版本或长度字段无效");
        return false;
    }
    const std::size_t payloadOffset = kFileHeaderSize;
    const auto* payload = fileBytes.data() + payloadOffset;
    if (Crc32(payload, payloadSize) != expectedCrc) {
        SetError(errorMessage, L"事务日志校验和不匹配");
        return false;
    }
    ApoInstallJournal decoded;
    if (!DeserializePayload(payload, payloadSize, &decoded) ||
        !ValidateApoInstallJournal(decoded, errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"事务日志字段编码无效";
        }
        return false;
    }
    *journal = std::move(decoded);
    return true;
}

}  // namespace meeting_audio
