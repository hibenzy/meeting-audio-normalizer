#ifdef NDEBUG
#undef NDEBUG
#endif

#include "meeting_audio/process_tracker.h"

#include <Windows.h>

#include <algorithm>
#include <cassert>
#include <string>
#include <vector>

namespace {

using meeting_audio::ProcessRecord;
using meeting_audio::ProcessTracker;

void TestSyntheticTree() {
    const std::vector<ProcessRecord> processes = {
        {10, 1, L"C:\\Zoom\\Zoom.exe"},
        {20, 10, L"C:\\Zoom\\Zoom.exe"},
        {30, 20, L"C:\\Zoom\\Zoom.exe"},
        {40, 99, L"C:\\Other\\Other.exe"},
        {50, 10, L"C:\\Zoom\\Zoom.exe"},
    };

    std::vector<DWORD> tree;
    assert(ProcessTracker::BuildProcessTree(processes, 10, &tree));
    assert(tree.size() == 4);
    assert(std::find(tree.begin(), tree.end(), DWORD{10}) != tree.end());
    assert(std::find(tree.begin(), tree.end(), DWORD{20}) != tree.end());
    assert(std::find(tree.begin(), tree.end(), DWORD{30}) != tree.end());
    assert(std::find(tree.begin(), tree.end(), DWORD{50}) != tree.end());
    assert(!ProcessTracker::BuildProcessTree(processes, 99, &tree));
    assert(ProcessTracker::PathsEqual(
        L"C:\\Users\\Test\\Zoom.exe",
        L"c:\\users\\test\\zoom.exe"));
    assert(!ProcessTracker::PathsEqual(
        L"C:\\Users\\Test\\Zoom.exe",
        L"C:\\Users\\Test\\Teams.exe"));
}

void TestCurrentProcessSnapshot() {
    ProcessTracker tracker;
    std::wstring error;
    std::vector<ProcessRecord> processes;
    assert(tracker.Snapshot(&processes, &error));
    const DWORD currentProcessId = GetCurrentProcessId();
    const auto current = std::find_if(
        processes.begin(),
        processes.end(),
        [currentProcessId](const ProcessRecord& process) {
            return process.processId == currentProcessId;
        });
    assert(current != processes.end());
    assert(!current->imagePath.empty());
    assert(current->creationTime != 0);

    std::vector<DWORD> tree;
    assert(tracker.GetProcessTreeForIdentity(
        currentProcessId,
        current->imagePath,
        current->creationTime,
        &tree,
        &error));
    assert(std::find(tree.begin(), tree.end(), currentProcessId) != tree.end());
    assert(!tracker.GetProcessTreeForIdentity(
        currentProcessId,
        current->imagePath,
        current->creationTime + 1,
        &tree,
        &error));

    std::vector<DWORD> matching;
    assert(tracker.FindByImagePath(current->imagePath, &matching, &error));
    assert(std::find(matching.begin(), matching.end(), currentProcessId) != matching.end());

    std::vector<ProcessRecord> matchingRecords;
    assert(tracker.FindRecordsByImagePath(
        current->imagePath,
        &matchingRecords,
        &error));
    const auto matchingRecord = std::find_if(
        matchingRecords.begin(),
        matchingRecords.end(),
        [currentProcessId](const ProcessRecord& process) {
            return process.processId == currentProcessId;
        });
    assert(matchingRecord != matchingRecords.end());
    assert(matchingRecord->creationTime == current->creationTime);
}

}  // namespace

int main() {
    TestSyntheticTree();
    TestCurrentProcessSnapshot();
    return 0;
}
