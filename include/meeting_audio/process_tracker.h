#pragma once

#include <Windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace meeting_audio {

struct ProcessRecord {
    DWORD processId = 0;
    DWORD parentProcessId = 0;
    std::wstring imagePath;
    std::uint64_t creationTime = 0;
};

class ProcessTracker {
public:
    bool Snapshot(
        std::vector<ProcessRecord>* processes,
        std::wstring* errorMessage) const;

    bool GetProcessTree(
        DWORD rootProcessId,
        std::vector<DWORD>* processIds,
        std::wstring* errorMessage) const;

    bool GetProcessTreeForIdentity(
        DWORD rootProcessId,
        const std::wstring& expectedImagePath,
        std::uint64_t expectedCreationTime,
        std::vector<DWORD>* processIds,
        std::wstring* errorMessage) const;

    bool FindByImagePath(
        const std::wstring& imagePath,
        std::vector<DWORD>* processIds,
        std::wstring* errorMessage) const;

    bool FindRecordsByImagePath(
        const std::wstring& imagePath,
        std::vector<ProcessRecord>* processes,
        std::wstring* errorMessage) const;

    static bool BuildProcessTree(
        const std::vector<ProcessRecord>& processes,
        DWORD rootProcessId,
        std::vector<DWORD>* processIds);

    static bool PathsEqual(
        const std::wstring& left,
        const std::wstring& right);
};

}  // namespace meeting_audio
