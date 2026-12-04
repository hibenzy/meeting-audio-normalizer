#pragma once

#include <Windows.h>

#include <chrono>
#include <cstdint>
#include <string>

namespace meeting_audio {

struct SystemGainSnapshot {
    bool enabled = false;
    float targetGainDb = 0.0f;
    float appliedGainDb = 0.0f;
    float inputPeak = 0.0f;
    float outputPeak = 0.0f;
    bool peakLimited = false;
    bool controlTimedOut = false;
    std::uint64_t apoProcessCount = 0;
};

struct SystemGainEndpointMeasurement {
    float rmsDbfs = -96.0f;
    float momentaryLufs = -96.0f;
    std::uint32_t frames = 0;
    std::uint64_t sequence = 0;
    bool hasSample = false;
    bool silent = true;
    bool rmsWindowValid = false;
    bool momentaryLufsValid = false;
};

class SystemGainCallbackWatchdog {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto kFreshnessTimeout = std::chrono::milliseconds(1500);

    void Reset(std::uint64_t baselineCount = 0) noexcept {
        lastCount_ = baselineCount;
        lastObservedAt_ = {};
        observed_ = false;
    }

    bool Observe(std::uint64_t count, Clock::time_point now) noexcept {
        if (count <= lastCount_) {
            return false;
        }
        lastCount_ = count;
        lastObservedAt_ = now;
        observed_ = true;
        return true;
    }

    bool HasObserved() const noexcept { return observed_; }

    bool IsFresh(Clock::time_point now) const noexcept {
        return observed_ && now >= lastObservedAt_ &&
            now - lastObservedAt_ <= kFreshnessTimeout;
    }

private:
    std::uint64_t lastCount_ = 0;
    Clock::time_point lastObservedAt_{};
    bool observed_ = false;
};

// Small process-shared control block. APOProcess only performs bounded
// Interlocked reads/writes; mapping and initialization happen off the RT path.
class SystemGainControl {
public:
    static constexpr wchar_t kDefaultMappingName[] =
        // AudioDG and the interactive GUI can run in different Windows sessions.
        L"Global\\MeetingAudioNormalizer.SystemGain.v9";
    static constexpr std::uint32_t kEndpointSlotCount = 64;
    static constexpr std::uint32_t kInvalidEndpointSlot = 0xffffffffu;

    SystemGainControl() = default;
    ~SystemGainControl();

    SystemGainControl(const SystemGainControl&) = delete;
    SystemGainControl& operator=(const SystemGainControl&) = delete;

    bool Open(const std::wstring& mappingName, bool createIfMissing,
              std::wstring* errorMessage = nullptr,
              DWORD* win32Error = nullptr);
    bool AcquireEndpointControl(const std::wstring& endpointId,
                                std::wstring* errorMessage = nullptr,
                                DWORD* win32Error = nullptr) noexcept;
    void ReleaseEndpointControl() noexcept;
    bool ReadEndpointControl(std::uint32_t endpointSlot,
                             SystemGainSnapshot* snapshot) const noexcept;
    void PublishEndpoint(std::uint32_t endpointSlot, float appliedGainDb,
                         float inputPeak, float outputPeak,
                         bool peakLimited) noexcept;
    void Close() noexcept;

    bool SetEnabled(bool enabled) noexcept;
    bool Heartbeat() noexcept;
    bool RefreshEnabledLease() noexcept;
    bool SetTargetGainDb(float gainDb) noexcept;
    bool Read(SystemGainSnapshot* snapshot) const noexcept;
    bool RegisterApoEndpoint(const std::wstring& endpointId,
                             std::uint32_t* slot) noexcept;
    bool ReadEndpointProcessCount(const std::wstring& endpointId,
                                  std::uint64_t* count) const noexcept;
    bool ReadEndpointMeasurement(
        const std::wstring& endpointId,
        SystemGainEndpointMeasurement* measurement) const noexcept;
    void ReportProcess(std::uint32_t endpointSlot) noexcept;
    void PublishEndpointMeasurement(
        std::uint32_t endpointSlot,
        const SystemGainEndpointMeasurement& measurement) noexcept;
    void Publish(float appliedGainDb, float inputPeak, float outputPeak,
                 bool peakLimited) noexcept;

private:
    struct SharedState;

    bool RefreshEndpointControlLease() noexcept;
    bool SetEndpointEnabled(bool enabled) noexcept;
    bool SetEndpointTargetGainDb(float gainDb) noexcept;

    HANDLE mappingHandle_ = nullptr;
    SharedState* sharedState_ = nullptr;
    std::uint32_t endpointControlSlot_ = kInvalidEndpointSlot;
    std::uint64_t endpointControlToken_ = 0;
    std::uint64_t endpointControlGeneration_ = 0;
};

}  // namespace meeting_audio
