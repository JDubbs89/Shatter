#pragma once
#include "pairing.hpp"
#include "playout.hpp"
#include <atomic>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <utility>
#include <vector>
#include <thread>
#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#ifdef __ANDROID__
#include <sys/resource.h>
#endif
#if !defined(__ANDROID__) && defined(__linux__)
#include <ifaddrs.h>
#include <fstream>
#include <sstream>
#endif
#endif

namespace shatter::link {
constexpr int discovery_port = 46980;
using Address = sockaddr_in;
inline Address address(unsigned ip, int port)
{
    Address a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(static_cast<unsigned short>(port));
    return a;
}
inline bool same(const Address& a, const Address& b)
{
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

class Socket {
#ifdef _WIN32
    SOCKET fd = INVALID_SOCKET;
    using Length = int;
#else
    int fd = -1;
    using Length = socklen_t;
#endif
public:
    Socket(const Socket&) = delete;
    Socket(bool discovery = false, bool local = false)
    {
        fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
        if (fd == INVALID_SOCKET) throw std::runtime_error("UDP unavailable");
        u_long yes = 1;
        bool ok = ioctlsocket(fd, FIONBIO, &yes) == 0;
#else
        if (fd < 0) throw std::runtime_error("UDP unavailable");
        bool ok = fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
        fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        int option = 1;
        if (!local) ok = ok && setsockopt(fd, SOL_SOCKET, discovery ? SO_REUSEADDR : SO_BROADCAST,
                                           reinterpret_cast<const char*>(&option), sizeof option) == 0;
#ifdef __APPLE__
        if (discovery) setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &option, sizeof option);
#endif
        auto a = address(local ? INADDR_LOOPBACK : INADDR_ANY, discovery ? discovery_port : 0);
        if (!ok || bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a)) {
            release();
            throw std::runtime_error("Cannot open LAN link socket");
        }
        if (discovery) return;
        // Best effort. Wi-Fi gives marked packets priority over bulk traffic.
        int room = 1 << 19, urgent = 0xb8;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof room);
        if (!local) setsockopt(fd, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&urgent), sizeof urgent);
    }
    ~Socket() { release(); }
    void release() {
#ifdef _WIN32
        closesocket(fd);
#else
        close(fd);
#endif
    }
    // Sleep until a packet arrives on either socket or the time passes.
    void wait(int ms, Socket* other = nullptr) {
#ifndef _WIN32
        pollfd ready[]{{fd,POLLIN,0},{other ? other->fd : -1,POLLIN,0}};
        poll(ready, 2, ms);
#else
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        if (other) FD_SET(other->fd, &set);
        timeval limit{ms / 1000, ms % 1000 * 1000};
        select(0, &set, nullptr, nullptr, &limit);
#endif
    }
    int port() const {
        Address a{};
        Length n = sizeof a;
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n)) throw std::runtime_error("No UDP port");
        return ntohs(a.sin_port);
    }
    bool send(const Address& a, const std::string& data) {
        return sendto(fd, data.data(), int(data.size()), 0, reinterpret_cast<const sockaddr*>(&a), sizeof a)
               == int(data.size());
    }
    bool read(Address& a, std::string& data) {
        char buf[1200];
        Length n = sizeof a;
        auto size = recvfrom(fd, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&a), &n);
        if (size <= 0) return false;
        data.assign(buf, size);
        return true;
    }
};

template<class Datagram>
struct BroadcastBrowser {
    Datagram socket{true};
    Clock::time_point last{};
    std::map<std::string, Clock::time_point> offers;
    bool next(Address& source, std::string& offer, std::string* key = nullptr) {
        std::string data;
        for (int i = 0; i < 32 && socket.read(source, data); ++i) {
            if (ntohs(source.sin_port)<1024 || data.size()<70 || data.compare(0,5,"SHL3 ")) continue;
            auto id = data.substr(5,data.size()-70);
            if (!valid_offer(id)) continue;
            offer = id;
            if (key) *key = data.substr(data.size()-65);
            return true;
        }
        return false;
    }
    std::string list(bool peers = true) {
        Address a;
        std::string id, result;
        auto now = Clock::now();
        if (last != Clock::time_point{} && now-last > 2s) {
            offers.clear();
            for (int i = 0; i < 256 && socket.read(a,id); ++i) {}
        }
        last = now;
        for (int i = 0; i < 64 && next(a,id); ++i)
            if ((peers || !peer_offer(id)) && (offers.size() < 32 || offers.count(id)))
                offers[id] = now;
        for (auto it = offers.begin(); it != offers.end();) {
            if (now - it->second > 2s) it = offers.erase(it);
            else { result += it->first + "\n"; ++it; }
        }
        return result;
    }
};
using Browser = BroadcastBrowser<Socket>;

inline std::string scan(bool peers = false)
{
    Browser browser;
    std::this_thread::sleep_for(950ms);
    return browser.list(peers);
}

// Use the local neighbour table. A hardware address supplied by a remote
// application would not establish where the packets actually came from.
inline std::string neighbour(const Address& a)
{
#if defined(__linux__) && !defined(__ANDROID__)
    if (a.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) return "local";
    ifaddrs* interfaces = nullptr;
    if (!getifaddrs(&interfaces)) {
        bool local = false;
        for (auto i = interfaces; i; i = i->ifa_next)
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET &&
                reinterpret_cast<Address*>(i->ifa_addr)->sin_addr.s_addr == a.sin_addr.s_addr) local = true;
        freeifaddrs(interfaces);
        if (local) return "local";
    }
    char ip[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
    std::ifstream arp("/proc/net/arp");
    std::string row, host, type, mac;
    unsigned flags;
    while (std::getline(arp,row)) {
        std::istringstream fields(row);
        if (fields >> host >> type >> std::hex >> flags >> mac && host == ip &&
            (flags & 2) && mac.size() == 17 && mac != "00:00:00:00:00:00") return mac;
    }
    return {};
#elif defined(_WIN32)
    MIB_IPNET_ROW2 row{};
    if (GetBestInterface(a.sin_addr.s_addr, &row.InterfaceIndex)) return {};
    row.Address.Ipv4 = a;
    row.Address.Ipv4.sin_port = 0;
    if (GetIpNetEntry2(&row) || row.PhysicalAddressLength != 6 || row.State <= NlnsIncomplete) return {};
    char mac[18];
    auto* p = row.PhysicalAddress;
    std::snprintf(mac,sizeof mac,"%02x:%02x:%02x:%02x:%02x:%02x",p[0],p[1],p[2],p[3],p[4],p[5]);
    return mac;
#else
    (void)a;
    return "mobile";
#endif
}

struct Subscription {
    Address source{};
    std::string mac;
    bool accepts(const Address& a, const std::string& current) const {
        // The table forgets a device while its address is being checked again.
        // Only a different address shows that something else has answered.
        return !mac.empty() && same(source,a) && (current.empty() || current == mac);
    }
};

// A saved device calls with its next offer. Only the other holder of the secret
// can recognize the call. A replay cannot complete the handshake that follows.
inline std::string call(const Saved& saved, const Pairing& next)
{
    auto body = std::string("SHC3") + saved.side() + next.offer + next.publicKey;
    return body + tag(saved.auth(), body);
}
inline bool called(const std::string& data, char from, const std::string& auth, std::string& offer, std::string& key)
{
    if (data.size() < 102 || data.compare(0,4,"SHC3") || data[4] != from ||
        !matches(data, tag(auth, data.substr(0,data.size()-32)))) return false;
    offer = data.substr(5, data.size()-102);
    key = data.substr(data.size()-97, 65);
    return valid_offer(offer);
}

// Finds saved devices without broadcasting a fixed identifier. A query carries
// a truncated proof per saved link and the holder of that link answers it.
template<class Datagram>
class SavedDirectory {
    struct Entry { Saved saved; std::string id, auth; Clock::time_point seen{}; };
    std::mutex mutex;
    std::vector<Entry> entries;
    std::set<std::string> calls;
    Clock::time_point wanted{};
    std::atomic<bool> running{true};
    std::thread worker;

    void run() {
        std::unique_ptr<Datagram> air, out;
        std::string nonces[2], data, offer, key;
        Address from{};
        auto tick = Clock::now();
        while (running) {
            bool idle, asking;
            {
                std::lock_guard lock(mutex);
                idle = entries.empty();
                asking = Clock::now() - wanted < 4s;
            }
            if (idle) { std::this_thread::sleep_for(100ms); continue; }
            try {
                if (!air) { air = std::make_unique<Datagram>(true); out = std::make_unique<Datagram>(); }
            } catch (const std::exception&) {
                air.reset();
                std::this_thread::sleep_for(1s); // Another program may hold the port.
                continue;
            }
            air->wait(asking ? 20 : 200);
            std::lock_guard lock(mutex);
            if (asking && Clock::now() >= tick) {
                nonces[1] = std::exchange(nonces[0], nonce());
                std::string query = "SHQ3" + nonces[0];
                for (const auto& e : entries)
                    query += tag(e.auth, std::string("SHQ3") + e.saved.side() + nonces[0]).substr(0,8);
                out->send(address(INADDR_BROADCAST,discovery_port), query);
                tick = Clock::now() + 1s;
            }
            for (int i = 0; i < 32 && air->read(from,data); ++i) {
                if (data.size() >= 44 && data.size() <= 36+8*saved_limit && data.compare(0,4,"SHQ3") == 0) {
                    const auto asked = data.substr(4,32);
                    for (const auto& e : entries) {
                        const auto proof = tag(e.auth, std::string("SHQ3") + e.saved.other() + asked).substr(0,8);
                        for (size_t at = 36; at + 8 <= data.size(); at += 8)
                            if (data.compare(at,8,proof) == 0) {
                                out->send(from, "SHR3" + tag(e.auth, std::string("SHR3") + e.saved.side() + asked));
                                break;
                            }
                    }
                } else for (auto& e : entries)
                    if (called(data, e.saved.other(), e.auth, offer, key)) {
                        e.seen = Clock::now();
                        calls.insert(e.id);
                    }
            }
            for (int i = 0; i < 64 && out->read(from,data); ++i) {
                if (data.size() != 36 || data.compare(0,4,"SHR3")) continue;
                for (auto& e : entries) for (const auto& n : nonces)
                    if (!n.empty() && matches(data, tag(e.auth, std::string("SHR3") + e.saved.other() + n)))
                        e.seen = Clock::now();
            }
        }
    }
public:
    static constexpr size_t saved_limit = 32;
    SavedDirectory() : worker([this] {
        try { run(); } catch (const std::exception&) {} // Saved devices then stay offline.
    }) {}
    ~SavedDirectory() { running = false; worker.join(); }
    void set(const std::vector<Saved>& saved) {
        std::lock_guard lock(mutex);
        std::vector<Entry> fresh;
        for (const auto& s : saved) {
            if (fresh.size() == saved_limit) break;
            Entry e{s, s.id(), s.auth()};
            for (const auto& old : entries) if (old.id == e.id) e.seen = old.seen;
            fresh.push_back(std::move(e));
        }
        entries = std::move(fresh);
    }
    // Asking keeps the search running for a few seconds.
    std::set<std::string> online() {
        std::lock_guard lock(mutex);
        wanted = Clock::now();
        std::set<std::string> ids;
        for (const auto& e : entries) if (e.seen != Clock::time_point{} && wanted - e.seen < 3500ms) ids.insert(e.id);
        return ids;
    }
    std::set<std::string> take_calls() { std::lock_guard lock(mutex); return std::exchange(calls, {}); }
};
using Directory = SavedDirectory<Socket>;

template<class Datagram>
class AudioEndpoint {
    Datagram socket;
    std::unique_ptr<Pairing> session; // Replaced by the worker under the mutex.
    const std::string name;
    const bool duplex, encrypted, host;
    const Device self;
    Saved saved_link;
    Codec encoder, decoder;
    mutable std::mutex mutex;
    std::deque<std::string> incoming, outgoing;
    std::atomic<bool> running{true}, connected{false};
    std::string message;
    Subscription sub;
    const std::shared_ptr<Playout> playout = std::make_shared<Playout>();
    std::atomic<unsigned> recovered{0}, lost{0};

    // Worker only. Packets wait here while an earlier one is missing.
    std::map<uint64_t,std::string> held;
    uint64_t expected = 0;
    int last_frames = 240;
    Clock::time_point gap{}, ask{};
    // Worker only. Recent packets, in case the other end misses one.
    struct Sent { uint64_t counter = 0; std::string wire; Clock::time_point at{}; int times = 0; };
    std::vector<Sent> recent = std::vector<Sent>(256);
    std::thread worker;

    std::string mode() const { return encrypted ? "  Encrypted" : "  Plain"; }
    std::string invitation() const {
        return "Code " + session->code + "  ID " + session->offer.substr(session->offer.size()-6) + mode();
    }
    void status(std::string s) { std::lock_guard lock(mutex); message = std::move(s); }

    void pair() {
        auto tick = Clock::now();
        std::string data;
        Address from{};
        if (!host) {
            session->deadline = Clock::now()+7s;
            BroadcastBrowser<Datagram> browser;
            while (running && !session->expired()) {
                std::string key;
                if (browser.next(from,data,&key) && data == session->offer && session->prepare(key)) { sub.source = from; break; }
                std::this_thread::sleep_for(10ms);
            }
        }
        while (running && !session->paired) {
            if (session->expired()) throw std::runtime_error(host ? "Invitation expired. Stop and retry" :
                                                               "Check broadcast and code. Stop and retry");
            if (Clock::now() >= tick) {
                bool ok = host ? socket.send(address(INADDR_BROADCAST,discovery_port),session->beacon())
                               : socket.send(sub.source, session->request());
                if (!ok) status("LAN unavailable. Retrying");
                else status(host ? invitation() : "Pairing");
                tick = Clock::now()+400ms;
            }
            if (!socket.read(from,data)) { std::this_thread::sleep_for(10ms); continue; }
            if (host) accept(*session,from,data);
            else if (same(from, sub.source)) {
                sub.mac = neighbour(from);
                if (!sub.mac.empty()) session->confirm(data);
            }
        }
    }
    bool accept(Pairing& invitation, const Address& from, const std::string& data) {
        if (data.size()!=Pairing::joinSize || data.compare(0,4,"JOIN")) return false;
        const auto mac = neighbour(from);
        if (mac.empty()) return false;
        auto reply = invitation.accept(data);
        if (reply.empty()) return false;
        sub = {from,mac};
        socket.send(from,reply);
        return true;
    }

    // Both ends call. The end that displayed the original code hosts, so the
    // other one answers and two simultaneous calls make a single session.
    bool reopen(Clock::duration window) {
        const auto limit = Clock::now()+window;
        const auto auth = saved_link.auth();
        auto next = std::make_unique<Pairing>(saved_link);
        next->deadline = limit;
        const auto knock = call(saved_link,*next);
        const auto adopt = [&](std::unique_ptr<Pairing> fresh) {
            std::lock_guard lock(mutex);
            session = std::move(fresh);
            decoder = Codec(name); // The other end may have restarted its sequence.
            held.clear();
            expected = 0;
            gap = {};
            for (auto& item : recent) item = {};
            incoming.clear();
            outgoing.clear();
            return true;
        };
        std::unique_ptr<Datagram> air;
        if (!saved_link.host) air = std::make_unique<Datagram>(true);
        auto tick = Clock::now();
        std::string data, offer, key;
        Address from{};
        while (running && Clock::now() < limit) {
            if (Clock::now() >= tick) {
                socket.send(address(INADDR_BROADCAST,discovery_port),knock);
                tick = Clock::now()+400ms;
            }
            if (saved_link.host) {
                while (socket.read(from,data)) if (accept(*next,from,data)) return adopt(std::move(next));
            } else while (running && air->read(from,data)) {
                if (!called(data,'H',auth,offer,key) || offer.substr(0,offer.find('@')) != name) continue;
                auto answer = std::make_unique<Pairing>(saved_link,offer);
                if (!answer->prepare(key)) continue;
                const auto caller = from;
                for (int i=0; running && i<100; ++i) {
                    if (i%20 == 0) socket.send(caller,answer->request());
                    while (socket.read(from,data)) {
                        if (!same(from,caller)) continue;
                        const auto mac = neighbour(from);
                        if (mac.empty() || !answer->confirm(data)) continue;
                        sub = {from,mac};
                        return adopt(std::move(answer));
                    }
                    std::this_thread::sleep_for(10ms);
                }
            }
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }

    void run(Socket* bridge, Clock::duration window) {
        if (session) pair();
        else if (!reopen(window)) {
            if (running) throw std::runtime_error("Device offline");
        }
        while (running) {
            exchange(bridge);
            if (!running) return;
            connected = false;
            status("Reconnecting" + mode());
            if (!reopen(120s) && running) throw std::runtime_error("Device offline");
        }
    }

    void deliver(const std::string& raw) {
        if (duplex) {
            std::lock_guard lock(mutex);
            if (incoming.size()>=256) incoming.pop_front();
            incoming.push_back(raw);
            return;
        }
        Packet packet{};
        std::memcpy(packet.data(),raw.data(),raw.size());
        const int frames = decoder.decode(packet,int(raw.size()));
        if (!frames) return;
        last_frames = frames;
        std::int16_t pcm[max_frames*2];
        std::memcpy(pcm,packet.data()+header,frames*frame_bytes);
        playout->push(pcm,frames);
    }
    // Pass packets on in order. An uninterrupted stream is never held back.
    void arrive(uint64_t counter, std::string raw) {
        if (!expected) expected = counter;
        if (counter < expected) { if (!duplex) playout->late(); return; }
        if (!held.empty() && counter < held.rbegin()->first) ++recovered;
        held.emplace(counter,std::move(raw));
        advance();
    }
    void advance() {
        while (!held.empty() && held.begin()->first == expected) {
            deliver(held.begin()->second);
            held.erase(held.begin());
            ++expected;
            gap = {};
        }
        if (!held.empty() && gap == Clock::time_point{}) gap = ask = Clock::now();
    }
    // Ask for missing packets while there is still time to play them.
    void chase(Clock::time_point now) {
        while (!held.empty() && (now-gap > (duplex ? 25ms : 100ms) || held.size() >= 128 ||
                                 (!duplex && playout->starving(now)))) {
            const auto missing = held.begin()->first-expected;
            lost += unsigned(missing);
            if (!duplex) playout->conceal(int(std::min<uint64_t>(missing,8))*last_frames);
            expected = held.begin()->first;
            advance();
        }
        if (held.empty() || now < ask) return;
        uint64_t mask = 0;
        for (int i=1; i<=64 && expected+i < held.rbegin()->first; ++i)
            if (!held.count(expected+i)) mask |= uint64_t(1) << (i-1);
        socket.send(sub.source,session->missing(expected,mask));
        ask = now+7ms;
    }
    void resend(uint64_t first, uint64_t mask) {
        const auto now = Clock::now();
        for (int i=0; i<=64; ++i) {
            if (i && !(mask >> (i-1) & 1)) continue;
            auto& item = recent[(first+i)%recent.size()];
            if (item.counter != first+i || item.times >= 8 || now-item.at < 4ms) continue;
            socket.send(sub.source,item.wire);
            item.at = now;
            ++item.times;
        }
    }

    // Returns when the link is lost. Ends the endpoint when the other end quits.
    void exchange(Socket* bridge) {
        status("Pairing");
        auto tick = Clock::now();
        auto lastSeen = tick;
        Packet packet{};
        std::string data;
        Address from{};
        while (running) {
            if (Clock::now() >= tick) {
                if (Clock::now()-lastSeen > 6s || !sub.accepts(sub.source, neighbour(sub.source))) return;
                socket.send(sub.source,session->heartbeat(self));
                tick = Clock::now() + (connected ? 1s : 200ms);
            }
            for (int i=0; i<128 && socket.read(from,data); ++i) {
                if (!same(from,sub.source)) continue;
                if (session->host && data == session->join) { socket.send(from,session->ack); continue; }
                if (session->live(data,true)) throw std::runtime_error("Stopped by the other device");
                if (session->live(data)) {
                    lastSeen = Clock::now();
                    if (!connected) {
                        // Discard local audio queued while waiting for pairing.
                        if (bridge) for (int j=0; j<512 && bridge->read(from,data); ++j) {}
                        std::lock_guard lock(mutex);
                        saved_link.secret = session->secret;
                        if (!session->remote.id.empty()) saved_link.device = session->remote;
                        message = "Paired " + sub.mac + mode();
                        connected = true;
                    }
                    continue;
                }
                if (!connected) continue;
                uint64_t first = 0, mask = 0;
                if (session->asked(data,first,mask)) {
                    lastSeen = Clock::now();
                    resend(first,mask);
                    continue;
                }
                int n = session->unwrap(data,packet);
                if (!n) continue;
                lastSeen = Clock::now();
                arrive(session->arrived,std::string(reinterpret_cast<const char*>(packet.data()),n));
            }
            chase(Clock::now());
            for (int i=0; connected && i<128; ++i) {
                if (bridge) {
                    if (!bridge->read(from,data)) break;
                    if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;
                } else {
                    std::lock_guard lock(mutex);
                    if (outgoing.empty()) break;
                    data = std::move(outgoing.front());
                    outgoing.pop_front();
                }
                auto wire = session->wrap(data.data(),int(data.size()));
                if (wire.empty()) continue;
                socket.send(sub.source,wire);
                recent[session->sent%recent.size()] = {session->sent,std::move(wire),Clock::now(),0};
            }
            socket.wait(2, connected ? bridge : nullptr);
        }
        for (int i=0; i<3; ++i) socket.send(sub.source,session->heartbeat(self,true));
    }
    std::thread start(Socket* bridge, Clock::duration window) {
        return std::thread([this,bridge,window] {
#ifdef __ANDROID__
            setpriority(PRIO_PROCESS,0,-16); // The level Android gives audio threads.
#endif
            try { run(bridge,window); }
            catch (const std::exception& e) { status(e.what()); connected = false; running = false; }
        });
    }

public:
    AudioEndpoint(const std::string& nameOrOffer, const std::string& code, bool peer = false,
             Socket* bridge = nullptr, bool encrypt = false, Device device = {})
        : session(std::make_unique<Pairing>(nameOrOffer,code,peer,encrypt)),
          name(session->offer.substr(0,session->offer.find('@'))), duplex(session->duplex),
          encrypted(session->encrypted), host(session->host), self(std::move(device)),
          saved_link{name,{},host,host && !duplex,duplex,encrypted,{}}, encoder(name), decoder(encoder),
          message(host ? invitation() : "Finding broadcast"),
          worker(start(bridge,120s)) {}
    // Reopen a saved link. Gives up if the other end stays away for the window.
    AudioEndpoint(const Saved& link, Device device, Socket* bridge = nullptr,
             Clock::duration window = 120s)
        : name(link.name), duplex(link.peer), encrypted(link.encrypted), host(link.host), self(std::move(device)),
          saved_link(link), encoder(name), decoder(encoder), message("Calling" + mode()),
          worker(start(bridge,window)) {}
    ~AudioEndpoint() { running = false; worker.join(); }
    std::string state() { std::lock_guard lock(mutex); return message; }
    bool alive() const { return running; }
    bool paired() const { return connected; }
    std::string id() const { std::lock_guard lock(mutex); return session ? session->offer : ""; }
    // What to keep for next time. False until paired, or if the other end cannot save.
    bool saved(Saved& link) const {
        std::lock_guard lock(mutex);
        if (saved_link.secret.empty() || saved_link.device.id.empty() || self.id.empty()) return false;
        link = saved_link;
        return true;
    }
    bool send_peer(std::string packet) {
        if (!duplex || !running || !connected || packet.size()<header || packet.size()>=Packet{}.size()) return false;
        std::lock_guard lock(mutex);
        if (outgoing.size()>=256) outgoing.pop_front();
        outgoing.push_back(std::move(packet));
        return true;
    }
    std::deque<std::string> receive_peer() {
        std::deque<std::string> batch;
        std::lock_guard lock(mutex);
        if (duplex) batch.swap(incoming);
        return batch;
    }
    void flush_peer() {
        std::lock_guard lock(mutex);
        if (duplex) outgoing.clear();
    }
    bool write(const void* pcm, int frames) {
        if (duplex) return false;
        if (!running) return false;
        if (!connected) return true;
        auto* data = static_cast<const unsigned char*>(pcm);
        Packet packet{};
        while (frames > 0) {
            int n = std::min(frames,240);
            int bytes = encoder.encode(packet,data,n);
            std::lock_guard lock(mutex);
            if (outgoing.size() >= 40) outgoing.pop_front();
            outgoing.emplace_back(reinterpret_cast<char*>(packet.data()),bytes);
            frames -= n;
            if (data) data += n*frame_bytes;
        }
        return true;
    }
    // Always fills the block and never waits. The audio device sets the pace.
    int read(void* pcm, int frames = 240) {
        if (duplex || !running) return 0;
        playout->pull(static_cast<std::int16_t*>(pcm),frames);
        return frames;
    }
    std::shared_ptr<Playout> playback() const { return playout; }
    unsigned packets_lost() const { return lost; }
    unsigned packets_recovered() const { return recovered; }
};
using Endpoint = AudioEndpoint<Socket>;
} // namespace shatter::link
