#include "meeting_audio/apo_component_preflight.h"
#include "meeting_audio/apo_install_manager_journal.h"
#include "meeting_audio/apo_install_preflight.h"
#include "meeting_audio/preset_store.h"
#include "meeting_audio/session_manager.h"
#include "meeting_audio/system_gain_control.h"
#include "meeting_audio/win32_apo_driver_package.h"
#include "meeting_audio/win32_apo_install_journal_device_store.h"

#include <Windows.h>
#include <roapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using meeting_audio::ApoAudioInterfaceFxNodeSnapshot;
using meeting_audio::ApoAudioInterfaceFxCandidateSnapshot;
using meeting_audio::ApoEndpointComponentSnapshot;
using meeting_audio::ApoEndpointFxSnapshot;
using meeting_audio::ApoInstallJournal;
using meeting_audio::AudioEndpointInfo;
using meeting_audio::AudioSessionInfo;
using meeting_audio::SystemGainControl;
using meeting_audio::SystemGainEndpointMeasurement;
using meeting_audio::Win32ApoInstallJournalDeviceStore;

class ScopedRuntime final {
public:
    HRESULT Initialize() {
        const HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
        initialized_ = SUCCEEDED(result);
        return result;
    }

    ~ScopedRuntime() {
        if (initialized_) RoUninitialize();
    }

private:
    bool initialized_ = false;
};

std::string ToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int required = WideCharToMultiByte(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, value.data(),
            static_cast<int>(value.size()), result.data(), required,
            nullptr, nullptr) != required) {
        return {};
    }
    return result;
}

std::string EscapeJson(std::string_view value) {
    std::ostringstream output;
    for (const unsigned char character : value) {
        switch (character) {
        case '"': output << "\\\""; break;
        case '\\': output << "\\\\"; break;
        case '\b': output << "\\b"; break;
        case '\f': output << "\\f"; break;
        case '\n': output << "\\n"; break;
        case '\r': output << "\\r"; break;
        case '\t': output << "\\t"; break;
        default:
            if (character < 0x20) {
                output << "\\u" << std::hex << std::setw(4)
                       << std::setfill('0') << static_cast<unsigned>(character)
                       << std::dec;
            } else {
                output << static_cast<char>(character);
            }
        }
    }
    return output.str();
}

std::string JsonString(std::wstring_view value) {
    return "\"" + EscapeJson(ToUtf8(value)) + "\"";
}

std::string JsonBool(bool value) {
    return value ? "true" : "false";
}

bool SameId(std::wstring_view left, std::wstring_view right) {
    return left.size() <= static_cast<std::size_t>((std::numeric_limits<int>::max)()) &&
        right.size() <= static_cast<std::size_t>((std::numeric_limits<int>::max)()) &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
            right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

std::string HexBytes(const std::vector<std::uint8_t>& data) {
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (const auto byte : data) {
        output << std::setw(2) << static_cast<unsigned>(byte);
    }
    return output.str();
}

std::string RegistryValuesJson(
    const std::vector<meeting_audio::ApoFxRegistryValue>& values) {
    std::ostringstream output;
    output << '[';
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index != 0) output << ',';
        output << "{\"name\":" << JsonString(values[index].name)
               << ",\"type\":" << values[index].type
               << ",\"bytes\":" << values[index].data.size();
        if (values[index].data.size() <= 65536) {
            output << ",\"dataHex\":\""
                   << HexBytes(values[index].data) << '"';
        } else {
            output << ",\"dataHex\":null";
        }
        output << '}';
    }
    output << ']';
    return output.str();
}

bool RegistryValuesContainText(
    const std::vector<meeting_audio::ApoFxRegistryValue>& values,
    std::wstring_view text) {
    if (text.empty()) return false;
    return std::any_of(values.begin(), values.end(), [text](const auto& value) {
        if (value.data.size() < text.size() * sizeof(wchar_t) ||
            value.data.size() % sizeof(wchar_t) != 0) {
            return false;
        }
        std::wstring data(value.data.size() / sizeof(wchar_t), L'\0');
        std::memcpy(data.data(), value.data.data(), value.data.size());
        for (std::size_t offset = 0; offset + text.size() <= data.size(); ++offset) {
            if (CompareStringOrdinal(data.data() + offset,
                    static_cast<int>(text.size()), text.data(),
                    static_cast<int>(text.size()), TRUE) == CSTR_EQUAL) {
                return true;
            }
        }
        return false;
    });
}

std::string FxNodesJson(
    const std::vector<ApoAudioInterfaceFxNodeSnapshot>& nodes) {
    std::ostringstream output;
    output << '[';
    for (std::size_t index = 0; index < nodes.size(); ++index) {
        if (index != 0) output << ',';
        output << "{\"node\":" << JsonString(nodes[index].nodeName)
               << ",\"values\":" << RegistryValuesJson(nodes[index].values)
               << '}';
    }
    output << ']';
    return output.str();
}

std::string FxCandidatesJson(
    const std::vector<ApoAudioInterfaceFxCandidateSnapshot>& candidates,
    std::wstring_view topologySelectedInterfaceId) {
    std::ostringstream output;
    output << '[';
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        if (index != 0) output << ',';
        const auto& candidate = candidates[index];
        output << "{\"id\":" << JsonString(candidate.interfaceId)
               << ",\"selectedByTopology\":"
               << JsonBool(!topologySelectedInterfaceId.empty() &&
                    SameId(candidate.interfaceId, topologySelectedInterfaceId))
               << ",\"fxKeyExists\":" << JsonBool(candidate.fxKeyExists)
               << ",\"fxNodes\":" << FxNodesJson(candidate.nodes);
        if (!candidate.errorMessage.empty()) {
            output << ",\"error\":" << JsonString(candidate.errorMessage);
        }
        output << '}';
    }
    output << ']';
    return output.str();
}

std::string UtcNow() {
    SYSTEMTIME time{};
    GetSystemTime(&time);
    std::ostringstream output;
    output << std::setfill('0') << std::setw(4) << time.wYear << '-'
           << std::setw(2) << time.wMonth << '-' << std::setw(2) << time.wDay
           << 'T' << std::setw(2) << time.wHour << ':'
           << std::setw(2) << time.wMinute << ':'
           << std::setw(2) << time.wSecond << 'Z';
    return output.str();
}

std::filesystem::path ModuleDirectory() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
        static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return {};
    return std::filesystem::path(path.data(), path.data() + length).parent_path();
}

std::vector<DWORD> FindToneProcessIds() {
    std::vector<DWORD> processIds;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return processIds;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (CompareStringOrdinal(entry.szExeFile, -1,
                    L"meeting_tone_source.exe", -1, TRUE) == CSTR_EQUAL) {
                processIds.push_back(entry.th32ProcessID);
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return processIds;
}

struct AudioDgProcessSnapshot {
    DWORD processId = 0;
    DWORD sessionId = 0;
    bool sessionReadable = false;
    bool modulesReadable = false;
    DWORD moduleError = ERROR_SUCCESS;
    std::vector<std::pair<std::wstring, std::wstring>> modules;
};

bool FindAudioDgProcessIds(std::vector<DWORD>* processIds, DWORD* errorCode) {
    if (processIds == nullptr) return false;
    processIds->clear();
    if (errorCode != nullptr) *errorCode = ERROR_SUCCESS;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (errorCode != nullptr) *errorCode = GetLastError();
        return false;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot, &entry)) {
        const DWORD error = GetLastError();
        CloseHandle(snapshot);
        if (errorCode != nullptr) *errorCode = error;
        return false;
    }
    SetLastError(ERROR_SUCCESS);
    do {
        if (CompareStringOrdinal(entry.szExeFile, -1,
                L"audiodg.exe", -1, TRUE) == CSTR_EQUAL) {
            processIds->push_back(entry.th32ProcessID);
        }
    } while (Process32NextW(snapshot, &entry));
    const DWORD iterationError = GetLastError();
    CloseHandle(snapshot);
    if (iterationError != ERROR_NO_MORE_FILES && iterationError != ERROR_SUCCESS) {
        if (errorCode != nullptr) *errorCode = iterationError;
        return false;
    }
    return true;
}

std::vector<AudioDgProcessSnapshot> CaptureAudioDgModules(
    const std::vector<DWORD>& processIds) {
    std::vector<AudioDgProcessSnapshot> snapshots;
    snapshots.reserve(processIds.size());
    for (const DWORD processId : processIds) {
        AudioDgProcessSnapshot process;
        process.processId = processId;
        process.sessionReadable = ProcessIdToSessionId(processId,
            &process.sessionId) != FALSE;
        HANDLE moduleSnapshot = CreateToolhelp32Snapshot(
            TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, processId);
        if (moduleSnapshot == INVALID_HANDLE_VALUE) {
            process.moduleError = GetLastError();
            snapshots.push_back(std::move(process));
            continue;
        }
        MODULEENTRY32W module{};
        module.dwSize = sizeof(module);
        if (!Module32FirstW(moduleSnapshot, &module)) {
            process.moduleError = GetLastError();
            CloseHandle(moduleSnapshot);
            snapshots.push_back(std::move(process));
            continue;
        }
        bool moduleLimitReached = false;
        SetLastError(ERROR_SUCCESS);
        do {
            process.modules.emplace_back(module.szModule, module.szExePath);
            if (process.modules.size() >= 8192) {
                moduleLimitReached = true;
                break;
            }
        } while (Module32NextW(moduleSnapshot, &module));
        const DWORD iterationError = GetLastError();
        CloseHandle(moduleSnapshot);
        process.modulesReadable = !moduleLimitReached &&
            iterationError == ERROR_NO_MORE_FILES;
        if (moduleLimitReached) process.moduleError = ERROR_MORE_DATA;
        else if (!process.modulesReadable) process.moduleError = iterationError;
        snapshots.push_back(std::move(process));
    }
    return snapshots;
}

std::string AudioDgProcessesJson(
    const std::vector<AudioDgProcessSnapshot>& processes) {
    std::ostringstream output;
    output << '[';
    for (std::size_t processIndex = 0; processIndex < processes.size();
         ++processIndex) {
        if (processIndex != 0) output << ',';
        const auto& process = processes[processIndex];
        output << "{\"processId\":" << process.processId
               << ",\"sessionId\":" << process.sessionId
               << ",\"sessionReadable\":" << JsonBool(process.sessionReadable)
               << ",\"modulesReadable\":" << JsonBool(process.modulesReadable)
               << ",\"moduleError\":" << process.moduleError
               << ",\"modules\":[";
        for (std::size_t moduleIndex = 0; moduleIndex < process.modules.size();
             ++moduleIndex) {
            if (moduleIndex != 0) output << ',';
            output << "{\"name\":"
                   << JsonString(process.modules[moduleIndex].first)
                   << ",\"path\":"
                   << JsonString(process.modules[moduleIndex].second) << '}';
        }
        output << "]}";
    }
    output << ']';
    return output.str();
}

std::string ProcessIdsJson(const std::vector<DWORD>& processIds) {
    std::ostringstream output;
    output << '[';
    for (std::size_t index = 0; index < processIds.size(); ++index) {
        if (index != 0) output << ',';
        output << processIds[index];
    }
    output << ']';
    return output.str();
}

std::string EndpointState(std::uint32_t state) {
    if ((state & DEVICE_STATE_ACTIVE) != 0) return "active";
    if ((state & DEVICE_STATE_DISABLED) != 0) return "disabled";
    if ((state & DEVICE_STATE_NOTPRESENT) != 0) return "not_present";
    if ((state & DEVICE_STATE_UNPLUGGED) != 0) return "unplugged";
    return "unknown";
}

std::string OperationStoreName(meeting_audio::ApoInstallJournalStoreKind kind) {
    return kind == meeting_audio::ApoInstallJournalStoreKind::AudioInterfaceFx
        ? "audio_interface_fx" : "endpoint_fx";
}

std::string OperationStateName(meeting_audio::ApoInstallJournalOperationState state) {
    switch (state) {
    case meeting_audio::ApoInstallJournalOperationState::Planned: return "planned";
    case meeting_audio::ApoInstallJournalOperationState::IntentDurable: return "intent_durable";
    case meeting_audio::ApoInstallJournalOperationState::Applied: return "applied";
    case meeting_audio::ApoInstallJournalOperationState::Conflict: return "conflict";
    }
    return "unknown";
}

std::string JournalJson(const ApoInstallJournal& journal, bool alreadyRestored,
    std::wstring_view storagePath) {
    std::set<std::string> stores;
    std::ostringstream operations;
    operations << '[';
    for (std::size_t index = 0; index < journal.operations.size(); ++index) {
        const auto& operation = journal.operations[index];
        const std::string store = OperationStoreName(operation.storeKind);
        stores.insert(store);
        if (index != 0) operations << ',';
        operations << "{\"store\":\"" << store
                   << "\",\"value\":" << JsonString(operation.valueName)
                   << ",\"state\":\"" << OperationStateName(operation.state)
                   << "\"}";
    }
    operations << ']';
    std::ostringstream storeList;
    storeList << '[';
    bool first = true;
    for (const auto& store : stores) {
        if (!first) storeList << ',';
        first = false;
        storeList << '"' << store << '"';
    }
    storeList << ']';
    return "{\"readable\":true,\"storagePath\":" +
        JsonString(storagePath) + ",\"alreadyRestored\":" +
        JsonBool(alreadyRestored) + ",\"transactionId\":" +
        JsonString(journal.transactionId) + ",\"schemaVersion\":" +
        std::to_string(journal.schemaVersion) + ",\"revision\":" +
        std::to_string(journal.revision) + ",\"phase\":" +
        std::to_string(static_cast<std::uint32_t>(journal.phase)) +
        ",\"endpointGuid\":" + JsonString(journal.endpointGuid) +
        ",\"parentInstanceId\":" + JsonString(journal.parentInstanceId) +
        ",\"audioInterfaceId\":" +
        JsonString(journal.originalAudioInterfaceFx.interfaceId) +
        ",\"stores\":" + storeList.str() + ",\"operations\":" +
        operations.str() + '}';
}

bool GetTransactionStorageDirectory(std::filesystem::path* directory,
    std::wstring* errorMessage) {
    if (directory == nullptr) return false;
    PWSTR knownFolder = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_ProgramData,
        KF_FLAG_DEFAULT, nullptr, &knownFolder);
    if (FAILED(result) || knownFolder == nullptr) {
        if (knownFolder != nullptr) CoTaskMemFree(knownFolder);
        if (errorMessage != nullptr) {
            *errorMessage = L"无法解析 ProgramData 事务目录";
        }
        return false;
    }
    *directory = std::filesystem::path(knownFolder) /
        L"MeetingAudioNormalizerApoTransactions";
    CoTaskMemFree(knownFolder);
    return true;
}

bool ParseEndpointGuid(std::wstring_view endpointId, std::wstring* guid) {
    if (guid == nullptr) return false;
    const std::size_t marker = endpointId.rfind(L".{");
    if (marker == std::wstring_view::npos || endpointId.back() != L'}') {
        return false;
    }
    *guid = endpointId.substr(marker + 1);
    return true;
}

std::string ReadTransactionJson(std::wstring_view endpointId) {
    std::wstring endpointGuid;
    if (!ParseEndpointGuid(endpointId, &endpointGuid)) {
        return "{\"readable\":false,\"error\":\"selected endpoint ID has no GUID\"}";
    }
    std::filesystem::path directory;
    std::wstring error;
    if (!GetTransactionStorageDirectory(&directory, &error)) {
        return "{\"readable\":false,\"error\":" + JsonString(error) + '}';
    }
    ApoInstallJournal journal;
    bool alreadyRestored = false;
    bool noInstallationFound = false;
    if (!meeting_audio::FindCompletedApoInstallForEndpoint(directory,
            endpointGuid, &journal, &alreadyRestored, &error,
            &noInstallationFound)) {
        return "{\"readable\":false,\"storagePath\":" +
            JsonString(directory.wstring()) + ",\"error\":" + JsonString(error) + '}';
    }
    if (noInstallationFound) {
        return "{\"readable\":true,\"found\":false,\"storagePath\":" +
            JsonString(directory.wstring()) + '}';
    }
    return JournalJson(journal, alreadyRestored, directory.wstring());
}

std::string EndpointJson(const AudioEndpointInfo& endpoint,
    std::span<const DWORD> toneProcessIds,
    SystemGainControl* control, bool controlMappingOpen,
    DWORD controlErrorCode, const std::wstring& controlError) {
    std::wstring sessionError;
    meeting_audio::SessionManager sessions;
    const bool sessionsReady = sessions.RefreshForEndpoint(endpoint.id, &sessionError);
    std::vector<DWORD> matchingTonePids;
    if (sessionsReady) {
        for (const auto& session : sessions.sessions()) {
            if (std::find(toneProcessIds.begin(), toneProcessIds.end(),
                    session.processId) != toneProcessIds.end()) {
                matchingTonePids.push_back(session.processId);
            }
        }
    }

    ApoEndpointFxSnapshot endpointFx;
    std::wstring endpointFxError;
    const bool endpointFxReady = meeting_audio::CaptureApoEndpointFxSnapshot(
        endpoint.id, &endpointFx, &endpointFxError);

    ApoEndpointComponentSnapshot component;
    std::wstring componentError;
    const bool componentReady = meeting_audio::CaptureApoEndpointComponentSnapshot(
        endpoint.id, &component, &componentError);

    std::wstring interfaceId;
    std::wstring pinCategory;
    bool interfaceFxKeyExists = false;
    std::vector<ApoAudioInterfaceFxNodeSnapshot> interfaceFxNodes;
    std::vector<std::wstring> topologyConnectedDeviceIds;
    std::wstring interfaceError;
    bool interfaceReady = false;
    std::vector<ApoAudioInterfaceFxCandidateSnapshot> interfaceCandidates;
    std::wstring interfaceCandidatesError;
    bool interfaceCandidatesReady = false;
    if (componentReady && !component.audioParentInstanceId.empty()) {
        interfaceReady = meeting_audio::CaptureApoAudioInterfaceFxNodes(
            endpoint.id, component.audioParentInstanceId, &interfaceId,
            &pinCategory, &interfaceFxKeyExists, &interfaceFxNodes,
            &interfaceError, &topologyConnectedDeviceIds);
        interfaceCandidatesReady =
            meeting_audio::CaptureApoAudioInterfaceFxCandidates(
                component.audioParentInstanceId, &interfaceCandidates,
                &interfaceCandidatesError);
    } else {
        interfaceError = componentError.empty()
            ? L"无法解析音频父设备实例 ID" : componentError;
        interfaceCandidatesError = interfaceError;
    }

    std::uint64_t processCount = 0;
    const bool processCountReady = controlMappingOpen && control != nullptr &&
        control->ReadEndpointProcessCount(endpoint.id, &processCount);
    SystemGainEndpointMeasurement measurement;
    const bool measurementReady = controlMappingOpen && control != nullptr &&
        control->ReadEndpointMeasurement(endpoint.id, &measurement);

    std::ostringstream output;
    output << "{\"id\":" << JsonString(endpoint.id)
           << ",\"friendlyName\":" << JsonString(endpoint.friendlyName)
           << ",\"state\":\"" << EndpointState(endpoint.state) << '"'
           << ",\"defaultConsole\":" << JsonBool(endpoint.defaultConsole)
           << ",\"defaultCommunications\":"
           << JsonBool(endpoint.defaultCommunications)
           << ",\"sessions\":{\"readable\":" << JsonBool(sessionsReady)
           << ",\"toneProcessIds\":" << ProcessIdsJson(matchingTonePids);
    if (!sessionsReady) output << ",\"error\":" << JsonString(sessionError);
    output << "},\"endpointFx\":{\"readable\":"
           << JsonBool(endpointFxReady);
    if (endpointFxReady) {
        output << ",\"keyExists\":" << JsonBool(endpointFx.keyExists)
               << ",\"productApoClsidPresent\":"
               << JsonBool(RegistryValuesContainText(endpointFx.values,
                    L"{5942E524-E2ED-4EAB-A5B7-9B2587240838}"))
               << ",\"values\":" << RegistryValuesJson(endpointFx.values);
    } else {
        output << ",\"error\":" << JsonString(endpointFxError);
    }
    output << "},\"audioParent\":{\"readable\":"
           << JsonBool(componentReady);
    if (componentReady) {
        output << ",\"instanceId\":" << JsonString(component.audioParentInstanceId)
               << ",\"friendlyName\":" << JsonString(component.audioParentFriendlyName)
               << ",\"driverProvider\":" << JsonString(component.audioParentDriverProvider)
               << ",\"driverVersion\":" << JsonString(component.audioParentDriverVersion)
               << ",\"publishedInfPath\":" << JsonString(component.audioParentPublishedInfPath)
               << ",\"started\":" << JsonBool(component.audioParentStarted);
    } else {
        output << ",\"error\":" << JsonString(componentError);
    }
    output << "},\"apoComponents\":{\"readable\":"
           << JsonBool(componentReady);
    if (componentReady) {
        output << ",\"devices\":[";
        for (std::size_t index = 0; index < component.components.size(); ++index) {
            if (index != 0) output << ',';
            const auto& device = component.components[index];
            output << "{\"instanceId\":" << JsonString(device.instanceId)
                   << ",\"parentInstanceId\":" << JsonString(device.parentInstanceId)
                   << ",\"hardwareId\":" << JsonString(device.hardwareId)
                   << ",\"deviceClass\":" << JsonString(device.deviceClass)
                   << ",\"publishedInfPath\":" << JsonString(device.publishedInfPath)
                   << ",\"driverProvider\":" << JsonString(device.driverProvider)
                   << ",\"driverVersion\":" << JsonString(device.driverVersion)
                   << ",\"parentMatchesEndpointPath\":"
                   << JsonBool(device.parentMatchesEndpointPath)
                   << ",\"present\":" << JsonBool(device.present)
                   << ",\"started\":" << JsonBool(device.started) << '}';
        }
        output << ']';
    } else {
        output << ",\"error\":" << JsonString(componentError);
    }
    output << "},\"audioInterface\":{\"readable\":"
           << JsonBool(interfaceReady)
           << ",\"topologyMappingResolved\":"
           << JsonBool(!interfaceId.empty());
    if (interfaceReady) {
        output << ",\"id\":" << JsonString(interfaceId)
               << ",\"pinCategoryGuid\":" << JsonString(pinCategory)
               << ",\"fxKeyExists\":" << JsonBool(interfaceFxKeyExists)
               << ",\"fxNodes\":" << FxNodesJson(interfaceFxNodes);
    } else {
        output << ",\"error\":" << JsonString(interfaceError);
        if (!interfaceId.empty()) {
            output << ",\"resolvedId\":" << JsonString(interfaceId)
                   << ",\"pinCategoryGuid\":" << JsonString(pinCategory);
        }
    }
    output << ",\"topologyConnectedDeviceIds\":[";
    for (std::size_t index = 0; index < topologyConnectedDeviceIds.size(); ++index) {
        if (index != 0) output << ',';
        output << JsonString(topologyConnectedDeviceIds[index]);
    }
    output << "],\"parentCandidatesReadable\":"
           << JsonBool(interfaceCandidatesReady)
           << ",\"parentCandidates\":"
           << FxCandidatesJson(interfaceCandidates,
                interfaceId.empty() ? std::wstring_view{} : std::wstring_view(interfaceId));
    if (!interfaceCandidatesReady) {
        output << ",\"parentCandidatesError\":"
               << JsonString(interfaceCandidatesError);
    }
    output << "},\"controlMapping\":{\"opened\":"
           << JsonBool(controlMappingOpen)
           << ",\"errorCode\":" << controlErrorCode;
    if (!controlError.empty()) output << ",\"error\":" << JsonString(controlError);
    output << ",\"endpointProcessCountReadable\":"
           << JsonBool(processCountReady);
    if (processCountReady) output << ",\"endpointProcessCount\":" << processCount;
    output << ",\"measurementReadable\":" << JsonBool(measurementReady);
    if (measurementReady) {
        output << ",\"measurementSequence\":" << measurement.sequence
               << ",\"hasSample\":" << JsonBool(measurement.hasSample)
               << ",\"silent\":" << JsonBool(measurement.silent)
               << ",\"rmsWindowValid\":" << JsonBool(measurement.rmsWindowValid)
               << ",\"rmsDbfs\":" << measurement.rmsDbfs
               << ",\"momentaryLufsValid\":"
               << JsonBool(measurement.momentaryLufsValid)
               << ",\"momentaryLufs\":" << measurement.momentaryLufs;
    }
    output << "}}";
    return output.str();
}

int ExportDiagnostic(const std::filesystem::path& outputPath,
    const std::filesystem::path& installDirectory) {
    const auto settingsPath = installDirectory / L"MeetingAudioNormalizer.settings";
    meeting_audio::Preset settings;
    std::wstring settingsError;
    const bool settingsReady = std::filesystem::exists(settingsPath) &&
        meeting_audio::LoadPreset(settingsPath.wstring(), &settings, &settingsError);
    if (!settingsReady && settingsError.empty()) {
        settingsError = L"程序目录中没有 MeetingAudioNormalizer.settings";
    }

    const auto toneProcessIds = FindToneProcessIds();
    std::vector<DWORD> audioDgProcessIds;
    DWORD audioDgEnumerationError = ERROR_SUCCESS;
    const bool audioDgProcessesReady = FindAudioDgProcessIds(
        &audioDgProcessIds, &audioDgEnumerationError);
    const auto audioDgProcesses = CaptureAudioDgModules(audioDgProcessIds);
    SystemGainControl control;
    std::wstring controlError;
    DWORD controlErrorCode = ERROR_SUCCESS;
    const bool controlMappingOpen = control.Open(
        SystemGainControl::kDefaultMappingName, false, &controlError,
        &controlErrorCode);

    std::vector<AudioEndpointInfo> endpoints;
    std::wstring endpointError;
    if (!meeting_audio::EnumerateAudioEndpoints(&endpoints, &endpointError)) {
        std::wcerr << L"Audio endpoint inventory failed: " << endpointError << L'\n';
        return 1;
    }

    std::vector<std::string> endpointReports;
    std::vector<std::wstring> toneEndpointIds;
    for (const auto& endpoint : endpoints) {
        if (endpoint.direction != meeting_audio::AudioEndpointDirection::Playback) {
            continue;
        }
        if ((endpoint.state & DEVICE_STATE_ACTIVE) == 0) continue;
        std::wstring sessionError;
        meeting_audio::SessionManager sessions;
        if (sessions.RefreshForEndpoint(endpoint.id, &sessionError)) {
            const bool hasToneSession = std::any_of(
                sessions.sessions().begin(), sessions.sessions().end(),
                [&toneProcessIds](const AudioSessionInfo& session) {
                    return std::find(toneProcessIds.begin(), toneProcessIds.end(),
                        session.processId) != toneProcessIds.end() &&
                        session.state == AudioSessionStateActive;
                });
            if (hasToneSession) toneEndpointIds.push_back(endpoint.id);
        }
        endpointReports.push_back(EndpointJson(endpoint, toneProcessIds,
            &control, controlMappingOpen, controlErrorCode, controlError));
    }

    std::filesystem::path managerPath = installDirectory /
        L"meeting_normalizer_apo_manager.exe";
    std::wstring managerHash;
    std::wstring managerHashError;
    const bool managerHashReady = meeting_audio::ReadApoDriverFileSha256(
        managerPath, &managerHash, &managerHashError);
    std::vector<std::string> packageReports;
    const auto packageRoot = installDirectory / L"apo-packages";
    std::error_code directoryError;
    if (std::filesystem::exists(packageRoot, directoryError) && !directoryError) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 packageRoot, directoryError)) {
            if (directoryError) break;
            if (!entry.is_regular_file(directoryError) || directoryError) continue;
            std::wstring hash;
            std::wstring hashError;
            const bool hashed = meeting_audio::ReadApoDriverFileSha256(
                entry.path(), &hash, &hashError);
            packageReports.push_back("{\"path\":" + JsonString(entry.path().wstring()) +
                ",\"readable\":" + JsonBool(hashed) +
                (hashed ? ",\"sha256\":" + JsonString(hash)
                        : ",\"error\":" + JsonString(hashError)) + '}');
        }
    }

    const AudioEndpointInfo* defaultConsole = nullptr;
    for (const auto& endpoint : endpoints) {
        if (endpoint.direction == meeting_audio::AudioEndpointDirection::Playback &&
            endpoint.defaultConsole) {
            defaultConsole = &endpoint;
            break;
        }
    }
    std::wstring diagnosticEndpointId;
    if (toneEndpointIds.size() == 1) {
        diagnosticEndpointId = toneEndpointIds.front();
    } else if (defaultConsole != nullptr) {
        diagnosticEndpointId = defaultConsole->id;
    } else if (settingsReady && !settings.outputEndpointId.empty()) {
        diagnosticEndpointId = settings.outputEndpointId;
    }

    std::string consistency = "unavailable";
    if (!toneProcessIds.empty() && toneEndpointIds.empty()) {
        consistency = "tone_process_has_no_active_render_session";
    } else if (toneEndpointIds.size() > 1) {
        consistency = "multiple_tone_endpoints";
    } else if (toneEndpointIds.size() == 1 && settingsReady) {
        const bool guiMatches = SameId(settings.outputEndpointId,
            toneEndpointIds.front());
        const bool apoSelected = std::any_of(
            settings.apoSelectedRenderEndpointIds.begin(),
            settings.apoSelectedRenderEndpointIds.end(),
            [&toneEndpointIds](const std::wstring& endpointId) {
                return SameId(endpointId, toneEndpointIds.front());
            });
        consistency = guiMatches && apoSelected ? "test_target_match"
                                                : "test_target_mismatch";
    } else if (toneProcessIds.empty()) {
        if (settingsReady && defaultConsole != nullptr) {
            const bool guiMatchesDefault = SameId(settings.outputEndpointId,
                defaultConsole->id);
            const bool apoSelectedDefault = std::any_of(
                settings.apoSelectedRenderEndpointIds.begin(),
                settings.apoSelectedRenderEndpointIds.end(),
                [defaultConsole](const std::wstring& endpointId) {
                    return SameId(endpointId, defaultConsole->id);
                });
            consistency = guiMatchesDefault && apoSelectedDefault
                ? "no_active_test_tone_settings_match_default"
                : "no_active_test_tone_settings_mismatch";
        } else {
            consistency = "no_active_test_tone";
        }
    }

    std::vector<std::string> packageArray = std::move(packageReports);
    std::ostringstream output;
    output << "{\"schemaVersion\":1,\"generatedUtc\":\"" << UtcNow()
           << "\",\"installDirectory\":" << JsonString(installDirectory.wstring())
           << ",\"manager\":{\"path\":" << JsonString(managerPath.wstring())
           << ",\"readable\":" << JsonBool(managerHashReady);
    if (managerHashReady) output << ",\"sha256\":" << JsonString(managerHash);
    else output << ",\"error\":" << JsonString(managerHashError);
    output << "},\"packages\":[";
    for (std::size_t index = 0; index < packageArray.size(); ++index) {
        if (index != 0) output << ',';
        output << packageArray[index];
    }
    output << "],\"settings\":{\"path\":" << JsonString(settingsPath.wstring())
           << ",\"readable\":" << JsonBool(settingsReady);
    if (settingsReady) {
        output << ",\"outputEndpointId\":" << JsonString(settings.outputEndpointId)
               << ",\"apoCompensationEnabled\":" << JsonBool(settings.apoCompensationEnabled)
               << ",\"maxApoGainDb\":" << settings.maxApoGainDb
               << ",\"apoSelectedRenderEndpointIds\":[";
        for (std::size_t index = 0; index < settings.apoSelectedRenderEndpointIds.size(); ++index) {
            if (index != 0) output << ',';
            output << JsonString(settings.apoSelectedRenderEndpointIds[index]);
        }
        output << ']';
    } else {
        output << ",\"error\":" << JsonString(settingsError);
    }
    output << "},\"audioDgInventory\":{\"readable\":"
           << JsonBool(audioDgProcessesReady)
           << ",\"errorCode\":" << audioDgEnumerationError
           << ",\"processes\":"
           << AudioDgProcessesJson(audioDgProcesses)
           << "},\"toneProcessIds\":" << ProcessIdsJson(toneProcessIds)
           << ",\"toneEndpointIds\":[";
    for (std::size_t index = 0; index < toneEndpointIds.size(); ++index) {
        if (index != 0) output << ',';
        output << JsonString(toneEndpointIds[index]);
    }
    output << "],\"defaultConsoleEndpointId\":"
           << (defaultConsole == nullptr ? "null" : JsonString(defaultConsole->id))
           << ",\"diagnosticEndpointId\":"
           << (diagnosticEndpointId.empty() ? "null" : JsonString(diagnosticEndpointId))
           << ",\"endpointConsistency\":\"" << consistency
           << "\",\"controlMapping\":{\"opened\":" << JsonBool(controlMappingOpen)
           << ",\"errorCode\":" << controlErrorCode;
    if (!controlMappingOpen) output << ",\"error\":" << JsonString(controlError);
    output << "},\"endpoints\":[";
    for (std::size_t index = 0; index < endpointReports.size(); ++index) {
        if (index != 0) output << ',';
        output << endpointReports[index];
    }
    output << "],\"installTransaction\":"
           << (diagnosticEndpointId.empty()
                   ? "{\"readable\":false,\"error\":\"no diagnostic endpoint resolved\"}"
                   : ReadTransactionJson(diagnosticEndpointId))
           << "}\n";

    const std::string json = output.str();
    std::ofstream report(outputPath, std::ios::binary | std::ios::trunc);
    if (!report || !report.write(json.data(),
            static_cast<std::streamsize>(json.size()))) {
        std::wcerr << L"Unable to write diagnostic report: "
                   << outputPath.wstring() << L'\n';
        return 1;
    }
    std::wcout << L"Wrote private APO runtime diagnostic: "
               << outputPath.wstring() << L'\n';
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc < 2 || argc > 3 || _wcsicmp(argv[1], L"--help") == 0 ||
        _wcsicmp(argv[1], L"-h") == 0) {
        std::wcout << L"Usage: meeting_apo_runtime_diagnostic.exe <report.json> [install-directory]\n"
            << L"Collects read-only APO endpoint, interface FX, control-channel, package, and transaction evidence.\n";
        return argc == 2 ? 0 : 2;
    }
    ScopedRuntime runtime;
    const HRESULT initialized = runtime.Initialize();
    if (FAILED(initialized)) {
        std::wcerr << L"COM initialization failed: 0x"
                   << std::hex << static_cast<unsigned long>(initialized) << L'\n';
        return 1;
    }
    const std::filesystem::path installDirectory = argc == 3
        ? std::filesystem::path(argv[2]) : ModuleDirectory();
    if (installDirectory.empty()) {
        std::wcerr << L"Unable to resolve the install directory.\n";
        return 1;
    }
    return ExportDiagnostic(std::filesystem::path(argv[1]), installDirectory);
}
