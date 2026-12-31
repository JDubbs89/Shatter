#pragma once
#include "vban.hpp"
#include "crypto.hpp"
#include "offer.hpp"
#include "saved.hpp"
#include <array>
#include <chrono>
#include <set>

namespace shatter::link {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

inline bool matches(const std::string& packet, const std::string& signature)
{
    if (packet.size() < signature.size()) return false;
    volatile unsigned diff = 0;
    for (size_t i = 0; i < signature.size(); ++i)
        diff = diff | (packet[packet.size()-signature.size()+i] ^ signature[i]);
    return diff == 0;
}

struct Pairing {
    const bool host;
    const std::string offer;
    const bool duplex, encrypted, sends;
    // Shared secret that reopens this channel later without a code.
    std::string secret;
    Device remote;
    std::string publicKey;
private:
    std::string privateKey, proofKey, sealKey, openKey;
public:
    std::string code;
    std::string client, outbound, inbound;
    Clock::time_point deadline = Clock::now() + 120s;
    std::set<std::string> failures;
    bool paired = false, resumed = false;
    uint64_t sent = 0, received = 0, arrived = 0; // Arrived is the packet unwrapped last.
    std::array<uint64_t,512> seen{};

    Pairing(const std::string& nameOrOffer, const std::string& pin, bool peer = false, bool encrypt = false)
        : host(pin.empty()), offer(host ? nameOrOffer + (encrypt ? (peer ? "@R" : "@E") : (peer ? "@Q" : "@S")) + nonce().substr(1) : nameOrOffer),
          duplex(peer_offer(offer)), encrypted(encrypted_offer(offer)), sends(host), code(host ? pairing_code() : pin),
          client(host ? "" : nonce())
    {
        if (!valid_offer(offer) || !valid_code(code)) throw std::invalid_argument("Check broadcast and eight-digit code");
        generate();
    }

    // Reopen a saved channel. The caller invites, the other end answers its
    // offer. Fresh ephemeral keys protect every session.
    explicit Pairing(const Saved& saved, const std::string& answer = {})
        : host(answer.empty()), offer(host ? saved.name + (saved.encrypted ? (saved.peer ? "@R" : "@E") :
              (saved.peer ? "@Q" : "@S")) + nonce().substr(1) : answer),
          duplex(saved.peer), encrypted(saved.encrypted), sends(saved.sends), secret(saved.secret),
          code(saved.secret), client(host ? "" : nonce()), resumed(true)
    {
        if (!valid_offer(offer) || peer_offer(offer) != duplex || encrypted_offer(offer) != encrypted)
            throw std::invalid_argument("Saved link does not match");
        generate();
    }

    // Bind the invitation, both ephemeral public keys and the code or saved
    // secret to the proofs. HKDF-SHA256 extract and single-block expand.
    bool prepare(const std::string& remoteKey) {
        if (remoteKey == publicKey || privateKey.empty()) return false;
        auto shared = crypto(Operation::agree,privateKey,{},remoteKey);
        if (shared.size()!=32) return false;
        auto transcript = offer + (host ? publicKey + remoteKey : remoteKey + publicKey);
        auto prk = tag(offer,shared);
        proofKey = tag(prk,"SHL3 proof" + transcript + code + char(1));
        return true;
    }
    static constexpr size_t joinSize = 133;

    bool expired() const { return !paired && (Clock::now() >= deadline || failures.size() >= 5); }
    std::string beacon() const { return host && !paired && !expired() ? "SHL3 " + offer + publicKey : ""; }
    std::string request() const {
        if (host || paired || expired() || proofKey.empty()) return {};
        return "JOIN" + client + publicKey + tag(proofKey, "JOIN" + offer + client);
    }

    // The caller pins the UDP endpoint on success. Re-send acknowledgments
    // only for the original subscriber if an acknowledgment was lost.
    std::string ack, join;
    std::string accept(const std::string& packet)
    {
        if (!host || expired() || packet.size() != joinSize || packet.compare(0,4,"JOIN")) return {};
        if (paired) return packet == join ? ack : "";
        auto candidate = packet.substr(4,32);
        if (!prepare(packet.substr(36,publicKey.size())) ||
            !matches(packet,tag(proofKey,"JOIN" + offer + candidate))) {
            if (!resumed) failures.insert(packet);
            return {};
        }
        client = candidate;
        join = packet;
        ack = "ACPT" + tag(proofKey, "ACPT" + offer + client);
        establish();
        return ack;
    }

    bool confirm(const std::string& packet)
    {
        if (host || paired || expired() || proofKey.empty() || packet.size() != 36 || packet.compare(0,4,"ACPT") ||
            !matches(packet, tag(proofKey, "ACPT" + offer + client))) return false;
        establish();
        return true;
    }

    // Both sides must prove possession of their directional key from
    // the registered endpoint before the first audio packet is released.
    uint64_t pulse_tx = 0, pulse_rx = 0;
    // It carries this device's identity. A final QUIT ends the link at once.
    std::string heartbeat(const Device& self = {}, bool quit = false) {
        if (!paired) return {};
        std::string body = quit ? "QUIT" : "LIVE";
        ++pulse_tx;
        for (int i = 0; i < 8; ++i) body.push_back(char(pulse_tx >> (8*i)));
        if (valid_hex(self.id,16)) body += self.id + device_name(self.name);
        return body + tag(outbound, body);
    }
    bool live(const std::string& packet, bool quit = false) {
        if (!paired || packet.size() < 44 || packet.size() > 92 || packet.compare(0,4,quit ? "QUIT" : "LIVE") ||
            !matches(packet, tag(inbound, packet.substr(0,packet.size()-32)))) return false;
        uint64_t next = 0;
        for (int i = 0; i < 8; ++i) next |= uint64_t(uint8_t(packet[4+i])) << (8*i);
        if (next <= pulse_rx) return false;
        pulse_rx = next;
        if (packet.size() > 60 && valid_hex(packet.substr(12,16),16))
            remote = {packet.substr(12,16), device_name(packet.substr(28,packet.size()-60))};
        return true;
    }

    // Asks for packets that did not arrive: the first one and a mask of the
    // 64 that follow it. Older versions ignore this.
    std::string missing(uint64_t first, uint64_t mask) {
        if (!paired) return {};
        std::string body = "MISS";
        ++pulse_tx;
        for (auto value : {pulse_tx,first,mask})
            for (int i = 0; i < 8; ++i) body.push_back(char(value >> (8*i)));
        return body + tag(outbound, body);
    }
    bool asked(const std::string& packet, uint64_t& first, uint64_t& mask) {
        if (!paired || packet.size() != 60 || packet.compare(0,4,"MISS") ||
            !matches(packet, tag(inbound, packet.substr(0,28)))) return false;
        uint64_t values[3]{};
        for (int n = 0; n < 3; ++n)
            for (int i = 0; i < 8; ++i) values[n] |= uint64_t(uint8_t(packet[4+8*n+i])) << (8*i);
        if (values[0] <= pulse_rx) return false;
        pulse_rx = values[0];
        first = values[1];
        mask = values[2];
        return true;
    }

    std::string wrap(const void* data, int bytes)
    {
        if (!pulse_rx || (!sends && !duplex) || bytes < header || bytes >= int(Packet{}.size())) return {};
        if (encrypted && sent >= 0xffffffffULL) throw std::runtime_error("Re-pair to renew encryption keys");
        std::string body = encrypted ? "SEAL" : "DATA";
        ++sent;
        for (int i = 0; i < 8; ++i) body.push_back(char(sent >> (8*i)));
        if (encrypted) {
            auto sealed = crypto(Operation::seal,sealKey,body,std::string(static_cast<const char*>(data),bytes));
            if (sealed.size()!=size_t(bytes+16)) throw std::runtime_error("Encryption failed");
            return body + sealed;
        }
        body.append(static_cast<const char*>(data), bytes);
        return body + tag(outbound, body);
    }

    int unwrap(const std::string& packet, Packet& audio)
    {
        size_t overhead = encrypted ? 28 : 44;
        if (!pulse_rx || (sends && !duplex) || packet.size() < overhead+header ||
            packet.size() >= overhead+audio.size() || packet.compare(0,4,encrypted ? "SEAL" : "DATA")) return 0;
        uint64_t counter = 0;
        for (int i = 0; i < 8; ++i) counter |= uint64_t(uint8_t(packet[4+i])) << (8*i);
        // A resent packet may follow newer ones. Each counter counts once.
        if (counter + seen.size() <= received || seen[counter%seen.size()] == counter) return 0;
        const auto bytes = packet.size()-overhead;
        if (encrypted) {
            auto raw = crypto(Operation::open,openKey,packet.substr(0,12),packet.substr(12));
            if (raw.size()!=bytes) return 0;
            std::memcpy(audio.data(),raw.data(),bytes);
        } else {
            if (!matches(packet,tag(inbound,packet.substr(0,packet.size()-32)))) return 0;
            std::memcpy(audio.data(),packet.data()+12,bytes);
        }
        seen[counter%seen.size()] = arrived = counter;
        received = std::max(received,counter);
        return int(bytes);
    }
private:
    void generate()
    {
        auto pair = crypto(Operation::generate);
        if (pair.size()<=65 || pair.front()!=4) throw std::runtime_error("Cannot initialize link");
        publicKey = pair.substr(0,65);
        privateKey = pair.substr(65);
    }
    void establish()
    {
        if (secret.empty()) secret = hex(tag(proofKey, "SHL3 saved" + offer + client));
        outbound = tag(proofKey, (host ? "HOST" : "SUBS") + offer + client);
        inbound = tag(proofKey, (host ? "SUBS" : "HOST") + offer + client);
        if (encrypted) {
            sealKey = tag(outbound,"SHL3 AES-256-GCM");
            openKey = tag(inbound,"SHL3 AES-256-GCM");
        }
        privateKey.clear();
        proofKey.clear();
        code.clear();
        paired = true;
    }
};
} // namespace shatter::link
