#include "meeting_audio/system_gain_control.h"

#include <aclapi.h>

#include <array>
#include <cmath>
#include <cwchar>
#include <iostream>
#include <string>

namespace {

bool HasExpectedAccess(PACL dacl, PSID expectedSid,
                       ACCESS_MASK expectedAccess) {
    if (dacl == nullptr || expectedSid == nullptr) {
        return false;
    }
    for (DWORD index = 0; index < dacl->AceCount; ++index) {
        LPVOID rawAce = nullptr;
        if (!GetAce(dacl, index, &rawAce)) {
            return false;
        }
        const auto* header = static_cast<const ACE_HEADER*>(rawAce);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            continue;
        }
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(rawAce);
        auto* aceSid = reinterpret_cast<PSID>(&ace->SidStart);
        if (EqualSid(aceSid, expectedSid) && ace->Mask == expectedAccess) {
            return true;
        }
    }
    return false;
}

bool VerifyMappingAcl(const std::wstring& mappingName) {
    HANDLE mapping = OpenFileMappingW(READ_CONTROL, FALSE, mappingName.c_str());
    if (mapping == nullptr) {
        std::cerr << "Unable to open shared mapping security descriptor\n";
        return false;
    }

    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD securityResult = GetSecurityInfo(mapping, SE_KERNEL_OBJECT,
        DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &descriptor);
    CloseHandle(mapping);
    if (securityResult != ERROR_SUCCESS) {
        std::cerr << "Unable to read shared mapping DACL: "
                  << securityResult << '\n';
        return false;
    }

    alignas(DWORD) BYTE localServiceSid[SECURITY_MAX_SID_SIZE]{};
    DWORD sidSize = sizeof(localServiceSid);
    const bool hasLocalServiceSid = CreateWellKnownSid(WinLocalServiceSid,
        nullptr, localServiceSid, &sidSize) && HasExpectedAccess(dacl,
            localServiceSid, READ_CONTROL | FILE_MAP_READ | FILE_MAP_WRITE);
    alignas(DWORD) BYTE interactiveSid[SECURITY_MAX_SID_SIZE]{};
    sidSize = sizeof(interactiveSid);
    const bool hasInteractiveSid = CreateWellKnownSid(WinInteractiveSid,
        nullptr, interactiveSid, &sidSize) && HasExpectedAccess(dacl,
            interactiveSid, READ_CONTROL | FILE_MAP_READ | FILE_MAP_WRITE);
    if (descriptor != nullptr) {
        LocalFree(descriptor);
    }
    if (!hasLocalServiceSid || !hasInteractiveSid) {
        std::cerr << "Shared mapping DACL does not grant LocalService and interactive-user access\n";
        return false;
    }
    return true;
}

int OpenMappingFromChild(const std::wstring& mappingName) {
    meeting_audio::SystemGainControl child;
    std::wstring error;
    if (!child.Open(mappingName, false, &error)) {
        return 21;
    }

    meeting_audio::SystemGainSnapshot snapshot;
    if (!child.Read(&snapshot) || !snapshot.enabled || snapshot.controlTimedOut ||
        std::abs(snapshot.targetGainDb - 13.25f) > 0.0001f) {
        return 22;
    }
    return 0;
}

bool VerifyCrossProcessMapping() {
    const std::wstring mappingName =
        L"Local\\MeetingAudioNormalizer.CrossProcess." +
        std::to_wstring(GetCurrentProcessId());
    meeting_audio::SystemGainControl controller;
    std::wstring error;
    if (!controller.Open(mappingName, true, &error) ||
        !controller.SetEnabled(true) ||
        !controller.SetTargetGainDb(13.25f) || !controller.Heartbeat()) {
        std::wcerr << L"Unable to initialize cross-process shared state: "
                   << error << L'\n';
        return false;
    }

    std::array<wchar_t, 32768> executablePath{};
    const DWORD executableLength = GetModuleFileNameW(nullptr,
        executablePath.data(), static_cast<DWORD>(executablePath.size()));
    if (executableLength == 0 || executableLength >= executablePath.size()) {
        std::cerr << "Unable to resolve the shared-control test executable\n";
        return false;
    }

    std::wstring commandLine = L"\"" +
        std::wstring(executablePath.data(), executableLength) +
        L"\" --open-mapping \"" + mappingName + L"\"";
    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    PROCESS_INFORMATION processInfo{};
    if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &startupInfo, &processInfo)) {
        std::cerr << "Unable to start the shared-control child process: "
                  << GetLastError() << '\n';
        return false;
    }

    const DWORD waitResult = WaitForSingleObject(processInfo.hProcess, 10000);
    if (waitResult != WAIT_OBJECT_0) {
        TerminateProcess(processInfo.hProcess, 23);
        WaitForSingleObject(processInfo.hProcess, INFINITE);
    }
    DWORD childExitCode = 24;
    const bool readExitCode = waitResult == WAIT_OBJECT_0 &&
        GetExitCodeProcess(processInfo.hProcess, &childExitCode);
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    if (!readExitCode || childExitCode != 0) {
        std::cerr << "A separate process could not read the current-session "
                     "APO control mapping; child exit="
                  << childExitCode << '\n';
        return false;
    }
    return true;
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc == 3 && std::wcscmp(argv[1], L"--open-mapping") == 0) {
        return OpenMappingFromChild(argv[2]);
    }

    if (std::wstring(meeting_audio::SystemGainControl::kDefaultMappingName)
            .rfind(L"Global\\", 0) != 0) {
        std::cerr << "The APO control mapping must be visible across Windows sessions\n";
        return 1;
    }

    if (!VerifyCrossProcessMapping()) {
        return 1;
    }

    const std::wstring mappingName = L"Local\\MeetingAudioNormalizer.Test." +
        std::to_wstring(GetCurrentProcessId());
    std::wstring error;
    const std::wstring missingMappingName = L"Local\\MeetingAudioNormalizer.Missing." +
        std::to_wstring(GetCurrentProcessId());
    meeting_audio::SystemGainControl missingMapping;
    DWORD mappingErrorCode = ERROR_SUCCESS;
    if (missingMapping.Open(missingMappingName, false, &error,
            &mappingErrorCode) || mappingErrorCode != ERROR_FILE_NOT_FOUND) {
        std::cerr << "Opening a missing APO mapping should fail without creating it\n";
        return 1;
    }

    const std::wstring mismatchedMappingName =
        L"Local\\MeetingAudioNormalizer.MismatchedAbi." +
        std::to_wstring(GetCurrentProcessId());
    HANDLE mismatchedMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
        PAGE_READWRITE, 0, 65536, mismatchedMappingName.c_str());
    if (mismatchedMapping == nullptr) {
        std::cerr << "Unable to create the ABI mismatch fixture\n";
        return 1;
    }
    auto* mismatchedHeader = static_cast<volatile LONG*>(MapViewOfFile(
        mismatchedMapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 65536));
    if (mismatchedHeader == nullptr) {
        CloseHandle(mismatchedMapping);
        std::cerr << "Unable to map the ABI mismatch fixture\n";
        return 1;
    }
    InterlockedExchange(&mismatchedHeader[0], 2);
    InterlockedExchange(&mismatchedHeader[1], 0x7fff);
    meeting_audio::SystemGainControl mismatchedControl;
    const bool mismatchedOpened = mismatchedControl.Open(
        mismatchedMappingName, false, &error, &mappingErrorCode);
    UnmapViewOfFile(const_cast<LONG*>(mismatchedHeader));
    CloseHandle(mismatchedMapping);
    if (mismatchedOpened || mappingErrorCode != ERROR_REVISION_MISMATCH) {
        std::cerr << "An unsupported APO mapping ABI should be classified as a version mismatch\n";
        return 1;
    }

    meeting_audio::SystemGainControl controller;
    meeting_audio::SystemGainControl observer;
    if (!controller.Open(mappingName, true, &error) ||
        !observer.Open(mappingName, false, &error)) {
        std::wcerr << L"Unable to open shared control state: " << error << L'\n';
        return 1;
    }
    if (!VerifyMappingAcl(mappingName)) {
        return 1;
    }
    if (!controller.Open(mappingName, true, &error)) {
        std::wcerr << L"Create-or-open failed for an existing restricted mapping: "
                   << error << L'\n';
        return 1;
    }

    std::uint32_t endpointSlot = meeting_audio::SystemGainControl::kInvalidEndpointSlot;
    std::uint32_t otherEndpointSlot = meeting_audio::SystemGainControl::kInvalidEndpointSlot;
    if (!controller.RegisterApoEndpoint(L"{RENDER-ENDPOINT-A}", &endpointSlot) ||
        !controller.RegisterApoEndpoint(L"{render-endpoint-a}", &otherEndpointSlot) ||
        endpointSlot != otherEndpointSlot ||
        !controller.RegisterApoEndpoint(L"{RENDER-ENDPOINT-B}", &otherEndpointSlot) ||
        endpointSlot == otherEndpointSlot) {
        std::cerr << "Endpoint registration or case-insensitive identity failed\n";
        return 1;
    }

    meeting_audio::SystemGainEndpointMeasurement endpointAMeasurement;
    endpointAMeasurement.rmsDbfs = -32.0f;
    endpointAMeasurement.momentaryLufs = -30.0f;
    endpointAMeasurement.frames = 480;
    endpointAMeasurement.silent = false;
    endpointAMeasurement.rmsWindowValid = true;
    endpointAMeasurement.momentaryLufsValid = true;
    controller.PublishEndpointMeasurement(endpointSlot, endpointAMeasurement);
    meeting_audio::SystemGainEndpointMeasurement endpointBMeasurement;
    endpointBMeasurement.rmsDbfs = -12.0f;
    endpointBMeasurement.momentaryLufs = -10.0f;
    endpointBMeasurement.frames = 480;
    endpointBMeasurement.silent = false;
    endpointBMeasurement.rmsWindowValid = true;
    endpointBMeasurement.momentaryLufsValid = true;
    controller.PublishEndpointMeasurement(otherEndpointSlot, endpointBMeasurement);

    if (!controller.SetEnabled(true) || !controller.SetTargetGainDb(7.5f)) {
        std::cerr << "Unable to update shared control state\n";
        return 1;
    }
    controller.ReportProcess(endpointSlot);
    controller.ReportProcess(endpointSlot);
    controller.ReportProcess(otherEndpointSlot);
    controller.Publish(3.25f, 0.5f, 0.75f, false);

    meeting_audio::SystemGainSnapshot snapshot;
    std::uint64_t endpointProcessCount = 0;
    std::uint64_t otherEndpointProcessCount = 0;
    meeting_audio::SystemGainEndpointMeasurement readEndpointA;
    meeting_audio::SystemGainEndpointMeasurement readEndpointB;
    if (!observer.Read(&snapshot) || !snapshot.enabled ||
        snapshot.controlTimedOut ||
        std::abs(snapshot.targetGainDb - 7.5f) > 0.0001f ||
        std::abs(snapshot.appliedGainDb - 3.25f) > 0.0001f ||
        std::abs(snapshot.inputPeak - 0.5f) > 0.0001f ||
        std::abs(snapshot.outputPeak - 0.75f) > 0.0001f ||
        snapshot.apoProcessCount != 3 ||
        !observer.ReadEndpointProcessCount(L"{render-endpoint-a}",
            &endpointProcessCount) || endpointProcessCount != 2 ||
        !observer.ReadEndpointProcessCount(L"{RENDER-ENDPOINT-B}",
            &otherEndpointProcessCount) || otherEndpointProcessCount != 1 ||
        !observer.ReadEndpointMeasurement(L"{render-endpoint-a}",
            &readEndpointA) || !readEndpointA.hasSample || readEndpointA.silent ||
        !readEndpointA.rmsWindowValid || !readEndpointA.momentaryLufsValid ||
        readEndpointA.sequence != 1 ||
        std::abs(readEndpointA.rmsDbfs + 32.0f) > 0.0001f ||
        std::abs(readEndpointA.momentaryLufs + 30.0f) > 0.0001f ||
        !observer.ReadEndpointMeasurement(L"{RENDER-ENDPOINT-B}",
            &readEndpointB) || !readEndpointB.hasSample ||
        std::abs(readEndpointB.rmsDbfs + 12.0f) > 0.0001f ||
        observer.ReadEndpointMeasurement(L"{unknown-endpoint}", &readEndpointB) ||
        observer.ReadEndpointProcessCount(L"{unknown-endpoint}",
            &otherEndpointProcessCount) ||
        snapshot.peakLimited) {
        std::cerr << "Shared control state did not round-trip\n";
        return 1;
    }

    if (!controller.SetTargetGainDb(100.0f) || !observer.Read(&snapshot) ||
        std::abs(snapshot.targetGainDb - 36.0f) > 0.0001f) {
        std::cerr << "Gain range clamp failed\n";
        return 1;
    }

    controller.SetEnabled(false);
    if (!observer.Read(&snapshot) || snapshot.enabled || snapshot.controlTimedOut ||
        !controller.SetEnabled(true)) {
        std::cerr << "Control enable/disable transition failed\n";
        return 1;
    }
    Sleep(1600);
    if (!observer.Read(&snapshot) || snapshot.enabled || !snapshot.controlTimedOut) {
        std::cerr << "Stale control heartbeat did not fail open\n";
        return 1;
    }
    if (!controller.RefreshEnabledLease() || !observer.Read(&snapshot) ||
        !snapshot.enabled || snapshot.controlTimedOut ||
        std::abs(snapshot.targetGainDb - 36.0f) > 0.0001f) {
        std::cerr << "Refreshing a timed-out APO lease did not preserve its target gain\n";
        return 1;
    }

    meeting_audio::SystemGainControl endpointController;
    meeting_audio::SystemGainControl endpointObserver;
    meeting_audio::SystemGainControl competingController;
    if (!endpointController.Open(mappingName, false, &error) ||
        !endpointObserver.Open(mappingName, false, &error) ||
        !competingController.Open(mappingName, false, &error) ||
        !endpointController.AcquireEndpointControl(L"{RENDER-ENDPOINT-A}", &error)) {
        std::wcerr << L"Unable to claim endpoint-scoped APO control: " << error << L'\n';
        return 1;
    }
    std::uint32_t scopedSlotA = meeting_audio::SystemGainControl::kInvalidEndpointSlot;
    std::uint32_t scopedSlotB = meeting_audio::SystemGainControl::kInvalidEndpointSlot;
    if (!endpointObserver.RegisterApoEndpoint(L"{render-endpoint-a}", &scopedSlotA) ||
        !endpointObserver.RegisterApoEndpoint(L"{RENDER-ENDPOINT-B}", &scopedSlotB) ||
        !endpointController.SetTargetGainDb(8.0f) || !endpointController.SetEnabled(true)) {
        std::cerr << "Unable to configure endpoint-scoped APO control\n";
        return 1;
    }
    meeting_audio::SystemGainSnapshot endpointAState;
    meeting_audio::SystemGainSnapshot endpointBState;
    std::wstring competingError;
    DWORD competingErrorCode = ERROR_SUCCESS;
    if (!endpointObserver.ReadEndpointControl(scopedSlotA, &endpointAState) ||
        !endpointObserver.ReadEndpointControl(scopedSlotB, &endpointBState) ||
        !endpointAState.enabled || endpointBState.enabled ||
        std::abs(endpointAState.targetGainDb - 8.0f) > 0.0001f ||
        competingController.AcquireEndpointControl(
            L"{RENDER-ENDPOINT-A}", &competingError,
            &competingErrorCode) || competingError.empty() ||
        competingErrorCode != ERROR_BUSY) {
        std::cerr << "Endpoint gain leaked to another device or ownership was not exclusive\n";
        return 1;
    }
    endpointController.Close();
    if (!competingController.AcquireEndpointControl(
            L"{RENDER-ENDPOINT-A}", &error) ||
        !endpointObserver.ReadEndpointControl(scopedSlotA, &endpointAState) ||
        endpointAState.enabled || std::abs(endpointAState.targetGainDb) > 0.0001f) {
        std::cerr << "A stopped endpoint owner did not release control at unity\n";
        return 1;
    }
    for (std::uint32_t index = 0; index < 40; ++index) {
        const std::wstring endpointId = L"{LIFECYCLE-ENDPOINT-" +
            std::to_wstring(index) + L"}";
        std::uint32_t lifecycleSlot = meeting_audio::SystemGainControl::kInvalidEndpointSlot;
        if (!endpointObserver.RegisterApoEndpoint(endpointId, &lifecycleSlot) ||
            lifecycleSlot < 2 || lifecycleSlot >= 64) {
            std::wcerr << L"Endpoint registration failed after more than 16 endpoint lifecycles\n";
            return 1;
        }
    }

    using WatchdogClock = meeting_audio::SystemGainCallbackWatchdog::Clock;
    meeting_audio::SystemGainCallbackWatchdog watchdog;
    const auto callbackStart = WatchdogClock::now();
    watchdog.Reset(41);
    if (watchdog.HasObserved() || watchdog.Observe(41, callbackStart) ||
        watchdog.IsFresh(callbackStart) ||
        !watchdog.Observe(42, callbackStart) || !watchdog.HasObserved() ||
        !watchdog.IsFresh(callbackStart + std::chrono::milliseconds(1499)) ||
        watchdog.IsFresh(callbackStart + std::chrono::milliseconds(1501)) ||
        watchdog.Observe(42, callbackStart + std::chrono::seconds(2)) ||
        watchdog.IsFresh(callbackStart + std::chrono::seconds(2)) ||
        !watchdog.Observe(43, callbackStart + std::chrono::seconds(2)) ||
        !watchdog.IsFresh(callbackStart + std::chrono::seconds(2))) {
        std::cerr << "APO callback watchdog did not track fresh endpoint activity\n";
        return 1;
    }
    watchdog.Reset(100);
    if (watchdog.HasObserved() ||
        watchdog.IsFresh(callbackStart + std::chrono::seconds(2))) {
        std::cerr << "APO callback watchdog reset retained stale readiness\n";
        return 1;
    }

    std::cout << "System gain shared control tests passed\n";
    return 0;
}
