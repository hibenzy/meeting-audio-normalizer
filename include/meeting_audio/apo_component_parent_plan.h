#pragma once

#include <string>
#include <vector>

namespace meeting_audio {

struct ApoParentEndpointInstallState {
    std::wstring endpointId;
    std::wstring parentInstanceId;
    bool identityComplete = false;
    bool effectChainKnown = false;
    bool productEffectLinked = false;
    bool canAppendProductEffect = false;
    bool canRestoreProductEffect = false;
    bool selected = false;
};

struct ApoParentComponentInstallSnapshot {
    std::wstring parentInstanceId;
    // True only when every present Render endpoint under this parent was
    // included, so removing the shared component cannot strand a sibling.
    bool renderEndpointInventoryComplete = false;
    bool componentPresent = false;
    bool componentMatchesProduct = false;
    std::vector<ApoParentEndpointInstallState> renderEndpoints;
};

enum class ApoParentComponentPlanStatus {
    Ready,
    InvalidParent,
    IncompleteInventory,
    InvalidEndpointIdentity,
    ParentMismatch,
    DuplicateEndpoint,
    UnknownEffectChain,
    EffectChainConflict,
    ComponentMismatch,
    InconsistentState,
};

struct ApoParentComponentInstallPlan {
    ApoParentComponentPlanStatus status = ApoParentComponentPlanStatus::InvalidParent;
    std::wstring reason;
    bool installComponentFirst = false;
    std::vector<std::wstring> linkProductEffectEndpoints;
    std::vector<std::wstring> restoreProductEffectEndpoints;
    // Re-enumerate the full parent scope after endpoint restores and re-plan
    // before removing the shared component.
    bool removeComponentLast = false;
};

// Plans one PnP parent's shared component lifetime and its selected Render
// endpoint links. This is pure planning: it performs no PnP or registry I/O.
ApoParentComponentInstallPlan PlanApoParentComponentLifecycle(
    const ApoParentComponentInstallSnapshot& snapshot);

const wchar_t* ToString(ApoParentComponentPlanStatus status) noexcept;

}  // namespace meeting_audio
