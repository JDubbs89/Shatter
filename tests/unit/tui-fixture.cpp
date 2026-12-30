#include "control/tui.hpp"

#include <string>

int main()
{
    bool started = false;
    bool reordered = false;
    bool muted = false;
    bool direct = false, device = false, created = false, app_on = true;
    bool renamed = false, unplugged = false;
    int frame = 0, send_db = 0;
    const auto request = [&](std::string_view command) -> std::string {
        if (!started) return {};
        if (command == "MIXER") {
            const std::string app = "app \"app-A\" \"Browser\" 1 0 0.1 0.01\n";
            const std::string output = std::string("output \"shatter.speakers\" \"Speakers\" 1 ") +
                (muted ? "1" : "0") + " 0.4 0.2\n";
            return "MIXER pipewire 1 2 \"show-" + std::to_string(++frame) + "\"\n" +
                (reordered ? output + app : app + output);
        }
        if (command == "FADER-INC output \"shatter.speakers\" 1") {
            reordered = true;
            return "OK gain\n";
        }
        if (reordered && command == "MUTE OUTPUT \"shatter.speakers\" on") {
            muted = true;
            return "OK muted\n";
        }
        if (command == "SEND-INC app \"app-A\" \"shatter.speakers\" -1") {
            --send_db;
            return "OK updated\n";
        }
        if (command == "SEND-RESET app \"app-A\" \"shatter.speakers\"") {
            send_db = 0;
            return "OK updated\n";
        }
        if (command == "ROUTING-LEVELS") {
            std::string rows =
                std::string("app app-A ") + (renamed ? "Quiet" : "Browser") + " app - " +
                (app_on ? "1 shatter.speakers " + std::to_string(send_db) : "0") + "\n" +
                "stream stream-1 Music stream app-A " + (direct ? "1 shatter.speakers -3" : "0") + "\n" +
                "capture source-B Microphone capture - 0\n"
                "output shatter.speakers Speakers default - 1 device-A\n"
                "output shatter.output.1 Desk playback - " + (device ? "1 device-A" : "0") + "\n";
            if (created) rows += "output shatter.output.2 \"Quick Mic\" \"virtual mic\" - 0\n";
            if (!unplugged) rows += "device device-B Bluetooth device - 0\n";
            rows += "device device-A Headphones device - 0\n";
            return "ROUTING-LEVELS " + std::to_string(7 + created - unplugged) + "\n" + rows;
        }
        if (command == "APP-OUTPUT-UNASSIGN \"app-A\" \"shatter.speakers\"") app_on = false;
        else if (command == "APP-OUTPUT-ASSIGN \"app-A\" \"shatter.speakers\"") app_on = true;
        else if (command == "INPUT-OUTPUT-ASSIGN stream \"stream-1\" \"shatter.speakers\"") direct = true;
        else if (command == "INPUT-OUTPUT-UNASSIGN stream \"stream-1\" \"shatter.speakers\"") direct = false;
        else if (command == "OUTPUT-DEVICE-ASSIGN \"shatter.output.1\" \"device-B\"") {
            unplugged = true;
            return "ERR Bluetooth disconnected\n";
        } else if (command == "OUTPUT-DEVICE-ASSIGN \"shatter.output.1\" \"device-A\"") device = true;
        else if (command == "OUTPUT-DEVICE-UNASSIGN \"shatter.output.1\" \"device-A\"") device = false;
        else if (command == "OUTPUT-MAKE \"Quick Mic\" capture") created = true;
        else if (command == "OUTPUT-DELETE \"Quick Mic\"") created = false;
        else if (command == "RENAME APP \"app-A\" \"Quiet\"") renamed = true;
        else if (command == "FADER-SET app \"app-A\" 0") return "OK reset\n";
        else if (command.starts_with("INPUT-OUTPUT-ASSIGN capture")) return "ERR test capture error\n";
        else {
            if (command.starts_with("LIST-IN ")) return "Input channels\n";
            if (command.starts_with("LIST-OUT ")) return "Playback sinks\n";
            if (command == "STATUS") return "Current show\n";
            if (command == "HEALTH") return "Xrun counters\n";
            return "ERR unexpected command\n";
        }
        return "OK updated\n";
    };
    return shatter::control::run_tui(request, [&] { started = true; });
}
