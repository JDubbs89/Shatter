#include "backend/pipewire/pipewire_backend.hpp"
#include "mixer/identifiers.hpp"

#include <algorithm>
#include <utility>

namespace shatter::backend {

mixer::RoutingSnapshot PipeWireBackend::routing_snapshot()
{
    std::lock_guard lock(nodes_mutex_);
    auto rows = channel_controls().routing_snapshot_locked();
    mixer::RoutingSnapshot devices;
    for (const auto& [id, node] : nodes_) {
        if (!is_output_destination(node) || node.application == "Shatter") continue;
        const bool app = node.media_class == "Stream/Input/Audio" && !node.link_destination();
        const auto prefix = app && !node.application.empty() ? node.application + " / " : "";
        const auto name = node.link_destination() ? node.name.substr(5) : prefix + output_destination_name(node);
        devices.push_back({"device", output_destination_selector(node), name,
                           node.link_destination() ? (node.link_peer ? "peer link" : "device link") : app ? "app input" : "device", {}, {}});
    }
    for (auto& row : rows) {
        if (row.scope != "output") continue;
        const auto it = std::find_if(output_channels_.begin(), output_channels_.end(),
            [&](const auto& output) { return output.in_use && output.identity == row.id; });
        if (it == output_channels_.end() || it->capture_source) continue;
        const bool follows_default = it == output_channels_.begin();
        const auto count = follows_default ? it->sink_count : it->assigned_sink_count;
        for (std::size_t i = 0; i < count; ++i) {
            const auto id = follows_default ? it->sink_node_ids[i] : it->assigned_sink_node_ids[i];
            if (auto node = nodes_.find(id); node != nodes_.end()) {
                row.targets.push_back(output_destination_selector(node->second));
            } else if (!follows_default) {
                const auto key = row.id + ".missing." + std::to_string(i);
                devices.push_back({"device", key, it->assigned_sink_names[i], "offline", {}, {}});
                row.targets.push_back(key);
            }
        }
    }
    std::sort(devices.begin(), devices.end(), [](const auto& a, const auto& b) {
        return a.name == b.name ? a.id < b.id : a.name < b.name;
    });
    rows.insert(rows.end(), devices.begin(), devices.end());
    return rows;
}

bool PipeWireBackend::enumerate_endpoints(std::vector<Endpoint>& endpoints, std::string& error) const
{
    std::lock_guard lock(nodes_mutex_);
    if (main_loop_ == nullptr) {
        error = "PipeWire engine is not running";
        return false;
    }
    std::vector<Endpoint> result;
    for (const auto& [id, node] : nodes_) {
        if (node.application == "Shatter") continue;
        Endpoint endpoint;
        endpoint.name = node.description.empty() ? node.name : node.description;
        if (node.media_class == "Audio/Sink" || node.link_destination()) {
            endpoint.kind = EndpointKind::playback_device;
            endpoint.id = output_destination_selector(node);
            endpoint.identity = output_destination_identity(node);
        } else if (node.media_class == "Audio/Source") {
            endpoint.kind = EndpointKind::capture_device;
            endpoint.identity = mixer::stable_device_identity(node.device_identity, capture_source_name(node));
            endpoint.id = mixer::make_stable_selector_id("source", endpoint.identity);
        } else if (node.media_class == "Stream/Input/Audio") {
            endpoint.kind = EndpointKind::application_capture;
            endpoint.id = output_destination_selector(node);
            endpoint.identity = output_destination_identity(node);
        } else if (node.media_class == "Stream/Output/Audio") {
            endpoint.kind = EndpointKind::playback_stream;
            const auto stream = stream_by_node_.find(id);
            if (stream == stream_by_node_.end()) continue;
            endpoint.id = playback_streams_[stream->second].selector_id;
            endpoint.identity = node.name;
        } else continue;
        result.push_back(std::move(endpoint));
    }
    std::sort(result.begin(), result.end(), [](const Endpoint& left, const Endpoint& right) {
        return left.id < right.id;
    });
    endpoints = std::move(result);
    error.clear();
    return true;
}

} // namespace shatter::backend
