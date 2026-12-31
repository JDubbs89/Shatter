#include "backend/pipewire/default_sink.hpp"
#include "backend/pipewire/device_identity.hpp"
#include "backend/pipewire/pipewire_backend.hpp"
#include "mixer/identifiers.hpp"

#include <pipewire/keys.h>
#include <pipewire/port.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <thread>
#include <utility>

namespace shatter::backend {
namespace {
constexpr char kSpeakerStreamName[] = "shatter.speakers";
}

void PipeWireBackend::release_metadata()
{
    if (!default_metadata_) return;
    spa_hook_remove(&metadata_listener_);
    pw_proxy_destroy(reinterpret_cast<pw_proxy*>(default_metadata_));
    default_metadata_ = nullptr;
    metadata_id_ = PW_ID_ANY;
    default_sink_name_.clear();
    speaker_target_.clear();
}

// Some desktop switchers move existing playback streams as well as setting
// the default. Repair only links that bypass a Shatter ingress or a pinned
// primary. Explicit secondary links to this same device are intentional.
void PipeWireBackend::check_default_link_locked(const LinkInfo& link)
{
    if (!default_metadata_ || default_sink_name_.empty() ||
        link.output_node == output_channels_[0].node_id) return;
    const auto target = nodes_.find(link.input_node);
    if (target == nodes_.end() || target->second.name != default_sink_name_) return;
    if (auto* stream = find_stream_locked(link.output_node)) {
        assign_stream_target(*stream);
        return;
    }
    for (const auto& output : output_channels_) {
        if (!output.in_use || output.capture_source || output.node_id != link.output_node) continue;
        const auto end = output.assigned_sink_node_ids.begin() + output.assigned_sink_count;
        if (std::find(output.assigned_sink_node_ids.begin(), end, link.input_node) != end) return;
        if (const auto* primary = primary_sink_locked(output))
            pw_metadata_set_property(default_metadata_, output.node_id, "target.object",
                                     "Spa:String", primary->name.c_str());
        return;
    }
}

void PipeWireBackend::follow_default_sink_locked()
{
    const auto& speakers = output_channels_[0];
    if (!default_metadata_ || speakers.node_id == PW_ID_ANY || default_sink_name_.empty() ||
        speaker_target_ == default_sink_name_) return;
    // Metadata, the output stream and the device may arrive in any order.
    for (const auto& [id, node] : nodes_) {
        if (node.media_class != "Audio/Sink" || node.name != default_sink_name_ ||
            !is_output_destination(node)) continue;
        if (pw_metadata_set_property(default_metadata_, speakers.node_id, "target.object",
                                     "Spa:String", node.name.c_str()) >= 0) {
            speaker_target_ = node.name;
            for (const auto& [link_id, link] : links_) check_default_link_locked(link);
        }
        break;
    }
}

int PipeWireBackend::on_metadata_property(void* data, std::uint32_t subject, const char* key,
                                         const char*, const char* value)
{
    auto& backend = *static_cast<PipeWireBackend*>(data);
    if (subject != PW_ID_CORE || (key && std::strcmp(key, "default.audio.sink") != 0)) return 0;
    std::lock_guard lock(backend.nodes_mutex_);
    backend.default_sink_name_ = key && value ? default_sink_name(value) : std::string{};
    if (backend.default_sink_name_.empty()) {
        // Release a stale target when there is temporarily no default.
        if (!backend.speaker_target_.empty() && backend.output_channels_[0].node_id != PW_ID_ANY)
            pw_metadata_set_property(backend.default_metadata_, backend.output_channels_[0].node_id,
                                     "target.object", nullptr, nullptr);
        backend.speaker_target_.clear();
    } else {
        backend.follow_default_sink_locked();
    }
    return 0;
}

void PipeWireBackend::on_global(void* data, std::uint32_t id, std::uint32_t,
                               const char* type, std::uint32_t version, const spa_dict* props)
{
    if (type == nullptr || props == nullptr) {
        return;
    }
    auto& backend = *static_cast<PipeWireBackend*>(data);

    if (std::strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
        const char* name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
        if (name != nullptr && std::strcmp(name, "default") == 0 && backend.default_metadata_ == nullptr) {
            backend.default_metadata_ = static_cast<pw_metadata*>(pw_registry_bind(
                backend.registry_, id, PW_TYPE_INTERFACE_Metadata,
                std::min<std::uint32_t>(version, PW_VERSION_METADATA), 0));
            if (backend.default_metadata_ != nullptr) {
                backend.metadata_id_ = id;
                backend.metadata_events_.version = PW_VERSION_METADATA_EVENTS;
                backend.metadata_events_.property = &PipeWireBackend::on_metadata_property;
                pw_metadata_add_listener(backend.default_metadata_, &backend.metadata_listener_,
                                         &backend.metadata_events_, &backend);
                std::lock_guard lock(backend.nodes_mutex_);
                for (std::size_t index = 0; index < backend.allocated_streams_.load(std::memory_order_acquire); ++index) {
                    auto& stream = backend.playback_streams_[index];
                    if (stream.active.load(std::memory_order_relaxed)) {
                        backend.assign_stream_target(stream);
                    }
                }
            }
        }
        return;
    }

    if (std::strcmp(type, PW_TYPE_INTERFACE_Link) == 0) {
        const char* output_text = spa_dict_lookup(props, PW_KEY_LINK_OUTPUT_NODE);
        const char* input_text = spa_dict_lookup(props, PW_KEY_LINK_INPUT_NODE);
        if (output_text == nullptr || input_text == nullptr) {
            return;
        }
        LinkInfo link;
        const auto output_parse = std::from_chars(output_text, output_text + std::strlen(output_text), link.output_node);
        const auto input_parse = std::from_chars(input_text, input_text + std::strlen(input_text), link.input_node);
        if (output_parse.ec != std::errc{} || input_parse.ec != std::errc{}) {
            return;
        }
        {
            std::lock_guard lock(backend.nodes_mutex_);
            backend.links_[id] = link;
            backend.check_default_link_locked(link);
            backend.refresh_output_link_locked();
            for (auto& output : backend.output_channels_)
                if (output.in_use && output.node_id == link.output_node)
                    backend.restore_output_routes_locked(output);
            backend.refresh_output_link_locked();
        }
        backend.state_changed_.notify_all();
        return;
    }

    if (std::strcmp(type, PW_TYPE_INTERFACE_Port) == 0) {
        const char* node_text = spa_dict_lookup(props, PW_KEY_NODE_ID);
        const char* port_text = spa_dict_lookup(props, PW_KEY_PORT_ID);
        const char* direction = spa_dict_lookup(props, PW_KEY_PORT_DIRECTION);
        if (node_text == nullptr || port_text == nullptr || direction == nullptr) return;
        PortInfo port;
        const auto node_parse = std::from_chars(node_text, node_text + std::strlen(node_text), port.node_id);
        const auto port_parse = std::from_chars(port_text, port_text + std::strlen(port_text), port.port_id);
        if (node_parse.ec != std::errc{} || port_parse.ec != std::errc{}) return;
        port.input = std::strcmp(direction, "in") == 0;
        if (const char* name = spa_dict_lookup(props, PW_KEY_PORT_NAME)) port.name = name;
        std::lock_guard lock(backend.nodes_mutex_);
        backend.ports_[id] = port;
        for (auto& output : backend.output_channels_)
            if (output.in_use && output.node_id == port.node_id) output.ports_configured = true;
        const auto sink = backend.nodes_.find(port.node_id);
        for (auto& output : backend.output_channels_)
            if (output.in_use && (output.node_id == port.node_id ||
                (sink != backend.nodes_.end() && PipeWireBackend::is_output_destination(sink->second))))
                backend.restore_output_routes_locked(output);
        backend.refresh_output_link_locked();
        return;
    }

    if (std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0) {
        return;
    }
    const char* media_class = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    if (media_class == nullptr) {
        return;
    }
    const std::string_view media_class_view(media_class);
    if (media_class_view != "Audio/Sink" && media_class_view != "Audio/Source" &&
        media_class_view != "Stream/Output/Audio" && media_class_view != "Stream/Input/Audio") {
        return;
    }

    NodeInfo node;
    node.node_id = id;
    node.media_class = media_class;
    if (const char* name = spa_dict_lookup(props, PW_KEY_NODE_NAME)) node.name = name;
    if (const char* description = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION)) node.description = description;
    if (const char* serial = spa_dict_lookup(props, PW_KEY_DEVICE_SERIAL)) node.device_identity = serial;
    if (node.device_identity.empty()) {
        if (const char* path = spa_dict_lookup(props, PW_KEY_OBJECT_PATH)) node.device_identity = path;
    }
    if (media_class_view == "Audio/Sink") {
        auto bluetooth = bluetooth_output_identity(node.name);
        if (!bluetooth.empty()) {
            node.legacy_device_identity = mixer::stable_device_identity(
                node.device_identity, output_destination_name(node));
            node.device_identity = std::move(bluetooth);
        }
    }
    if (const char* application = spa_dict_lookup(props, PW_KEY_APP_NAME)) node.application = application;
    if (const char* app_id = spa_dict_lookup(props, PW_KEY_APP_ID)) node.application_id = app_id;
    if (const char* binary = spa_dict_lookup(props, PW_KEY_APP_PROCESS_BINARY)) node.process_binary = binary;

    // Registry announcements may omit application.id or inherit our client
    // name. Resolve the module's node name against the active send first.
    if (media_class_view == "Stream/Input/Audio") {
        for (const auto& [key, session] : backend.device_links_) {
            if (session.link.action == mixer::DeviceLink::Action::receive) continue;
            if (node.name != "vban." + key && node.application_id != "org.shatter.send." + key) continue;
            node.link_peer = session.link.action == mixer::DeviceLink::Action::peer;
            node.application = "DeviceLink";
            node.name = "vban." + key;
            node.application_id = "org.shatter.send." + key;
            break;
        }
    }
    if (media_class_view == "Stream/Input/Audio" &&
        (node.application == "Shatter" || node.name == "shatter.capture.input")) return;

    if (media_class_view == "Stream/Output/Audio") {
        if (node.name == kSpeakerStreamName || (node.application == "Shatter" &&
            mixer::device_link_key(node.application_id,node.name).empty())) {
            return;
        }
        backend.handle_playback_node(id, std::move(node));
        return;
    }

    const bool is_capture_source = node.media_class == "Audio/Source" && node.application != "Shatter";
    NodeInfo capture_source = node;
    {
        std::lock_guard lock(backend.nodes_mutex_);
        backend.nodes_[id] = std::move(node);
        const auto added = backend.nodes_.find(id);
        if (added != backend.nodes_.end() && backend.is_output_destination(added->second)) {
            if (added->second.name == backend.default_sink_name_) backend.follow_default_sink_locked();
            for (auto& output : backend.output_channels_)
                if (output.in_use) backend.restore_output_routes_locked(output);
        }
        backend.refresh_output_link_locked();
    }
    if (is_capture_source) {
        std::string error;
        backend.add_capture_channel(capture_source, error);
    }
}

// The policy can reconfigure a node after Shatter linked it. That replaces the
// ports and drops the links. Hold the route until the new ports are announced.
void PipeWireBackend::release_port_links_locked(const PortInfo& port)
{
    for (auto it = managed_links_.begin(); it != managed_links_.end();) {
        if ((port.input ? it->sink_node : it->output_node) != port.node_id) { ++it; continue; }
        for (auto& output : output_channels_) {
            if (!output.in_use || output.node_id != it->output_node) continue;
            for (std::size_t i = 0; i < output.assigned_sink_count; ++i)
                if (output.assigned_sink_node_ids[i] == it->sink_node) output.assigned_sink_node_ids[i] = PW_ID_ANY;
        }
        if (it->proxy != nullptr) pw_proxy_destroy(it->proxy);
        it = managed_links_.erase(it);
    }
}

void PipeWireBackend::on_global_remove(void* data, std::uint32_t id)
{
    auto& backend = *static_cast<PipeWireBackend*>(data);
    PlaybackStream* removed = nullptr;
    CaptureChannel* removed_capture_source = nullptr;
    {
        std::lock_guard lock(backend.nodes_mutex_);
        if (id == backend.metadata_id_) backend.release_metadata();
        const auto removed_node = backend.nodes_.find(id);
        if (removed_node != backend.nodes_.end() && removed_node->second.name == backend.speaker_target_)
            backend.speaker_target_.clear();
        const bool destination_removed = removed_node != backend.nodes_.end() &&
            backend.is_output_destination(removed_node->second);
        if (destination_removed) {
            for (auto& output : backend.output_channels_) {
                if (!output.in_use) continue;
                for (std::size_t i = 0; i < output.assigned_sink_count; ++i)
                    if (output.assigned_sink_node_ids[i] == id) output.assigned_sink_node_ids[i] = PW_ID_ANY;
            }
        }
        if (const auto port = backend.ports_.find(id); port != backend.ports_.end())
            backend.release_port_links_locked(port->second);
        for (auto& channel : backend.capture_channels_) {
            if (!channel.in_use || channel.source_node_id != id) continue;
            channel.source_node_id = PW_ID_ANY;
            removed_capture_source = &channel;
        }
        const auto stream = backend.stream_by_node_.find(id);
        if (stream != backend.stream_by_node_.end()) {
            removed = &backend.playback_streams_[stream->second];
            const auto app_identity = backend.app_channels_[removed->channel_index].identity;
            auto& route = backend.playback_route_state_[backend.playback_route_key(app_identity, removed->original_name)];
            route = {
                removed->name,
                removed->target_gain.load(std::memory_order_relaxed),
                removed->muted.load(std::memory_order_relaxed),
                removed->output_mask.load(std::memory_order_relaxed)
            };
            for (std::size_t i = 0; i < removed->sends.size(); ++i)
                route.send_gains[i] = removed->sends[i].target.load();
            removed->active.store(false, std::memory_order_release);
            removed->in_use = false;
            removed->process_gate.close();
            removed->mixer_gate.close();
            backend.stream_by_node_.erase(stream);
        }
        backend.nodes_.erase(id);
        backend.links_.erase(id);
        backend.ports_.erase(id);
        for (auto it = backend.managed_links_.begin(); it != backend.managed_links_.end();) {
            if (it->output_node == id || it->sink_node == id) {
                if (it->proxy != nullptr) pw_proxy_destroy(it->proxy);
                it = backend.managed_links_.erase(it);
            }
            else ++it;
        }
        backend.refresh_output_link_locked();
        // A replacement profile can appear before the old node disappears.
        // Retry once the two profiles no longer have an ambiguous identity.
        if (destination_removed) {
            for (auto& output : backend.output_channels_)
                if (output.in_use) backend.restore_output_routes_locked(output);
        }
    }
    if (removed_capture_source != nullptr) backend.destroy_capture_channel(*removed_capture_source, false);
    if (removed != nullptr) {
        if (removed->sink != nullptr) {
            pw_stream_disconnect(removed->sink);
            removed->process_gate.wait_for_quiescence();
            pw_stream_destroy(removed->sink);
            removed->sink = nullptr;
        }
        removed->process_gate.wait_for_quiescence();
        removed->mixer_gate.wait_for_quiescence();
        for (auto& ring : removed->audio) ring.discard_all();
        for (auto& ring : removed->send_audio) ring.discard_all();
        std::lock_guard lock(backend.nodes_mutex_);
        removed->name.clear();
        removed->original_name.clear();
        removed->application.clear();
        removed->sink_name.clear();
        removed->node_id = PW_ID_ANY;
        removed->in_use = false;
        removed->process_gate.reopen();
        removed->mixer_gate.reopen();
    }
    backend.state_changed_.notify_all();
}

} // namespace shatter::backend
