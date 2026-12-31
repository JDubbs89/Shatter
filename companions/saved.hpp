#pragma once
#include "auth.hpp"
#include "offer.hpp"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace shatter::link {

inline std::string hex(const std::string& bytes)
{
    std::string out;
    for (unsigned char c : bytes) { out += "0123456789abcdef"[c >> 4]; out += "0123456789abcdef"[c & 15]; }
    return out;
}

inline bool valid_hex(const std::string& text, size_t size)
{
    return text.size() == size && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}

// Identifies one installation to the devices it pairs with. Without an id the
// other device does not save the link.
struct Device { std::string id, name; };

// Names arrive from the network and end up in terminals, files and JNI.
inline std::string device_name(const std::string& text)
{
    std::string name;
    for (char c : text) if (c >= 32 && c < 127 && name.size() < 32) name += c;
    name.erase(0, name.find_first_not_of(' '));
    name.erase(name.find_last_not_of(' ') + 1);
    return name.empty() ? "Device" : name;
}

// One paired channel. Both ends hold the same secret. Host is the end that
// displayed the pairing code, which breaks ties when both ends reopen at once.
struct Saved {
    std::string name, secret;
    bool host = false, sends = false, peer = false, encrypted = false;
    Device device;

    std::string id() const { return hex(tag(secret, "SHL3 id")).substr(0, 16); }
    std::string auth() const { return tag(secret, "SHL3 presence"); }
    char side() const { return host ? 'H' : 'S'; }
    char other() const { return host ? 'S' : 'H'; }
    std::string kind() const { return peer ? "peer" : sends ? "send" : "receive"; }
    // Pairing again replaces the entry it supersedes.
    bool replaces(const Saved& old) const {
        return device.id == old.device.id && name == old.name && peer == old.peer && (peer || sends == old.sends);
    }

    std::string format() const {
        std::ostringstream out;
        out << name << ' ' << side() << ' ' << kind() << ' ' << (encrypted ? "aes" : "plain") << ' '
            << secret << ' ' << device.id << ' ' << std::quoted(device.name);
        return out.str();
    }
    static bool parse(const std::string& line, Saved& saved) {
        std::istringstream in(line);
        std::string side, kind, mode, extra;
        Saved s;
        if (!(in >> s.name >> side >> kind >> mode >> s.secret >> s.device.id >> std::quoted(s.device.name)) ||
            (in >> extra) || !valid_offer(s.name + "@S" + std::string(31, '0')) || (side != "H" && side != "S") ||
            (kind != "peer" && kind != "send" && kind != "receive") || (mode != "aes" && mode != "plain") ||
            !valid_hex(s.secret, 64) || !valid_hex(s.device.id, 16)) return false;
        s.device.name = device_name(s.device.name);
        s.host = side == "H";
        s.peer = kind == "peer";
        s.sends = kind == "send";
        s.encrypted = mode == "aes";
        saved = std::move(s);
        return true;
    }
};
} // namespace shatter::link
