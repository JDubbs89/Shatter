#include "control/tui.hpp"

#include <string>

int main()
{
    bool started = false, peer = false;
    bool reordered = false;
    bool muted = false;
    bool direct = false, device = false, created = false, app_on = true;
    bool forgotten = false, called = false, receiving = false, sending = false, routed = false, fed = false;
    bool renamed = false, unplugged = false;
    std::string access = "off";
    int sends = 0, frame = 0, send_db = 0, polls = 0, remote_db = 0;
    const auto request = [&](std::string_view command) -> std::string {
        if (!started) return {};
        if (command == "WEB info") return "Off\n";
        if (command == "WEB local operator long password") return "OK Local test-token\n";
        if (command == "LINK channels Studio") {
            if (!peer) return "ERR Unknown console peer\n";
            if (++polls < 3) return "WAIT Code 01234567  ID aaaaaa  Encrypted\n";
            return "PAIRED Studio \nlocal app:app-A " + access + " 0 0 Browser\n"
                "local output:shatter.speakers off 0 0 Speakers\n"
                "remote 4.5 route -3 0 Discord\nremote 6.7 edit " + std::to_string(remote_db) + " 0 Guitar\n";
        }
        if (command == "LINK share Studio app:app-A route") { access = "route"; return "OK Access updated\n"; }
        if (command == "LINK share Studio app:app-A edit") { access = "edit"; return "OK Access updated\n"; }
        if (command == "LINK share Studio app:app-A off") { access = "off"; return "OK Access updated\n"; }
        if (command == "LINK edit Studio 6.7 down") { --remote_db; return "OK Requested change\n"; }
        if (command == "LINK overview") {
            std::string rows = "LINKS\n";
            if (peer) rows += "session Studio peer aes paired \"Paired local\" \"\"\n";
            if (receiving) rows += "session Phone receive plain paired \"Paired local\" \"Pixel\"\n";
            if (sending) rows += ++sends < 3 ? "session Return send plain code \"01234567 c0ffee\" \"\"\n" :
                "session Return send plain paired \"Paired local\" \"Tablet\"\n";
            if (called) rows += "session Car send aes waiting \"Calling\" \"Old phone\"\n";
            else if (!forgotten) rows += "saved 00000000000000aa Car send aes offline \"Old phone\"\n";
            rows += "saved 00000000000000bb Voice receive plain online \"Laptop\"\n";
            if (!receiving) rows += "offer Phone@Saaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n";
            return rows;
        }
        if (command == "LINK open 00000000000000aa") { called = true; return "OK Calling\n"; }
        if (command == "LINK stop Car") { called = false; return "OK stopped\n"; }
        if (command == "LINK forget 00000000000000aa") { forgotten = true; return "OK Forgot\n"; }
        if (command == "LINK peer Studio --encrypt") { peer = true; return "OK linked\n"; }
        if (command == "LINK stop Studio") { peer = false; return "OK stopped\n"; }
        if (command == "LINK receive Phone@Saaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 01234567") { receiving = true; return "OK listening\n"; }
        if (command == "LINK send Return") { sending = true; return "OK ready\n"; }
        if (command == "MIXER") {
            const std::string app = "app \"app-A\" \"Browser\" 1 0 0.1 0.01\n";
            const std::string output = std::string("output \"shatter.speakers\" \"Speakers\" 1 ") +
                (muted ? "1" : "0") + " 0.4 0.2\n";
            const std::string link = peer || receiving ?
                std::string("app app-phone Alias 1 0 0.1 0.01\nLINK 2 ") +
                    (peer ? "\"peer link\"" : "\"device link\"") + "\n" : "";
            return "MIXER pipewire 1 " + std::to_string(link.empty() ? 2 : 3) +
                " \"show-" + std::to_string(++frame) + "\"\n" + (reordered ? output + app : app + output) + link;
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
                std::to_string(app_on + fed) + (app_on ? " shatter.speakers" : "") + (fed ? " shatter.output.3" : "") +
                (app_on ? " " + std::to_string(send_db) : "") + (fed ? " 0" : "") + "\n" +
                "stream stream-1 Music stream app-A " + (direct ? "1 shatter.speakers -3" : "0") + "\n" +
                "capture source-B Microphone capture - 0\n"
                "output shatter.speakers Speakers default - 1 device-A\n"
                "output shatter.output.1 Desk playback - " + (routed ? "1 device-link" : device ? "1 device-A" : "0") + "\n";
            if (created) rows += "output shatter.output.2 \"Quick Mic\" \"virtual mic\" - 0\n";
            if (!unplugged) rows += "device device-B Bluetooth device - 0\n";
            rows += "device device-A Headphones device - 0\n";
            if (peer || receiving) rows += std::string("app app-phone ") + (peer ? "\"Studio / Guitar\" \"peer link\"" : "Phone \"device link\"") +
                " - 1 shatter.speakers -2\n";
            if (sending) rows += "output shatter.output.3 Return \"device link\" - 1 device-link\n"
                "device device-link Return \"device link\" - 0\n";
            return "ROUTING-LEVELS " + std::to_string(7 + created - unplugged + (peer || receiving) + 2 * sending) + "\n" + rows;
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
        else if (command == "OUTPUT-DEVICE-ASSIGN \"shatter.output.1\" \"device-link\"") routed = true;
        else if (command == "OUTPUT-DEVICE-UNASSIGN \"shatter.output.1\" \"device-link\"") routed = false;
        else if (command == "APP-OUTPUT-ASSIGN \"app-A\" \"shatter.output.3\"") fed = true;
        else if (command == "APP-OUTPUT-UNASSIGN \"app-A\" \"shatter.output.3\"") fed = false;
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
