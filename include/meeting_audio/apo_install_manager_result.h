#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace meeting_audio {

enum class ApoInstallManagerEndpointState : std::uint32_t {
    Completed = 0,
    Cancelled = 1,
    Paused = 2,
    Failed = 3,
    NotStarted = 4,
};

struct ApoInstallManagerEndpointResult {
    std::wstring endpointGuid;
    ApoInstallManagerEndpointState state =
        ApoInstallManagerEndpointState::NotStarted;
    int exitCode = 0;
    std::vector<std::wstring> recoveryTransactionIds;
};

struct ApoInstallManagerResult {
    std::wstring requestId;
    std::wstring resultUserSid;
    int exitCode = 0;
    std::wstring message;
    std::vector<ApoInstallManagerEndpointResult> endpoints;
    std::vector<std::wstring> recoveryTransactionIds;
};

bool SerializeApoInstallManagerResult(
    const ApoInstallManagerResult& result,
    std::vector<std::uint8_t>* bytes,
    std::wstring* errorMessage = nullptr);

bool DeserializeApoInstallManagerResult(
    const std::vector<std::uint8_t>& bytes,
    ApoInstallManagerResult* result,
    std::wstring* errorMessage = nullptr);

bool GetApoInstallManagerResultPath(
    const std::wstring& requestId,
    const std::wstring& userSid,
    std::filesystem::path* path,
    std::wstring* errorMessage = nullptr);

bool GetCurrentApoInstallManagerResultUserSid(std::wstring* userSid);

bool WriteApoInstallManagerResult(
    const ApoInstallManagerResult& result,
    std::wstring* errorMessage = nullptr);

bool ReadApoInstallManagerResult(
    const std::wstring& requestId,
    const std::wstring& userSid,
    ApoInstallManagerResult* result,
    std::wstring* errorMessage = nullptr);

}  // namespace meeting_audio
