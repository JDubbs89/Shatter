#include "../../companions/network.hpp"
#include "../../companions/peer.hpp"
#include <fstream>
#include <iostream>

// Act as a second console: echo the channel it is offered back as "Echo", and
// ask for gain changes throughout. Only a grant to edit may let one through.
// The pairing is stored in the given file. With "reopen", call back using it
// and report the access that the console restores without being asked.
int main(int argc, char** argv)
{
    using namespace shatter::link;
    if (argc < 2) return 2;
    const Device self{"00000000000000cc", "Test Console"};
    Saved saved;
    if (argc == 3) {
        std::string line;
        std::ifstream file(argv[1]);
        if (!std::getline(file,line) || !Saved::parse(line,saved)) return 2;
        Endpoint console(saved,self);
        peer::Channels offered;
        for (const auto end = Clock::now()+10s; Clock::now()<end && console.alive(); std::this_thread::sleep_for(5ms))
            for (auto& data : console.receive_peer())
                if (peer::parse_manifest(data,offered) && !offered.empty()) {
                    const auto& channel = offered.begin()->second;
                    std::cout << channel.name << (channel.edit ? " edit" : " route") << std::endl;
                    return offered.size() == 1 ? 0 : 1;
                }
        std::cerr << "no channel was shared again: " << console.state() << '\n';
        return 1;
    }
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
        Endpoint console(id,pin,false,nullptr,0,false,self);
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
            if (saved.name.empty() && console.saved(saved)) std::ofstream(argv[1]) << saved.format() << '\n';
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
