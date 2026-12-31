#include "backend/pipewire/pipewire_backend.hpp"
#include "mixer/device_link.hpp"

#include <pipewire/keys.h>
#include <pipewire/stream.h>
#include <spa/param/audio/raw-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/param/format.h>
#include <spa/param/port-config.h>

#include <array>
#include <cmath>
#include <utility>

namespace shatter::backend {
namespace {
constexpr std::uint32_t kSampleRate = 48000;
constexpr std::uint32_t kChannels = 2;

spa_pod* build_stereo_format(spa_pod_builder* builder)
{
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32;
    info.rate = kSampleRate;
    info.channels = kChannels;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    return spa_format_audio_raw_build(builder, SPA_PARAM_EnumFormat, &info);
}
}

void PipeWireBackend::handle_playback_node(std::uint32_t node_id, NodeInfo node)
{
    PlaybackStream* stream = nullptr;
    {
        std::lock_guard lock(nodes_mutex_);
        if (stream_by_node_.contains(node_id)) {
            return;
        }
        if (const auto key = mixer::device_link_key(node.application_id, node.name); !key.empty()) {
            // Transport helpers can share a binary and change node names on restart.
            const std::string stable_key(key);
            node.identity = "device-link:" + stable_key;
            node.application = stable_key;
            node.name = "Playback from " + stable_key;
        } else if (!node.application_id.empty()) {
            node.identity = "app-id:" + node.application_id;
        } else if (!node.process_binary.empty()) {
            node.identity = "binary:" + node.process_binary;
        } else {
            const std::string fallback_name = !node.application.empty() ? node.application :
                !node.name.empty() ? node.name : node.description;
            node.identity = "app-name:" + (fallback_name.empty() ? std::string("unknown") : fallback_name);
        }
        node.channel_index = get_or_create_channel_locked(node);
        if (node.channel_index >= max_app_channels) {
            unrouted_playback_streams_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        auto stream_count = allocated_streams_.load(std::memory_order_relaxed);
        std::size_t stream_index = playback_streams_.size();
        for (std::size_t index = 0; index < stream_count; ++index) {
            if (!playback_streams_[index].in_use) {
                stream_index = index;
                break;
            }
        }
        if (stream_index == playback_streams_.size()) {
            if (stream_count >= playback_streams_.size()) {
                unrouted_playback_streams_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            stream_index = stream_count++;
            allocated_streams_.store(stream_count, std::memory_order_release);
        }
        stream = &playback_streams_[stream_index];
        stream->backend = this;
        stream->meter.reset();
        stream->peer_tap.reset();
        stream->in_use = true;
        stream->target_gain.store(1.0F, std::memory_order_relaxed);
        stream->muted.store(false, std::memory_order_relaxed);
        stream->output_mask.store(0, std::memory_order_relaxed);
        restore_send_levels(stream->sends, {});
        stream->smoothed_gain = 1.0F;
        for (auto& send : stream->sends) send.previous = -1.0F;
        stream->node_id = node_id;
        stream->channel_index = node.channel_index;
        stream->name = node.name.empty() ? node.description : node.name;
        stream->original_name = stream->name;
        stream->selector_id = "stream-" + std::to_string(next_stream_selector_id_++);
        stream->application = node.application;
        for (const auto& saved : loaded_show_.streams) {
            if (saved.app_identity == node.identity && saved.original_name == stream->original_name) {
                stream->name = saved.name;
                stream->target_gain.store(std::pow(10.0F, saved.gain_db / 20.0F));
                stream->muted.store(saved.muted);
                restore_send_levels(stream->sends, saved.send_db);
                if (saved.has_output_sends)
                    stream->output_mask.store(output_mask_for_identities(saved.output_identities));
                break;
            }
        }
        if (const auto saved = playback_route_state_.find(
                playback_route_key(node.identity, stream->original_name)); saved != playback_route_state_.end()) {
            stream->name = saved->second.name;
            stream->target_gain.store(saved->second.gain, std::memory_order_relaxed);
            stream->muted.store(saved->second.muted, std::memory_order_relaxed);
            for (std::size_t i = 0; i < stream->sends.size(); ++i)
                stream->sends[i].target.store(saved->second.send_gains[i]);
            stream->output_mask.store(saved->second.output_mask, std::memory_order_relaxed);
        }
        stream->sink_name = "shatter.stream." + std::to_string(node_id);
        stream->events.version = PW_VERSION_STREAM_EVENTS;
        stream->events.state_changed = &PipeWireBackend::on_stream_input_state_changed;
        stream->events.process = &PipeWireBackend::on_stream_input_process;
        stream_by_node_[node_id] = stream_index;
        nodes_[node_id] = node;
    }
    create_stream_sink(*stream);
}

void PipeWireBackend::create_stream_sink(PlaybackStream& stream)
{
    const std::string description = "Shatter input: " + stream.application + " / " + stream.name;
    stream.sink = pw_stream_new(core_, description.c_str(),
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
                         PW_KEY_MEDIA_CATEGORY, "Playback",
                         PW_KEY_MEDIA_ROLE, "Production",
                         PW_KEY_MEDIA_CLASS, "Audio/Sink",
                         PW_KEY_NODE_NAME, stream.sink_name.c_str(),
                         PW_KEY_NODE_DESCRIPTION, description.c_str(),
                         // Schedule ingress and output on one driver. PipeWire adapts
                         // each device clock to that driver, including Bluetooth.
                         PW_KEY_NODE_GROUP, "shatter.mixer",
                         PW_KEY_PRIORITY_SESSION, "0",
                         PW_KEY_NODE_VIRTUAL, "true",
                         PW_KEY_APP_NAME, "Shatter",
                         PW_KEY_AUDIO_CHANNELS, "2",
                         nullptr));
    if (stream.sink == nullptr) {
        return;
    }
    pw_stream_add_listener(stream.sink, &stream.listener, &stream.events, &stream);
    std::array<std::uint8_t, 1024> format_storage{};
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(format_storage.data(), format_storage.size());
    const spa_pod* params[] = {build_stereo_format(&builder)};
    const auto result = pw_stream_connect(
        stream.sink, PW_DIRECTION_INPUT, PW_ID_ANY,
        static_cast<pw_stream_flags>(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
        params, 1);
    if (result < 0) {
        pw_stream_destroy(stream.sink);
        stream.sink = nullptr;
    }
}

bool PipeWireBackend::create_output_stream(OutputChannel& output, bool autoconnect, std::string& error,
                                           const std::string& target)
{
    output.explicit_ports = output.ports_configured = false;
    output.events = {};
    output.events.version = PW_VERSION_STREAM_EVENTS;
    output.events.state_changed = &PipeWireBackend::on_output_state_changed;
    output.events.process = &PipeWireBackend::on_output_process;
    const char* media_class = output.capture_source ? "Audio/Source" : "Stream/Output/Audio";
    const char* media_category = output.capture_source ? "Capture" : "Playback";
    const char* media_role = output.capture_source ? "Communication" : "Production";
    const std::string description = output.capture_source
        ? "Shatter virtual microphone: " + output.name
        : output.name == "speakers" ? "Shatter Speakers" : "Shatter output: " + output.name;
    pw_properties* properties = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, media_category,
        PW_KEY_MEDIA_ROLE, media_role, PW_KEY_MEDIA_CLASS, media_class,
        PW_KEY_NODE_GROUP, "shatter.mixer",
        PW_KEY_NODE_NAME, output.identity.c_str(), PW_KEY_NODE_DESCRIPTION, description.c_str(),
        PW_KEY_NODE_AUTOCONNECT, output.capture_source ? "false" : "true", "node.dont-fallback", autoconnect ? "false" : "true",
        "state.restore-target", "false",
        PW_KEY_NODE_VIRTUAL, "true", PW_KEY_APP_NAME, "Shatter", nullptr);
    if (properties == nullptr) { error = "could not allocate PipeWire output properties"; return false; }
    if (!autoconnect && !output.capture_source) {
        // Stay silent until a destination is assigned. Without linger,
        // WirePlumber destroys a node whose target is unset or missing.
        pw_properties_set(properties, PW_KEY_TARGET_OBJECT, target.c_str());
        pw_properties_set(properties, "node.linger", "true");
    }
    output.stream = pw_stream_new(core_, description.c_str(), properties);
    if (output.stream == nullptr) { error = "could not create PipeWire output stream"; return false; }
    pw_stream_add_listener(output.stream, &output.listener, &output.events, &output);
    std::array<std::uint8_t, 1024> storage{};
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage.data(), storage.size());
    const spa_pod* params[] = {build_stereo_format(&builder)};
    auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS);
    if (autoconnect) flags = static_cast<pw_stream_flags>(flags | PW_STREAM_FLAG_AUTOCONNECT);
    if (pw_stream_connect(output.stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) < 0) {
        pw_stream_destroy(output.stream);
        output.stream = nullptr;
        error = "could not connect PipeWire output stream";
        return false;
    }
    return true;
}

bool PipeWireBackend::configure_output_ports(OutputChannel& output)
{
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32P;
    info.rate = kSampleRate;
    info.channels = kChannels;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    std::array<std::uint8_t, 1024> storage{};
    spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage.data(), storage.size());
    const auto* format = spa_format_audio_raw_build(&builder, SPA_PARAM_Format, &info);
    const auto* config = static_cast<const spa_pod*>(spa_pod_builder_add_object(&builder,
        SPA_TYPE_OBJECT_ParamPortConfig, SPA_PARAM_PortConfig,
        SPA_PARAM_PORT_CONFIG_direction, SPA_POD_Id(SPA_DIRECTION_OUTPUT),
        SPA_PARAM_PORT_CONFIG_mode, SPA_POD_Id(SPA_PARAM_PORT_CONFIG_MODE_dsp),
        SPA_PARAM_PORT_CONFIG_format, SPA_POD_Pod(format)));
    output.explicit_ports = output.ports_configured = output.stream != nullptr &&
        pw_stream_set_param(output.stream, SPA_PARAM_PortConfig, config) >= 0;
    return output.ports_configured;
}

void PipeWireBackend::destroy_output_stream(OutputChannel& output)
{
    output.active.store(false, std::memory_order_release);
    output.linked.store(false, std::memory_order_release);
    output.sink_count = 0;
    output.process_gate.close();
    output.input_gate.close();
    if (output.stream != nullptr) {
        pw_stream_disconnect(output.stream);
        output.process_gate.wait_for_quiescence();
        pw_stream_destroy(output.stream);
        output.stream = nullptr;
    }
    output.process_gate.wait_for_quiescence();
    output.input_gate.wait_for_quiescence();
    output.process_gate.reopen();
    output.input_gate.reopen();
}

} // namespace shatter::backend
