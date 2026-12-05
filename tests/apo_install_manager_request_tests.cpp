#include "meeting_audio/apo_install_manager_request.h"
#include "meeting_audio/apo_install_manager_result.h"
#include "meeting_audio/win32_apo_install_manager_result.h"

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

    failures += !Expect(apo_manager::ResultDialogIcon(0) == MB_ICONINFORMATION,
        "completed manager operations show an informational result");
    failures += !Expect(apo_manager::ResultDialogIcon(4) == MB_ICONINFORMATION &&
            apo_manager::ResultDialogIcon(6) == MB_ICONINFORMATION,
        "cancellation and pending runtime validation retain informational results");
    failures += !Expect(apo_manager::ResultDialogIcon(5) == MB_ICONWARNING,
        "a paused transaction shows a warning");
    failures += !Expect(apo_manager::ResultDialogIcon(2) == MB_ICONERROR &&
            apo_manager::ResultDialogIcon(3) == MB_ICONERROR &&
            apo_manager::ResultDialogIcon(99) == MB_ICONERROR,
        "invalid, blocked, and unrecognized outcomes show errors");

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
            request.transactionId.empty() && !request.confirmReapply,
        "reapply accepts and canonicalizes exactly one endpoint GUID");

    const std::vector<std::wstring_view> confirmedReapplyArguments{
        L"--reapply", L"{01234567-89ab-cdef-0123-456789abcdef}",
        L"--confirm-reapply"};
    failures += !Expect(ParseApoInstallManagerRequest(
            confirmedReapplyArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::ReapplySelectedEndpoint &&
            request.endpointGuids.size() == 1 && request.confirmReapply,
        "explicit reapply confirmation is accepted only with the reapply action");

    const std::vector<std::wstring_view> extraReapplyArguments{
        L"--reapply", L"{01234567-89AB-CDEF-0123-456789ABCDEF}", L"extra"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraReapplyArguments, &request, &error),
        "reapply rejects extra arguments");

    const std::vector<std::wstring_view> misplacedReapplyConfirmationArguments{
        L"--reapply", L"--confirm-reapply",
        L"{01234567-89AB-CDEF-0123-456789ABCDEF}"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            misplacedReapplyConfirmationArguments, &request, &error),
        "reapply confirmation cannot replace the required endpoint GUID");

    const std::vector<std::wstring_view> restoreWithReapplyConfirmationArguments{
        L"--restore", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--confirm-reapply"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            restoreWithReapplyConfirmationArguments, &request, &error),
        "reapply confirmation is rejected for restore requests");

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
            request.endpointGuids.empty() && !request.confirmResume,
        "resume requests accept exactly one transaction GUID");

    const std::vector<std::wstring_view> confirmedResumeArguments{
        L"--resume", L"{AAAAAAAA-1111-2222-3333-444444444444}",
        L"--confirm-resume"};
    failures += !Expect(ParseApoInstallManagerRequest(
            confirmedResumeArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::ResumeTransaction &&
            request.transactionId == L"{AAAAAAAA-1111-2222-3333-444444444444}" &&
            request.confirmResume,
        "explicit resume confirmation is accepted only with the resume action");

    const std::vector<std::wstring_view> invalidResumeFlagArguments{
        L"--resume", L"{AAAAAAAA-1111-2222-3333-444444444444}", L"--force"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            invalidResumeFlagArguments, &request, &error),
        "resume rejects unsupported confirmation and force flags");

    const std::vector<std::wstring_view> restoreWithResumeConfirmationArguments{
        L"--restore", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--confirm-resume"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            restoreWithResumeConfirmationArguments, &request, &error),
        "resume confirmation is rejected for restore requests");

    const std::vector<std::wstring_view> removeProductReferenceArguments{
        L"--remove-product-reference",
        L"{01234567-89ab-cdef-0123-456789abcdef}"};
    failures += !Expect(ParseApoInstallManagerRequest(
            removeProductReferenceArguments, &request, &error) &&
            request.action == ApoInstallManagerAction::RemoveProductReference &&
            request.endpointGuids.size() == 1 &&
            request.endpointGuids.front() ==
                L"{01234567-89AB-CDEF-0123-456789ABCDEF}" &&
            request.transactionId.empty(),
        "product reference cleanup accepts one canonical endpoint GUID");

    const std::vector<std::wstring_view> extraProductReferenceArguments{
        L"--remove-product-reference",
        L"{01234567-89AB-CDEF-0123-456789ABCDEF}", L"extra"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            extraProductReferenceArguments, &request, &error),
        "product reference cleanup rejects extra arguments");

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

    const std::vector<std::wstring_view> restoreWithResultId{
        L"--restore", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--result-id", L"{BBBBBBBB-1111-2222-3333-444444444444}",
        L"--result-user-sid", L"S-1-5-21-111111111-222222222-333333333-1001"};
    failures += !Expect(ParseApoInstallManagerRequest(
            restoreWithResultId, &request, &error) &&
            request.action == ApoInstallManagerAction::RestoreSelectedEndpoints &&
            request.resultId == L"{BBBBBBBB-1111-2222-3333-444444444444}" &&
            request.resultUserSid ==
                L"S-1-5-21-111111111-222222222-333333333-1001" &&
            request.endpointGuids.size() == 1,
        "manager result requests preserve the action and canonicalize the request GUID");

    const std::vector<std::wstring_view> invalidResultId{
        L"--restore", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--result-id", L"C:\\ProgramData\\result"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            invalidResultId, &request, &error),
        "manager result requests reject caller-controlled paths");

    const std::vector<std::wstring_view> invalidResultUser{
        L"--restore", L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        L"--result-id", L"{BBBBBBBB-1111-2222-3333-444444444444}",
        L"--result-user-sid", L"C:\\ProgramData"};
    failures += !Expect(!ParseApoInstallManagerRequest(
            invalidResultUser, &request, &error),
        "manager result requests reject paths where a user SID is required");

    ApoInstallManagerResult result;
    result.requestId = L"{BBBBBBBB-1111-2222-3333-444444444444}";
    failures += !Expect(GetCurrentApoInstallManagerResultUserSid(
            &result.resultUserSid),
        "current user SID is available to scope manager result receipts");
    result.exitCode = 5;
    result.message = L"paused\n恢复事务：{AAAAAAAA-1111-2222-3333-444444444444}";
    result.endpoints.push_back({L"{01234567-89AB-CDEF-0123-456789ABCDEF}",
        ApoInstallManagerEndpointState::Paused, 5,
        {L"{AAAAAAAA-1111-2222-3333-444444444444}"}});
    result.recoveryTransactionIds = {L"{AAAAAAAA-1111-2222-3333-444444444444}"};
    std::vector<std::uint8_t> resultBytes;
    ApoInstallManagerResult decodedResult;
    failures += !Expect(SerializeApoInstallManagerResult(
            result, &resultBytes, &error) &&
            DeserializeApoInstallManagerResult(
                resultBytes, &decodedResult, &error) &&
            decodedResult.requestId == result.requestId &&
            decodedResult.resultUserSid == result.resultUserSid &&
            decodedResult.exitCode == result.exitCode &&
            decodedResult.message == result.message &&
            decodedResult.endpoints.size() == 1 &&
            decodedResult.endpoints.front().state ==
                ApoInstallManagerEndpointState::Paused &&
            decodedResult.endpoints.front().recoveryTransactionIds ==
                result.endpoints.front().recoveryTransactionIds &&
            decodedResult.recoveryTransactionIds ==
                result.recoveryTransactionIds,
        "manager result receipts round trip endpoint states and resume IDs");
    resultBytes.push_back(0);
    failures += !Expect(!DeserializeApoInstallManagerResult(
            resultBytes, &decodedResult, &error),
        "manager result receipts reject trailing data");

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
