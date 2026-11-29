#include "meeting_audio/apo_install_manager_result.h"

#include <Windows.h>
#include <aclapi.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <span>
#include <string_view>

namespace meeting_audio {
namespace {

constexpr std::array<std::uint8_t, 8> kMagic{
    'M', 'N', 'A', 'A', 'P', 'O', 'R', '1'};
constexpr std::uint32_t kSchemaVersion = 1;
constexpr std::size_t kMaximumResultBytes = 1024 * 1024;
constexpr std::uint32_t kMaximumEndpoints = 128;
constexpr std::uint32_t kMaximumRecoveryIds = 16;
constexpr wchar_t kResultDirectoryName[] = L"MeetingAudioNormalizerApoResults";

void SetError(std::wstring* errorMessage, const wchar_t* message) {
    if (errorMessage != nullptr) *errorMessage = message;
}

bool IsCanonicalGuid(const std::wstring& value) {
    if (value.size() != 38 || value.front() != L'{' || value.back() != L'}') {
        return false;
    }
    GUID parsed{};
    if (FAILED(CLSIDFromString(value.c_str(), &parsed))) return false;
    std::array<wchar_t, 40> formatted{};
    return StringFromGUID2(parsed, formatted.data(),
        static_cast<int>(formatted.size())) != 0 &&
        CompareStringOrdinal(value.c_str(), -1, formatted.data(), -1, TRUE) ==
            CSTR_EQUAL;
}

bool IsCanonicalSid(const std::wstring& value) {
    if (value.empty() || value.size() > 184) return false;
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(value.c_str(), &sid)) return false;
    LPWSTR formatted = nullptr;
    const bool converted = ConvertSidToStringSidW(sid, &formatted) != FALSE;
    LocalFree(sid);
    if (!converted) return false;
    const bool matches =
        CompareStringOrdinal(value.c_str(), -1, formatted, -1, TRUE) ==
            CSTR_EQUAL;
    LocalFree(formatted);
    return matches;
}

bool AppendUint32(
    std::vector<std::uint8_t>* bytes,
    std::uint32_t value) {
    if (bytes == nullptr || bytes->size() > kMaximumResultBytes - 4) return false;
    bytes->push_back(static_cast<std::uint8_t>(value & 0xff));
    bytes->push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
    bytes->push_back(static_cast<std::uint8_t>((value >> 16) & 0xff));
    bytes->push_back(static_cast<std::uint8_t>((value >> 24) & 0xff));
    return true;
}

bool AppendString(
    std::vector<std::uint8_t>* bytes,
    const std::wstring& value) {
    static_assert(sizeof(wchar_t) == sizeof(std::uint16_t));
    if (bytes == nullptr || bytes->size() > kMaximumResultBytes - 4 ||
        value.size() > 128 * 1024 ||
        value.size() > (kMaximumResultBytes - bytes->size() - 4) / 2 ||
        !AppendUint32(bytes, static_cast<std::uint32_t>(value.size()))) {
        return false;
    }
    for (const wchar_t character : value) {
        const auto codeUnit = static_cast<std::uint16_t>(character);
        bytes->push_back(static_cast<std::uint8_t>(codeUnit & 0xff));
        bytes->push_back(static_cast<std::uint8_t>(codeUnit >> 8));
    }
    return true;
}

class ResultReader final {
public:
    explicit ResultReader(const std::vector<std::uint8_t>& bytes)
        : bytes_(bytes) {}

    bool ReadUint32(std::uint32_t* value) {
        if (value == nullptr || remaining() < 4) return false;
        *value = static_cast<std::uint32_t>(bytes_[offset_]) |
            (static_cast<std::uint32_t>(bytes_[offset_ + 1]) << 8) |
            (static_cast<std::uint32_t>(bytes_[offset_ + 2]) << 16) |
            (static_cast<std::uint32_t>(bytes_[offset_ + 3]) << 24);
        offset_ += 4;
        return true;
    }

    bool ReadString(std::wstring* value) {
        if (value == nullptr) return false;
        std::uint32_t length = 0;
        if (!ReadUint32(&length) || length > 128 * 1024 ||
            static_cast<std::size_t>(length) > remaining() / 2) {
            return false;
        }
        value->clear();
        value->reserve(length);
        for (std::uint32_t index = 0; index < length; ++index) {
            const auto codeUnit =
                static_cast<std::uint16_t>(bytes_[offset_]) |
                (static_cast<std::uint16_t>(bytes_[offset_ + 1]) << 8);
            value->push_back(static_cast<wchar_t>(codeUnit));
            offset_ += 2;
        }
        return true;
    }

    bool ReadMagic() {
        if (remaining() < kMagic.size() ||
            !std::equal(kMagic.begin(), kMagic.end(),
                bytes_.begin() + static_cast<std::ptrdiff_t>(offset_))) {
            return false;
        }
        offset_ += kMagic.size();
        return true;
    }

    bool AtEnd() const noexcept { return offset_ == bytes_.size(); }

private:
    std::size_t remaining() const noexcept {
        return bytes_.size() - offset_;
    }

    const std::vector<std::uint8_t>& bytes_;
    std::size_t offset_ = 0;
};

bool GetCurrentUserSid(std::wstring* sidText) {
    if (sidText == nullptr) return false;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD required = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &required);
    if (required == 0) {
        CloseHandle(token);
        return false;
    }
    std::vector<std::uint8_t> tokenInfo(required);
    const bool queried = GetTokenInformation(token, TokenUser,
        tokenInfo.data(), required, &required) != FALSE;
    CloseHandle(token);
    if (!queried) return false;

    const auto* user = reinterpret_cast<const TOKEN_USER*>(tokenInfo.data());
    LPWSTR sidBuffer = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &sidBuffer)) return false;
    *sidText = sidBuffer;
    LocalFree(sidBuffer);
    return true;
}

bool EnsureSecureDirectory(
    const std::filesystem::path& directory,
    const std::wstring& sddl) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
        return false;
    }
    SECURITY_ATTRIBUTES securityAttributes{};
    securityAttributes.nLength = sizeof(securityAttributes);
    securityAttributes.lpSecurityDescriptor = descriptor;

    const BOOL created = CreateDirectoryW(directory.c_str(), &securityAttributes);
    const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
    LocalFree(descriptor);
    if (!created && createError != ERROR_ALREADY_EXISTS) return false;

    const DWORD attributes = GetFileAttributesW(directory.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

bool GetResultDirectory(const std::wstring& userSid,
    std::filesystem::path* directory,
    std::filesystem::path* rootDirectory,
    std::wstring* errorMessage) {
    if (directory == nullptr || rootDirectory == nullptr ||
        !IsCanonicalSid(userSid)) {
        return false;
    }
    PWSTR programData = nullptr;
    const HRESULT knownFolderResult =
        SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr,
            &programData);
    if (FAILED(knownFolderResult) || programData == nullptr) {
        SetError(errorMessage, L"无法定位系统 APO 操作结果目录。");
        return false;
    }
    const std::filesystem::path root =
        std::filesystem::path(programData) / kResultDirectoryName;
    CoTaskMemFree(programData);
    *rootDirectory = root;
    *directory = root / userSid;
    return true;
}

bool EnsureResultDirectory(
    const std::filesystem::path& root,
    const std::filesystem::path& userDirectory,
    const std::wstring& userSid,
    std::wstring* errorMessage) {
    constexpr wchar_t kAdminOnlySddl[] =
        L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    if (!EnsureSecureDirectory(root, kAdminOnlySddl)) {
        SetError(errorMessage, L"无法创建或验证系统 APO 操作结果目录的安全属性。");
        return false;
    }
    std::wstring userDirectorySddl = kAdminOnlySddl;
    userDirectorySddl += L"(A;OICI;GRGX;;;";
    userDirectorySddl += userSid + L")";
    if (!EnsureSecureDirectory(userDirectory, userDirectorySddl)) {
        SetError(errorMessage, L"无法创建或验证当前用户的 APO 操作结果目录。");
        return false;
    }

    std::wstring searchPattern = userDirectory.wstring();
    if (!searchPattern.empty() && searchPattern.back() != L'\\') {
        searchPattern.push_back(L'\\');
    }
    searchPattern += L"*.mnar";
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW(searchPattern.c_str(), &entry);
    if (search != INVALID_HANDLE_VALUE) {
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER currentTime{};
        currentTime.LowPart = now.dwLowDateTime;
        currentTime.HighPart = now.dwHighDateTime;
        constexpr ULONGLONG kReceiptLifetime100ns =
            7ull * 24 * 60 * 60 * 10'000'000;
        do {
            if ((entry.dwFileAttributes &
                    (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
                continue;
            }
            const std::wstring fileName(entry.cFileName);
            constexpr std::wstring_view suffix = L".mnar";
            if (fileName.size() != 38 + suffix.size() ||
                fileName.compare(38, suffix.size(), suffix) != 0 ||
                !IsCanonicalGuid(fileName.substr(0, 38))) {
                continue;
            }
            ULARGE_INTEGER lastWrite{};
            lastWrite.LowPart = entry.ftLastWriteTime.dwLowDateTime;
            lastWrite.HighPart = entry.ftLastWriteTime.dwHighDateTime;
            if (currentTime.QuadPart > lastWrite.QuadPart &&
                currentTime.QuadPart - lastWrite.QuadPart >
                    kReceiptLifetime100ns) {
                DeleteFileW((userDirectory / fileName).c_str());
            }
        } while (FindNextFileW(search, &entry));
        FindClose(search);
    }
    return true;
}

bool ReadResultFile(
    const std::filesystem::path& path,
    std::vector<std::uint8_t>* bytes,
    std::wstring* errorMessage) {
    if (bytes == nullptr) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"当前 APO 操作结果尚未写入或无法读取。");
        return false;
    }
    FILE_ATTRIBUTE_TAG_INFO tagInfo{};
    LARGE_INTEGER size{};
    const bool safeFile =
        GetFileInformationByHandleEx(file, FileAttributeTagInfo,
            &tagInfo, sizeof(tagInfo)) &&
        (tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
        GetFileSizeEx(file, &size) && size.QuadPart >= 0 &&
        static_cast<std::uint64_t>(size.QuadPart) <= kMaximumResultBytes;
    if (!safeFile) {
        CloseHandle(file);
        SetError(errorMessage, L"APO 操作结果文件类型或大小无效。");
        return false;
    }
    bytes->resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t offset = 0;
    while (offset < bytes->size()) {
        const DWORD requested = static_cast<DWORD>(
            (std::min)(bytes->size() - offset,
                static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD read = 0;
        if (!ReadFile(file, bytes->data() + offset, requested, &read, nullptr) ||
            read == 0) {
            CloseHandle(file);
            SetError(errorMessage, L"读取 APO 操作结果失败。");
            return false;
        }
        offset += read;
    }
    CloseHandle(file);
    return true;
}

}  // namespace

bool SerializeApoInstallManagerResult(
    const ApoInstallManagerResult& result,
    std::vector<std::uint8_t>* bytes,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (bytes == nullptr || !IsCanonicalGuid(result.requestId) ||
        !IsCanonicalSid(result.resultUserSid) ||
        result.exitCode < 0 || result.exitCode > 255 ||
        result.endpoints.size() > kMaximumEndpoints ||
        result.recoveryTransactionIds.size() > kMaximumRecoveryIds ||
        result.message.size() > 128 * 1024) {
        SetError(errorMessage, L"APO 操作结果字段无效。");
        return false;
    }
    bytes->clear();
    bytes->insert(bytes->end(), kMagic.begin(), kMagic.end());
    if (!AppendUint32(bytes, kSchemaVersion) ||
        !AppendString(bytes, result.requestId) ||
        !AppendString(bytes, result.resultUserSid) ||
        !AppendUint32(bytes, static_cast<std::uint32_t>(result.exitCode)) ||
        !AppendString(bytes, result.message) ||
        !AppendUint32(bytes, static_cast<std::uint32_t>(result.endpoints.size()))) {
        SetError(errorMessage, L"APO 操作结果超出支持的大小。");
        return false;
    }
    for (const auto& endpoint : result.endpoints) {
        const auto state = static_cast<std::uint32_t>(endpoint.state);
        if (!IsCanonicalGuid(endpoint.endpointGuid) ||
            state > static_cast<std::uint32_t>(
                ApoInstallManagerEndpointState::NotStarted) ||
            endpoint.exitCode < 0 || endpoint.exitCode > 255 ||
            endpoint.recoveryTransactionIds.size() > kMaximumRecoveryIds ||
            !AppendString(bytes, endpoint.endpointGuid) ||
            !AppendUint32(bytes, state) ||
            !AppendUint32(bytes,
                static_cast<std::uint32_t>(endpoint.exitCode)) ||
            !AppendUint32(bytes, static_cast<std::uint32_t>(
                endpoint.recoveryTransactionIds.size()))) {
            SetError(errorMessage, L"APO 端点操作结果字段无效。");
            return false;
        }
        for (const auto& transactionId : endpoint.recoveryTransactionIds) {
            if (!IsCanonicalGuid(transactionId) ||
                !AppendString(bytes, transactionId)) {
                SetError(errorMessage, L"APO 恢复事务 GUID 无效。");
                return false;
            }
        }
    }
    if (bytes->size() > kMaximumResultBytes) {
        SetError(errorMessage, L"APO 操作结果超过 1 MiB 上限。");
        bytes->clear();
        return false;
    }
    for (const auto& transactionId : result.recoveryTransactionIds) {
        if (!IsCanonicalGuid(transactionId)) {
            SetError(errorMessage, L"APO 恢复事务 GUID 无效。");
            bytes->clear();
            return false;
        }
    }
    if (!AppendUint32(bytes, static_cast<std::uint32_t>(
            result.recoveryTransactionIds.size()))) {
        SetError(errorMessage, L"APO 操作结果超过 1 MiB 上限。");
        bytes->clear();
        return false;
    }
    for (const auto& transactionId : result.recoveryTransactionIds) {
        if (!AppendString(bytes, transactionId)) {
            SetError(errorMessage, L"APO 操作结果超过 1 MiB 上限。");
            bytes->clear();
            return false;
        }
    }
    if (bytes->size() > kMaximumResultBytes) {
        SetError(errorMessage, L"APO 操作结果超过 1 MiB 上限。");
        bytes->clear();
        return false;
    }
    return true;
}

bool DeserializeApoInstallManagerResult(
    const std::vector<std::uint8_t>& bytes,
    ApoInstallManagerResult* result,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (result == nullptr || bytes.size() > kMaximumResultBytes) {
        SetError(errorMessage, L"APO 操作结果为空或过大。");
        return false;
    }
    ResultReader reader(bytes);
    std::uint32_t version = 0;
    std::uint32_t exitCode = 0;
    std::uint32_t endpointCount = 0;
    ApoInstallManagerResult parsed;
    if (!reader.ReadMagic() || !reader.ReadUint32(&version) ||
        version != kSchemaVersion || !reader.ReadString(&parsed.requestId) ||
        !IsCanonicalGuid(parsed.requestId) ||
        !reader.ReadString(&parsed.resultUserSid) ||
        !IsCanonicalSid(parsed.resultUserSid) ||
        !reader.ReadUint32(&exitCode) || exitCode > 255 ||
        !reader.ReadString(&parsed.message) ||
        !reader.ReadUint32(&endpointCount) ||
        endpointCount > kMaximumEndpoints) {
        SetError(errorMessage, L"APO 操作结果头部无效或版本不受支持。");
        return false;
    }
    parsed.exitCode = static_cast<int>(exitCode);
    parsed.endpoints.reserve(endpointCount);
    for (std::uint32_t index = 0; index < endpointCount; ++index) {
        ApoInstallManagerEndpointResult endpoint;
        std::uint32_t state = 0;
        std::uint32_t endpointExitCode = 0;
        std::uint32_t transactionCount = 0;
        if (!reader.ReadString(&endpoint.endpointGuid) ||
            !IsCanonicalGuid(endpoint.endpointGuid) ||
            !reader.ReadUint32(&state) ||
            state > static_cast<std::uint32_t>(
                ApoInstallManagerEndpointState::NotStarted) ||
            !reader.ReadUint32(&endpointExitCode) || endpointExitCode > 255 ||
            !reader.ReadUint32(&transactionCount) ||
            transactionCount > kMaximumRecoveryIds) {
            SetError(errorMessage, L"APO 端点操作结果无效。");
            return false;
        }
        endpoint.state = static_cast<ApoInstallManagerEndpointState>(state);
        endpoint.exitCode = static_cast<int>(endpointExitCode);
        endpoint.recoveryTransactionIds.reserve(transactionCount);
        for (std::uint32_t transactionIndex = 0;
            transactionIndex < transactionCount; ++transactionIndex) {
            std::wstring transactionId;
            if (!reader.ReadString(&transactionId) ||
                !IsCanonicalGuid(transactionId)) {
                SetError(errorMessage, L"APO 端点恢复事务 GUID 无效。");
                return false;
            }
            endpoint.recoveryTransactionIds.push_back(std::move(transactionId));
        }
        const auto duplicate = std::find_if(parsed.endpoints.begin(),
            parsed.endpoints.end(), [&endpoint](const auto& candidate) {
                return CompareStringOrdinal(candidate.endpointGuid.c_str(), -1,
                    endpoint.endpointGuid.c_str(), -1, TRUE) == CSTR_EQUAL;
            });
        if (duplicate != parsed.endpoints.end()) {
            SetError(errorMessage, L"APO 操作结果包含重复端点。");
            return false;
        }
        parsed.endpoints.push_back(std::move(endpoint));
    }
    std::uint32_t recoveryCount = 0;
    if (!reader.ReadUint32(&recoveryCount) ||
        recoveryCount > kMaximumRecoveryIds) {
        SetError(errorMessage, L"APO 恢复事务列表无效。");
        return false;
    }
    parsed.recoveryTransactionIds.reserve(recoveryCount);
    for (std::uint32_t index = 0; index < recoveryCount; ++index) {
        std::wstring transactionId;
        if (!reader.ReadString(&transactionId) ||
            !IsCanonicalGuid(transactionId)) {
            SetError(errorMessage, L"APO 恢复事务 GUID 无效。");
            return false;
        }
        parsed.recoveryTransactionIds.push_back(std::move(transactionId));
    }
    if (!reader.AtEnd()) {
        SetError(errorMessage, L"APO 操作结果包含无法识别的尾随数据。");
        return false;
    }
    *result = std::move(parsed);
    return true;
}

bool GetApoInstallManagerResultPath(
    const std::wstring& requestId,
    const std::wstring& userSid,
    std::filesystem::path* path,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (path == nullptr || !IsCanonicalGuid(requestId) ||
        !IsCanonicalSid(userSid)) {
        SetError(errorMessage, L"APO 结果请求 GUID 无效。");
        return false;
    }
    std::filesystem::path directory;
    std::filesystem::path root;
    if (!GetResultDirectory(userSid, &directory, &root, errorMessage)) return false;
    *path = directory / (requestId + L".mnar");
    return true;
}

bool GetCurrentApoInstallManagerResultUserSid(std::wstring* userSid) {
    return GetCurrentUserSid(userSid);
}

bool WriteApoInstallManagerResult(
    const ApoInstallManagerResult& result,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    ApoInstallManagerResult storedResult = result;
    if (storedResult.resultUserSid.empty() &&
        !GetCurrentUserSid(&storedResult.resultUserSid)) {
        SetError(errorMessage, L"无法取得当前用户 SID 来写入 APO 操作结果。");
        return false;
    }
    std::vector<std::uint8_t> bytes;
    if (!SerializeApoInstallManagerResult(storedResult, &bytes, errorMessage)) {
        return false;
    }
    const std::wstring& userSid = storedResult.resultUserSid;
    std::filesystem::path resultPath;
    if (!GetApoInstallManagerResultPath(storedResult.requestId, userSid, &resultPath,
            errorMessage)) {
        return false;
    }
    std::filesystem::path resultDirectory;
    std::filesystem::path rootDirectory;
    if (!GetResultDirectory(userSid, &resultDirectory, &rootDirectory,
            errorMessage) ||
        !EnsureResultDirectory(rootDirectory, resultDirectory, userSid,
            errorMessage)) {
        return false;
    }
    std::filesystem::path temporaryPath = resultPath;
    temporaryPath += L".pending";
    HANDLE file = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0,
        nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"无法新建 APO 操作结果临时文件。");
        return false;
    }
    std::size_t offset = 0;
    bool written = true;
    while (offset < bytes.size()) {
        const DWORD requested = static_cast<DWORD>((std::min)(
            bytes.size() - offset,
            static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD count = 0;
        if (!WriteFile(file, bytes.data() + offset, requested, &count, nullptr) ||
            count == 0) {
            written = false;
            break;
        }
        offset += count;
    }
    written = written && FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!written || !MoveFileExW(temporaryPath.c_str(), resultPath.c_str(),
            MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporaryPath.c_str());
        SetError(errorMessage, L"无法原子完成 APO 操作结果文件。");
        return false;
    }
    return true;
}

bool ReadApoInstallManagerResult(
    const std::wstring& requestId,
    const std::wstring& userSid,
    ApoInstallManagerResult* result,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (result == nullptr || !IsCanonicalGuid(requestId) ||
        !IsCanonicalSid(userSid)) {
        SetError(errorMessage, L"APO 结果读取请求无效。");
        return false;
    }
    std::filesystem::path path;
    if (!GetApoInstallManagerResultPath(requestId, userSid, &path,
            errorMessage)) {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    if (!ReadResultFile(path, &bytes, errorMessage)) return false;
    ApoInstallManagerResult parsed;
    if (!DeserializeApoInstallManagerResult(bytes, &parsed, errorMessage) ||
        CompareStringOrdinal(parsed.requestId.c_str(), -1,
            requestId.c_str(), -1, TRUE) != CSTR_EQUAL ||
        CompareStringOrdinal(parsed.resultUserSid.c_str(), -1,
            userSid.c_str(), -1, TRUE) != CSTR_EQUAL) {
        SetError(errorMessage, L"APO 操作结果与本次请求不匹配或内容无效。");
        return false;
    }
    *result = std::move(parsed);
    return true;
}

}  // namespace meeting_audio
