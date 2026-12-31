#pragma once

#include "mixer/device_link.hpp"

#include "../../companions/offer.hpp"
#include <sstream>

namespace shatter::control {

inline bool parse_link(std::string_view command, mixer::DeviceLink& link, std::string& error)
{
    using Action = mixer::DeviceLink::Action;
    std::istringstream input{std::string(command)};
    std::string action, extra;
    link = {};
    error = "Expected list, browse, saved, open/forget DEVICE, stop NAME, send/peer NAME [--encrypt] or receive OFFER CODE";
    if (!(input >> action)) return false;
    if (action == "list") return !(input >> extra);
    if (action == "browse") {
        link.action = Action::browse;
        return !(input >> extra);
    }
    if (action == "saved" || action == "overview") {
        link.action = action == "saved" ? Action::saved : Action::overview;
        return !(input >> extra);
    }
    if (action == "open" || action == "forget") {
        link.action = action == "open" ? Action::open : Action::forget;
        error = "Name a saved device, channel or ID from link saved";
        return static_cast<bool>(std::getline(input >> std::ws, link.source));
    }
    if (action == "receive") {
        error = "Select a broadcast and enter its eight-digit code";
        if (!(input >> link.offer >> link.code) || (input >> extra) ||
            !shatter::link::valid_offer(link.offer) || !shatter::link::valid_code(link.code)) return false;
        link.name = link.offer.substr(0,link.offer.find('@'));
        link.encrypted = shatter::link::encrypted_offer(link.offer);
        link.action = shatter::link::peer_offer(link.offer) ? Action::peer : Action::receive;
        return true;
    }
    if (action != "stop" && action != "send" && action != "peer" &&
        action != "channels" && action != "share" && action != "edit") return false;
    if (!(input >> link.name) || !mixer::valid_link_key(link.name)) {
        error = "Use 1-15 letters, digits, underscores or hyphens for the VBAN name";
        return false;
    }
    if (action == "channels") {
        link.action = Action::channels;
        return !(input >> extra);
    }
    if (action == "share" || action == "edit") {
        link.action = action == "share" ? Action::share : Action::edit;
        error = "Expected share PEER SOURCE off|route|edit or edit PEER TOKEN up|down|mute|unmute";
        if (!(input >> link.source >> link.access) || (input >> extra)) return false;
        if (action == "share") return link.access=="off" || link.access=="route" || link.access=="edit";
        return link.access=="up" || link.access=="down" || link.access=="mute" || link.access=="unmute";
    }
    if (action == "stop") {
        link.action = Action::stop;
        return !(input >> extra);
    }
    if (input >> extra) {
        if (extra != "--encrypt") return false;
        link.encrypted = true;
    }
    link.action = action == "peer" ? Action::peer : Action::send;
    return !(input >> extra);
}

} // namespace shatter::control
