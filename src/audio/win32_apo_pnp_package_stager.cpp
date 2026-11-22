#include "meeting_audio/win32_apo_pnp_package_stager.h"

#include "meeting_audio/win32_apo_driver_package.h"

#include <Windows.h>
#include <setupapi.h>

#include <array>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>

namespace meeting_audio {
namespace {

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

bool IsPackageFileName(std::wstring_view name, std::wstring_view extension) {
    return !name.empty() && name.find_first_of(L"\\/:") == std::wstring_view::npos &&
        name.size() > extension.size() &&
        SameName(name.substr(name.size() - extension.size()), extension);
}

bool IsPublishedOemInf(std::wstring_view fileName) {
    const std::filesystem::path path(fileName);
    if (path.has_parent_path() || !SameName(path.extension().native(), L".inf")) {
        return false;
    }
    const std::wstring stem = path.stem().native();
    if (stem.size() < 4 || !SameName(stem.substr(0, 3), L"oem")) return false;
    for (const wchar_t character : std::wstring_view(stem).substr(3)) {
        if (character < L'0' || character > L'9') return false;
    }
    return true;
}

}  // namespace

bool detail::ExtractPublishedOemInfName(std::wstring_view publishedInfPath,
    std::wstring_view windowsDirectory,
    std::wstring* fileName) {
    if (fileName == nullptr) return false;
    fileName->clear();
    if (publishedInfPath.empty() || windowsDirectory.empty()) return false;

    const std::filesystem::path destination(publishedInfPath);
    const std::filesystem::path windowsRoot(windowsDirectory);
    if (!destination.is_absolute() || !windowsRoot.is_absolute()) return false;

    const auto expectedDirectory = (windowsRoot / L"INF").lexically_normal();
    const auto destinationPath = destination.lexically_normal();
    const std::wstring destinationDirectory = destinationPath.parent_path().native();
    if (!SameName(destinationDirectory, expectedDirectory.native())) return false;

    const std::wstring name = destinationPath.filename().native();
    if (!IsPublishedOemInf(name)) return false;
    *fileName = name;
    return true;
}

Win32ApoPnpPackageStager::Win32ApoPnpPackageStager(
    std::filesystem::path packageDirectory)
    : packageDirectory_(std::move(packageDirectory)) {}

bool Win32ApoPnpPackageStager::VerifySourcePackage(
    const ApoPnpDriverPackageIdentity& expected,
    std::wstring* errorMessage) const {
    if (errorMessage != nullptr) errorMessage->clear();
    if (!IsPackageFileName(expected.infName, L".inf") ||
        !IsPackageFileName(expected.catalogName, L".cat") ||
        packageDirectory_.empty()) {
        SetError(errorMessage, L"驱动包目录或 INF/CAT 文件名无效。");
        return false;
    }
    std::error_code pathError;
    const auto packageDirectory = std::filesystem::absolute(packageDirectory_, pathError);
    if (pathError || !std::filesystem::is_directory(packageDirectory, pathError) || pathError) {
        SetError(errorMessage, L"驱动包源目录不存在或不可读取。");
        return false;
    }
    const std::filesystem::path infPath = packageDirectory / expected.infName;
    const std::filesystem::path catalogPath = packageDirectory / expected.catalogName;
    if (!std::filesystem::is_regular_file(infPath, pathError) || pathError) {
        SetError(errorMessage, L"驱动包源 INF 不存在。");
        return false;
    }
    pathError.clear();
    if (!std::filesystem::is_regular_file(catalogPath, pathError) || pathError) {
        SetError(errorMessage, L"驱动包源 CAT 不存在。");
        return false;
    }

    std::filesystem::path signedCatalogPath;
    if (!VerifySignedApoDriverPackage(infPath, expected,
            &signedCatalogPath, errorMessage)) {
        return false;
    }
    pathError.clear();
    if (!std::filesystem::equivalent(catalogPath, signedCatalogPath, pathError) ||
        pathError) {
        SetError(errorMessage, L"SetupAPI 验证的目录与包目录中的预期 CAT 不一致。");
        return false;
    }
    return true;
}

bool Win32ApoPnpPackageStager::StagePackage(
    const ApoPnpDriverPackageIdentity& expected,
    std::wstring* publishedInfName,
    std::wstring* errorMessage) const {
    if (errorMessage != nullptr) errorMessage->clear();
    if (publishedInfName == nullptr) {
        SetError(errorMessage, L"已发布 INF 名称输出为空。");
        return false;
    }
    publishedInfName->clear();
    if (!VerifySourcePackage(expected, errorMessage)) return false;

    std::error_code pathError;
    const std::filesystem::path packageDirectory =
        std::filesystem::absolute(packageDirectory_, pathError);
    if (pathError) {
        SetError(errorMessage, L"无法解析驱动包源目录。");
        return false;
    }
    const std::filesystem::path infPath = packageDirectory / expected.infName;
    if (infPath.native().size() >= MAX_PATH) {
        SetError(errorMessage, L"SetupAPI 驱动包 INF 路径超过 MAX_PATH。");
        return false;
    }

    std::array<wchar_t, MAX_PATH> destinationInf{};
    DWORD requiredSize = 0;
    if (!SetupCopyOEMInfW(infPath.c_str(), nullptr, SPOST_PATH,
            SP_COPY_NOOVERWRITE, destinationInf.data(),
            static_cast<DWORD>(destinationInf.size()), &requiredSize, nullptr)) {
        SetError(errorMessage, L"SetupAPI 暂存驱动包失败: Win32 error " +
            std::to_wstring(GetLastError()));
        return false;
    }
    const std::wstring publishedPath(destinationInf.data());
    std::array<wchar_t, MAX_PATH> windowsDirectory{};
    const UINT windowsDirectoryLength = GetWindowsDirectoryW(
        windowsDirectory.data(), static_cast<UINT>(windowsDirectory.size()));
    if (windowsDirectoryLength == 0 || windowsDirectoryLength >= windowsDirectory.size()) {
        SetError(errorMessage, L"无法读取 Windows 目录以核验暂存 INF 路径。");
        return false;
    }
    std::wstring publishedName;
    if (!detail::ExtractPublishedOemInfName(publishedPath,
            std::wstring_view(windowsDirectory.data(), windowsDirectoryLength),
            &publishedName)) {
        SetError(errorMessage, L"SetupAPI 返回的已发布 INF 路径不在 Windows\\INF 或名称无效。");
        return false;
    }

    std::filesystem::path driverStoreInf;
    if (!GetApoDriverStoreInfPath(publishedPath, &driverStoreInf, errorMessage)) {
        return false;
    }
    if (!SameName(driverStoreInf.filename().native(), expected.infName) ||
        !VerifySignedApoDriverPackage(driverStoreInf, expected, nullptr,
            errorMessage)) {
        if (errorMessage != nullptr && errorMessage->empty()) {
            *errorMessage = L"暂存后的 Driver Store 包身份与源包不一致。";
        }
        return false;
    }
    *publishedInfName = publishedName;
    return true;
}

}  // namespace meeting_audio
