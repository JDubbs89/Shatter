#include "../../companions/network.hpp"
#include <fstream>
#include <iostream>

// Act as a phone that saves its pairing. With a code on standard input it
// pairs and stores the link. Later runs use the stored link:
//   call  reopens it from this end.
//   wait  stays online and answers when the console opens it.
// Exits with success once it hears audio on the link.
int main(int argc, char** argv)
{
    using namespace shatter::link;
    if (argc != 3) return 2;
    const std::string mode = argv[1];
    const Device self{"00000000000000bb", "Test Phone"};
    const auto limit = Clock::now() + 20s;
    std::unique_ptr<Endpoint> link;
    Saved saved;
    if (mode == "pair") {
        std::string pin;
        std::getline(std::cin, pin);
        Browser browser;
        Address from;
        for (std::string id; !link && Clock::now() < limit; std::this_thread::sleep_for(10ms))
            if (browser.next(from, id) && id.find("Phone@") == 0 && neighbour(from) == "local")
                link = std::make_unique<Endpoint>(id, pin, false, nullptr, 0, false, self);
    } else {
        std::string line;
        std::ifstream file(argv[2]);
        if (!std::getline(file, line) || !Saved::parse(line, saved)) return 2;
        if (mode == "wait") {
            Directory directory;
            directory.set({saved});
            while (directory.take_calls().empty())
                if (Clock::now() > limit) { std::cerr << "never called\n"; return 1; }
                else std::this_thread::sleep_for(20ms);
        }
        link = std::make_unique<Endpoint>(saved, self);
    }
    std::array<std::int16_t, max_frames * 2> pcm{};
    while (link && link->alive() && Clock::now() < limit) {
        int peak = 0;
        for (int i = link->read(pcm.data()) * 2; i-- > 0;) peak = std::max(peak, std::abs(int(pcm[i])));
        if (peak < 1000) continue;
        if (!link->saved(saved)) return 1;
        std::ofstream(argv[2]) << saved.format() << '\n';
        std::cout << "heard " << saved.device.name << std::endl;
        std::this_thread::sleep_for(1500ms); // Let the console look at the open link.
        return 0;
    }
    std::cerr << (link ? link->state() : "no invitation") << '\n';
    return 1;
}
