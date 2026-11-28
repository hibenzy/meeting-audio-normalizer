#include "meeting_audio/apo_install_manager_request.h"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

}  // namespace

int main() {
    using namespace meeting_audio;
    int failures = 0;

    failures += !Expect(!IsSupportedApoComponentizedInstallBuild(19040),
        "componentized APO install rejects builds below the supported Windows 10 floor");
    failures += !Expect(IsSupportedApoComponentizedInstallBuild(19041),
        "componentized APO install supports Windows 10 build 19041 and later");
    failures += !Expect(IsSupportedApoComponentizedInstallBuild(21999) &&
            IsSupportedApoComponentizedInstallBuild(22000),
        "componentized APO install stays selected across the Windows 10 and Windows 11 build boundary");

    ApoInstallManagerRequest request;
    std::wstring error;
    const std::vector<std::wstring_view> installArguments{
        L"--install",
        L"{01234567-89ab-cdef-0123-456789abcdef}",
        L"{11234567-89AB-CDEF-0123-456789ABCDEF}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            installArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::InstallSelectedEndpoints &&
            request.endpointGuids.size() == 2 &&
            request.endpointGuids.front() == L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        "install requests accept and canonicalize endpoint GUIDs");

    const std::vector<std::wstring_view> reapplyArguments{
        L"--reapply", L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            reapplyArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::ReapplySelectedEndpoint &&
            request.endpointGuids.size() == 1 &&
            request.endpointGuids.front() == L"{01234567-89AB-CDEF-0123-456789ABCDEF}" &&
            request.transactionId.empty(),
        "reapply accepts and canonicalizes exactly one endpoint GUID");

    const std::vector<std::wstring_view> extraReapplyArguments{
        L"--reapply", L"{01234567-89AB-CDEF-0123-456789ABCDEF}", L"extra"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraReapplyArguments, &request, &error),
        "reapply rejects extra arguments");

    const std::vector<std::wstring_view> invalidReapplyArguments{
        L"--reapply", L"C:\\Windows\\System32"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            invalidReapplyArguments, &request, &error),
        "reapply does not accept caller-controlled paths");

    const std::vector<std::wstring_view> migrateGlobalArguments{
        L"--migrate-global", L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            migrateGlobalArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::MigrateClassicGlobalEndpoint &&
            request.endpointGuids.size() == 1 &&
            request.endpointGuids.front() ==
                L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        "ClassicGlobal migration accepts a canonical endpoint GUID");

    const std::vector<std::wstring_view> multiMigrationArguments{
        L"--migrate-global",
        L"{01234567-89ab-cdef-0123-456789abcdef}",
        L"{11234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            multiMigrationArguments, &request, &error) &&
            request.endpointGuids.size() == 2 &&
            request.endpointGuids[1] ==
                L"{11234567-89AB-CDEF-0123-456789ABCDEF}",
        "ClassicGlobal migration accepts a bounded batch of distinct endpoint GUIDs");

    const std::vector<std::wstring_view> duplicateMigrationArguments{
        L"--migrate-global",
        L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            duplicateMigrationArguments, &request, &error),
        "ClassicGlobal migration rejects duplicate endpoint GUIDs");

    const std::vector<std::wstring_view> extraMigrationArguments{
        L"--migrate-global", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"extra"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraMigrationArguments, &request, &error),
        "ClassicGlobal migration rejects extra arguments");

    const std::vector<std::wstring_view> invalidMigrationArguments{
        L"--migrate-global", L"C:\\Windows\\System32"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            invalidMigrationArguments, &request, &error),
        "ClassicGlobal migration does not accept caller-controlled paths");

    const std::vector<std::wstring_view> installGlobalArguments{
        L"--install-global", L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            installGlobalArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::InstallGlobalEndpoint &&
            request.endpointGuids.size() == 1 &&
            request.endpointGuids.front() == L"{01234567-89AB-CDEF-0123-456789ABCDEF}" &&
            !request.allowUnprotectedAudio,
        "global install accepts one canonical endpoint GUID with protected audio unchanged");

    const std::vector<std::wstring_view> installGlobalCompatibilityArguments{
        L"--install-global", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--allow-unprotected-audio"};
    failures += !Expect(ParseApoInstallManagerRequest(
            installGlobalCompatibilityArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::InstallGlobalEndpoint &&
            request.endpointGuids.size() == 1 && request.allowUnprotectedAudio,
        "global install requires an explicit opt-in for the machine-wide compatibility setting");

    const std::vector<std::wstring_view> invalidGlobalFlagArguments{
        L"--install-global", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--force"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            invalidGlobalFlagArguments, &request, &error),
        "global install rejects unknown flags");

    const std::vector<std::wstring_view> extraGlobalArguments{
        L"--install-global", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--allow-unprotected-audio", L"extra"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraGlobalArguments, &request, &error),
        "global install rejects extra arguments");

    const std::vector<std::wstring_view> resumeArguments{
        L"--resume", L"{AAAAAAAA-1111-2222-3333-444444444444}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            resumeArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::ResumeTransaction &&
            request.transactionId == L"{AAAAAAAA-1111-2222-3333-444444444444}" &&
            request.endpointGuids.empty(),
        "resume requests accept exactly one transaction GUID");

    const std::vector<std::wstring_view> restoreArguments{
        L"--restore", L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            restoreArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::RestoreSelectedEndpoints &&
            request.endpointGuids.size() == 1 &&
            request.endpointGuids.front() == L"{01234567-89AB-CDEF-0123-456789ABCDEF}" &&
            request.transactionId.empty(),
        "restore requests accept and canonicalize one endpoint GUID");

    const std::vector<std::wstring_view> multiRestoreArguments{
        L"--restore",
        L"{01234567-89ab-cdef-0123-456789abcdef}",
        L"{11234567-89AB-CDEF-0123-456789ABCDEF}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            multiRestoreArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::RestoreSelectedEndpoints &&
            request.endpointGuids.size() == 2 &&
            request.endpointGuids[0] == L"{01234567-89AB-CDEF-0123-456789ABCDEF}" &&
            request.endpointGuids[1] == L"{11234567-89AB-CDEF-0123-456789ABCDEF}",
        "restore requests accept and canonicalize a batch of endpoint GUIDs");

    const std::vector<std::wstring_view> duplicateRestoreArguments{
        L"--restore",
        L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            duplicateRestoreArguments, &request, &error),
        "restore requests reject duplicate endpoint GUIDs case-insensitively");

    const std::vector<std::wstring_view> resumeRestoreArguments{
        L"--resume-restore", L"{AAAAAAAA-1111-2222-3333-444444444444}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            resumeRestoreArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::ResumeRestoreTransaction &&
            request.transactionId == L"{AAAAAAAA-1111-2222-3333-444444444444}" &&
            request.endpointGuids.empty(),
        "restore recovery requests accept exactly one restore transaction GUID");

    const std::vector<std::wstring_view> duplicateArguments{
        L"--install",
        L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            duplicateArguments, &request, &error),
        "install requests reject duplicate endpoint GUIDs case-insensitively");

    const std::vector<std::wstring_view> pathArguments{
        L"--install", L"C:\\Windows\\System32\\drivers\\audio.inf"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            pathArguments, &request, &error),
        "install requests do not accept caller-controlled paths");

    const std::vector<std::wstring_view> extraResumeArguments{
        L"--resume", L"{AAAAAAAA-1111-2222-3333-444444444444}",
        L"C:\\ProgramData"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraResumeArguments, &request, &error),
        "resume requests reject extra path or command arguments");

    const std::vector<std::wstring_view> extraRestoreArguments{
        L"--restore", L"{AAAAAAAA-1111-2222-3333-444444444444}", L"C:\\ProgramData"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraRestoreArguments, &request, &error),
        "restore requests reject extra path or command arguments");

    const std::vector<std::wstring_view> unknownArguments{L"--execute-anything"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            unknownArguments, &request, &error),
        "only the fixed install, global-install, resume, and restore actions are accepted");

    if (failures == 0) std::cout << "All APO install-manager request tests passed.\n";
    return failures == 0 ? 0 : 1;
}
