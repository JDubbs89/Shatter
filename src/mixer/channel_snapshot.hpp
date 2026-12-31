#pragma once

#include "mixer/meter/meter_bus.hpp"

#include <string>
#include <vector>

namespace shatter::mixer {

// Copied on the control thread. Clients never retain a mixer slot or native handle.
struct ChannelSnapshot {
    std::string scope;
    std::string id;
    std::string name;
    float gain;
    bool muted;
    meter::Reading level;
    std::string link_kind{};
};

// Direct edges only. A stream's parent app may independently feed an output.
struct RouteNode {
    std::string scope, id, name;
    std::string kind; // output type, device type or input scope
    std::string parent;
    std::vector<std::string> targets;
    std::vector<float> send_db{}; // parallel to targets for direct sends only
};

using RoutingSnapshot = std::vector<RouteNode>;

} // namespace shatter::mixer
