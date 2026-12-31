#pragma once

#include "mixer/device_link.hpp"

#include <arpa/inet.h>
#include <string>

namespace shatter::backend {

// PipeWire owns packet parsing, jitter buffering and rate matching. The two
// endpoints look like local playback and recording clients to the mixer.
inline std::string vban_arguments(const mixer::DeviceLink& link, int local_port)
{
    using Action = mixer::DeviceLink::Action;
    if (!mixer::valid_link_key(link.name) || local_port < 1024 || local_port > 65535)
        return {};
    const auto port = std::to_string(local_port);
    if (link.action == Action::receive) {
        const std::string id = std::string(mixer::link_prefix) + link.name;
        return "{ source.ip = 127.0.0.1 source.port = " + port +
            " sess.latency.msec = 40 stream.props = { media.class = Stream/Output/Audio"
            " node.autoconnect = true application.name = DeviceLink application.id = " + id +
            " node.name = " + id + " } stream.rules = [ { matches = [ { sess.media = audio"
            " vban.ip = \"127.0.0.1\" sess.name = \"" + link.name +
            "\" } ] actions = { create-stream = { } } } ] }";
    }
    if (link.action != Action::send) return {};
    // Leave the sender unconnected until an output explicitly links to its
    // ports. Never fall back to recording the default microphone.
    return "{ destination.ip = 127.0.0.1 destination.port = " + port +
        " sess.name = \"" + link.name + "\" sess.media = audio audio.format = S16LE"
        " audio.rate = 48000 audio.channels = 2 audio.position = [ FL FR ]"
        " stream.props = { media.class = Stream/Input/Audio node.autoconnect = false"
        " node.dont-fallback = true node.linger = true target.object = shatter.manual-only"
        " state.restore-target = false application.name = DeviceLink application.id = org.shatter.send." +
        link.name + " node.name = vban." + link.name + " node.description = \"VBAN " + link.name + "\" } }";
}

} // namespace shatter::backend
