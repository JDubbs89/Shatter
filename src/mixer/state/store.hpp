#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <cstddef>

namespace shatter::mixer::state {

using SendGains = std::map<std::string, float>; // dB by output identity

struct AppSetting {
    std::string identity;
    std::string name;
    float gain_db = 0.0F;
    bool muted = false;
    std::vector<std::string> output_identities;
    bool has_output_sends = false;
    SendGains send_db{};
};

struct StreamSetting {
    std::string app_identity;
    std::string original_name;
    std::string name;
    float gain_db = 0.0F;
    bool muted = false;
    std::vector<std::string> output_identities;
    bool has_output_sends = false;
    SendGains send_db{};
};

struct DeviceBinding {
    std::string identity;
    std::string name;
};

struct OutputSetting {
    std::size_t slot = 0;
    std::string identity;
    std::string name;
    std::vector<DeviceBinding> devices;
    float gain_db = 0.0F;
    bool muted = false;
    bool capture_source = false;
};

struct CaptureSetting {
    std::string identity;
    std::string name;
    float gain_db = 0.0F;
    bool muted = false;
    std::vector<std::string> output_identities;
    SendGains send_db{};
};

struct Show {
    std::vector<AppSetting> apps;
    std::vector<StreamSetting> streams;
    std::vector<OutputSetting> outputs;
    std::vector<CaptureSetting> captures;
    std::vector<std::string> capture_output_identities;
    bool has_capture_sends = false;
    std::string capture_source_identity;
    float capture_gain_db = 0.0F;
    bool capture_muted = false;
};

class Store {
public:
    Store() = default;
    explicit Store(std::filesystem::path directory);

    bool load(std::string_view name, Show& show, std::string& error) const;
    bool save(std::string_view name, const Show& show, std::string& error) const;
    bool has_show(std::string_view name) const;
    bool default_show(std::string& name, std::string& error) const;
    bool set_default_show(std::string_view name, std::string& error) const;
    std::filesystem::path directory() const { return default_show_path().parent_path(); }

private:
    std::filesystem::path config_path(std::string_view name) const;
    std::filesystem::path default_show_path() const;

    std::filesystem::path directory_;
};

} // namespace shatter::mixer::state
