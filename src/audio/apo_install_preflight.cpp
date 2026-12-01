#include "meeting_audio/apo_install_preflight.h"

#include "meeting_audio/system_gain_apo.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <cwctype>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace meeting_audio {
namespace {

constexpr wchar_t kRenderEndpointRegistryPath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\";
constexpr std::array<std::wstring_view, 12> kPlaybackEffectValueNames = {
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},1",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},2",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},6",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},11",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},12",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},13",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},14",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},19",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},20",
};
constexpr std::array<std::wstring_view, 5> kCompositePlaybackEffectValueNames = {
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},13",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},14",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},19",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},20",
};
constexpr std::array<std::wstring_view, 4> kStandardStreamAndModeEffectValueNames = {
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},6",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},13",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},14",
};
constexpr std::array<std::wstring_view, 4> kKnownOffloadEffectValueNames = {
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},11",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},12",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},19",
    L"{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},20",
};
constexpr wchar_t kProductApoFriendlyName[] =
    L"Meeting Audio Normalizer system gain";
constexpr wchar_t kProductComRegistryPath[] =
    L"SOFTWARE\\Classes\\CLSID\\";
constexpr wchar_t kProductAudioEngineRegistryPath[] =
    L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\";
constexpr wchar_t kAudioPolicyRegistryPath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";

class RegistryKey final {
public:
    explicit RegistryKey(HKEY key = nullptr) noexcept : key_(key) {}
    ~RegistryKey() { if (key_ != nullptr) RegCloseKey(key_); }
    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;
    HKEY* put() noexcept { return &key_; }
    HKEY get() const noexcept { return key_; }

private:
    HKEY key_ = nullptr;
};

std::wstring FormatWin32Error(LSTATUS status) {
    wchar_t* rawMessage = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
            FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(status), 0,
        reinterpret_cast<LPWSTR>(&rawMessage), 0, nullptr);
    std::wstring message = length != 0 && rawMessage != nullptr
        ? std::wstring(rawMessage, length)
        : std::format(L"Win32 error {}", static_cast<unsigned long>(status));
    if (rawMessage != nullptr) LocalFree(rawMessage);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n')) {
        message.pop_back();
    }
    return message;
}

bool ParseEndpointGuid(std::wstring_view endpointId, std::wstring* endpointGuid) {
    if (endpointGuid == nullptr) return false;
    const std::size_t brace = endpointId.rfind(L'{');
    if (brace == std::wstring_view::npos || endpointId.size() - brace != 38) {
        return false;
    }
    const std::wstring candidate(endpointId.substr(brace));
    GUID parsed{};
    if (FAILED(CLSIDFromString(candidate.c_str(), &parsed))) return false;
    std::array<wchar_t, 40> canonical{};
    if (StringFromGUID2(parsed, canonical.data(), static_cast<int>(canonical.size())) == 0) {
        return false;
    }
    *endpointGuid = canonical.data();
    return true;
}

std::wstring UpperInvariant(std::wstring_view value) {
    std::wstring result(value);
    std::transform(result.begin(), result.end(), result.begin(),
        [](wchar_t character) { return static_cast<wchar_t>(std::towupper(character)); });
    return result;
}

std::wstring ClsidString(const CLSID& clsid) {
    std::array<wchar_t, 40> buffer{};
    if (StringFromGUID2(clsid, buffer.data(), static_cast<int>(buffer.size())) == 0) {
        return {};
    }
    return buffer.data();
}

bool IsNullClsid(std::wstring_view clsid) {
    return UpperInvariant(clsid) == L"{00000000-0000-0000-0000-000000000000}";
}

bool AppendClsid(std::wstring_view text, std::vector<std::wstring>* clsids) {
    if (clsids == nullptr) return false;
    GUID parsed{};
    const std::wstring candidate(text);
    if (FAILED(CLSIDFromString(candidate.c_str(), &parsed))) return false;
    if (IsNullClsid(candidate)) return true;
    const std::wstring canonical = ClsidString(parsed);
    if (canonical.empty()) return false;
    clsids->push_back(canonical);
    return true;
}

bool ParseStringValue(const ApoFxRegistryValue& value,
    std::vector<std::wstring>* clsids) {
    if (clsids == nullptr || value.data.size() < sizeof(wchar_t) ||
        value.data.size() % sizeof(wchar_t) != 0) {
        return false;
    }
    std::vector<wchar_t> text(value.data.size() / sizeof(wchar_t));
    std::memcpy(text.data(), value.data.data(), value.data.size());
    if (text.back() != L'\0') return false;
    const auto terminator = std::find(text.begin(), text.end(), L'\0');
    if (std::any_of(terminator, text.end(), [](wchar_t character) {
            return character != L'\0';
        })) {
        return false;
    }
    const std::wstring_view clsid(text.data(),
        static_cast<std::size_t>(terminator - text.begin()));
    return clsid.empty() || AppendClsid(clsid, clsids);
}

bool ParseMultiStringValue(const ApoFxRegistryValue& value,
    std::vector<std::wstring>* clsids) {
    if (clsids == nullptr || value.data.size() < sizeof(wchar_t) * 2 ||
        value.data.size() % sizeof(wchar_t) != 0) {
        return false;
    }
    std::vector<wchar_t> text(value.data.size() / sizeof(wchar_t));
    std::memcpy(text.data(), value.data.data(), value.data.size());
    if (text[text.size() - 1] != L'\0' || text[text.size() - 2] != L'\0') {
        return false;
    }
    std::size_t offset = 0;
    while (offset < text.size() && text[offset] != L'\0') {
        const auto terminator = std::find(text.begin() + static_cast<std::ptrdiff_t>(offset),
            text.end(), L'\0');
        if (terminator == text.end()) return false;
        const std::wstring_view clsid(text.data() + offset,
            static_cast<std::size_t>(terminator - (text.begin() + static_cast<std::ptrdiff_t>(offset))));
        if (!AppendClsid(clsid, clsids)) return false;
        offset = static_cast<std::size_t>(terminator - text.begin()) + 1;
    }
    return true;
}

bool SameRegistryName(std::wstring_view left, std::wstring_view right) {
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

const ApoFxRegistryValue* FindFxValue(
    const ApoEndpointFxSnapshot& snapshot, std::wstring_view name) {
    const auto found = std::find_if(snapshot.values.begin(), snapshot.values.end(),
        [name](const ApoFxRegistryValue& value) {
            return SameRegistryName(value.name, name);
        });
    return found == snapshot.values.end() ? nullptr : &*found;
}

bool HasUniqueFxValueNames(const ApoEndpointFxSnapshot& snapshot) {
    for (std::size_t left = 0; left < snapshot.values.size(); ++left) {
        if (snapshot.values[left].name.empty()) return false;
        for (std::size_t right = left + 1; right < snapshot.values.size(); ++right) {
            if (SameRegistryName(snapshot.values[left].name,
                    snapshot.values[right].name)) {
                return false;
            }
        }
    }
    return snapshot.keyExists || snapshot.values.empty();
}

bool SameFxValue(const ApoFxRegistryValue* left,
    const ApoFxRegistryValue* right) {
    if (left == nullptr || right == nullptr) return left == right;
    return SameRegistryName(left->name, right->name) && left->type == right->type &&
        left->data == right->data;
}

void AddFxValueNames(const ApoEndpointFxSnapshot& snapshot,
    std::vector<std::wstring>* names) {
    for (const auto& value : snapshot.values) {
        if (std::none_of(names->begin(), names->end(), [&value](const std::wstring& name) {
                return SameRegistryName(name, value.name);
            })) {
            names->push_back(value.name);
        }
    }
}

bool HasValidEndpointIdentity(const ApoEndpointFxSnapshot& snapshot) {
    if (snapshot.endpointId.empty() || snapshot.endpointGuid.empty()) return false;
    std::wstring parsedGuid;
    return ParseEndpointGuid(snapshot.endpointId, &parsedGuid) &&
        SameRegistryName(parsedGuid, snapshot.endpointGuid);
}

bool IsRelevantValueName(std::wstring_view name) {
    return std::any_of(kPlaybackEffectValueNames.begin(),
        kPlaybackEffectValueNames.end(), [name](std::wstring_view candidate) {
            return SameRegistryName(name, candidate);
        });
}

bool IsCompositeEffectValueName(std::wstring_view name) {
    return std::any_of(kCompositePlaybackEffectValueNames.begin(),
        kCompositePlaybackEffectValueNames.end(), [name](std::wstring_view candidate) {
            return SameRegistryName(name, candidate);
        });
}

bool IsEndpointEffectValueName(std::wstring_view name) {
    return SameRegistryName(name, kLegacyEfxEndpointEffectValueName) ||
        SameRegistryName(name, kCompositeEfxEndpointEffectValueName);
}

bool IsStandardStreamOrModeEffectValueName(std::wstring_view name) {
    return std::any_of(kStandardStreamAndModeEffectValueNames.begin(),
        kStandardStreamAndModeEffectValueNames.end(),
        [name](std::wstring_view candidate) {
            return SameRegistryName(name, candidate);
        });
}

bool IsKnownOffloadEffectValueName(std::wstring_view name) {
    return std::any_of(kKnownOffloadEffectValueNames.begin(),
        kKnownOffloadEffectValueNames.end(), [name](std::wstring_view candidate) {
            return SameRegistryName(name, candidate);
        });
}

bool ParseRelevantValue(const ApoFxRegistryValue& value,
    std::vector<std::wstring>* clsids) {
    if (IsCompositeEffectValueName(value.name)) {
        return value.type == REG_MULTI_SZ && ParseMultiStringValue(value, clsids);
    }
    return value.type == REG_SZ && ParseStringValue(value, clsids);
}

bool ReadAllValues(HKEY key, std::vector<ApoFxRegistryValue>* values,
    std::wstring* errorMessage) {
    if (key == nullptr || values == nullptr) return false;
    DWORD valueCount = 0;
    DWORD maxValueNameLength = 0;
    DWORD maxValueDataLength = 0;
    LSTATUS status = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        &valueCount, &maxValueNameLength, &maxValueDataLength, nullptr, nullptr);
    if (status != ERROR_SUCCESS) {
        if (errorMessage != nullptr) *errorMessage = FormatWin32Error(status);
        return false;
    }

    std::vector<wchar_t> nameBuffer(static_cast<std::size_t>(maxValueNameLength) + 2);
    std::vector<std::uint8_t> dataBuffer(static_cast<std::size_t>(maxValueDataLength) + 1);
    values->clear();
    values->reserve(valueCount);
    for (DWORD index = 0; index < valueCount; ++index) {
        for (;;) {
            DWORD nameLength = static_cast<DWORD>(nameBuffer.size() - 1);
            DWORD dataLength = static_cast<DWORD>(dataBuffer.size());
            DWORD type = REG_NONE;
            status = RegEnumValueW(key, index, nameBuffer.data(), &nameLength,
                nullptr, &type, dataBuffer.empty() ? nullptr : dataBuffer.data(), &dataLength);
            if (status == ERROR_MORE_DATA) {
                nameBuffer.resize((std::max)(nameBuffer.size() * 2,
                    static_cast<std::size_t>(nameLength) + 2));
                dataBuffer.resize((std::max)(dataBuffer.size() * 2,
                    static_cast<std::size_t>(dataLength) + 1));
                continue;
            }
            if (status != ERROR_SUCCESS) {
                if (errorMessage != nullptr) *errorMessage = FormatWin32Error(status);
                return false;
            }
            ApoFxRegistryValue value;
            value.name.assign(nameBuffer.data(), nameLength);
            value.type = type;
            value.data.assign(dataBuffer.begin(), dataBuffer.begin() + dataLength);
            values->push_back(std::move(value));
            break;
        }
    }
    return true;
}

bool OpenOptionalKey(HKEY root, const std::wstring& path, RegistryKey* key,
    bool* exists, std::wstring* errorMessage) {
    if (key == nullptr || exists == nullptr) return false;
    *exists = false;
    const LSTATUS status = RegOpenKeyExW(root, path.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, key->put());
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        return true;
    }
    if (status != ERROR_SUCCESS) {
        if (errorMessage != nullptr) *errorMessage = FormatWin32Error(status);
        return false;
    }
    *exists = true;
    return true;
}

bool ReadRegistryString(HKEY key, const wchar_t* valueName, bool expand,
    std::wstring* value, bool* present, std::wstring* errorMessage) {
    if (key == nullptr || value == nullptr || present == nullptr) return false;
    value->clear();
    *present = false;
    DWORD type = REG_NONE;
    DWORD byteCount = 0;
    LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type, nullptr,
        &byteCount);
    if (status == ERROR_FILE_NOT_FOUND) return true;
    if (status != ERROR_SUCCESS) {
        if (errorMessage != nullptr) *errorMessage = FormatWin32Error(status);
        return false;
    }
    if ((type != REG_SZ && type != REG_EXPAND_SZ) ||
        byteCount < sizeof(wchar_t) || byteCount % sizeof(wchar_t) != 0) {
        return true;
    }
    std::vector<wchar_t> buffer(byteCount / sizeof(wchar_t));
    status = RegQueryValueExW(key, valueName, nullptr, &type,
        reinterpret_cast<BYTE*>(buffer.data()), &byteCount);
    if (status != ERROR_SUCCESS) {
        if (errorMessage != nullptr) *errorMessage = FormatWin32Error(status);
        return false;
    }
    if (buffer.back() != L'\0') return true;
    const auto end = std::find(buffer.begin(), buffer.end(), L'\0');
    if (std::any_of(end, buffer.end(), [](wchar_t character) {
            return character != L'\0';
        })) {
        return true;
    }
    value->assign(buffer.begin(), end);
    if (type == REG_EXPAND_SZ && expand) {
        const DWORD required = ExpandEnvironmentStringsW(value->c_str(), nullptr, 0);
        if (required == 0) return true;
        std::vector<wchar_t> expanded(required);
        const DWORD written = ExpandEnvironmentStringsW(value->c_str(),
            expanded.data(), required);
        if (written == 0 || written > required) return true;
        value->assign(expanded.data());
    }
    *present = true;
    return true;
}

bool ReadRegistryDword(HKEY key, const wchar_t* valueName, DWORD* value,
    bool* present, std::wstring* errorMessage) {
    if (key == nullptr || value == nullptr || present == nullptr) return false;
    *value = 0;
    *present = false;
    DWORD type = REG_NONE;
    DWORD byteCount = sizeof(DWORD);
    const LSTATUS status = RegQueryValueExW(key, valueName, nullptr, &type,
        reinterpret_cast<BYTE*>(value), &byteCount);
    if (status == ERROR_FILE_NOT_FOUND) return true;
    if (status != ERROR_SUCCESS) {
        if (errorMessage != nullptr) *errorMessage = FormatWin32Error(status);
        return false;
    }
    *present = type == REG_DWORD && byteCount == sizeof(DWORD);
    if (!*present) *value = 0;
    return true;
}

}  // namespace

ApoEndpointSelectionChanges PlanApoEndpointSelectionChanges(
    std::span<const std::wstring> installedEndpointIds,
    std::span<const std::wstring> requestedEndpointIds) {
    const auto contains = [](std::span<const std::wstring> endpointIds,
                             std::wstring_view endpointId) {
        return std::any_of(endpointIds.begin(), endpointIds.end(),
            [endpointId](const std::wstring& candidate) {
                return !candidate.empty() &&
                    SameRegistryName(candidate, endpointId);
            });
    };
    const auto appendUnique = [](std::vector<std::wstring>* endpointIds,
                                 const std::wstring& endpointId) {
        if (endpointIds == nullptr || endpointId.empty()) return;
        const bool exists = std::any_of(endpointIds->begin(), endpointIds->end(),
            [&endpointId](const std::wstring& candidate) {
                return SameRegistryName(candidate, endpointId);
            });
        if (!exists) endpointIds->push_back(endpointId);
    };

    ApoEndpointSelectionChanges changes;
    for (const auto& endpointId : installedEndpointIds) {
        if (!endpointId.empty() && !contains(requestedEndpointIds, endpointId)) {
            appendUnique(&changes.restoreEndpointIds, endpointId);
        }
    }
    for (const auto& endpointId : requestedEndpointIds) {
        if (!endpointId.empty() && !contains(installedEndpointIds, endpointId)) {
            appendUnique(&changes.installEndpointIds, endpointId);
        }
    }
    return changes;
}

bool CaptureApoEndpointFxSnapshot(std::wstring_view endpointId,
    ApoEndpointFxSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"Snapshot output is null.";
        return false;
    }
    snapshot->endpointId.assign(endpointId);
    snapshot->endpointGuid.clear();
    snapshot->keyExists = false;
    snapshot->values.clear();
    if (!ParseEndpointGuid(endpointId, &snapshot->endpointGuid)) {
        if (errorMessage != nullptr) *errorMessage = L"Endpoint ID does not end in a valid endpoint GUID.";
        return false;
    }

    const std::wstring path = std::wstring(kRenderEndpointRegistryPath) +
        snapshot->endpointGuid + L"\\FxProperties";
    RegistryKey key;
    const LSTATUS openStatus = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, key.put());
    if (openStatus == ERROR_FILE_NOT_FOUND || openStatus == ERROR_PATH_NOT_FOUND) {
        return true;
    }
    if (openStatus != ERROR_SUCCESS) {
        if (errorMessage != nullptr) *errorMessage = FormatWin32Error(openStatus);
        return false;
    }
    snapshot->keyExists = true;
    return ReadAllValues(key.get(), &snapshot->values, errorMessage);
}

ApoInstallPreflightResult ClassifyApoEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& snapshot) {
    ApoInstallPreflightResult result;
    if (!snapshot.keyExists) {
        result.status = ApoInstallPreflightStatus::FxPropertiesMissing;
        result.reason = L"The selected endpoint has no FxProperties key.";
        return result;
    }

    std::vector<std::wstring> endpointEffectClsids;
    std::vector<std::wstring> compositeEndpointEffectClsids;
    std::vector<std::wstring> unsupportedNonEndpointEffectClsids;
    std::vector<std::wstring> seenPropertyNames;
    bool hasKnownOffloadEffectValue = false;
    for (const auto& value : snapshot.values) {
        if (!IsRelevantValueName(value.name)) continue;
        const bool duplicateName = std::any_of(seenPropertyNames.begin(),
            seenPropertyNames.end(), [&value](const std::wstring& seenName) {
                return SameRegistryName(value.name, seenName);
            });
        std::vector<std::wstring> propertyClsids;
        if (duplicateName || !ParseRelevantValue(value, &propertyClsids)) {
            result.status = ApoInstallPreflightStatus::InvalidFxProperties;
            result.reason = L"The playback effect properties contain duplicate names or an unsupported/malformed CLSID value.";
            return result;
        }
        seenPropertyNames.push_back(value.name);
        result.referencedClsids.insert(result.referencedClsids.end(),
            propertyClsids.begin(), propertyClsids.end());
        if (IsEndpointEffectValueName(value.name)) {
            endpointEffectClsids.insert(endpointEffectClsids.end(),
                propertyClsids.begin(), propertyClsids.end());
            if (SameRegistryName(value.name,
                    kCompositeEfxEndpointEffectValueName)) {
                compositeEndpointEffectClsids.insert(
                    compositeEndpointEffectClsids.end(),
                    propertyClsids.begin(), propertyClsids.end());
            }
        } else if (IsStandardStreamOrModeEffectValueName(value.name)) {
            // Preserve standard shared-mode SFX/MFX values unchanged.
        } else if (IsKnownOffloadEffectValueName(value.name)) {
            // Offload effects describe a separate playback path. Installation
            // edits only endpoint EFX and does not claim offload support.
            hasKnownOffloadEffectValue = true;
        } else {
            unsupportedNonEndpointEffectClsids.insert(
                unsupportedNonEndpointEffectClsids.end(),
                propertyClsids.begin(), propertyClsids.end());
        }
    }

    const std::wstring legacyR6 = UpperInvariant(kLegacyR6SystemGainApoClsid);
    const bool referencesLegacyR6 = std::any_of(result.referencedClsids.begin(),
        result.referencedClsids.end(), [&legacyR6](const std::wstring& clsid) {
            return UpperInvariant(clsid) == legacyR6;
        });
    if (referencesLegacyR6) {
        result.status = ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery;
        result.reason = L"The endpoint effect chain still references the legacy R6 APO CLSID; installation is blocked until its effect-chain baseline is recovered.";
        return result;
    }
    const std::wstring classicGlobalClsid =
        UpperInvariant(ClsidString(CLSID_SystemGainApo));
    const std::wstring componentizedClsid =
        UpperInvariant(ClsidString(CLSID_SystemGainApoComponentized));
    const std::vector<std::wstring> productClsids = {
        classicGlobalClsid,
        componentizedClsid,
    };
    const auto isProductClsid = [&productClsids](const std::wstring& clsid) {
        const std::wstring normalized = UpperInvariant(clsid);
        return std::find(productClsids.begin(), productClsids.end(), normalized) !=
            productClsids.end();
    };
    const auto countProductReferences = [&isProductClsid](
        const std::vector<std::wstring>& clsids) {
        return static_cast<std::size_t>(
            std::count_if(clsids.begin(), clsids.end(),
                [&isProductClsid](const std::wstring& clsid) {
                    return isProductClsid(clsid);
                }));
    };
    const auto hasUnvalidatedReference = [&isProductClsid](
        const std::vector<std::wstring>& clsids) {
        return std::any_of(clsids.begin(), clsids.end(),
            [&isProductClsid](const std::wstring& clsid) {
                return !isProductClsid(clsid);
            });
    };
    const std::size_t productReferenceCount = countProductReferences(
        result.referencedClsids);
    const std::size_t endpointProductReferenceCount = static_cast<std::size_t>(
        std::count_if(endpointEffectClsids.begin(), endpointEffectClsids.end(),
            [&isProductClsid](const std::wstring& clsid) {
                return isProductClsid(clsid);
            }));
    const std::size_t compositeProductReferenceCount = static_cast<std::size_t>(
        std::count_if(compositeEndpointEffectClsids.begin(),
            compositeEndpointEffectClsids.end(),
            [&isProductClsid](const std::wstring& clsid) {
                return isProductClsid(clsid);
            }));
    if (hasUnvalidatedReference(unsupportedNonEndpointEffectClsids)) {
        result.status = ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation;
        result.reason = L"A non-standard non-endpoint effect slot is present; coexistence with this endpoint APO has not been validated.";
        return result;
    }

    if (productReferenceCount == 0 &&
        hasUnvalidatedReference(endpointEffectClsids)) {
        result.status = ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended;
        result.reason = hasKnownOffloadEffectValue
            ? L"The endpoint EFX chain can be preserved and extended through Composite EFX; standard stream/mode and known offload slots remain unchanged. Offload-path behavior is outside this experimental EFX integration."
            : L"The existing endpoint EFX chain can be preserved in order and extended through Composite EFX; standard stream and mode slots remain unchanged, and combined runtime behavior remains experimental.";
        return result;
    }

    if (productReferenceCount == 1) {
        const auto hasProductReference = [&result](
            const std::wstring& expectedClsid) {
            return std::any_of(result.referencedClsids.begin(),
                result.referencedClsids.end(),
                [&expectedClsid](const std::wstring& clsid) {
                    return UpperInvariant(clsid) == expectedClsid;
                });
        };
        if (hasProductReference(classicGlobalClsid)) {
            result.productReferenceKind =
                ApoProductReferenceKind::ClassicGlobal;
        } else if (hasProductReference(componentizedClsid)) {
            result.productReferenceKind =
                ApoProductReferenceKind::Componentized;
        }
        if (endpointProductReferenceCount == 1 &&
            compositeProductReferenceCount == 1) {
            result.status = ApoInstallPreflightStatus::ProductApoReferenceFound;
            if (result.productReferenceKind ==
                    ApoProductReferenceKind::ClassicGlobal) {
                result.reason = hasUnvalidatedReference(endpointEffectClsids)
                    ? L"The Composite EFX slot already references this product's ClassicGlobal APO once and retains other endpoint APOs. This componentized install request is blocked; use the current Global installation or an explicit journaled migration. Combined runtime behavior with retained APOs remains experimental."
                    : L"The Composite EFX slot already references this product's ClassicGlobal APO once. This componentized install request is blocked until an explicit journaled migration is performed.";
            } else {
                result.reason = hasUnvalidatedReference(endpointEffectClsids)
                    ? L"The Composite EFX slot references this product's componentized APO once; other endpoint APOs are retained, and combined runtime behavior remains experimental."
                    : L"The Composite EFX slot references this product's componentized APO once; verify package ownership and runtime state before changing it.";
            }
            return result;
        }
        result.status = ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation;
        result.reason = L"The product APO is not referenced exactly once in the endpoint effect slot; verify the effect-chain layout before enabling compensation.";
        return result;
    }

    if (productReferenceCount > 1) {
        result.status = ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation;
        result.reason = L"The product APO is referenced more than once; verify the effect-chain layout before enabling compensation.";
        return result;
    }

    result.status = ApoInstallPreflightStatus::ReadyForPackage;
    if (result.referencedClsids.empty()) {
        result.reason = L"No existing playback APO reference was found; package and device-family checks are still required.";
    } else if (hasKnownOffloadEffectValue) {
        result.reason = L"Only recognized standard stream/mode or offload effects were found outside endpoint EFX; those slots remain unchanged, and offload-path behavior is not covered by endpoint EFX.";
    } else {
        result.reason = L"Only standard stream or mode effects were found outside the endpoint EFX slot; those slots remain unchanged, and package and device-family checks are still required.";
    }
    return result;
}

bool CanPreserveExistingApoComponentizedEfxReference(
    const ApoEndpointFxSnapshot& snapshot) {
    const auto preflight = ClassifyApoEndpointFxSnapshot(snapshot);
    if (preflight.status != ApoInstallPreflightStatus::ProductApoReferenceFound) {
        return false;
    }
    const std::wstring componentizedClsid = UpperInvariant(
        ClsidString(CLSID_SystemGainApoComponentized));
    return !componentizedClsid.empty() &&
        std::count_if(preflight.referencedClsids.begin(),
            preflight.referencedClsids.end(),
            [&componentizedClsid](const std::wstring& clsid) {
                return UpperInvariant(clsid) == componentizedClsid;
            }) == 1;
}

bool CanPreserveExistingApoClassicGlobalEfxReference(
    const ApoEndpointFxSnapshot& snapshot) {
    const auto preflight = ClassifyApoEndpointFxSnapshot(snapshot);
    const std::wstring classicGlobalClsid = UpperInvariant(
        ClsidString(CLSID_SystemGainApo));
    return preflight.status == ApoInstallPreflightStatus::ProductApoReferenceFound &&
        preflight.productReferenceKind == ApoProductReferenceKind::ClassicGlobal &&
        !classicGlobalClsid.empty() &&
        std::count_if(preflight.referencedClsids.begin(),
            preflight.referencedClsids.end(), [&classicGlobalClsid](const std::wstring& clsid) {
                return UpperInvariant(clsid) == classicGlobalClsid;
            }) == 1;
}

bool RemoveApoProductReferencesFromEndpointFxSnapshot(
    const ApoEndpointFxSnapshot& current,
    ApoEndpointFxSnapshot* withoutProductReferences,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (withoutProductReferences == nullptr ||
        !HasValidEndpointIdentity(current) || !HasUniqueFxValueNames(current)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"端点 FxProperties 身份或值名称无效，不能生成产品引用清理快照。";
        }
        return false;
    }

    const std::vector<std::wstring> productClsids = {
        UpperInvariant(ClsidString(CLSID_SystemGainApo)),
        UpperInvariant(ClsidString(CLSID_SystemGainApoComponentized)),
        UpperInvariant(kLegacyR6SystemGainApoClsid),
    };
    const auto isProductClsid = [&productClsids](const std::wstring& clsid) {
        const std::wstring normalized = UpperInvariant(clsid);
        return std::find(productClsids.begin(), productClsids.end(), normalized) !=
            productClsids.end();
    };

    std::size_t productReferences = 0;
    std::size_t endpointProductReferences = 0;
    for (const auto& value : current.values) {
        if (!IsRelevantValueName(value.name)) continue;
        std::vector<std::wstring> clsids;
        if (!ParseRelevantValue(value, &clsids)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"播放效果属性格式无效，不能安全清理产品 APO 引用。";
            }
            return false;
        }
        for (const auto& clsid : clsids) {
            if (!isProductClsid(clsid)) continue;
            ++productReferences;
            if (IsEndpointEffectValueName(value.name)) {
                ++endpointProductReferences;
            }
        }
    }
    if (productReferences == 0) {
        if (errorMessage != nullptr) {
            *errorMessage = L"所选端点没有可清理的本产品 APO 引用。";
        }
        return false;
    }
    if (productReferences != endpointProductReferences) {
        if (errorMessage != nullptr) {
            *errorMessage = L"本产品 APO 还出现在非端点 EFX 槽位；本清理操作不会改写该效果路径。";
        }
        return false;
    }

    ApoEndpointFxSnapshot cleaned = current;
    auto valueIt = cleaned.values.begin();
    while (valueIt != cleaned.values.end()) {
        if (!IsEndpointEffectValueName(valueIt->name)) {
            ++valueIt;
            continue;
        }

        std::vector<std::wstring> clsids;
        if (!ParseRelevantValue(*valueIt, &clsids)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"端点 EFX 值格式无效，未生成清理计划。";
            }
            return false;
        }
        const std::size_t originalCount = clsids.size();
        clsids.erase(std::remove_if(clsids.begin(), clsids.end(), isProductClsid),
            clsids.end());
        if (clsids.size() == originalCount) {
            ++valueIt;
            continue;
        }
        if (clsids.empty()) {
            valueIt = cleaned.values.erase(valueIt);
            continue;
        }

        std::wstring encoded;
        if (valueIt->type == REG_SZ) {
            if (clsids.size() != 1) {
                if (errorMessage != nullptr) {
                    *errorMessage = L"单字符串 EFX 值包含多个 CLSID，拒绝改写。";
                }
                return false;
            }
            encoded = clsids.front();
            encoded.push_back(L'\0');
        } else if (valueIt->type == REG_MULTI_SZ) {
            for (const auto& clsid : clsids) {
                encoded.append(clsid);
                encoded.push_back(L'\0');
            }
            encoded.push_back(L'\0');
        } else {
            if (errorMessage != nullptr) {
                *errorMessage = L"端点 EFX 值类型不受支持，拒绝改写。";
            }
            return false;
        }
        valueIt->data.resize(encoded.size() * sizeof(wchar_t));
        std::memcpy(valueIt->data.data(), encoded.data(), valueIt->data.size());
        ++valueIt;
    }

    for (const auto& value : cleaned.values) {
        if (!IsRelevantValueName(value.name)) continue;
        std::vector<std::wstring> clsids;
        if (!ParseRelevantValue(value, &clsids) ||
            std::any_of(clsids.begin(), clsids.end(), isProductClsid)) {
            if (errorMessage != nullptr) {
                *errorMessage = L"清理快照仍含本产品 APO 引用或无效效果值。";
            }
            return false;
        }
    }

    *withoutProductReferences = std::move(cleaned);
    return true;
}

bool ExtractApoEndpointEfxChain(const ApoEndpointFxSnapshot& snapshot,
    std::vector<std::wstring>* clsids) {
    if (clsids == nullptr || !snapshot.keyExists ||
        !HasUniqueFxValueNames(snapshot)) {
        return false;
    }
    const auto* composite = FindFxValue(snapshot,
        kCompositeEfxEndpointEffectValueName);
    const auto* legacy = FindFxValue(snapshot,
        kLegacyEfxEndpointEffectValueName);
    std::vector<std::wstring> extracted;
    const auto* selected = composite != nullptr ? composite : legacy;
    if (selected != nullptr && !ParseRelevantValue(*selected, &extracted)) {
        return false;
    }
    *clsids = std::move(extracted);
    return true;
}

bool BuildClassicGlobalApoEndpointEfxChain(
    const ApoEndpointFxSnapshot& snapshot,
    std::vector<std::wstring>* clsids) {
    if (clsids == nullptr || !snapshot.keyExists ||
        !HasUniqueFxValueNames(snapshot)) {
        return false;
    }
    const auto* composite = FindFxValue(snapshot,
        kCompositeEfxEndpointEffectValueName);
    const auto* legacy = FindFxValue(snapshot,
        kLegacyEfxEndpointEffectValueName);
    std::vector<std::wstring> extracted;
    const auto appendUnique = [&extracted](
        const std::vector<std::wstring>& values) {
        for (const auto& value : values) {
            if (std::none_of(extracted.begin(), extracted.end(),
                    [&value](const std::wstring& existing) {
                        return SameRegistryName(existing, value);
                    })) {
                extracted.push_back(value);
            }
        }
    };
    for (const auto* value : {composite, legacy}) {
        if (value == nullptr) continue;
        std::vector<std::wstring> parsed;
        if (!ParseRelevantValue(*value, &parsed)) return false;
        appendUnique(parsed);
    }
    *clsids = std::move(extracted);
    return true;
}

bool BuildClassicGlobalApoMigrationChain(
    std::span<const std::wstring> currentChain,
    std::vector<std::wstring>* migratedChain) {
    if (migratedChain == nullptr || currentChain.empty()) return false;
    const std::wstring legacyClsid = ClsidString(CLSID_SystemGainApo);
    const std::wstring componentizedClsid =
        ClsidString(CLSID_SystemGainApoComponentized);
    std::size_t componentizedCount = 0;
    std::size_t legacyCount = 0;
    for (const auto& clsid : currentChain) {
        if (SameRegistryName(clsid, componentizedClsid)) ++componentizedCount;
        if (SameRegistryName(clsid, legacyClsid)) ++legacyCount;
    }
    if (componentizedCount != 1 || legacyCount != 0) return false;

    std::vector<std::wstring> migrated;
    migrated.reserve(currentChain.size());
    for (const auto& clsid : currentChain) {
        if (!SameRegistryName(clsid, componentizedClsid)) {
            migrated.push_back(clsid);
        }
    }
    migrated.push_back(legacyClsid);
    *migratedChain = std::move(migrated);
    return true;
}

bool BuildComponentizedApoMigrationChain(
    std::span<const std::wstring> currentChain,
    std::vector<std::wstring>* migratedChain) {
    if (migratedChain == nullptr || currentChain.empty()) return false;
    const std::wstring legacyClsid = ClsidString(CLSID_SystemGainApo);
    const std::wstring componentizedClsid =
        ClsidString(CLSID_SystemGainApoComponentized);
    std::size_t legacyCount = 0;
    std::size_t componentizedCount = 0;
    for (const auto& clsid : currentChain) {
        if (SameRegistryName(clsid, legacyClsid)) ++legacyCount;
        if (SameRegistryName(clsid, componentizedClsid)) ++componentizedCount;
    }
    if (legacyCount != 1 || componentizedCount != 0) return false;

    std::vector<std::wstring> migrated(currentChain.begin(), currentChain.end());
    const auto legacy = std::find_if(migrated.begin(), migrated.end(),
        [&legacyClsid](const std::wstring& clsid) {
            return SameRegistryName(clsid, legacyClsid);
        });
    if (legacy == migrated.end()) return false;
    *legacy = componentizedClsid;
    *migratedChain = std::move(migrated);
    return true;
}

bool AreApoEndpointFxSnapshotsEqual(const ApoEndpointFxSnapshot& left,
    const ApoEndpointFxSnapshot& right) noexcept {
    if (!SameRegistryName(left.endpointId, right.endpointId) ||
        !SameRegistryName(left.endpointGuid, right.endpointGuid) ||
        left.keyExists != right.keyExists ||
        left.values.size() != right.values.size() ||
        !HasUniqueFxValueNames(left) || !HasUniqueFxValueNames(right)) {
        return false;
    }
    for (const auto& leftValue : left.values) {
        const auto* rightValue = FindFxValue(right, leftValue.name);
        if (rightValue == nullptr || leftValue.type != rightValue->type ||
            leftValue.data.size() != rightValue->data.size() ||
            !std::equal(leftValue.data.begin(), leftValue.data.end(),
                rightValue->data.begin())) {
            return false;
        }
    }
    return true;
}

ApoEndpointFxRestorePlan PlanApoEndpointFxRestore(
    const ApoEndpointFxSnapshot& original,
    const ApoEndpointFxSnapshot& installed,
    const ApoEndpointFxSnapshot& current) {
    ApoEndpointFxRestorePlan plan;
    const ApoEndpointFxSnapshot* snapshots[] = {&original, &installed, &current};
    for (const auto* snapshot : snapshots) {
        if (!HasValidEndpointIdentity(*snapshot) ||
            !HasUniqueFxValueNames(*snapshot)) {
            plan.reason = L"An endpoint snapshot has invalid identity, key state, or duplicate value names.";
            return plan;
        }
    }
    if (!SameRegistryName(original.endpointId, installed.endpointId) ||
        !SameRegistryName(original.endpointId, current.endpointId) ||
        !SameRegistryName(original.endpointGuid, installed.endpointGuid) ||
        !SameRegistryName(original.endpointGuid, current.endpointGuid)) {
        plan.status = ApoEndpointFxRestorePlanStatus::EndpointMismatch;
        plan.reason = L"The snapshots do not identify the same playback endpoint.";
        return plan;
    }

    plan.endpointId = current.endpointId;
    plan.endpointGuid = current.endpointGuid;
    plan.expectedKeyExists = current.keyExists;
    plan.restoreKeyExists = original.keyExists;
    if (original.keyExists == installed.keyExists &&
        current.keyExists != installed.keyExists) {
        plan.status = ApoEndpointFxRestorePlanStatus::Conflict;
        plan.reason = L"The FxProperties key existence changed outside the recorded transaction.";
        return plan;
    }

    std::vector<std::wstring> valueNames;
    valueNames.reserve(original.values.size() + installed.values.size() +
        current.values.size());
    AddFxValueNames(original, &valueNames);
    AddFxValueNames(installed, &valueNames);
    AddFxValueNames(current, &valueNames);

    for (const auto& name : valueNames) {
        const auto* originalValue = FindFxValue(original, name);
        const auto* installedValue = FindFxValue(installed, name);
        const auto* currentValue = FindFxValue(current, name);
        if (SameFxValue(originalValue, installedValue) ||
            SameFxValue(currentValue, originalValue)) {
            continue;
        }
        if (!SameFxValue(currentValue, installedValue)) {
            plan.conflictingValues.push_back(name);
            continue;
        }
        ApoEndpointFxValueRestore restore;
        restore.name = name;
        if (currentValue != nullptr) restore.expectedCurrent = *currentValue;
        if (originalValue != nullptr) restore.restoreTo = *originalValue;
        plan.values.push_back(std::move(restore));
    }

    if (!plan.conflictingValues.empty()) {
        plan.status = ApoEndpointFxRestorePlanStatus::Conflict;
        plan.reason = L"A value changed after this product's write; no restore values may be applied.";
        plan.values.clear();
        return plan;
    }

    plan.removeKeyIfEmpty = !original.keyExists && installed.keyExists &&
        current.keyExists;
    if (plan.values.empty() && current.keyExists == original.keyExists) {
        plan.status = ApoEndpointFxRestorePlanStatus::NoChanges;
        plan.reason = L"No product-owned restore changes are required; unrelated values are preserved.";
        return plan;
    }

    plan.status = ApoEndpointFxRestorePlanStatus::Ready;
    plan.reason = L"A value-level restore plan is ready for a separately journaled apply step.";
    return plan;
}

bool CaptureApoGlobalRegistrationSnapshot(
    ApoGlobalRegistrationSnapshot* snapshot, std::wstring* errorMessage) {
    if (snapshot == nullptr) {
        if (errorMessage != nullptr) *errorMessage = L"Snapshot output is null.";
        return false;
    }
    *snapshot = {};
    const std::wstring clsid = ClsidString(CLSID_SystemGainApo);
    if (clsid.empty()) {
        if (errorMessage != nullptr) *errorMessage = L"The product APO CLSID could not be formatted.";
        return false;
    }

    RegistryKey classKey;
    if (!OpenOptionalKey(HKEY_LOCAL_MACHINE,
            std::wstring(kProductComRegistryPath) + clsid,
            &classKey, &snapshot->comClassKeyExists, errorMessage)) {
        return false;
    }
    std::wstring inprocPath;
    bool inprocPathPresent = false;
    bool threadModelPresent = false;
    std::wstring threadModel;
    if (snapshot->comClassKeyExists) {
        RegistryKey inprocKey;
        if (!OpenOptionalKey(HKEY_LOCAL_MACHINE,
                std::wstring(kProductComRegistryPath) + clsid + L"\\InProcServer32",
                &inprocKey, &snapshot->inprocServerKeyExists, errorMessage)) {
            return false;
        }
        if (snapshot->inprocServerKeyExists) {
            if (!ReadRegistryString(inprocKey.get(), nullptr, true,
                    &inprocPath, &inprocPathPresent, errorMessage) ||
                !ReadRegistryString(inprocKey.get(), L"ThreadingModel", false,
                    &threadModel, &threadModelPresent, errorMessage)) {
                return false;
            }
        }
    }
    snapshot->inprocServerPathPresent = snapshot->inprocServerKeyExists &&
        inprocPathPresent;
    snapshot->threadingModelBoth = threadModelPresent &&
        CompareStringOrdinal(threadModel.data(), static_cast<int>(threadModel.size()),
            L"Both", -1, TRUE) == CSTR_EQUAL;
    if (snapshot->inprocServerPathPresent) {
        SetLastError(ERROR_SUCCESS);
        const DWORD attributes = GetFileAttributesW(inprocPath.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            snapshot->inprocServerFileAccessDenied =
                GetLastError() == ERROR_ACCESS_DENIED;
        } else {
            snapshot->inprocServerFileExists =
                (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
        }
    }

    RegistryKey audioEngineKey;
    if (!OpenOptionalKey(HKEY_LOCAL_MACHINE,
            std::wstring(kProductAudioEngineRegistryPath) + clsid,
            &audioEngineKey, &snapshot->audioEngineKeyExists, errorMessage)) {
        return false;
    }
    if (snapshot->audioEngineKeyExists) {
        DWORD subKeyCount = 0;
        DWORD valueCount = 0;
        const LSTATUS queryStatus = RegQueryInfoKeyW(audioEngineKey.get(),
            nullptr, nullptr, nullptr, &subKeyCount, nullptr, nullptr,
            &valueCount, nullptr, nullptr, nullptr, nullptr);
        if (queryStatus != ERROR_SUCCESS) {
            if (errorMessage != nullptr) {
                *errorMessage = L"无法统计 APO AudioEngine 注册值: " +
                    FormatWin32Error(queryStatus);
            }
            return false;
        }
        snapshot->audioEngineValueCount = valueCount;
        snapshot->audioEngineSubKeyCount = subKeyCount;
        std::wstring friendlyName;
        std::wstring apoInterface;
        bool friendlyNamePresent = false;
        bool apoInterfacePresent = false;
        if (!ReadRegistryString(audioEngineKey.get(), L"FriendlyName", false,
                &friendlyName, &friendlyNamePresent, errorMessage) ||
            !ReadRegistryString(audioEngineKey.get(), L"APOInterface0", false,
                &apoInterface, &apoInterfacePresent, errorMessage)) {
            return false;
        }
        snapshot->audioEngineFriendlyNameMatches = friendlyNamePresent &&
            friendlyName == kProductApoFriendlyName;
        snapshot->audioEngineInterfacePresent = apoInterfacePresent &&
            !apoInterface.empty();
    }

    RegistryKey audioPolicyKey;
    bool audioPolicyExists = false;
    if (!OpenOptionalKey(HKEY_LOCAL_MACHINE, kAudioPolicyRegistryPath,
            &audioPolicyKey, &audioPolicyExists, errorMessage)) {
        return false;
    }
    if (audioPolicyExists) {
        DWORD disableProtectedAudioDg = 0;
        bool policyValuePresent = false;
        if (!ReadRegistryDword(audioPolicyKey.get(), L"DisableProtectedAudioDG",
                &disableProtectedAudioDg, &policyValuePresent, errorMessage)) {
            return false;
        }
        snapshot->unsignedApoLoadEnabled = policyValuePresent &&
            disableProtectedAudioDg == 1;
    }
    return true;
}

ApoGlobalRegistrationStatus ClassifyApoGlobalRegistrationSnapshot(
    const ApoGlobalRegistrationSnapshot& snapshot) noexcept {
    const bool anyRegistration = snapshot.comClassKeyExists ||
        snapshot.inprocServerKeyExists || snapshot.inprocServerPathPresent ||
        snapshot.audioEngineKeyExists;
    if (!anyRegistration) return ApoGlobalRegistrationStatus::NotRegistered;
    if (snapshot.comClassKeyExists && snapshot.inprocServerKeyExists &&
        snapshot.inprocServerPathPresent &&
        snapshot.inprocServerFileExists && snapshot.threadingModelBoth &&
        snapshot.audioEngineKeyExists &&
        snapshot.audioEngineFriendlyNameMatches &&
        snapshot.audioEngineInterfacePresent) {
        return ApoGlobalRegistrationStatus::Registered;
    }
    return ApoGlobalRegistrationStatus::RegistrationIncomplete;
}

bool CanAttemptApoGlobalRuntimeProbe(
    const ApoGlobalRegistrationSnapshot& snapshot) noexcept {
    const bool fileVisibleOrProtected = snapshot.inprocServerFileExists ||
        snapshot.inprocServerFileAccessDenied;
    return snapshot.comClassKeyExists && snapshot.inprocServerKeyExists &&
        snapshot.inprocServerPathPresent && fileVisibleOrProtected &&
        snapshot.threadingModelBoth && snapshot.audioEngineKeyExists &&
        snapshot.audioEngineFriendlyNameMatches &&
        snapshot.audioEngineInterfacePresent;
}

bool CanAdoptApoGlobalAudioEngineOnlyRegistration(
    const ApoGlobalRegistrationSnapshot& snapshot,
    std::uint32_t expectedAudioEngineValueCount) noexcept {
    return expectedAudioEngineValueCount > 0 &&
        snapshot.audioEngineKeyExists &&
        snapshot.audioEngineValueCount == expectedAudioEngineValueCount &&
        snapshot.audioEngineSubKeyCount == 0 &&
        snapshot.audioEngineFriendlyNameMatches &&
        snapshot.audioEngineInterfacePresent &&
        !snapshot.comClassKeyExists &&
        !snapshot.inprocServerKeyExists &&
        !snapshot.inprocServerPathPresent &&
        !snapshot.inprocServerFileExists;
}

bool AreApoGlobalAudioEngineRegistrationValuesCompatible(
    const ApoFxRegistryValue& existing,
    const ApoFxRegistryValue& desired) noexcept {
    if (!SameRegistryName(existing.name, desired.name) ||
        existing.type != desired.type) {
        return false;
    }
    if (existing.data == desired.data) return true;

    // The previous TEST_ONLY build registered 16 instances per endpoint;
    // the current controller uses 64 endpoint slots. Journal this one known
    // metadata upgrade, but reject every other difference.
    if (!SameRegistryName(existing.name, L"MaxInstances") ||
        existing.type != REG_DWORD ||
        existing.data.size() != sizeof(DWORD) ||
        desired.data.size() != sizeof(DWORD)) {
        return false;
    }
    DWORD existingCount = 0;
    DWORD desiredCount = 0;
    std::memcpy(&existingCount, existing.data.data(), sizeof(existingCount));
    std::memcpy(&desiredCount, desired.data.data(), sizeof(desiredCount));
    return existingCount == 16 && desiredCount == 64;
}

const wchar_t* ToString(ApoInstallPreflightStatus status) noexcept {
    switch (status) {
        case ApoInstallPreflightStatus::ReadyForPackage: return L"READY_FOR_PACKAGE";
        case ApoInstallPreflightStatus::ProductApoReferenceFound: return L"PRODUCT_APO_REFERENCE_FOUND";
        case ApoInstallPreflightStatus::LegacyR6ReferenceNeedsRecovery: return L"LEGACY_R6_RECOVERY_REQUIRED";
        case ApoInstallPreflightStatus::ExistingEffectChainNeedsValidation: return L"EFFECT_CHAIN_UNVERIFIED";
        case ApoInstallPreflightStatus::ExistingEfxChainCanBeExtended: return L"EXISTING_EFX_CHAIN_CAN_BE_EXTENDED";
        case ApoInstallPreflightStatus::FxPropertiesMissing: return L"FX_PROPERTIES_MISSING";
        case ApoInstallPreflightStatus::InvalidFxProperties: return L"INVALID_FX_PROPERTIES";
    }
    return L"UNKNOWN";
}

const wchar_t* ToString(ApoGlobalRegistrationStatus status) noexcept {
    switch (status) {
        case ApoGlobalRegistrationStatus::NotRegistered: return L"NOT_REGISTERED";
        case ApoGlobalRegistrationStatus::RegistrationIncomplete: return L"REGISTRATION_INCOMPLETE";
        case ApoGlobalRegistrationStatus::Registered: return L"REGISTERED";
    }
    return L"UNKNOWN";
}

}  // namespace meeting_audio
