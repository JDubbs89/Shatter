#pragma once

#include <spa/utils/json.h>

#include <string>
#include <string_view>

namespace shatter::backend {

// WirePlumber publishes the effective sink separately from the configured
// preference. Only the effective sink reflects fallback after a disconnection.
inline std::string default_sink_name(std::string_view json)
{
    if (json.empty()) return {};
    spa_json root{}, object{};
    spa_json_init(&root, json.data(), json.size());
    if (spa_json_enter_object(&root, &object) <= 0) return {};
    char key[128];
    const char* value = nullptr;
    while (spa_json_get_string(&object, key, sizeof(key)) > 0) {
        const int size = spa_json_next(&object, &value);
        if (size <= 0) break;
        if (std::string_view(key) != "name") continue;
        if (!spa_json_is_string(value, size)) break;
        std::string name(size + 1, '\0');
        if (spa_json_parse_stringn(value, size, name.data(), size + 1) < 0) break;
        name.resize(name.find('\0'));
        if (name.starts_with("shatter.stream.")) break;
        return name;
    }
    return {};
}

} // namespace shatter::backend
