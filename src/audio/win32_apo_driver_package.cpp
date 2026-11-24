#include "meeting_audio/win32_apo_driver_package.h"

#include <Windows.h>
#include <bcrypt.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace meeting_audio {
namespace {

class AlgorithmHandle final {
public:
    ~AlgorithmHandle() {
        if (handle_ != nullptr) BCryptCloseAlgorithmProvider(handle_, 0);
    }
    BCRYPT_ALG_HANDLE* put() noexcept { return &handle_; }
    BCRYPT_ALG_HANDLE get() const noexcept { return handle_; }

private:
    BCRYPT_ALG_HANDLE handle_ = nullptr;
};

class HashHandle final {
public:
    ~HashHandle() { if (handle_ != nullptr) BCryptDestroyHash(handle_); }
    BCRYPT_HASH_HANDLE* put() noexcept { return &handle_; }
    BCRYPT_HASH_HANDLE get() const noexcept { return handle_; }

private:
    BCRYPT_HASH_HANDLE handle_ = nullptr;
};

std::wstring Win32ErrorText(DWORD error) {
    return L"Win32 error " + std::to_wstring(error);
}

void SetError(std::wstring* errorMessage, std::wstring message) {
    if (errorMessage != nullptr) *errorMessage = std::move(message);
}

bool SameName(std::wstring_view left, std::wstring_view right) {
    if (left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
        right.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool IsSha256(std::wstring_view digest) {
    return digest.size() == 64 && std::all_of(digest.begin(), digest.end(),
        [](wchar_t character) {
            return (character >= L'0' && character <= L'9') ||
                (character >= L'a' && character <= L'f') ||
                (character >= L'A' && character <= L'F');
        });
}

}  // namespace

bool IsApoDriverStoreDirectoryNameForInf(std::wstring_view directoryName,
    std::wstring_view infFileName) noexcept {
    if (infFileName.empty() || directoryName.size() <= infFileName.size() ||
        directoryName[infFileName.size()] != L'_') {
        return false;
    }
    return SameName(directoryName.substr(0, infFileName.size()), infFileName);
}

bool ReadApoDriverFileSha256(const std::filesystem::path& path,
    std::wstring* digest,
    std::wstring* errorMessage) {
    if (digest == nullptr) {
        SetError(errorMessage, L"SHA-256 输出为空。");
        return false;
    }
    AlgorithmHandle algorithm;
    NTSTATUS cryptoStatus = BCryptOpenAlgorithmProvider(algorithm.put(),
        BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (cryptoStatus < 0) {
        SetError(errorMessage, L"打开 SHA-256 提供程序失败。");
        return false;
    }
    DWORD objectLength = 0;
    DWORD resultLength = 0;
    cryptoStatus = BCryptGetProperty(algorithm.get(), BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength),
        &resultLength, 0);
    if (cryptoStatus < 0 || objectLength == 0) {
        SetError(errorMessage, L"读取 SHA-256 对象长度失败。");
        return false;
    }
    DWORD hashLength = 0;
    cryptoStatus = BCryptGetProperty(algorithm.get(), BCRYPT_HASH_LENGTH,
        reinterpret_cast<PUCHAR>(&hashLength), sizeof(hashLength),
        &resultLength, 0);
    if (cryptoStatus < 0 || hashLength != 32) {
        SetError(errorMessage, L"读取 SHA-256 摘要长度失败。");
        return false;
    }
    std::vector<std::uint8_t> hashObject(objectLength);
    HashHandle hash;
    cryptoStatus = BCryptCreateHash(algorithm.get(), hash.put(), hashObject.data(),
        objectLength, nullptr, 0, 0);
    if (cryptoStatus < 0) {
        SetError(errorMessage, L"创建 SHA-256 对象失败。");
        return false;
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        SetError(errorMessage, L"打开驱动包文件失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    struct FileHandle final {
        explicit FileHandle(HANDLE handle) : value(handle) {}
        ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
        HANDLE value;
    } fileHandle(file);

    std::array<std::uint8_t, 64 * 1024> buffer{};
    for (;;) {
        DWORD bytesRead = 0;
        if (!ReadFile(fileHandle.value, buffer.data(),
                static_cast<DWORD>(buffer.size()), &bytesRead, nullptr)) {
            SetError(errorMessage, L"读取驱动包文件失败: " +
                Win32ErrorText(GetLastError()));
            return false;
        }
        if (bytesRead == 0) break;
        cryptoStatus = BCryptHashData(hash.get(), buffer.data(), bytesRead, 0);
        if (cryptoStatus < 0) {
            SetError(errorMessage, L"计算 SHA-256 失败。");
            return false;
        }
    }

    std::array<std::uint8_t, 32> bytes{};
    cryptoStatus = BCryptFinishHash(hash.get(), bytes.data(),
        static_cast<ULONG>(bytes.size()), 0);
    if (cryptoStatus < 0) {
        SetError(errorMessage, L"完成 SHA-256 失败。");
        return false;
    }
    constexpr wchar_t hex[] = L"0123456789abcdef";
    digest->clear();
    digest->reserve(bytes.size() * 2);
    for (const std::uint8_t byte : bytes) {
        digest->push_back(hex[byte >> 4]);
        digest->push_back(hex[byte & 0x0f]);
    }
    return true;
}

bool GetApoDriverStoreInfPath(const std::wstring& publishedInfPath,
    std::filesystem::path* driverStoreInf,
    std::wstring* errorMessage) {
    if (driverStoreInf == nullptr || publishedInfPath.empty()) {
        SetError(errorMessage, L"已发布 INF 路径或驱动存储输出无效。");
        return false;
    }
    DWORD requiredSize = 0;
    SetLastError(ERROR_SUCCESS);
    SetupGetInfDriverStoreLocationW(publishedInfPath.c_str(), nullptr, nullptr,
        nullptr, 0, &requiredSize);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || requiredSize == 0) {
        SetError(errorMessage, L"无法解析已发布 INF 对应的驱动存储包: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    std::vector<wchar_t> path(requiredSize, L'\0');
    if (!SetupGetInfDriverStoreLocationW(publishedInfPath.c_str(), nullptr, nullptr,
            path.data(), static_cast<DWORD>(path.size()), &requiredSize)) {
        SetError(errorMessage, L"读取驱动存储 INF 路径失败: " +
            Win32ErrorText(GetLastError()));
        return false;
    }
    *driverStoreInf = std::filesystem::path(path.data());
    return true;
}

bool ReadSignedApoDriverPackageIdentity(const std::filesystem::path& infPath,
    ApoPnpDriverPackageIdentity* identity,
    std::filesystem::path* catalogPath,
    std::wstring* errorMessage) {
    if (identity == nullptr || infPath.empty() ||
        !SameName(infPath.extension().native(), L".inf")) {
        SetError(errorMessage, L"驱动包 INF 路径或身份输出无效。");
        return false;
    }
    std::wstring infDigest;
    if (!ReadApoDriverFileSha256(infPath, &infDigest, errorMessage)) return false;
    SP_INF_SIGNER_INFO_W signerInfo{};
    signerInfo.cbSize = sizeof(signerInfo);
    const BOOL setupApiAccepted = SetupVerifyInfFileW(
        infPath.c_str(), nullptr, &signerInfo);
    const DWORD setupError = setupApiAccepted ? ERROR_SUCCESS : GetLastError();
    const auto signatureStatus = ClassifyApoInfSignatureResult(
        setupApiAccepted != FALSE, setupError);
    if (signatureStatus == ApoInfSignatureStatus::Rejected) {
        if (setupError == kApoErrorAuthenticodeTrustNotEstablished) {
            SetError(errorMessage,
                L"INF 的 Authenticode 签名有效，但 SetupAPI 未能自动建立发布者信任 "
                L"(0xE0000242)；当前包策略拒绝继续。");
        } else {
            SetError(errorMessage, L"SetupAPI 未能验证驱动包 INF 对应的签名目录: " +
                Win32ErrorText(setupError));
        }
        return false;
    }
    // SetupVerifyInfFileW returns FALSE with ERROR_AUTHENTICODE_TRUSTED_PUBLISHER
    // for a valid Authenticode-signed INF whose publisher is already trusted but
    // which does not have a WHQL signature. Keep validating the exact INF/CAT
    // identity below; SetupAPI's package staging and device-install operations
    // remain responsible for enforcing the target system's installation policy.
    const wchar_t* catalogEnd = std::find(std::begin(signerInfo.CatalogFile),
        std::end(signerInfo.CatalogFile), L'\0');
    if (catalogEnd == std::end(signerInfo.CatalogFile)) {
        SetError(errorMessage, L"SetupAPI 返回的 CAT 路径未终止。");
        return false;
    }
    const std::filesystem::path signedCatalog(signerInfo.CatalogFile);
    if (signedCatalog.empty() ||
        !SameName(signedCatalog.extension().native(), L".cat")) {
        SetError(errorMessage, L"SetupAPI 返回的 CAT 路径无效。");
        return false;
    }
    std::error_code existsError;
    if (!std::filesystem::exists(signedCatalog, existsError) || existsError) {
        SetError(errorMessage, L"SetupAPI 返回的签名 CAT 文件不存在。");
        return false;
    }
    std::wstring catalogDigest;
    if (!ReadApoDriverFileSha256(signedCatalog, &catalogDigest, errorMessage)) {
        return false;
    }
    identity->infName = infPath.filename().native();
    identity->catalogName = signedCatalog.filename().native();
    identity->infSha256 = std::move(infDigest);
    identity->catalogSha256 = std::move(catalogDigest);
    if (catalogPath != nullptr) *catalogPath = signedCatalog;
    return true;
}

bool VerifySignedApoDriverPackage(const std::filesystem::path& infPath,
    const ApoPnpDriverPackageIdentity& expected,
    std::filesystem::path* catalogPath,
    std::wstring* errorMessage) {
    if (infPath.empty() || expected.infName.empty() ||
        !SameName(infPath.filename().native(), expected.infName) ||
        !IsSha256(expected.infSha256) || !IsSha256(expected.catalogSha256) ||
        (!expected.catalogName.empty() &&
            (expected.catalogName.find_first_of(L"\\/:") != std::wstring::npos ||
                !SameName(std::filesystem::path(expected.catalogName).extension().native(),
                    L".cat")))) {
        SetError(errorMessage, L"预期驱动包 INF/CAT 名称或 SHA-256 无效。");
        return false;
    }

    ApoPnpDriverPackageIdentity observed;
    std::filesystem::path observedCatalog;
    if (!ReadSignedApoDriverPackageIdentity(infPath, &observed,
            &observedCatalog, errorMessage)) {
        return false;
    }
    if (!SameName(observed.infName, expected.infName) ||
        !SameName(observed.infSha256, expected.infSha256)) {
        SetError(errorMessage, L"驱动包 INF 名称或 SHA-256 与事务记录不一致。");
        return false;
    }
    if ((!expected.catalogName.empty() &&
            !SameName(observed.catalogName, expected.catalogName)) ||
        !SameName(observed.catalogSha256, expected.catalogSha256)) {
        SetError(errorMessage, L"签名 CAT 名称或 SHA-256 与事务记录不一致。");
        return false;
    }
    if (catalogPath != nullptr) *catalogPath = observedCatalog;
    return true;
}

}  // namespace meeting_audio
