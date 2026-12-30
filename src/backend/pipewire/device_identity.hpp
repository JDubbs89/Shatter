#pragma once

#include <string>
#include <string_view>

namespace shatter::backend {

// BlueZ playback node names include the device address followed by a profile
// or instance suffix. Only collapse a complete address, never a display name.
inline std::string bluetooth_output_identity(std::string_view name)
{
    constexpr std::string_view prefix = "bluez_output.";
    if (!name.starts_with(prefix)) return {};
    name.remove_prefix(prefix.size());
    if (name.size() < 17 || (name.size() > 17 && name[17] != '.')) return {};
    std::string identity = "bluez:";
    for (std::size_t i = 0; i < 17; ++i) {
        char c = name[i];
        if (i % 3 == 2) {
            if (c != '_' && c != ':') return {};
            c = ':';
        } else {
            if (c >= 'a' && c <= 'f') c -= 'a' - 'A';
            if (!(c >= 'A' && c <= 'F') && !(c >= '0' && c <= '9')) return {};
        }
        identity += c;
    }
    return identity;
}

} // namespace shatter::backend
