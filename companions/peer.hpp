#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

namespace shatter::link::peer {

// The enclosing paired transport authenticates each datagram and rejects
// duplicates. Never interpret network data as local command strings.
constexpr size_t limit = 8;
constexpr size_t frames = 240;
struct Channel {
    uint32_t id{}, revision{};
    std::string name;
    bool edit{}, muted{};
    int db{};
};
using Channels = std::map<uint32_t,Channel>;

inline std::string label(std::string name)
{
    if (name.size()>40) {
        size_t n = 40;
        while (n && (name[n]&0xc0)==0x80) --n;
        name.resize(n);
    }
    for (char& c : name) if (static_cast<unsigned char>(c)<32 || c==127) c = ' ';
    return name.empty() ? "Channel" : name;
}

inline std::string padded(std::string data)
{
    if (data.size()<28) data.resize(28,' ');
    return data;
}

inline std::string manifest(const Channels& channels)
{
    std::ostringstream out;
    out << "MAP1 " << channels.size();
    for (const auto& [id,c] : channels)
        out << ' ' << id << ' ' << c.revision << ' ' << c.edit << ' ' << c.muted << ' '
            << c.db << ' ' << std::quoted(label(c.name));
    return padded(out.str());
}

inline bool parse_manifest(const std::string& packet, Channels& channels)
{
    if (packet.compare(0,5,"MAP1 ") || packet.size()>1052) return false;
    std::istringstream in(packet.substr(5));
    size_t count;
    if (!(in >> count) || count>limit) return false;
    Channels fresh;
    for (size_t i=0; i<count; ++i) {
        Channel c;
        if (!(in >> c.id >> c.revision >> c.edit >> c.muted >> c.db >> std::quoted(c.name)) ||
            !c.id || !c.revision || c.name!=label(c.name) || c.db < -60 || c.db>12 ||
            !fresh.emplace(c.id,c).second) return false;
    }
    if (!(in >> std::ws).eof()) return false;
    channels.swap(fresh);
    return true;
}

inline bool valid_edit(std::string_view action)
{
    return action=="up" || action=="down" || action=="mute" || action=="unmute";
}

inline std::string request(const Channel& c, const std::string& action)
{
    if (!c.edit || !valid_edit(action)) return {};
    return padded("SET1 "+std::to_string(c.id)+" "+std::to_string(c.revision)+" "+action);
}

// Local source selectors never cross the network. Grant IDs are not reused
// within a session. A permission change invalidates outstanding requests.
struct Grants {
    std::map<std::string,uint32_t> sources;
    Channels channels;
    uint32_t serial = 0;

    bool set(const std::string& source, const std::string& access) {
        auto it = sources.find(source);
        if (access=="off") {
            if (it!=sources.end()) { channels.erase(it->second); sources.erase(it); }
            return true;
        }
        if (access!="route" && access!="edit") return false;
        if (it==sources.end()) {
            if (sources.size()>=limit) return false;
            it = sources.emplace(source,++serial).first;
        }
        auto& c = channels[it->second];
        c.id = it->second;
        c.revision = ++serial;
        c.edit = access=="edit";
        return true;
    }

    template<class Apply>
    bool apply(const std::string& packet, Apply change) const {
        if (packet.compare(0,5,"SET1 ") || packet.size()>64) return false;
        std::istringstream in(packet.substr(5));
        uint32_t id, revision;
        std::string action, extra;
        if (!(in >> id >> revision >> action) || (in >> extra) || !valid_edit(action)) return false;
        auto c = channels.find(id);
        if (c==channels.end() || !c->second.edit || c->second.revision!=revision) return false;
        for (const auto& [source,token] : sources)
            if (id==token) return change(source,action);
        return false;
    }
};

// Position counts the channel's frames, so the other end can place a loss.
inline std::string audio(uint32_t id, const float* samples, size_t count, uint32_t position = 0)
{
    if (!id || !count || count>frames) return {};
    std::string data(28+count*4,0);
    data.replace(0,4,"PCM1");
    for (int i=0;i<4;++i) { data[4+i]=char(id>>(i*8)); data[8+i]=char(position>>(i*8)); }
    for (size_t i=0;i<count*2;++i) {
        float sample = std::isfinite(samples[i]) ? samples[i] : 0;
        int value = int(std::clamp(sample,-1.f,1.f)*32767);
        data[28+2*i] = char(value);
        data[29+2*i] = char(value>>8);
    }
    return data;
}

inline uint32_t audio_id(const std::string& packet)
{
    if (packet.size()<32 || packet.size()>28+frames*4 || packet.size()%4 ||
        packet.compare(0,4,"PCM1")) return 0;
    uint32_t id = 0;
    for (int i=0;i<4;++i) id |= uint32_t(uint8_t(packet[4+i]))<<(8*i);
    return id;
}

inline uint32_t audio_position(const std::string& packet)
{
    uint32_t position = 0;
    for (int i=0;i<4;++i) position |= uint32_t(uint8_t(packet[8+i]))<<(8*i);
    return position;
}
} // namespace shatter::link::peer
