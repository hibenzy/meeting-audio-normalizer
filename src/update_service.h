#pragma once

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>

namespace meeting_audio::updates {

struct ReleaseInfo {
    std::string tag;
    std::string version;
    std::wstring notes;
    std::wstring archiveUrl;
    std::wstring checksumUrl;
};

bool IsVersionNewer(std::string_view candidate, std::string_view current);

bool ParseLatestReleaseJson(
    std::string_view json,
    std::string_view currentVersion,
    ReleaseInfo* release,
    bool* updateAvailable,
    std::wstring* error);

bool CheckLatestRelease(
    std::string_view currentVersion,
    const std::atomic_bool* cancellationRequested,
    ReleaseInfo* release,
    bool* updateAvailable,
    std::wstring* error);

bool DownloadAndVerifyRelease(
    const ReleaseInfo& release,
    const std::atomic_bool* cancellationRequested,
    std::filesystem::path* archivePath,
    std::wstring* error);

bool LaunchUpdateInstaller(
    const std::filesystem::path& installerScript,
    const std::filesystem::path& archivePath,
    const std::filesystem::path& installDirectory,
    unsigned long processId,
    std::wstring* error);

}  // namespace meeting_audio::updates
