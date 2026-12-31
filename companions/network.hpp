#pragma once
#include "pairing.hpp"
#include <atomic>
#include <cstdio>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <fcntl.h>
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
    }
    ~Socket() { release(); }
    void release() {
#ifdef _WIN32
        closesocket(fd);
#else
        close(fd);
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
            const bool secure = data.compare(0,5,"SHL2 ") == 0;
            if (ntohs(source.sin_port)<1024 || (secure ? data.size()<70 : data.compare(0,5,"SHL1 ")!=0)) continue;
            auto id = data.substr(5,data.size()-5-(secure ? 65 : 0));
            if (!valid_offer(id) || encrypted_offer(id)!=secure) continue;
            offer = id;
            if (key) *key = secure ? data.substr(data.size()-65) : "";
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
        return !mac.empty() && same(source,a) && current == mac;
    }
};

template<class Datagram>
class AudioEndpoint {
    Datagram socket;
    Pairing session;
    Codec encoder, decoder;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::string> incoming, outgoing;
    std::atomic<bool> running{true}, connected{false};
    std::string message;
    std::thread worker;

    std::string invitation() const {
        return "Code " + session.code + "  ID " + session.offer.substr(session.offer.size()-6) + (session.encrypted ? "  Encrypted" : "  Plain");
    }
    void status(std::string s) { std::lock_guard lock(mutex); message = std::move(s); }
    void run(Socket* bridge, int inputPort) {
        Subscription sub;
        auto tick = Clock::now();
        std::string data;
        Address from{};
        if (!session.host) {
            session.deadline = Clock::now()+7s;
            BroadcastBrowser<Datagram> browser;
            while (running && !session.expired()) {
                std::string key;
                if (browser.next(from,data,&key) && data == session.offer && session.prepare(key)) { sub.source = from; break; }
                std::this_thread::sleep_for(10ms);
            }
        }
        while (running && !session.paired) {
            if (session.expired()) throw std::runtime_error(session.host ? "Invitation expired. Stop and retry" :
                                                               "Check broadcast and code. Stop and retry");
            if (Clock::now() >= tick) {
                bool ok = session.host ? socket.send(address(INADDR_BROADCAST,discovery_port),session.beacon())
                                       : socket.send(sub.source, session.request());
                if (!ok) status("LAN unavailable. Retrying");
                else status(session.host ? invitation() : "Pairing");
                tick = Clock::now()+400ms;
            }
            if (!socket.read(from,data)) { std::this_thread::sleep_for(10ms); continue; }
            if (session.host) {
                if (data.size()!=session.joinSize() || data.compare(0,4,"JOIN")) continue;
                sub.source = from;
                sub.mac = neighbour(from);
                if (sub.mac.empty()) continue;
                auto reply = session.accept(data);
                if (!reply.empty()) socket.send(from,reply);
            } else if (same(from, sub.source)) {
                sub.mac = neighbour(from);
                if (!sub.mac.empty()) session.confirm(data);
            }
        }
        if (!running) return;
        status("Pairing");
        tick = Clock::now();
        auto lastSeen = tick;
        auto local = address(INADDR_LOOPBACK,inputPort);
        Packet packet{};
        while (running) {
            if (Clock::now() >= tick) {
                if (!sub.accepts(sub.source, neighbour(sub.source)))
                    throw std::runtime_error("Neighbour changed. Stop and pair again");
                if (Clock::now()-lastSeen > 6s) throw std::runtime_error("Peer offline. Stop and retry");
                socket.send(sub.source,session.heartbeat());
                tick = Clock::now() + (connected ? 1s : 200ms);
            }
            for (int i=0; i<16 && socket.read(from,data); ++i) {
                if (!same(from,sub.source)) continue;
                if (session.host && data == session.join) { socket.send(from,session.ack); continue; }
                if (session.live(data)) {
                    lastSeen = Clock::now();
                    if (!connected) {
                        // Discard local audio queued while waiting for pairing.
                        if (bridge) for (int j=0; j<512 && bridge->read(from,data); ++j) {}
                        status("Paired " + sub.mac + (session.encrypted ? "  Encrypted" : "  Plain"));
                        connected = true;
                    }
                    continue;
                }
                if (!connected) continue;
                int n = session.unwrap(data,packet);
                if (!n) continue;
                if (session.duplex) {
                    std::lock_guard lock(mutex);
                    if (incoming.size()>=64) incoming.pop_front();
                    incoming.emplace_back(reinterpret_cast<const char*>(packet.data()),n);
                    continue;
                }
                if (!decoder.decode(packet,n)) continue;
                std::string raw(reinterpret_cast<char*>(packet.data()),n);
                if (bridge) bridge->send(local,raw);
                else {
                    std::lock_guard lock(mutex);
                    if (incoming.size() >= 10) incoming.pop_front();
                    incoming.push_back(std::move(raw));
                    ready.notify_one();
                }
            }
            for (int i=0; connected && i<16; ++i) {
                if (bridge) {
                    if (!bridge->read(from,data)) break;
                    if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;
                } else {
                    std::lock_guard lock(mutex);
                    if (outgoing.empty()) break;
                    data = std::move(outgoing.front());
                    outgoing.pop_front();
                }
                auto wire = session.wrap(data.data(),int(data.size()));
                if (!wire.empty()) socket.send(sub.source,wire);
            }
            std::this_thread::sleep_for(2ms);
        }
    }

public:
    AudioEndpoint(const std::string& nameOrOffer, const std::string& code, bool peer = false,
             Socket* bridge = nullptr, int inputPort = 0, bool encrypt = false)
        : session(nameOrOffer,code,peer,encrypt), encoder(session.offer.substr(0,session.offer.find('@'))),
          decoder(encoder), message(session.host ? invitation() : "Finding broadcast"),
          worker([this,bridge,inputPort] {
              try { run(bridge,inputPort); }
              catch (const std::exception& e) { status(e.what()); running = false; }
          }) {}
    ~AudioEndpoint() { running = false; worker.join(); }
    std::string state() { std::lock_guard lock(mutex); return message; }
    bool alive() const { return running; }
    bool paired() const { return connected; }
    std::string id() const { return session.offer; }
    bool send_peer(std::string packet) {
        if (!session.duplex || !running || !connected || packet.size()<header || packet.size()>=Packet{}.size()) return false;
        std::lock_guard lock(mutex);
        if (outgoing.size()>=64) outgoing.pop_front();
        outgoing.push_back(std::move(packet));
        return true;
    }
    std::deque<std::string> receive_peer() {
        std::deque<std::string> batch;
        std::lock_guard lock(mutex);
        if (session.duplex) batch.swap(incoming);
        return batch;
    }
    void flush_peer() {
        std::lock_guard lock(mutex);
        if (session.duplex) outgoing.clear();
    }
    bool write(const void* pcm, int frames) {
        if (session.duplex) return false;
        if (!running) return false;
        if (!connected) return true;
        auto* data = static_cast<const unsigned char*>(pcm);
        Packet packet{};
        while (frames > 0) {
            int n = std::min(frames,240);
            int bytes = encoder.encode(packet,data,n);
            std::lock_guard lock(mutex);
            if (outgoing.size() >= 10) outgoing.pop_front();
            outgoing.emplace_back(reinterpret_cast<char*>(packet.data()),bytes);
            frames -= n;
            if (data) data += n*frame_bytes;
        }
        return true;
    }
    int read(void* pcm) {
        if (session.duplex) return 0;
        std::unique_lock lock(mutex);
        ready.wait_for(lock,100ms,[this]{return !incoming.empty();});
        if (incoming.empty()) return 0;
        auto& packet = incoming.front();
        int bytes = int(packet.size())-header;
        std::memcpy(pcm,packet.data()+header,bytes);
        incoming.pop_front();
        return bytes/frame_bytes;
    }
};
using Endpoint = AudioEndpoint<Socket>;
} // namespace shatter::link
