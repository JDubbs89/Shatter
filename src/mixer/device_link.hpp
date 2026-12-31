#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace shatter::mixer {

struct DeviceLink {
    enum class Action { list, browse, receive, send, peer, stop, channels, share, edit,
                        saved, open, forget, overview };
    Action action = Action::list;
    std::string name;
    std::string offer, code;
    bool encrypted = false;
    std::string source, access;
};

// A local key survives reconnects, IP address changes and user-facing renames.
// Keep it safe for unquoted PipeWire and PulseAudio property lists.
inline constexpr std::string_view link_prefix = "org.shatter.link.";

inline bool valid_link_key(std::string_view key)
{
    if (key.empty() || key.size() > 15) return false;
    for (char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') continue;
        return false;
    }
    return key.front() != '-';
}

inline std::string_view device_link_key(std::string_view app_id, std::string_view node_name)
{
    for (auto field : {app_id, node_name}) {
        if (!field.starts_with(link_prefix)) continue;
        field.remove_prefix(link_prefix.size());
        if (valid_link_key(field)) return field;
    }
    return {};
}

} // namespace shatter::mixer
