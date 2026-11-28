#include "meeting_audio/session_manager.h"

#include <iostream>
#include <vector>

namespace {

using meeting_audio::AudioSessionInfo;
using meeting_audio::HasPotentiallyAudibleSessionOutsideProcessTree;

AudioSessionInfo Session(DWORD processId,
                         AudioSessionState state,
                         float volume,
                         bool muted = false) {
    AudioSessionInfo session;
    session.processId = processId;
    session.state = state;
    session.volumeScalar = volume;
    session.muted = muted;
    return session;
}

bool Check(bool condition, const char* name) {
    if (!condition) {
        std::cerr << "FAIL: " << name << '\n';
        return false;
    }
    std::cout << "PASS: " << name << '\n';
    return true;
}

}  // namespace

int main() {
    const std::vector<DWORD> targetProcessTree{100, 101};
    bool passed = true;

    passed &= Check(!HasPotentiallyAudibleSessionOutsideProcessTree(
        {Session(100, AudioSessionStateActive, 1.0f),
         Session(101, AudioSessionStateActive, 0.5f)},
        targetProcessTree), "target process tree is allowed");
    passed &= Check(HasPotentiallyAudibleSessionOutsideProcessTree(
        {Session(100, AudioSessionStateActive, 1.0f),
         Session(200, AudioSessionStateActive, 0.5f)},
        targetProcessTree), "other active output session blocks mixed capture");
    passed &= Check(!HasPotentiallyAudibleSessionOutsideProcessTree(
        {Session(100, AudioSessionStateActive, 1.0f),
         Session(300, AudioSessionStateActive, 0.5f)},
        targetProcessTree, 300), "controller's own audio session is ignored");
    passed &= Check(HasPotentiallyAudibleSessionOutsideProcessTree(
        {Session(100, AudioSessionStateActive, 1.0f),
         Session(200, AudioSessionStateActive, 0.5f)},
        targetProcessTree, 300), "unrelated active session still blocks compensation");
    passed &= Check(!HasPotentiallyAudibleSessionOutsideProcessTree(
        {Session(200, AudioSessionStateInactive, 1.0f),
         Session(201, AudioSessionStateActive, 0.0f),
         Session(202, AudioSessionStateActive, 1.0f, true)},
        targetProcessTree), "inactive muted and zero-volume sessions are ignored");
    passed &= Check(HasPotentiallyAudibleSessionOutsideProcessTree(
        {Session(200, AudioSessionStateActive, 1.0f)}, {}),
        "unknown target tree fails closed");

    return passed ? 0 : 1;
}
