#include "backend/pipewire/pipewire_backend.hpp"
#include "mixer/presentation.hpp"
#include "mixer/identifiers.hpp"
#include "../../../companions/network.hpp"
#include "../../../companions/peer.hpp"

#include <array>
#include <cmath>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>

namespace shatter::backend {
namespace peer = shatter::link::peer;
using Action = mixer::DeviceLink::Action;
using namespace std::chrono_literals;

struct PipeWireBackend::PeerState {
    struct Input {
        LinkPlayback receiver;
        std::string key;
        std::shared_ptr<link::Playout> audio = std::make_shared<link::Playout>();
        uint32_t position = 0;
    };
    std::map<uint32_t,uint32_t> sent; // Frames shared so far, by channel.
    peer::Grants grants;
    peer::Channels remote;
    std::map<uint32_t,Input> inputs;
    link::Clock::time_point announce{}, lastMap{};
    std::string error;

    struct Source {
        std::string name;
        std::atomic<float>* gain;
        std::atomic<bool>* mute;
        std::vector<mixer::PeerTap*> taps;
        bool app = false;
        int level() const {
            return std::clamp(int(std::lround(mixer::presentation::gain_db(gain->load()))),-60,12);
        }
        bool change(const std::string& op) const {
            if (op=="mute" || op=="unmute") mute->store(op=="mute");
            else if (op=="up" || op=="down") {
                const float db = mixer::presentation::gain_db(gain->load()) + (op=="up" ? 1.f : -1.f);
                gain->store(std::pow(10.f,std::clamp(db,-60.f,12.f)/20.f));
            } else return false;
            return true;
        }
    };
    using Sources = std::map<std::string,Source>;
    static Sources sources_locked(PipeWireBackend& b) {
        Sources rows;
        for (size_t i=0;i<b.allocated_streams_.load();++i) {
            auto& stream = b.playback_streams_[i];
            if (!stream.in_use || !stream.active || stream.channel_index>=b.allocated_channels_.load()) continue;
            auto& app = b.app_channels_[stream.channel_index];
            if (app.link_peer) continue; // Never automatically relay imports.
            auto& row = rows.try_emplace("app:"+app.id,Source{app.name,&app.target_gain,&app.muted,{},true}).first->second;
            row.taps.push_back(&stream.peer_tap);
            rows.emplace("stream:"+stream.selector_id,Source{stream.name,&stream.target_gain,&stream.muted,{&stream.peer_tap}});
        }
        for (auto& c : b.capture_channels_) {
            if (!c.in_use || !c.active || c.source_node_id==PW_ID_ANY) continue;
            rows.emplace("capture:"+c.selector_id+"."+std::to_string(c.peer_tap.generation),
                         Source{c.name,&c.target_gain,&c.muted,{&c.peer_tap}});
        }
        for (auto& o : b.output_channels_) {
            if (!o.in_use || !o.stream) continue;
            rows.emplace("output:"+o.identity+"."+std::to_string(o.peer_tap.generation),
                         Source{o.name,&o.target_gain,&o.muted,{&o.peer_tap}});
        }
        return rows;
    }
};

namespace {
// Capture and output selectors end in a generation that changes every session.
std::string stable_source(const std::string& key)
{
    return key.starts_with("app:") ? key : key.substr(0,key.rfind('.'));
}

// Reuse one local channel each time a peer shares the same name, so its fader
// survives a new session and re-pairing does not consume more channels.
template<class Inputs>
std::string import_key(const std::string& peer, const std::string& channel, const Inputs& inputs)
{
    for (int copy=0;;++copy) {
        const auto id = mixer::make_stable_selector_id("p",peer+'\x1f'+channel+'\x1f'+std::to_string(copy));
        auto key = "p"+id.substr(id.size()-14);
        if (std::none_of(inputs.begin(),inputs.end(),[&](const auto& item){ return item.second.key==key; })) return key;
    }
}
}

bool PipeWireBackend::start_peer(const mixer::DeviceLink& cmd,
    std::shared_ptr<link::AudioEndpoint<link::Socket>> endpoint, std::string& result)
{
    auto state = std::make_shared<PeerState>();
    auto loop = pw_main_loop_get_loop(main_loop_);
    if (!peer_timer_) {
        peer_timer_ = pw_loop_add_timer(loop,[](void* data,uint64_t) {
            auto& backend = *static_cast<PipeWireBackend*>(data);
            try { backend.pump_peers(); }
            catch (...) {
                // Fail closed if a worker cannot service a share.
                std::erase_if(backend.device_links_,[](auto& item){return bool(item.second.peer);});
            }
        },this);
        timespec interval{0,5000000};
        if (!peer_timer_ || pw_loop_update_timer(loop,peer_timer_,&interval,&interval,false)<0) {
            if (peer_timer_) pw_loop_destroy_source(loop,peer_timer_);
            peer_timer_ = nullptr;
            result = "Cannot schedule peer audio";
            return false;
        }
    }
    auto& session = device_links_[cmd.name];
    session.link.action = Action::peer;
    session.peer = std::move(state);
    session.endpoint = std::move(endpoint);
    result = session.endpoint->state();
    return true;
}

bool PipeWireBackend::peer_command(const mixer::DeviceLink& cmd, std::string& result)
{
    auto it = device_links_.find(cmd.name);
    if (it==device_links_.end() || !it->second.peer) { result = "Unknown console peer"; return false; }
    auto& endpoint = *it->second.endpoint;
    auto& state = *it->second.peer;
    if (!endpoint.alive() || !endpoint.paired()) {
        result = endpoint.state();
        if (cmd.action!=Action::channels) return false;
        result = "WAIT " + result;
        return true;
    }
    if (cmd.action==Action::edit) {
        for (auto& [id,c] : state.remote) {
            if (std::to_string(id)+"."+std::to_string(c.revision)!=cmd.source || !c.edit) continue;
            if (!endpoint.send_peer(peer::request(c,cmd.access))) break;
            result = "Requested change";
            return true;
        }
        result = "Peer has not granted editing for this channel";
        return false;
    }
    std::lock_guard lock(nodes_mutex_);
    auto sources = PeerState::sources_locked(*this);
    if (cmd.action==Action::share) {
        if (cmd.access!="off" && !sources.contains(cmd.source)) {
            result = "Channel no longer available";
            return false;
        }
        if (!state.grants.set(cmd.source,cmd.access)) { result = "Up to eight channels per peer"; return false; }
        // Streams come and go without a stable identity, so they are not kept.
        if (auto* item = saved_links_ ? saved_links_->find(it->second.saved_id) : nullptr;
            item && !cmd.source.starts_with("stream:")) {
            const auto key = stable_source(cmd.source);
            if (cmd.access=="off") item->shares.erase(key);
            else item->shares[key] = {cmd.access, link::device_name(sources.at(cmd.source).name)};
            saved_links_->write();
        }
        endpoint.flush_peer();
        state.announce = {};
        result = "Access updated";
        return true;
    }
    std::ostringstream rows;
    rows << "PAIRED " << cmd.name << ' ' << state.error << '\n';
    for (const auto& [key,source] : sources) {
        auto grant = state.grants.sources.find(key);
        auto access = grant==state.grants.sources.end() ? "off" :
            state.grants.channels.at(grant->second).edit ? "edit" : "route";
        rows << "local " << key << ' ' << access << ' ' << source.level() << ' ' << source.mute->load()
             << ' ' << std::quoted(peer::label(source.name)) << '\n';
    }
    for (const auto& [id,c] : state.remote)
        rows << "remote " << id << '.' << c.revision << ' ' << (c.edit?"edit":"route") << ' '
             << c.db << ' ' << c.muted << ' ' << std::quoted(c.name) << '\n';
    result = rows.str();
    return true;
}

// PipeWire control loop only. The network thread authenticates and bounds the
// queues. Real-time callbacks only write to a selected, preallocated SPSC tap.
void PipeWireBackend::pump_peers()
{
    auto now = link::Clock::now();
    bool any = false, sharing = false;
    for (auto& [name,s] : device_links_) {
        if (!s.peer) continue;
        any = true;
        auto& p = *s.peer;
        auto& endpoint = *s.endpoint;
        if (!endpoint.alive()) {
            p.remote.clear();
            p.inputs.clear();
            p.grants = {};
            continue;
        }
        if (!endpoint.paired()) continue;
        for (auto& data : endpoint.receive_peer()) {
            if (peer::parse_manifest(data,p.remote)) {
                p.lastMap = now;
                std::erase_if(p.inputs,[&](const auto& item){ return !p.remote.contains(item.first); });
                for (const auto& [id,c] : p.remote) {
                    if (p.inputs.contains(id)) continue;
                    auto& input = p.inputs[id];
                    // Never pass the peer's display name into PipeWire arguments.
                    input.key = import_key(name,c.name,p.inputs);
                    if (!input.receiver.open(core_,input.key,input.audio,p.error)) {
                        p.inputs.erase(id);
                        continue;
                    }
                    NodeInfo node;
                    node.identity = "device-link:"+input.key;
                    node.application = name+" / "+c.name;
                    std::lock_guard lock(nodes_mutex_);
                    auto index = get_or_create_channel_locked(node);
                    if (index==max_app_channels) {
                        p.error="Playback channel limit reached";
                        p.inputs.erase(id);
                        break;
                    }
                    auto& app = app_channels_[index];
                    app.link_peer = true;
                    app.output_mask.store(0); // Never feed an incoming channel back into a shared mix by default.
                }
            } else if (data.starts_with("SET1")) {
                std::lock_guard lock(nodes_mutex_);
                p.grants.apply(data,[&](const auto& key,const auto& action){
                    auto sources = PeerState::sources_locked(*this);
                    auto match = sources.find(key);
                    if (match==sources.end()) return false;
                    p.announce = {};
                    return match->second.change(action);
                });
            } else if (auto id = peer::audio_id(data); id && p.inputs.contains(id)) {
                auto& input = p.inputs.at(id);
                std::array<std::int16_t,peer::frames*2> pcm;
                std::memcpy(pcm.data(),data.data()+28,data.size()-28);
                const auto frames = uint32_t(data.size()-28)/4;
                // Fill the place of a lost packet. Older versions send no position.
                const auto at = peer::audio_position(data);
                if (at && input.position && at-input.position<=2400) input.audio->conceal(int(at-input.position));
                input.audio->push(pcm.data(),int(frames));
                input.position = at ? at+frames : 0;
            }
        }
        if (!p.remote.empty() && now-p.lastMap>3s) { p.remote.clear(); p.inputs.clear(); }
        sharing |= !p.grants.sources.empty();
    }

    // Share again what this console shared before, once the same channel is here.
    if (saved_links_ && now>=restore_shares_) {
        restore_shares_ = now+1s;
        std::lock_guard lock(nodes_mutex_);
        std::optional<PeerState::Sources> all;
        for (auto& [name,s] : device_links_) {
            if (!s.peer || !s.endpoint->paired() || !s.endpoint->alive()) continue;
            const auto* item = saved_links_->find(s.saved_id);
            if (!item || item->shares.empty()) continue;
            if (!all) all = PeerState::sources_locked(*this);
            for (const auto& [key,source] : *all) {
                const auto share = item->shares.find(stable_source(key));
                if (key.starts_with("stream:") || share==item->shares.end() || s.peer->grants.sources.contains(key) ||
                    share->second.name!=link::device_name(source.name)) continue;
                if (s.peer->grants.set(key,share->second.access)) { s.peer->announce = {}; sharing = true; }
            }
        }
    }

    std::lock_guard lock(nodes_mutex_);
    auto sources = sharing ? PeerState::sources_locked(*this) : PeerState::Sources{};
    std::set<mixer::PeerTap*> needed;
    for (auto& [name,s] : device_links_) {
        if (!s.peer || !s.endpoint->paired() || !s.endpoint->alive()) continue;
        auto& p = *s.peer;
        for (auto it=p.grants.sources.begin();it!=p.grants.sources.end();) {
            auto found = sources.find(it->first);
            if (found==sources.end()) {
                p.grants.channels.erase(it->second);
                it = p.grants.sources.erase(it);
                p.announce = {};
                s.endpoint->flush_peer();
                continue;
            }
            auto& src = found->second;
            needed.insert(src.taps.begin(),src.taps.end());
            auto& c = p.grants.channels.at(it->second);
            c.name = src.name;
            c.db = src.level();
            c.muted = src.mute->load();
            ++it;
        }
        if (now>=p.announce) {
            s.endpoint->send_peer(peer::manifest(p.grants.channels));
            p.announce = now+300ms;
        }
    }
    for (auto& stream : playback_streams_) stream.peer_tap.enable(needed.contains(&stream.peer_tap));
    for (auto& capture : capture_channels_) capture.peer_tap.enable(needed.contains(&capture.peer_tap));
    for (auto& output : output_channels_) {
        bool on = needed.contains(&output.peer_tap);
        if (on==output.peer_tap.enabled.load()) continue;
        output.peer_tap.enable(on);
        if (output.stream) {
            auto item = SPA_DICT_ITEM_INIT("node.always-process",on ? "true" : "false");
            spa_dict props = SPA_DICT_INIT(&item,1);
            pw_stream_update_properties(output.stream,&props);
        }
    }
    if (!any && peer_timer_) {
        pw_loop_destroy_source(pw_main_loop_get_loop(main_loop_),peer_timer_);
        peer_timer_=nullptr;
    }
    using Block = std::array<float,peer::frames*2>;
    struct Samples { Block samples{}; size_t count{}; };
    std::map<mixer::PeerTap*,Samples> blocks;
    for (auto* tap : needed) tap->audio->trim_backlog(peer::frames*2);
    for (int burst=0;burst<5;++burst) {
        bool data = false;
        for (auto* tap : needed) {
            auto& block = blocks[tap];
            block.count = tap->audio->read(block.samples.data(),peer::frames);
            data |= block.count!=0;
        }
        if (!data) break;
        for (auto& [name,s] : device_links_) {
            if (!s.peer || !s.endpoint->alive()) continue;
            for (auto& [source,id] : s.peer->grants.sources) {
                auto& src = sources.at(source);
                Block mix{};
                size_t count = 0;
                float gain = src.app ? (src.mute->load()?0.f:src.gain->load()) : 1.f;
                for (auto* tap : src.taps) {
                    auto& block = blocks.at(tap);
                    count = std::max(count,block.count);
                    for (size_t i=0;i<block.count*2;++i) mix[i]+=block.samples[i]*gain;
                }
                if (!count) continue;
                auto& position = s.peer->sent.try_emplace(id,1).first->second;
                s.endpoint->send_peer(peer::audio(id,mix.data(),count,position));
                position += uint32_t(count);
            }
        }
    }
}
} // namespace shatter::backend
