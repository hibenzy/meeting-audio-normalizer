#include "meeting_audio/process_tracker.h"

#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>
#include <format>
#include <iterator>

namespace meeting_audio {
namespace {

struct ProcessDetails {
    std::wstring imagePath;
    std::uint64_t creationTime = 0;
};

ProcessDetails QueryProcessDetails(DWORD processId) {
    if (processId == 0) {
        return {};
    }

    HANDLE process = OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION,
        FALSE,
        processId);
    if (process == nullptr) {
        return {};
    }

    std::wstring buffer(32768, L'\0');
    DWORD size = static_cast<DWORD>(buffer.size());
    ProcessDetails details;
    if (QueryFullProcessImageNameW(process, 0, buffer.data(), &size)) {
        details.imagePath.assign(buffer.data(), size);
    }
    FILETIME creationTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (GetProcessTimes(
            process,
            &creationTime,
            &exitTime,
            &kernelTime,
            &userTime)) {
        details.creationTime =
            (static_cast<std::uint64_t>(creationTime.dwHighDateTime) << 32) |
            creationTime.dwLowDateTime;
    }
    CloseHandle(process);
    return details;
}

std::wstring Lowercase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t character) {
            return static_cast<wchar_t>(std::towlower(character));
        });
    return value;
}

}  // namespace

bool ProcessTracker::Snapshot(
    std::vector<ProcessRecord>* processes,
    std::wstring* errorMessage) const {
    if (processes == nullptr) {
        if (errorMessage != nullptr) {
            *errorMessage = L"A process list output is required";
        }
        return false;
    }
    processes->clear();

    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (errorMessage != nullptr) {
            *errorMessage = std::format(
                L"CreateToolhelp32Snapshot failed: Win32 error {}",
                GetLastError());
        }
        return false;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    BOOL hasEntry = Process32FirstW(snapshot, &entry);
    while (hasEntry) {
        const ProcessDetails details = QueryProcessDetails(entry.th32ProcessID);
        processes->push_back({
            entry.th32ProcessID,
            entry.th32ParentProcessID,
            details.imagePath,
            details.creationTime,
        });
        hasEntry = Process32NextW(snapshot, &entry);
    }
    const DWORD enumerationError = GetLastError();
    CloseHandle(snapshot);

    if (enumerationError != ERROR_NO_MORE_FILES) {
        if (errorMessage != nullptr) {
            *errorMessage = std::format(
                L"Process enumeration failed: Win32 error {}",
                enumerationError);
        }
        return false;
    }
    return true;
}

bool ProcessTracker::GetProcessTree(
    DWORD rootProcessId,
    std::vector<DWORD>* processIds,
    std::wstring* errorMessage) const {
    std::vector<ProcessRecord> processes;
    if (!Snapshot(&processes, errorMessage)) {
        return false;
    }
    if (!BuildProcessTree(processes, rootProcessId, processIds)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The tracked process is no longer running";
        }
        return false;
    }
    return true;
}

bool ProcessTracker::GetProcessTreeForIdentity(
    DWORD rootProcessId,
    const std::wstring& expectedImagePath,
    std::uint64_t expectedCreationTime,
    std::vector<DWORD>* processIds,
    std::wstring* errorMessage) const {
    if (expectedImagePath.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An expected process image path is required";
        }
        return false;
    }

    std::vector<ProcessRecord> processes;
    if (!Snapshot(&processes, errorMessage)) {
        return false;
    }

    const auto root = std::find_if(
        processes.begin(),
        processes.end(),
        [rootProcessId](const ProcessRecord& process) {
            return process.processId == rootProcessId;
        });
    if (root == processes.end()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The tracked process is no longer running";
        }
        return false;
    }
    if (!PathsEqual(root->imagePath, expectedImagePath)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The tracked PID now belongs to a different executable";
        }
        return false;
    }
    if (expectedCreationTime != 0 &&
        root->creationTime != 0 &&
        root->creationTime != expectedCreationTime) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The tracked PID has been reused by a new process instance";
        }
        return false;
    }
    if (expectedCreationTime != 0 && root->creationTime == 0) {
        if (errorMessage != nullptr) {
            *errorMessage = L"Unable to verify the tracked process creation time";
        }
        return false;
    }
    if (!BuildProcessTree(processes, rootProcessId, processIds)) {
        if (errorMessage != nullptr) {
            *errorMessage = L"The tracked process tree is no longer available";
        }
        return false;
    }
    return true;
}

bool ProcessTracker::FindByImagePath(
    const std::wstring& imagePath,
    std::vector<DWORD>* processIds,
    std::wstring* errorMessage) const {
    if (processIds == nullptr || imagePath.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An image path and process ID output are required";
        }
        return false;
    }

    std::vector<ProcessRecord> matchingProcesses;
    if (!FindRecordsByImagePath(imagePath, &matchingProcesses, errorMessage)) {
        return false;
    }

    processIds->clear();
    processIds->reserve(matchingProcesses.size());
    for (const auto& process : matchingProcesses) {
        processIds->push_back(process.processId);
    }
    return true;
}

bool ProcessTracker::FindRecordsByImagePath(
    const std::wstring& imagePath,
    std::vector<ProcessRecord>* matchingProcesses,
    std::wstring* errorMessage) const {
    if (matchingProcesses == nullptr || imagePath.empty()) {
        if (errorMessage != nullptr) {
            *errorMessage = L"An image path and process output are required";
        }
        return false;
    }

    std::vector<ProcessRecord> processes;
    if (!Snapshot(&processes, errorMessage)) {
        return false;
    }

    matchingProcesses->clear();
    for (const auto& process : processes) {
        if (!process.imagePath.empty() && PathsEqual(process.imagePath, imagePath)) {
            matchingProcesses->push_back(process);
        }
    }
    return true;
}

bool ProcessTracker::BuildProcessTree(
    const std::vector<ProcessRecord>& processes,
    DWORD rootProcessId,
    std::vector<DWORD>* processIds) {
    if (processIds == nullptr || rootProcessId == 0) {
        return false;
    }

    const auto root = std::find_if(
        processes.begin(),
        processes.end(),
        [rootProcessId](const ProcessRecord& process) {
            return process.processId == rootProcessId;
        });
    if (root == processes.end()) {
        return false;
    }

    processIds->clear();
    processIds->push_back(rootProcessId);
    for (std::size_t index = 0; index < processIds->size(); ++index) {
        const DWORD parentProcessId = (*processIds)[index];
        for (const auto& process : processes) {
            if (process.parentProcessId != parentProcessId ||
                std::find(
                    processIds->begin(),
                    processIds->end(),
                    process.processId) != processIds->end()) {
                continue;
            }
            processIds->push_back(process.processId);
        }
    }
    return true;
}

bool ProcessTracker::PathsEqual(
    const std::wstring& left,
    const std::wstring& right) {
    return !left.empty() && !right.empty() && Lowercase(left) == Lowercase(right);
}

}  // namespace meeting_audio
