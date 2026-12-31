#pragma once

#include "mixer/channel_snapshot.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace shatter::control {

std::string link_badge(std::string_view kind, std::string_view scope);

struct RouteItem {
    std::string scope, id, name;
    std::string label, detail, command;
    std::string send_selector{}, level{};
    std::string section{};
};

// Both ends of a send edit the same edge. The UI keeps selectors, not backend
// slot numbers, across refreshes and addresses the exact item shown on screen.
struct RoutePanel {
    std::string focus_scope, focus_id, title;
    std::vector<RouteItem> items;
    int selected = 0;
    int top = 0;
    bool editing() const { return !focus_id.empty(); }
    bool update(const std::string& reply, int tab);
    void open(std::string scope, std::string id);
    void close();
};

} // namespace shatter::control
