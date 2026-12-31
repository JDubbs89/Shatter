#include "../../companions/network.hpp"
#include "../../companions/peer.hpp"
#include <iostream>

// Act as a second console: echo the channel it is offered back as "Echo", and
// ask for gain changes throughout. Only a grant to edit may let one through.
int main()
{
    using namespace shatter::link;
    std::string pin;
    if (!std::getline(std::cin,pin) || !valid_code(pin)) return 1;
    Browser browser;
    const auto limit = Clock::now()+25s;
    while (Clock::now()<limit) {
        Address sender;
        std::string id;
        if (!browser.next(sender,id) || id.find("TestLink@Q") != 0 || neighbour(sender) != "local") {
            std::this_thread::sleep_for(10ms);
            continue;
        }
        Endpoint console(id,pin);
        peer::Channels offered;
        peer::Channel echo;
        echo.id = echo.revision = 1;
        echo.name = "Echo";
        bool changed = false;
        auto tick = Clock::now();
        while (Clock::now()<limit && console.alive()) {
            for (auto& data : console.receive_peer()) {
                if (peer::parse_manifest(data,offered)) continue;
                if (!peer::audio_id(data)) continue;
                data[4] = 1;
                data[5] = data[6] = data[7] = 0;
                console.send_peer(data);
            }
            if (console.paired() && Clock::now()>=tick) {
                console.send_peer(peer::manifest({{1,echo}}));
                for (auto [key,channel] : offered) {
                    if (changed) break;
                    changed = channel.edit;
                    channel.edit = true; // Forge the request while listening only.
                    console.send_peer(peer::request(channel,"down"));
                }
                tick = Clock::now()+200ms;
            }
            std::this_thread::sleep_for(2ms);
        }
        return 0;
    }
    return 1;
}
