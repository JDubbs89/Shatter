#include "backend/pipewire/pipewire_backend.hpp"
#include "backend/pipewire/vban.hpp"

#include "../../../companions/network.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <future>
#include <sstream>

namespace shatter::backend {
using Action = mixer::DeviceLink::Action;

bool PipeWireBackend::device_link(const mixer::DeviceLink& link, std::string& result)
{
    struct Request {
        PipeWireBackend& backend;
        mixer::DeviceLink link;
        std::string result;
        std::promise<bool> done;
    };
    auto request = std::make_shared<Request>(*this, link);
    auto done = request->done.get_future();
    // Loading or destroying a module invokes the loop recursively, which can
    // release a blocking pw_loop_invoke before this callback has finished. Wait
    // for the callback itself, which owns the request until then.
    auto* owned = new std::shared_ptr<Request>(request);
    if (!main_loop_ || !loop_thread_.joinable() ||
        pw_loop_invoke(pw_main_loop_get_loop(main_loop_),
            [](spa_loop*, bool, std::uint32_t, const void*, std::size_t, void* data) -> int {
                const std::unique_ptr<std::shared_ptr<Request>> owner(static_cast<std::shared_ptr<Request>*>(data));
                auto& r = **owner;
                bool success = false;
                try { success = r.backend.update_device_link(r.link, r.result); }
                catch (const std::exception& e) { r.result = e.what(); }
                r.done.set_value(success);
                return 0;
            }, 0, nullptr, 0, false, owned) < 0) {
        delete owned;
        result = "PipeWire control loop unavailable";
        return false;
    }
    if (done.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
        result = "PipeWire control loop is not responding";
        return false;
    }
    result = request->result;
    return done.get();
}

bool PipeWireBackend::update_device_link(const mixer::DeviceLink& link, std::string& result)
{
    if (link.action == Action::browse) {
        if (!browser_) browser_ = std::make_shared<shatter::link::Browser>();
        result = browser_->list();
        for (auto& [key, session] : device_links_) {
            auto own = session.endpoint->id() + "\n";
            if (auto i = result.find(own); i != std::string::npos && (i == 0 || result[i-1] == '\n'))
                result.erase(i, own.size());
        }
        if (result.empty()) result = "Searching for broadcasts";
        return true;
    }
    if (link.action == Action::list) {
        std::ostringstream rows;
        std::lock_guard lock(nodes_mutex_);
        for (const auto& [key, session] : device_links_) {
            const auto action = session.link.action;
            rows << (action == Action::peer ? "Peer " : action == Action::receive ? "Receive " : "Send ")
                 << key << "  " << session.endpoint->state();
            if (action == Action::peer) {
                rows << "  Open sharing with Enter\n";
                continue;
            }
            if (action != Action::send) {
                const auto id = "device-link:" + key;
                const bool present = std::any_of(playback_streams_.begin(), playback_streams_.end(),
                    [&](const auto& stream) { return stream.in_use && stream.active.load() &&
                        app_channels_[stream.channel_index].identity == id; });
                rows << (!session.receiver.module ? "  Input failed" : present ? "  Input present" : "  Listening");
            }
            if (action != Action::receive) {
                const bool present = std::any_of(nodes_.begin(), nodes_.end(), [&](const auto& node) {
                    return node.second.name == "vban." + key;
                });
                rows << (!session.sender.module ? "  Output failed" : present ? "  Destination ready" : "  Starting");
            }
            rows << '\n';
        }
        result = device_links_.empty() ? "No device links" : rows.str();
        return true;
    }

    auto existing = device_links_.find(link.name);
    if (link.action == Action::channels || link.action == Action::share || link.action == Action::edit)
        return peer_command(link,result);
    if (link.action == Action::stop) {
        if (existing == device_links_.end()) { result = "Unknown device link"; return false; }
        const bool peer = bool(existing->second.peer);
        device_links_.erase(existing);
        if (peer) pump_peers();
        result = "Stopped " + link.name;
        return true;
    }

    const bool receive = link.action != Action::send;
    const bool send = link.action != Action::receive;
    if (existing != device_links_.end()) { result = "Stop the existing link first"; return false; }
    if (device_links_.size() >= 16) { result = "Device link limit reached"; return false; }
    if (link.action == Action::peer) return peer_command(link,result);
    using namespace shatter::link;
    auto bridge = std::make_shared<Socket>(false,true);
    const int inputPort = receive ? Socket(false,true).port() : 0;
    auto& session = device_links_[link.name];
    session.link.action = link.action;
    session.bridge = bridge;
    auto direction = link;
    direction.action = Action::receive;
    const bool received = !receive || session.receiver.load(context_, direction, inputPort, result);
    direction.action = Action::send;
    if (!received || (send && !session.sender.load(context_, direction, bridge->port(), result))) {
        device_links_.erase(link.name);
        return false;
    }
    try {
        session.endpoint = std::make_shared<shatter::link::Endpoint>(link.offer.empty() ? link.name : link.offer,
            link.code, link.action == Action::peer, bridge.get(), inputPort, link.encrypted);
    } catch (...) {
        device_links_.erase(link.name);
        throw;
    }
    // Expose the input immediately, even if the other console has not sent
    // its first packet yet. The live stream resolves the same channel key.
    if (receive) {
        NodeInfo input;
        input.application = link.name;
        input.identity = "device-link:" + link.name;
        std::size_t index;
        {
            std::lock_guard lock(nodes_mutex_);
            index = get_or_create_channel_locked(input);
            if (index < max_app_channels) app_channels_[index].link_peer = link.action == Action::peer;
        }
        if (index == max_app_channels) {
            device_links_.erase(link.name);
            result = "Playback channel limit reached";
            return false;
        }
    }
    result = session.endpoint->state();
    if (send) result += ". Assign a named output to vban." + link.name;
    return true;
}

bool PipeWireBackend::LinkModule::load(pw_context* context, const mixer::DeviceLink& link, int port, std::string& error)
{
    const auto args = vban_arguments(link, port);
    if (args.empty()) { error = "Invalid local VBAN endpoint"; return false; }
    const char* name = link.action == Action::receive ? "libpipewire-module-vban-recv" : "libpipewire-module-vban-send";
    module = pw_context_load_module(context, name, args.c_str(), nullptr);
    if (!module) {
        error = std::string("Cannot load ") + name + ": " + std::strerror(errno);
        return false;
    }
    static const pw_impl_module_events events = [] {
        pw_impl_module_events e{};
        e.version = PW_VERSION_IMPL_MODULE_EVENTS;
        e.destroy = [](void* data) {
            auto& session = *static_cast<LinkModule*>(data);
            spa_hook_remove(&session.listener);
            session.module = nullptr;
        };
        return e;
    }();
    pw_impl_module_add_listener(module, &listener, &events, this);
    return true;
}
} // namespace shatter::backend
