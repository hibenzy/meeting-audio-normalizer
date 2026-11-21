#include "meeting_audio/apo_component_parent_plan.h"

#include <iostream>
#include <string>

namespace {

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

meeting_audio::ApoParentComponentInstallSnapshot EmptySnapshot() {
    meeting_audio::ApoParentComponentInstallSnapshot snapshot;
    snapshot.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298";
    snapshot.renderEndpointInventoryComplete = true;
    return snapshot;
}

meeting_audio::ApoParentEndpointInstallState Endpoint(
    const wchar_t* endpointId, bool selected) {
    meeting_audio::ApoParentEndpointInstallState endpoint;
    endpoint.endpointId = endpointId;
    endpoint.parentInstanceId = L"HDAUDIO\\FUNC_01&VEN_10EC&DEV_0298";
    endpoint.identityComplete = true;
    endpoint.effectChainKnown = true;
    endpoint.canAppendProductEffect = true;
    endpoint.canRestoreProductEffect = true;
    endpoint.selected = selected;
    return endpoint;
}

}  // namespace

int main() {
    using meeting_audio::ApoParentComponentPlanStatus;
    using meeting_audio::PlanApoParentComponentLifecycle;
    int failures = 0;

    auto snapshot = EmptySnapshot();
    snapshot.renderEndpoints = {Endpoint(L"{render-a}", true)};
    auto plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::Ready &&
        plan.installComponentFirst && !plan.removeComponentLast &&
        plan.linkProductEffectEndpoints == std::vector<std::wstring>{L"{render-a}"},
        "a new selected endpoint installs the parent component before linking its effect");

    snapshot.renderEndpoints.push_back(Endpoint(L"{render-b}", true));
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::Ready &&
        plan.installComponentFirst && plan.linkProductEffectEndpoints.size() == 2,
        "multiple selected Render endpoints under one parent share one component install");

    snapshot.componentPresent = true;
    snapshot.componentMatchesProduct = true;
    snapshot.renderEndpoints[0].productEffectLinked = true;
    snapshot.renderEndpoints[0].canAppendProductEffect = false;
    snapshot.renderEndpoints[1].selected = false;
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::Ready &&
        !plan.installComponentFirst && plan.linkProductEffectEndpoints.empty() &&
        plan.restoreProductEffectEndpoints.empty() && !plan.removeComponentLast,
        "a still-selected installed endpoint keeps the shared component in use");

    snapshot.renderEndpoints[0].selected = false;
    snapshot.renderEndpoints[1].selected = false;
    snapshot.renderEndpoints[1].productEffectLinked = true;
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::Ready &&
        plan.restoreProductEffectEndpoints.size() == 2 && plan.removeComponentLast,
        "deselected endpoint links are restored before the final shared component removal");

    snapshot.renderEndpoints[0].productEffectLinked = false;
    snapshot.renderEndpoints[1].productEffectLinked = false;
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::Ready &&
        plan.restoreProductEffectEndpoints.empty() && plan.removeComponentLast,
        "an unused matching parent component can be removed last");

    snapshot.renderEndpointInventoryComplete = false;
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::IncompleteInventory &&
        !plan.removeComponentLast,
        "component removal is refused when sibling Render inventory is incomplete");

    snapshot = EmptySnapshot();
    snapshot.renderEndpoints = {Endpoint(L"{render-a}", false)};
    snapshot.componentPresent = true;
    snapshot.componentMatchesProduct = true;
    snapshot.renderEndpoints[0].productEffectLinked = true;
    snapshot.renderEndpoints[0].canRestoreProductEffect = false;
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::EffectChainConflict &&
        !plan.removeComponentLast,
        "a product link changed outside its recorded value blocks restoration and removal");

    snapshot.renderEndpoints[0].canRestoreProductEffect = true;
    snapshot.renderEndpoints[0].effectChainKnown = false;
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::UnknownEffectChain &&
        !plan.removeComponentLast,
        "an unknown sibling effect chain blocks parent-scope changes");

    snapshot = EmptySnapshot();
    snapshot.renderEndpoints = {Endpoint(L"{render-a}", true)};
    snapshot.renderEndpoints[0].parentInstanceId = L"HDAUDIO\\OTHER";
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::ParentMismatch &&
        !plan.installComponentFirst,
        "an endpoint associated with another parent is rejected");

    snapshot = EmptySnapshot();
    snapshot.renderEndpoints = {
        Endpoint(L"{render-a}", true), Endpoint(L"{RENDER-A}", false)};
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::DuplicateEndpoint &&
        !plan.installComponentFirst,
        "endpoint IDs are deduplicated case-insensitively");

    snapshot = EmptySnapshot();
    snapshot.componentPresent = true;
    snapshot.renderEndpoints = {Endpoint(L"{render-a}", true)};
    plan = PlanApoParentComponentLifecycle(snapshot);
    failures += !Expect(plan.status == ApoParentComponentPlanStatus::ComponentMismatch &&
        plan.linkProductEffectEndpoints.empty(),
        "an unverified installed component package blocks endpoint changes");

    return failures == 0 ? 0 : 1;
}
