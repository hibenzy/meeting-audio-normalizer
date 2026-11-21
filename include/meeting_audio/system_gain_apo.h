#pragma once

#include <Windows.h>

namespace meeting_audio {

inline constexpr CLSID CLSID_SystemGainApo = {
    0x7bfb47e5, 0x40c2, 0x4798,
    {0x9d, 0xb5, 0xa8, 0xca, 0xb8, 0xbd, 0x74, 0x6b}};

// Componentized APOs registered in a device-relative HKR store require a
// distinct CLSID from the legacy machine-wide COM registration.
inline constexpr CLSID CLSID_SystemGainApoComponentized = {
    0x5942e524, 0xe2ed, 0x4eab,
    {0xa5, 0xb7, 0x9b, 0x25, 0x87, 0x24, 0x08, 0x38}};

}  // namespace meeting_audio
