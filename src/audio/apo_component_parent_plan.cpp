#include "meeting_audio/apo_component_parent_plan.h"

#include <Windows.h>

#include <algorithm>
#include <limits>
#include <string_view>

namespace meeting_audio {
namespace {

bool SameName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
        right.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

ApoParentComponentInstallPlan Fail(ApoParentComponentPlanStatus status,
    const wchar_t* reason) {
    ApoParentComponentInstallPlan plan;
    plan.status = status;
    plan.reason = reason;
    return plan;
}

}  // namespace

ApoParentComponentInstallPlan PlanApoParentComponentLifecycle(
    const ApoParentComponentInstallSnapshot& snapshot) {
    if (snapshot.parentInstanceId.empty()) {
        return Fail(ApoParentComponentPlanStatus::InvalidParent,
            L"The selected audio parent has no PnP instance identity.");
    }
    if (!snapshot.renderEndpointInventoryComplete) {
        return Fail(ApoParentComponentPlanStatus::IncompleteInventory,
            L"The Render endpoint inventory under this audio parent is incomplete.");
    }
    if (snapshot.componentPresent && !snapshot.componentMatchesProduct) {
        return Fail(ApoParentComponentPlanStatus::ComponentMismatch,
            L"A different or unverifiable component package is installed under this parent.");
    }

    ApoParentComponentInstallPlan plan;
    plan.status = ApoParentComponentPlanStatus::Ready;
    plan.reason = L"The parent component and selected endpoint changes can be planned safely.";

    for (std::size_t index = 0; index < snapshot.renderEndpoints.size(); ++index) {
        const auto& endpoint = snapshot.renderEndpoints[index];
        if (endpoint.endpointId.empty() || !endpoint.identityComplete) {
            return Fail(ApoParentComponentPlanStatus::InvalidEndpointIdentity,
                L"A Render endpoint is missing a complete endpoint or PnP identity.");
        }
        if (!SameName(endpoint.parentInstanceId, snapshot.parentInstanceId)) {
            return Fail(ApoParentComponentPlanStatus::ParentMismatch,
                L"A Render endpoint does not belong to the planned audio parent.");
        }
        if (std::any_of(snapshot.renderEndpoints.begin(),
                snapshot.renderEndpoints.begin() + static_cast<std::ptrdiff_t>(index),
                [&endpoint](const ApoParentEndpointInstallState& previous) {
                    return SameName(previous.endpointId, endpoint.endpointId);
                })) {
            return Fail(ApoParentComponentPlanStatus::DuplicateEndpoint,
                L"The Render endpoint inventory contains a duplicate endpoint ID.");
        }
        if (!endpoint.effectChainKnown) {
            return Fail(ApoParentComponentPlanStatus::UnknownEffectChain,
                L"A Render endpoint effect chain is unknown, so the parent scope cannot be changed safely.");
        }
        if (endpoint.productEffectLinked && !snapshot.componentPresent) {
            return Fail(ApoParentComponentPlanStatus::InconsistentState,
                L"A product endpoint effect link exists without its parent component.");
        }

        if (endpoint.selected) {
            if (!endpoint.productEffectLinked) {
                if (!endpoint.canAppendProductEffect) {
                    return Fail(ApoParentComponentPlanStatus::EffectChainConflict,
                        L"A selected endpoint does not have a verified, safe effect-chain insertion point.");
                }
                plan.linkProductEffectEndpoints.push_back(endpoint.endpointId);
            }
        } else if (endpoint.productEffectLinked) {
            if (!endpoint.canRestoreProductEffect) {
                return Fail(ApoParentComponentPlanStatus::EffectChainConflict,
                    L"A deselected endpoint's product effect link cannot be safely restored.");
            }
            plan.restoreProductEffectEndpoints.push_back(endpoint.endpointId);
        }
    }

    const bool componentInUseAfterEndpointChanges = std::any_of(
        snapshot.renderEndpoints.begin(), snapshot.renderEndpoints.end(),
        [](const ApoParentEndpointInstallState& endpoint) {
            return endpoint.selected;
        });
    if (componentInUseAfterEndpointChanges && !snapshot.componentPresent) {
        plan.installComponentFirst = true;
    }
    if (!componentInUseAfterEndpointChanges && snapshot.componentPresent) {
        plan.removeComponentLast = true;
    }
    return plan;
}

const wchar_t* ToString(ApoParentComponentPlanStatus status) noexcept {
    switch (status) {
        case ApoParentComponentPlanStatus::Ready: return L"READY";
        case ApoParentComponentPlanStatus::InvalidParent: return L"INVALID_PARENT";
        case ApoParentComponentPlanStatus::IncompleteInventory: return L"INCOMPLETE_INVENTORY";
        case ApoParentComponentPlanStatus::InvalidEndpointIdentity: return L"INVALID_ENDPOINT_IDENTITY";
        case ApoParentComponentPlanStatus::ParentMismatch: return L"PARENT_MISMATCH";
        case ApoParentComponentPlanStatus::DuplicateEndpoint: return L"DUPLICATE_ENDPOINT";
        case ApoParentComponentPlanStatus::UnknownEffectChain: return L"UNKNOWN_EFFECT_CHAIN";
        case ApoParentComponentPlanStatus::EffectChainConflict: return L"EFFECT_CHAIN_CONFLICT";
        case ApoParentComponentPlanStatus::ComponentMismatch: return L"COMPONENT_MISMATCH";
        case ApoParentComponentPlanStatus::InconsistentState: return L"INCONSISTENT_STATE";
    }
    return L"UNKNOWN";
}

}  // namespace meeting_audio
