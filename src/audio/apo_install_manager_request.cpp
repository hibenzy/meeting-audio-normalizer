#include "meeting_audio/apo_install_manager_request.h"

#include <Windows.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <utility>

namespace meeting_audio {
namespace {

bool SameName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size() ||
        left.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        return false;
    }
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

bool ParseCanonicalGuid(std::wstring_view value, std::wstring* canonical) {
    if (canonical == nullptr || value.size() != 38 || value.front() != L'{' ||
        value.back() != L'}' || value[9] != L'-' || value[14] != L'-' ||
        value[19] != L'-' || value[24] != L'-') {
        return false;
    }
    const std::wstring input(value);
    GUID parsed{};
    if (FAILED(CLSIDFromString(input.c_str(), &parsed))) return false;
    std::array<wchar_t, 40> formatted{};
    if (StringFromGUID2(parsed, formatted.data(),
            static_cast<int>(formatted.size())) == 0) {
        return false;
    }
    *canonical = formatted.data();
    return true;
}

bool ParseCanonicalSid(std::wstring_view value, std::wstring* canonical) {
    if (canonical == nullptr || value.empty() || value.size() > 184) return false;
    const std::wstring input(value);
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(input.c_str(), &sid)) return false;
    LPWSTR formatted = nullptr;
    const bool converted = ConvertSidToStringSidW(sid, &formatted) != FALSE;
    LocalFree(sid);
    if (!converted) return false;
    *canonical = formatted;
    LocalFree(formatted);
    return true;
}

void SetError(std::wstring* errorMessage, const wchar_t* message) {
    if (errorMessage != nullptr) *errorMessage = message;
}

}  // namespace

bool IsSupportedApoComponentizedInstallBuild(std::uint32_t osBuild) noexcept {
    return osBuild >= 19041;
}

bool ParseApoInstallManagerRequest(
    std::span<const std::wstring_view> arguments,
    ApoInstallManagerRequest* request,
    std::wstring* errorMessage) {
    if (errorMessage != nullptr) errorMessage->clear();
    if (request == nullptr || arguments.empty()) {
        SetError(errorMessage, L"安装管理器请求为空");
        return false;
    }

    ApoInstallManagerRequest parsed;
    if (arguments.size() >= 5 &&
        SameName(arguments[arguments.size() - 4], L"--result-id") &&
        SameName(arguments[arguments.size() - 2], L"--result-user-sid")) {
        if (!ParseCanonicalSid(arguments.back(), &parsed.resultUserSid)) {
            SetError(errorMessage, L"--result-user-sid 参数必须是 Windows 用户 SID");
            return false;
        }
        arguments = arguments.first(arguments.size() - 2);
    }
    if (arguments.size() >= 3 &&
        SameName(arguments[arguments.size() - 2], L"--result-id")) {
        if (!ParseCanonicalGuid(arguments.back(), &parsed.resultId)) {
            SetError(errorMessage, L"--result-id 参数必须是带大括号的请求 GUID");
            return false;
        }
        arguments = arguments.first(arguments.size() - 2);
    } else if (!parsed.resultUserSid.empty()) {
        SetError(errorMessage, L"--result-user-sid 必须与 --result-id 一起使用");
        return false;
    }
    if (SameName(arguments.front(), L"--install")) {
        if (arguments.size() < 2 || arguments.size() > 129) {
            SetError(errorMessage, L"--install 需要 1 到 128 个播放端点 GUID");
            return false;
        }
        parsed.action = ApoInstallManagerAction::InstallSelectedEndpoints;
        parsed.endpointGuids.reserve(arguments.size() - 1);
        for (std::size_t index = 1; index < arguments.size(); ++index) {
            std::wstring canonical;
            if (!ParseCanonicalGuid(arguments[index], &canonical)) {
                SetError(errorMessage, L"--install 参数必须是带大括号的端点 GUID");
                return false;
            }
            for (const auto& existing : parsed.endpointGuids) {
                if (SameName(existing, canonical)) {
                    SetError(errorMessage, L"--install 请求包含重复端点 GUID");
                    return false;
                }
            }
            parsed.endpointGuids.push_back(std::move(canonical));
        }
    } else if (SameName(arguments.front(), L"--reapply")) {
        if ((arguments.size() != 2 && arguments.size() != 3) ||
            (arguments.size() == 3 &&
                !SameName(arguments[2], L"--confirm-reapply"))) {
            SetError(errorMessage,
                L"--reapply 需要一个播放端点 GUID，可选 --confirm-reapply");
            return false;
        }
        parsed.action = ApoInstallManagerAction::ReapplySelectedEndpoint;
        parsed.confirmReapply = arguments.size() == 3;
        if (!ParseCanonicalGuid(arguments[1], &parsed.endpointGuids.emplace_back())) {
            parsed.endpointGuids.clear();
            SetError(errorMessage, L"--reapply 参数必须是带大括号的端点 GUID");
            return false;
        }
    } else if (SameName(arguments.front(), L"--migrate-global")) {
        if (arguments.size() < 2 || arguments.size() > 129) {
            SetError(errorMessage,
                L"--migrate-global 需要 1 到 128 个播放端点 GUID");
            return false;
        }
        parsed.action = ApoInstallManagerAction::MigrateClassicGlobalEndpoint;
        parsed.endpointGuids.reserve(arguments.size() - 1);
        for (std::size_t index = 1; index < arguments.size(); ++index) {
            std::wstring canonical;
            if (!ParseCanonicalGuid(arguments[index], &canonical)) {
                SetError(errorMessage,
                    L"--migrate-global 参数必须是带大括号的端点 GUID");
                return false;
            }
            if (std::any_of(parsed.endpointGuids.begin(),
                    parsed.endpointGuids.end(), [&canonical](const std::wstring& existing) {
                        return SameName(existing, canonical);
                    })) {
                SetError(errorMessage,
                    L"--migrate-global 请求包含重复端点 GUID");
                return false;
            }
            parsed.endpointGuids.push_back(std::move(canonical));
        }
    } else if (SameName(arguments.front(), L"--install-global")) {
        if ((arguments.size() != 2 && arguments.size() != 3) ||
            (arguments.size() == 3 &&
                !SameName(arguments[2], L"--allow-unprotected-audio"))) {
            SetError(errorMessage,
                L"--install-global 需要一个播放端点 GUID，可选 --allow-unprotected-audio");
            return false;
        }
        parsed.action = ApoInstallManagerAction::InstallGlobalEndpoint;
        parsed.endpointGuids.reserve(1);
        if (!ParseCanonicalGuid(arguments[1], &parsed.endpointGuids.emplace_back())) {
            parsed.endpointGuids.clear();
            SetError(errorMessage, L"--install-global 参数必须是带大括号的端点 GUID");
            return false;
        }
        parsed.allowUnprotectedAudio = arguments.size() == 3;
    } else if (SameName(arguments.front(), L"--resume")) {
        if ((arguments.size() != 2 && arguments.size() != 3) ||
            (arguments.size() == 3 &&
                !SameName(arguments[2], L"--confirm-resume"))) {
            SetError(errorMessage,
                L"--resume 需要一个父事务 GUID，可选 --confirm-resume");
            return false;
        }
        parsed.action = ApoInstallManagerAction::ResumeTransaction;
        parsed.confirmResume = arguments.size() == 3;
        if (!ParseCanonicalGuid(arguments[1], &parsed.transactionId)) {
            SetError(errorMessage, L"--resume 参数必须是带大括号的父事务 GUID");
            return false;
        }
    } else if (SameName(arguments.front(), L"--remove-product-reference")) {
        if (arguments.size() != 2) {
            SetError(errorMessage,
                L"--remove-product-reference 只接受一个播放端点 GUID");
            return false;
        }
        parsed.action = ApoInstallManagerAction::RemoveProductReference;
        if (!ParseCanonicalGuid(arguments[1],
                &parsed.endpointGuids.emplace_back())) {
            parsed.endpointGuids.clear();
            SetError(errorMessage,
                L"--remove-product-reference 参数必须是带大括号的端点 GUID");
            return false;
        }
    } else if (SameName(arguments.front(), L"--restore")) {
        if (arguments.size() < 2 || arguments.size() > 129) {
            SetError(errorMessage, L"--restore 需要 1 到 128 个播放端点 GUID");
            return false;
        }
        parsed.action = ApoInstallManagerAction::RestoreSelectedEndpoints;
        parsed.endpointGuids.reserve(arguments.size() - 1);
        for (std::size_t index = 1; index < arguments.size(); ++index) {
            std::wstring canonical;
            if (!ParseCanonicalGuid(arguments[index], &canonical)) {
                SetError(errorMessage, L"--restore 参数必须是带大括号的端点 GUID");
                return false;
            }
            for (const auto& existing : parsed.endpointGuids) {
                if (SameName(existing, canonical)) {
                    SetError(errorMessage, L"--restore 请求包含重复端点 GUID");
                    return false;
                }
            }
            parsed.endpointGuids.push_back(std::move(canonical));
        }
    } else if (SameName(arguments.front(), L"--resume-restore")) {
        if (arguments.size() != 2) {
            SetError(errorMessage, L"--resume-restore 只接受一个恢复事务 GUID");
            return false;
        }
        parsed.action = ApoInstallManagerAction::ResumeRestoreTransaction;
        if (!ParseCanonicalGuid(arguments[1], &parsed.transactionId)) {
            SetError(errorMessage, L"--resume-restore 参数必须是带大括号的恢复事务 GUID");
            return false;
        }
    } else {
        SetError(errorMessage,
            L"只支持 --install、--migrate-global、--reapply、--install-global、--resume、--remove-product-reference、--restore 或 --resume-restore 请求，可附加 --result-id {request-guid}");
        return false;
    }

    *request = std::move(parsed);
    return true;
}

}  // namespace meeting_audio
