#include "update_service.h"

#include <Windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

namespace meeting_audio::updates {
namespace {

constexpr wchar_t kReleaseApiUrl[] =
    L"https://api.github.com/repos/hibenzy/meeting-audio-normalizer/releases/latest";
constexpr std::string_view kReleaseAssetPrefix =
    "https://github.com/hibenzy/meeting-audio-normalizer/releases/download/";
constexpr wchar_t kUserAgent[] = L"MeetingAudioNormalizer/1.1.0";
constexpr std::size_t kMaximumReleaseResponseBytes = 8U * 1024U * 1024U;

struct InternetHandle {
    HINTERNET value = nullptr;

    ~InternetHandle() {
        if (value != nullptr) {
            WinHttpCloseHandle(value);
        }
    }
};

std::wstring WindowsError(std::wstring_view action, DWORD errorCode) {
    return std::format(L"{}（Windows 错误 {}）", action, errorCode);
}

void AppendUtf8(std::string* output, std::uint32_t codePoint) {
    if (codePoint <= 0x7f) {
        output->push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7ff) {
        output->push_back(static_cast<char>(0xc0 | (codePoint >> 6)));
        output->push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
    } else if (codePoint <= 0xffff) {
        output->push_back(static_cast<char>(0xe0 | (codePoint >> 12)));
        output->push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)));
        output->push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
    } else {
        output->push_back(static_cast<char>(0xf0 | (codePoint >> 18)));
        output->push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3f)));
        output->push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)));
        output->push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
    }
}

class JsonReader {
public:
    explicit JsonReader(std::string_view source) : source_(source) {}

    bool Consume(char expected) {
        SkipWhitespace();
        if (position_ >= source_.size() || source_[position_] != expected) {
            return false;
        }
        ++position_;
        return true;
    }

    bool ReadString(std::string* value) {
        if (value == nullptr || !Consume('"')) {
            return false;
        }
        value->clear();
        while (position_ < source_.size()) {
            const auto current = static_cast<unsigned char>(source_[position_++]);
            if (current == '"') {
                return true;
            }
            if (current < 0x20) {
                return false;
            }
            if (current != '\\') {
                value->push_back(static_cast<char>(current));
                continue;
            }
            if (position_ >= source_.size()) {
                return false;
            }
            const char escaped = source_[position_++];
            switch (escaped) {
            case '"': value->push_back('"'); break;
            case '\\': value->push_back('\\'); break;
            case '/': value->push_back('/'); break;
            case 'b': value->push_back('\b'); break;
            case 'f': value->push_back('\f'); break;
            case 'n': value->push_back('\n'); break;
            case 'r': value->push_back('\r'); break;
            case 't': value->push_back('\t'); break;
            case 'u': {
                std::uint32_t codePoint = 0;
                if (!ReadHexCodePoint(&codePoint)) {
                    return false;
                }
                if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
                    if (position_ + 2 > source_.size() ||
                        source_[position_] != '\\' || source_[position_ + 1] != 'u') {
                        return false;
                    }
                    position_ += 2;
                    std::uint32_t low = 0;
                    if (!ReadHexCodePoint(&low) || low < 0xdc00 || low > 0xdfff) {
                        return false;
                    }
                    codePoint = 0x10000 + ((codePoint - 0xd800) << 10) +
                        (low - 0xdc00);
                } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
                    return false;
                }
                AppendUtf8(value, codePoint);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool SkipValue(unsigned depth = 0) {
        if (depth > 64) {
            return false;
        }
        SkipWhitespace();
        if (position_ >= source_.size()) {
            return false;
        }
        if (source_[position_] == '"') {
            std::string ignored;
            return ReadString(&ignored);
        }
        if (source_[position_] == '{') {
            ++position_;
            SkipWhitespace();
            if (Consume('}')) {
                return true;
            }
            for (;;) {
                std::string key;
                if (!ReadString(&key) || !Consume(':') || !SkipValue(depth + 1)) {
                    return false;
                }
                if (Consume('}')) {
                    return true;
                }
                if (!Consume(',')) {
                    return false;
                }
            }
        }
        if (source_[position_] == '[') {
            ++position_;
            SkipWhitespace();
            if (Consume(']')) {
                return true;
            }
            for (;;) {
                if (!SkipValue(depth + 1)) {
                    return false;
                }
                if (Consume(']')) {
                    return true;
                }
                if (!Consume(',')) {
                    return false;
                }
            }
        }
        const std::size_t start = position_;
        while (position_ < source_.size()) {
            const char character = source_[position_];
            if (character == ',' || character == '}' || character == ']' ||
                character == ' ' || character == '\r' || character == '\n' ||
                character == '\t') {
                break;
            }
            ++position_;
        }
        return position_ > start;
    }

    bool AtEnd() {
        SkipWhitespace();
        return position_ == source_.size();
    }

private:
    void SkipWhitespace() {
        while (position_ < source_.size() &&
            (source_[position_] == ' ' || source_[position_] == '\r' ||
             source_[position_] == '\n' || source_[position_] == '\t')) {
            ++position_;
        }
    }

    bool ReadHexCodePoint(std::uint32_t* value) {
        if (value == nullptr || position_ + 4 > source_.size()) {
            return false;
        }
        std::uint32_t result = 0;
        for (int i = 0; i < 4; ++i) {
            const char character = source_[position_++];
            result <<= 4;
            if (character >= '0' && character <= '9') {
                result |= static_cast<std::uint32_t>(character - '0');
            } else if (character >= 'a' && character <= 'f') {
                result |= static_cast<std::uint32_t>(character - 'a' + 10);
            } else if (character >= 'A' && character <= 'F') {
                result |= static_cast<std::uint32_t>(character - 'A' + 10);
            } else {
                return false;
            }
        }
        *value = result;
        return true;
    }

    std::string_view source_;
    std::size_t position_ = 0;
};

struct Asset {
    std::string name;
    std::string url;
};

bool ParseAssetObject(JsonReader* reader, Asset* asset) {
    if (reader == nullptr || asset == nullptr || !reader->Consume('{')) {
        return false;
    }
    if (reader->Consume('}')) {
        return true;
    }
    for (;;) {
        std::string key;
        if (!reader->ReadString(&key) || !reader->Consume(':')) {
            return false;
        }
        if (key == "name" || key == "browser_download_url") {
            std::string value;
            if (reader->ReadString(&value)) {
                if (key == "name") {
                    asset->name = std::move(value);
                } else {
                    asset->url = std::move(value);
                }
            } else if (!reader->SkipValue()) {
                return false;
            }
        } else if (!reader->SkipValue()) {
            return false;
        }
        if (reader->Consume('}')) {
            return true;
        }
        if (!reader->Consume(',')) {
            return false;
        }
    }
}

bool ParseAssets(JsonReader* reader, std::vector<Asset>* assets) {
    if (reader == nullptr || assets == nullptr || !reader->Consume('[')) {
        return false;
    }
    if (reader->Consume(']')) {
        return true;
    }
    for (;;) {
        Asset asset;
        if (!ParseAssetObject(reader, &asset)) {
            return false;
        }
        assets->push_back(std::move(asset));
        if (reader->Consume(']')) {
            return true;
        }
        if (!reader->Consume(',')) {
            return false;
        }
    }
}

bool ParseVersion(std::string_view version, std::array<std::uint64_t, 3>* parts) {
    if (parts == nullptr || version.empty()) {
        return false;
    }
    if (version.front() == 'v' || version.front() == 'V') {
        version.remove_prefix(1);
    }
    if (version.empty()) {
        return false;
    }
    parts->fill(0);
    std::size_t position = 0;
    for (std::size_t index = 0; index < parts->size(); ++index) {
        const std::size_t start = position;
        while (position < version.size() &&
            std::isdigit(static_cast<unsigned char>(version[position]))) {
            ++position;
        }
        if (position == start) {
            return false;
        }
        const auto result = std::from_chars(
            version.data() + start, version.data() + position, (*parts)[index]);
        if (result.ec != std::errc{}) {
            return false;
        }
        if (position == version.size()) {
            return true;
        }
        if (version[position++] != '.' || position == version.size()) {
            return false;
        }
    }
    return false;
}

bool ToWide(std::string_view value, std::wstring* wide) {
    if (wide == nullptr) {
        return false;
    }
    wide->clear();
    if (value.empty()) {
        return true;
    }
    if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int sourceLength = static_cast<int>(value.size());
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), sourceLength, nullptr, 0);
    if (required <= 0) {
        return false;
    }
    wide->resize(static_cast<std::size_t>(required));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        sourceLength, wide->data(), required) == required;
}

bool ParseReleaseObject(
    std::string_view json,
    std::string* tag,
    std::string* notes,
    std::vector<Asset>* assets) {
    if (tag == nullptr || notes == nullptr || assets == nullptr) {
        return false;
    }
    JsonReader reader(json);
    if (!reader.Consume('{')) {
        return false;
    }
    if (!reader.Consume('}')) {
        for (;;) {
            std::string key;
            if (!reader.ReadString(&key) || !reader.Consume(':')) {
                return false;
            }
            if (key == "tag_name" || key == "body") {
                std::string value;
                if (reader.ReadString(&value)) {
                    if (key == "tag_name") {
                        *tag = std::move(value);
                    } else {
                        *notes = std::move(value);
                    }
                } else if (!reader.SkipValue()) {
                    return false;
                }
            } else if (key == "assets") {
                if (!ParseAssets(&reader, assets)) {
                    return false;
                }
            } else if (!reader.SkipValue()) {
                return false;
            }
            if (reader.Consume('}')) {
                break;
            }
            if (!reader.Consume(',')) {
                return false;
            }
        }
    }
    return reader.AtEnd();
}

bool IsAllowedAssetUrl(std::string_view url) {
    return url.starts_with(kReleaseAssetPrefix) &&
        url.size() > kReleaseAssetPrefix.size();
}

bool IsAllowedAssetUrl(std::wstring_view url) {
    constexpr std::wstring_view prefix =
        L"https://github.com/hibenzy/meeting-audio-normalizer/releases/download/";
    return url.starts_with(prefix) && url.size() > prefix.size();
}

bool GetAssetUrl(
    const std::vector<Asset>& assets,
    std::string_view expectedName,
    std::wstring* url) {
    if (url == nullptr) {
        return false;
    }
    const auto found = std::find_if(assets.begin(), assets.end(),
        [&](const Asset& asset) { return asset.name == expectedName; });
    if (found == assets.end() || !IsAllowedAssetUrl(found->url)) {
        return false;
    }
    return ToWide(found->url, url);
}

bool HttpGet(
    std::wstring_view url,
    std::wstring_view accept,
    const std::atomic_bool* cancellationRequested,
    const std::function<bool(const void*, std::size_t)>& consume,
    std::wstring* error) {
    if (cancellationRequested != nullptr && cancellationRequested->load()) {
        if (error != nullptr) *error = L"更新操作已取消。";
        return false;
    }
    std::wstring ownedUrl(url);
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(ownedUrl.c_str(), 0, 0, &components) ||
        components.nScheme != INTERNET_SCHEME_HTTPS) {
        if (error != nullptr) *error = L"更新服务器地址无效或未使用 HTTPS。";
        return false;
    }
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength > 0) {
        path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    }

    InternetHandle session{WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (session.value == nullptr) {
        if (error != nullptr) *error = WindowsError(L"无法连接更新服务器", GetLastError());
        return false;
    }
    if (!WinHttpSetTimeouts(session.value, 5000, 5000, 10000, 10000)) {
        if (error != nullptr) *error = WindowsError(L"设置网络超时失败", GetLastError());
        return false;
    }
    InternetHandle connection{WinHttpConnect(
        session.value, host.c_str(), components.nPort, 0)};
    if (connection.value == nullptr) {
        if (error != nullptr) *error = WindowsError(L"连接更新服务器失败", GetLastError());
        return false;
    }
    InternetHandle request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (request.value == nullptr) {
        if (error != nullptr) *error = WindowsError(L"创建更新请求失败", GetLastError());
        return false;
    }
    std::wstring headers = std::format(L"Accept: {}\r\n", accept);
    if (!WinHttpAddRequestHeaders(request.value, headers.c_str(),
            static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD) ||
        !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) {
        if (error != nullptr) *error = WindowsError(L"发送更新请求失败", GetLastError());
        return false;
    }
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.value,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
            WINHTTP_NO_HEADER_INDEX) || status != HTTP_STATUS_OK) {
        if (error != nullptr) {
            *error = status == 0
                ? WindowsError(L"读取更新服务器响应失败", GetLastError())
                : std::format(L"更新服务器返回 HTTP {}。", status);
        }
        return false;
    }

    std::array<char, 64U * 1024U> buffer{};
    for (;;) {
        if (cancellationRequested != nullptr && cancellationRequested->load()) {
            if (error != nullptr) *error = L"更新操作已取消。";
            return false;
        }
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available)) {
            if (error != nullptr) *error = WindowsError(L"读取更新数据失败", GetLastError());
            return false;
        }
        if (available == 0) {
            return true;
        }
        const DWORD requested = std::min<DWORD>(available,
            static_cast<DWORD>(buffer.size()));
        DWORD read = 0;
        if (!WinHttpReadData(request.value, buffer.data(), requested, &read)) {
            if (error != nullptr) *error = WindowsError(L"下载更新数据失败", GetLastError());
            return false;
        }
        if (read == 0) {
            return true;
        }
        if (!consume(buffer.data(), read)) {
            if (error != nullptr && error->empty()) *error = L"无法保存更新数据。";
            return false;
        }
    }
}

bool ReadUrl(
    std::wstring_view url,
    std::wstring_view accept,
    const std::atomic_bool* cancellationRequested,
    std::string* content,
    std::wstring* error) {
    if (content == nullptr) {
        if (error != nullptr) *error = L"缺少网络响应缓冲区。";
        return false;
    }
    content->clear();
    bool tooLarge = false;
    const bool fetched = HttpGet(url, accept, cancellationRequested,
        [&](const void* data, std::size_t size) {
            if (content->size() + size > kMaximumReleaseResponseBytes) {
                tooLarge = true;
                return false;
            }
            content->append(static_cast<const char*>(data), size);
            return true;
        }, error);
    if (tooLarge && error != nullptr) {
        *error = L"GitHub 更新信息超过允许大小。";
    }
    return fetched;
}

bool DownloadUrl(
    std::wstring_view url,
    const std::atomic_bool* cancellationRequested,
    const std::filesystem::path& destination,
    std::wstring* error) {
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    if (!output) {
        if (error != nullptr) *error = L"无法创建更新下载文件。";
        return false;
    }
    const bool downloaded = HttpGet(url, L"application/octet-stream",
        cancellationRequested,
        [&](const void* data, std::size_t size) {
            output.write(static_cast<const char*>(data),
                static_cast<std::streamsize>(size));
            return output.good();
        }, error);
    output.close();
    if (downloaded && !output) {
        if (error != nullptr) *error = L"保存更新文件失败。";
        return false;
    }
    return downloaded;
}

bool ParseSha256(std::string_view content, std::array<unsigned char, 32>* digest) {
    if (digest == nullptr) {
        return false;
    }
    std::size_t start = 0;
    while (start < content.size() && std::isspace(static_cast<unsigned char>(content[start]))) {
        ++start;
    }
    if (content.size() - start < 64) {
        return false;
    }
    auto hexValue = [](char character) -> int {
        if (character >= '0' && character <= '9') return character - '0';
        if (character >= 'a' && character <= 'f') return character - 'a' + 10;
        if (character >= 'A' && character <= 'F') return character - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < digest->size(); ++i) {
        const int high = hexValue(content[start + i * 2]);
        const int low = hexValue(content[start + i * 2 + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        (*digest)[i] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

bool HashFile(const std::filesystem::path& path,
              std::array<unsigned char, 32>* digest,
              std::wstring* error) {
    if (digest == nullptr) {
        if (error != nullptr) *error = L"缺少 SHA256 输出缓冲区。";
        return false;
    }
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    NTSTATUS status = BCryptOpenAlgorithmProvider(
        &algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (status < 0) {
        if (error != nullptr) *error = std::format(L"初始化 SHA256 失败（0x{:08X}）。", status);
        return false;
    }
    DWORD objectSize = 0;
    DWORD bytesReturned = 0;
    status = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &bytesReturned, 0);
    if (status < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (error != nullptr) *error = std::format(L"读取 SHA256 参数失败（0x{:08X}）。", status);
        return false;
    }
    std::vector<UCHAR> object(objectSize);
    BCRYPT_HASH_HANDLE hash = nullptr;
    status = BCryptCreateHash(algorithm, &hash, object.data(), objectSize,
        nullptr, 0, 0);
    if (status < 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (error != nullptr) *error = std::format(L"创建 SHA256 计算失败（0x{:08X}）。", status);
        return false;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (error != nullptr) *error = L"无法读取下载的更新文件。";
        return false;
    }
    std::array<UCHAR, 64U * 1024U> buffer{};
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()),
            static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0) {
            status = BCryptHashData(hash, buffer.data(), static_cast<ULONG>(count), 0);
            if (status < 0) {
                BCryptDestroyHash(hash);
                BCryptCloseAlgorithmProvider(algorithm, 0);
                if (error != nullptr) *error = std::format(L"计算 SHA256 失败（0x{:08X}）。", status);
                return false;
            }
        }
    }
    if (input.bad()) {
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (error != nullptr) *error = L"读取下载文件时发生错误。";
        return false;
    }
    status = BCryptFinishHash(hash, digest->data(),
        static_cast<ULONG>(digest->size()), 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) {
        if (error != nullptr) *error = std::format(L"完成 SHA256 计算失败（0x{:08X}）。", status);
        return false;
    }
    return true;
}

std::wstring QuoteCommandLineArgument(std::wstring_view argument) {
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'\"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'\"');
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(character);
        }
        backslashes = 0;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'\"');
    return quoted;
}

}  // namespace

bool IsVersionNewer(std::string_view candidate, std::string_view current) {
    std::array<std::uint64_t, 3> candidateParts{};
    std::array<std::uint64_t, 3> currentParts{};
    if (!ParseVersion(candidate, &candidateParts) || !ParseVersion(current, &currentParts)) {
        return false;
    }
    return candidateParts > currentParts;
}

bool ParseLatestReleaseJson(
    std::string_view json,
    std::string_view currentVersion,
    ReleaseInfo* release,
    bool* updateAvailable,
    std::wstring* error) {
    if (release == nullptr || updateAvailable == nullptr) {
        if (error != nullptr) *error = L"缺少版本检查结果缓冲区。";
        return false;
    }
    std::string tag;
    std::string notes;
    std::vector<Asset> assets;
    if (!ParseReleaseObject(json, &tag, &notes, &assets) || tag.empty()) {
        if (error != nullptr) *error = L"无法解析 GitHub 稳定版信息。";
        return false;
    }
    std::string version = tag;
    if (version.starts_with('v') || version.starts_with('V')) {
        version.erase(0, 1);
    }
    std::array<std::uint64_t, 3> parsedVersion{};
    std::array<std::uint64_t, 3> parsedCurrent{};
    if (!ParseVersion(version, &parsedVersion) ||
        !ParseVersion(currentVersion, &parsedCurrent)) {
        if (error != nullptr) *error = L"GitHub 版本号格式无效。";
        return false;
    }
    const std::string archiveName =
        "MeetingAudioNormalizer-" + tag + "-windows-x64.zip";
    const std::string checksumName = archiveName + ".sha256";
    ReleaseInfo parsed;
    parsed.tag = tag;
    parsed.version = version;
    if (!GetAssetUrl(assets, archiveName, &parsed.archiveUrl) ||
        !GetAssetUrl(assets, checksumName, &parsed.checksumUrl)) {
        if (error != nullptr) *error = L"GitHub 稳定版缺少 Windows x64 下载包或 SHA256 校验文件。";
        return false;
    }
    if (!ToWide(notes, &parsed.notes)) {
        if (error != nullptr) *error = L"GitHub 更新说明不是有效的 UTF-8 文本。";
        return false;
    }
    *updateAvailable = parsedVersion > parsedCurrent;
    *release = std::move(parsed);
    if (error != nullptr) error->clear();
    return true;
}

bool CheckLatestRelease(
    std::string_view currentVersion,
    const std::atomic_bool* cancellationRequested,
    ReleaseInfo* release,
    bool* updateAvailable,
    std::wstring* error) {
    std::string json;
    if (!ReadUrl(kReleaseApiUrl, L"application/vnd.github+json",
            cancellationRequested, &json, error)) {
        return false;
    }
    return ParseLatestReleaseJson(json, currentVersion, release, updateAvailable, error);
}

bool DownloadAndVerifyRelease(
    const ReleaseInfo& release,
    const std::atomic_bool* cancellationRequested,
    std::filesystem::path* archivePath,
    std::wstring* error) {
    if (archivePath == nullptr || release.version.empty() ||
        !IsAllowedAssetUrl(release.archiveUrl) ||
        !IsAllowedAssetUrl(release.checksumUrl)) {
        if (error != nullptr) *error = L"更新信息不完整。";
        return false;
    }
    const std::wstring archiveUrl = release.archiveUrl;
    const std::wstring checksumUrl = release.checksumUrl;
    if (archiveUrl.empty() || checksumUrl.empty()) {
        if (error != nullptr) *error = L"更新下载地址不完整。";
        return false;
    }
    std::string checksumText;
    if (!ReadUrl(checksumUrl, L"application/octet-stream", cancellationRequested,
            &checksumText, error)) {
        return false;
    }
    std::array<unsigned char, 32> expected{};
    if (!ParseSha256(checksumText, &expected)) {
        if (error != nullptr) *error = L"GitHub SHA256 校验文件格式无效。";
        return false;
    }
    std::error_code pathError;
    const std::filesystem::path tempDirectory = std::filesystem::temp_directory_path(pathError);
    if (pathError) {
        if (error != nullptr) *error = L"无法定位临时下载目录。";
        return false;
    }
    const std::filesystem::path destination = tempDirectory /
        std::format(L"MeetingAudioNormalizer-v{}-{}.zip",
            std::wstring(release.version.begin(), release.version.end()),
            GetCurrentProcessId());
    if (!DownloadUrl(archiveUrl, cancellationRequested, destination, error)) {
        return false;
    }
    std::array<unsigned char, 32> actual{};
    if (!HashFile(destination, &actual, error)) {
        return false;
    }
    if (actual != expected) {
        if (error != nullptr) *error = L"更新包 SHA256 校验失败，已取消安装。";
        return false;
    }
    *archivePath = destination;
    if (error != nullptr) error->clear();
    return true;
}

bool LaunchUpdateInstaller(
    const std::filesystem::path& installerScript,
    const std::filesystem::path& archivePath,
    const std::filesystem::path& installDirectory,
    unsigned long processId,
    std::wstring* error) {
    if (!std::filesystem::is_regular_file(installerScript) ||
        !std::filesystem::is_regular_file(archivePath) ||
        !std::filesystem::is_directory(installDirectory)) {
        if (error != nullptr) *error = L"升级程序、下载包或安装目录不存在。";
        return false;
    }
    wchar_t tempPathBuffer[MAX_PATH]{};
    wchar_t tempFileBuffer[MAX_PATH]{};
    const DWORD tempLength = GetTempPathW(MAX_PATH, tempPathBuffer);
    if (tempLength == 0 || tempLength >= MAX_PATH ||
        GetTempFileNameW(tempPathBuffer, L"man", 0, tempFileBuffer) == 0) {
        if (error != nullptr) *error = WindowsError(L"创建升级启动文件失败", GetLastError());
        return false;
    }
    std::filesystem::path scriptCopy(tempFileBuffer);
    scriptCopy.replace_extension(L".ps1");
    if (!MoveFileW(tempFileBuffer, scriptCopy.c_str())) {
        if (error != nullptr) *error = WindowsError(L"准备升级启动文件失败", GetLastError());
        return false;
    }
    if (!CopyFileW(installerScript.c_str(), scriptCopy.c_str(), FALSE)) {
        if (error != nullptr) *error = WindowsError(L"准备升级启动文件失败", GetLastError());
        return false;
    }

    wchar_t systemDirectory[MAX_PATH]{};
    const UINT systemLength = GetSystemDirectoryW(systemDirectory, MAX_PATH);
    if (systemLength == 0 || systemLength >= MAX_PATH) {
        if (error != nullptr) *error = WindowsError(L"查找 Windows PowerShell 失败", GetLastError());
        return false;
    }
    const std::filesystem::path powershell = std::filesystem::path(systemDirectory) /
        L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
    if (!std::filesystem::is_regular_file(powershell)) {
        if (error != nullptr) *error = L"Windows PowerShell 5.1 不可用，无法自动安装更新。";
        return false;
    }
    const std::wstring command =
        QuoteCommandLineArgument(powershell.native()) + L" -NoProfile -NonInteractive"
        L" -ExecutionPolicy Bypass -File " + QuoteCommandLineArgument(scriptCopy.native()) +
        L" -TargetProcessId " + std::to_wstring(processId) +
        L" -ArchivePath " + QuoteCommandLineArgument(archivePath.native()) +
        L" -InstallDirectory " + QuoteCommandLineArgument(installDirectory.native()) +
        L" -ExecutableName \"meeting_normalizer_gui.exe\"";
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(powershell.c_str(), mutableCommand.data(), nullptr, nullptr,
            FALSE, CREATE_NO_WINDOW, nullptr, installDirectory.c_str(), &startup, &process)) {
        if (error != nullptr) *error = WindowsError(L"启动更新安装程序失败", GetLastError());
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (error != nullptr) error->clear();
    return true;
}

}  // namespace meeting_audio::updates
