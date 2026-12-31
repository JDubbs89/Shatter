#include "backend/pipewire/pipewire_backend.hpp"
#include "backend/pipewire/vban.hpp"

#include "../../../companions/network.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <future>
#include <iomanip>
#include <set>
#include <spa/param/audio/raw-utils.h>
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
    if (!saved_links_) {
        result = "Device links are starting";
        return false;
    }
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
                rows << (!session.receiver.stream ? "  Input failed" : present ? "  Input present" : "  Listening");
                if (session.endpoint->paired())
                    rows << "  Buffer " << session.endpoint->playback()->delay_ms() << " ms  Recovered "
                         << session.endpoint->packets_recovered() << "  Lost " << session.endpoint->packets_lost();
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
        // A connected device is told to stop. One that is not may still be calling.
        const auto& ending = existing->second;
        if (!ending.saved_id.empty() && !ending.endpoint->paired())
            ignored_calls_[ending.saved_id] = std::chrono::steady_clock::now() + std::chrono::seconds(125);
        const bool peer = bool(existing->second.peer);
        device_links_.erase(existing);
        if (peer) pump_peers();
        result = "Stopped " + link.name;
        return true;
    }

    if (link.action == Action::saved) {
        std::ostringstream rows;
        const auto online = directory_->online();
        for (const auto& item : saved_links_->items()) {
            const bool active = std::any_of(device_links_.begin(), device_links_.end(),
                [&](const auto& s) { return s.second.saved_id == item.id; });
            rows << item.link.device.name << "  " << item.link.kind() << ' ' << item.link.name
                 << (item.link.encrypted ? "  Encrypted" : "  Plain")
                 << (active ? "  Open" : online.contains(item.id) ? "  Online" : "  Offline") << "  " << item.id << '\n';
        }
        result = saved_links_->items().empty() ? "No saved devices. Pair one with a code first" : rows.str();
        return true;
    }
    if (link.action == Action::overview) { result = link_overview(); return true; }
    if (link.action == Action::open || link.action == Action::forget) {
        const auto* item = saved_links_->resolve(link.source, result);
        if (!item) return false;
        if (link.action == Action::open) {
            ignored_calls_.erase(item->id);
            return open_saved(*item, 120, result);
        }
        const auto id = item->id;
        result = "Forgot " + item->link.name + " on " + item->link.device.name;
        std::erase_if(device_links_, [&](const auto& s) { return s.second.saved_id == id; });
        if (!saved_links_->erase(id)) { result = "Cannot write the saved devices file"; return false; }
        directory_->set(saved_links_->links());
        return true;
    }
    return start_link(link, nullptr, 120, result);
}

bool PipeWireBackend::open_saved(const SavedLinks::Item& item, int seconds, std::string& result)
{
    for (const auto& [name, session] : device_links_)
        if (session.saved_id == item.id && session.endpoint->alive()) { result = name + " is already open"; return false; }
    mixer::DeviceLink link;
    link.name = item.link.name;
    link.encrypted = item.link.encrypted;
    link.action = item.link.peer ? Action::peer : item.link.sends ? Action::send : Action::receive;
    const auto saved = item.link;
    return start_link(link, &saved, seconds, result);
}

void PipeWireBackend::open_directory()
{
    saved_links_ = std::make_unique<SavedLinks>(mixer::state::Store{}.directory() / "saved-devices");
    directory_ = std::make_shared<shatter::link::Directory>();
    directory_->set(saved_links_->links());
}

void PipeWireBackend::service_links()
{
    for (const auto& id : directory_->take_calls()) {
        const auto pause = ignored_calls_.find(id);
        if (pause != ignored_calls_.end() && std::chrono::steady_clock::now() < pause->second) continue;
        const auto* item = saved_links_->find(id);
        std::string ignored;
        if (item) open_saved(*item, 10, ignored);
    }
    std::vector<std::string> ended;
    for (auto& [name, session] : device_links_) {
        if (!session.endpoint) continue;
        // The saved list shows the device from here on.
        if (!session.endpoint->alive() && !session.saved_id.empty()) { ended.push_back(name); continue; }
        shatter::link::Saved saved;
        if (!session.endpoint->paired() || !session.endpoint->saved(saved)) continue;
        const auto id = saved.id();
        const auto* item = saved_links_->find(id);
        // Also refresh the name of a device that has been renamed.
        if (item && item->link.device.name == saved.device.name) { session.saved_id = id; continue; }
        if (!session.saved_id.empty() && !item) continue; // Forgotten during the session.
        if (!saved_links_->put(saved)) continue;
        session.saved_id = id;
        directory_->set(saved_links_->links());
    }
    for (const auto& name : ended) device_links_.erase(name);
}

// One line per session, saved device and open invitation, for the interface.
std::string PipeWireBackend::link_overview()
{
    std::ostringstream rows;
    std::string own;
    if (!browser_) browser_ = std::make_shared<shatter::link::Browser>();
    const auto online = directory_->online();
    std::set<std::string> active;
    for (const auto& [name, session] : device_links_) {
        const auto state = session.endpoint->state();
        const auto action = session.link.action;
        const bool waiting = state.starts_with("Calling") || state.starts_with("Reconnecting") ||
            state.starts_with("Pairing") || state.starts_with("Finding");
        const auto* item = saved_links_->find(session.saved_id);
        active.insert(session.saved_id);
        own += session.endpoint->id() + '\n';
        rows << "session " << name << ' ' << (action == Action::peer ? "peer" : action == Action::send ? "send" : "receive")
             << ' ' << (session.link.encrypted ? "aes" : "plain") << ' '
             << (!session.endpoint->alive() ? "failed" : session.endpoint->paired() ? "paired" :
                 state.starts_with("Code ") ? "code" : waiting ? "waiting" : "failed") << ' '
             << std::quoted(state.starts_with("Code ") ? state.substr(5, 8) + " " + session.endpoint->id().substr(session.endpoint->id().size() - 6) :
                 session.endpoint->paired() && action == Action::receive ? std::to_string(session.endpoint->playback()->delay_ms()) + " ms" : state.substr(0, state.find("  "))) << ' '
             << std::quoted(item ? item->link.device.name : "") << '\n';
    }
    for (const auto& item : saved_links_->items())
        if (!active.contains(item.id))
            rows << "saved " << item.id << ' ' << item.link.name << ' ' << item.link.kind() << ' '
                 << (item.link.encrypted ? "aes" : "plain") << ' ' << (online.contains(item.id) ? "online" : "offline")
                 << ' ' << std::quoted(item.link.device.name) << '\n';
    std::istringstream offers(browser_->list());
    for (std::string offer; std::getline(offers, offer);)
        if (own.find(offer) == std::string::npos) rows << "offer " << offer << '\n';
    return "LINKS\n" + rows.str();
}

bool PipeWireBackend::start_link(const mixer::DeviceLink& link, const shatter::link::Saved* saved, int seconds,
                                 std::string& result)
{
    using namespace shatter::link;
    const auto existing = device_links_.find(link.name);
    if (existing != device_links_.end()) {
        if (existing->second.endpoint->alive()) { result = "Stop the existing link first"; return false; }
        device_links_.erase(existing);
    }
    if (device_links_.size() >= 16) { result = "Device link limit reached"; return false; }
    const auto connect = [&](Socket* bridge) {
        return saved ? std::make_shared<shatter::link::Endpoint>(*saved, saved_links_->self(), bridge, std::chrono::seconds(seconds)) :
            std::make_shared<shatter::link::Endpoint>(link.offer.empty() ? link.name : link.offer, link.code,
                                       link.action == Action::peer, bridge, link.encrypted, saved_links_->self());
    };
    const auto id = saved ? saved->id() : std::string{};
    if (link.action == Action::peer) {
        if (!start_peer(link, connect(nullptr), result)) return false;
        auto& session = device_links_[link.name];
        session.link.encrypted = link.encrypted;
        session.saved_id = id;
        return true;
    }
    const bool send = link.action == Action::send;
    auto bridge = send ? std::make_shared<Socket>(false,true) : nullptr;
    auto& session = device_links_[link.name];
    session.link.action = link.action;
    session.link.encrypted = link.encrypted;
    session.saved_id = id;
    session.bridge = bridge;
    try {
        // The endpoint comes first. Loading a module can run other loop callbacks.
        session.endpoint = connect(bridge.get());
        if (!(send ? session.sender.load(context_, link, bridge->port(), result) :
                     session.receiver.open(core_, link.name, session.endpoint->playback(), result))) {
            device_links_.erase(link.name);
            return false;
        }
    } catch (...) {
        device_links_.erase(link.name);
        throw;
    }
    // Expose the input immediately, even if the other device has not sent
    // its first packet yet. The live stream resolves the same channel key.
    if (!send) {
        NodeInfo input;
        input.application = link.name;
        input.identity = "device-link:" + link.name;
        std::size_t index;
        {
            std::lock_guard lock(nodes_mutex_);
            index = get_or_create_channel_locked(input);
            if (index < max_app_channels) app_channels_[index].link_peer = false;
        }
        if (index == max_app_channels) {
            device_links_.erase(link.name);
            result = "Playback channel limit reached";
            return false;
        }
    }
    result = session.endpoint->state();
    if (send) result += ensure_link_send(link.name) ? ". Route channels to output " + link.name :
        ". Assign a named output to vban." + link.name;
    return true;
}

bool PipeWireBackend::LinkModule::load(pw_context* context, const mixer::DeviceLink& link, int port, std::string& error)
{
    const auto args = vban_arguments(link, port);
    if (args.empty()) { error = "Invalid local VBAN endpoint"; return false; }
    const char* name = "libpipewire-module-vban-send";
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

bool PipeWireBackend::LinkPlayback::open(pw_core* core, const std::string& key, std::shared_ptr<link::Playout> from,
                                         std::string& error)
{
    source = std::move(from);
    const auto id = std::string(mixer::link_prefix) + key;
    events.version = PW_VERSION_STREAM_EVENTS;
    events.process = [](void* data) {
        auto& self = *static_cast<LinkPlayback*>(data);
        auto* buffer = pw_stream_dequeue_buffer(self.stream);
        if (!buffer) return;
        auto& audio = buffer->buffer->datas[0];
        constexpr std::uint32_t stride = 2*sizeof(float);
        auto frames = audio.maxsize/stride;
        if (buffer->requested) frames = std::min<std::uint32_t>(frames, buffer->requested);
        if (audio.data) self.source->pull(static_cast<float*>(audio.data), int(frames));
        audio.chunk->offset = 0;
        audio.chunk->stride = stride;
        audio.chunk->size = audio.data ? frames*stride : 0;
        buffer->size = frames;
        pw_stream_queue_buffer(self.stream, buffer);
    };
    stream = pw_stream_new(core, id.c_str(), pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_CLASS, "Stream/Output/Audio",
        PW_KEY_NODE_NAME, id.c_str(), PW_KEY_APP_ID, id.c_str(), PW_KEY_APP_NAME, "DeviceLink",
        PW_KEY_NODE_LATENCY, "256/48000", nullptr));
    std::uint8_t space[512];
    spa_pod_builder pod = SPA_POD_BUILDER_INIT(space, sizeof space);
    spa_audio_info_raw format{};
    format.format = SPA_AUDIO_FORMAT_F32;
    format.rate = link::Playout::rate;
    format.channels = 2;
    format.position[0] = SPA_AUDIO_CHANNEL_FL;
    format.position[1] = SPA_AUDIO_CHANNEL_FR;
    const spa_pod* params[]{spa_format_audio_raw_build(&pod, SPA_PARAM_EnumFormat, &format)};
    static const auto closed = [](void* data) { static_cast<LinkPlayback*>(data)->stream = nullptr; };
    events.destroy = closed;
    if (!stream) { error = "Cannot create the link's playback stream"; return false; }
    pw_stream_add_listener(stream, &listener, &events, this);
    if (pw_stream_connect(stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
            static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
            params, 1) < 0) {
        error = "Cannot connect the link's playback stream";
        return false;
    }
    return true;
}
} // namespace shatter::backend
