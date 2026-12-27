#ifdef NDEBUG
#undef NDEBUG
#endif

#include "../src/update_service.h"

#include <cassert>
#include <iostream>
#include <string>
#include <string_view>

namespace {

void TestNumericVersionComparison() {
    assert(meeting_audio::updates::IsVersionNewer("1.10.0", "1.9.9"));
    assert(meeting_audio::updates::IsVersionNewer("v1.2", "1.1.99"));
    assert(!meeting_audio::updates::IsVersionNewer("1.1.0", "1.1.0"));
    assert(!meeting_audio::updates::IsVersionNewer("1.0.9", "1.1.0"));
    assert(!meeting_audio::updates::IsVersionNewer("1.2.0-rc1", "1.1.0"));
}

void TestReleaseMetadataIncludesZipAndChecksum() {
    const std::string json = R"({
        "tag_name": "v1.2.0",
        "body": "\u4fee\u590d\u4e0e\u66f4\u65b0",
        "assets": [
            {"name": "MeetingAudioNormalizer-v1.2.0-windows-x64.zip",
             "browser_download_url": "https://github.com/hibenzy/meeting-audio-normalizer/releases/download/v1.2.0/MeetingAudioNormalizer-v1.2.0-windows-x64.zip"},
            {"name": "MeetingAudioNormalizer-v1.2.0-windows-x64.zip.sha256",
             "browser_download_url": "https://github.com/hibenzy/meeting-audio-normalizer/releases/download/v1.2.0/MeetingAudioNormalizer-v1.2.0-windows-x64.zip.sha256"}
        ]
    })";
    meeting_audio::updates::ReleaseInfo release;
    bool available = false;
    std::wstring error;
    assert(meeting_audio::updates::ParseLatestReleaseJson(
        json, "1.1.0", &release, &available, &error));
    assert(available);
    assert(release.version == "1.2.0");
    assert(release.tag == "v1.2.0");
    assert(release.notes == L"修复与更新");
    assert(release.archiveUrl.ends_with(L"MeetingAudioNormalizer-v1.2.0-windows-x64.zip"));
    assert(release.checksumUrl.ends_with(L"MeetingAudioNormalizer-v1.2.0-windows-x64.zip.sha256"));

    assert(meeting_audio::updates::ParseLatestReleaseJson(
        json, "1.2.0", &release, &available, &error));
    assert(!available);
}

void TestReleaseMetadataRejectsMissingOrUnexpectedAssets() {
    const std::string missingChecksum = R"({
        "tag_name": "v1.2.0",
        "body": "",
        "assets": [{
            "name": "MeetingAudioNormalizer-v1.2.0-windows-x64.zip",
            "browser_download_url": "https://github.com/hibenzy/meeting-audio-normalizer/releases/download/v1.2.0/archive.zip"
        }]
    })";
    meeting_audio::updates::ReleaseInfo release;
    bool available = false;
    std::wstring error;
    assert(!meeting_audio::updates::ParseLatestReleaseJson(
        missingChecksum, "1.1.0", &release, &available, &error));

    const std::string unexpectedHost = R"({
        "tag_name": "v1.2.0",
        "body": "",
        "assets": [
            {"name": "MeetingAudioNormalizer-v1.2.0-windows-x64.zip",
             "browser_download_url": "https://example.com/release.zip"},
            {"name": "MeetingAudioNormalizer-v1.2.0-windows-x64.zip.sha256",
             "browser_download_url": "https://github.com/hibenzy/meeting-audio-normalizer/releases/download/v1.2.0/release.sha256"}
        ]
    })";
    assert(!meeting_audio::updates::ParseLatestReleaseJson(
        unexpectedHost, "1.1.0", &release, &available, &error));
}

}  // namespace

int main(int argumentCount, char** arguments) {
    TestNumericVersionComparison();
    TestReleaseMetadataIncludesZipAndChecksum();
    TestReleaseMetadataRejectsMissingOrUnexpectedAssets();
    if (argumentCount == 2 && std::string_view(arguments[1]) == "--github-download") {
        meeting_audio::updates::ReleaseInfo release;
        bool available = false;
        std::wstring error;
        assert(meeting_audio::updates::CheckLatestRelease(
            "0.0.0", nullptr, &release, &available, &error));
        assert(available);
        std::filesystem::path archivePath;
        assert(meeting_audio::updates::DownloadAndVerifyRelease(
            release, nullptr, &archivePath, &error));
        assert(std::filesystem::is_regular_file(archivePath));
        std::wcout << L"GitHub archive download and SHA256 verification passed.\n";
    }
    return 0;
}
