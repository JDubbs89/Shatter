#pragma once
#include <string>
namespace shatter::link {
inline bool encrypted_offer(const std::string& id) {
    return id.find("@E") != std::string::npos || id.find("@R") != std::string::npos;
}
inline bool peer_offer(const std::string& id) {
    return id.find("@Q") != std::string::npos || id.find("@R") != std::string::npos;
}

inline bool valid_code(const std::string& code)
{
    return code.size() == 8 && code.find_first_not_of("0123456789") == std::string::npos;
}

// Public identifier. The random suffix disambiguates identical channel names.
inline bool valid_offer(const std::string& offer)
{
    const auto i = offer.find('@');
    if (i < 1 || i > 15 || offer.size() != i + 33 || (offer[i+1] != 'Q' && offer[i+1] != 'S' && !encrypted_offer(offer)) ||
        offer.find_first_not_of("0123456789abcdef", i+2) != std::string::npos) return false;
    if (offer.front() == '-' || offer.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != i) return false;
    return true;
}

}
