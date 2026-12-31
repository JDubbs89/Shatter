#include "control/tui.hpp"
#include "../../companions/offer.hpp"
#include "control/tui_routes.hpp"
#include "control/tui_peers.hpp"
#include "control/platform/terminal.hpp"
#include "control/platform/bluetooth.hpp"
#include "mixer/channel_snapshot.hpp"
#include "mixer/presentation.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <vector>

namespace shatter::control {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using mixer::ChannelSnapshot;
using mixer::presentation::fit_column;
using mixer::presentation::wrap_text;
using platform::BluetoothMode;
constexpr std::string_view tabs[]{"Mixer", "Inputs", "Outputs", "Health",
#ifndef _WIN32
    "Settings", "Links",
#endif
};
constexpr int tab_count = std::size(tabs);
constexpr int settings_tab = 4;
constexpr int links_tab = 5;
constexpr auto cyan = "\033[1;36m";
constexpr auto dim = "\033[90m";
constexpr auto reset = "\033[0m";

std::string clean(std::string value)
{
    for (char& c : value)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    return value;
}

// Add color after clipping so escape sequences never consume terminal cells.
std::string highlight_link(std::string row)
{
    for (const auto badge : {std::string_view("[PLAY]"), std::string_view("[SEND]"),
                             std::string_view("[P2P IN]"), std::string_view("[P2P OUT]"), std::string_view("[P2P]")}) {
        const auto index = row.find(badge);
        if (index == std::string::npos) continue;
        row.insert(index + badge.size(), "\033[39m");
        row.insert(index, badge == "[PLAY]" ? "\033[96m" : badge == "[SEND]" ? "\033[93m" : "\033[95m");
        break;
    }
    return row;
}

enum class Prompt { none, create, rename, remove, receive, transmit, peer, disconnect };

struct View {
    int tab = 0;
    int selected = 0;
    int top = 0;
    bool scanning = false;
    bool encrypt = false;
    int choice_link = 0;
    std::string offer;
    bool connected = false;
    bool ready = false;
    bool help = false;
    int help_top = 0;
    BluetoothMode mode = BluetoothMode::unavailable;
    BluetoothMode choice = BluetoothMode::quality;

#ifndef _WIN32
    void read_settings()
    {
        mode = platform::bluetooth_mode();
        if (mode != BluetoothMode::unavailable) choice = mode;
    }

    void settings_key(int key)
    {
        if (key == 'r' || key == 'R') {
            read_settings();
            return;
        }
        if (mode == BluetoothMode::unavailable) return;
        if (key == 'j' || key == '+' || key == '=') choice = BluetoothMode::latency;
        if (key == 'k' || key == '-') choice = BluetoothMode::quality;
        if (key == '\r' || key == '\n' || key == ' ') {
            const auto requested = choice;
            const bool saved = platform::save_bluetooth_mode(requested);
            read_settings();
            notice = !saved ? "Could not save Bluetooth mode" :
                     mode != requested ? "Could not verify Bluetooth mode" :
                     mode == BluetoothMode::latency ? "Saved low latency preference" : "Saved high quality preference";
        }
    }
#endif
    RoutePanel panel;
    bool browsing = false;
    bool table = false;
    Prompt prompt = Prompt::none;
    std::string text, edit_scope, edit_id, edit_name;
    bool virtual_mic = false;
    std::string restore_id, restore_scope, select_new, select_link;
    Clock::time_point link_deadline{};

    bool link_prompt() const {
        return prompt == Prompt::transmit || prompt == Prompt::receive ||
               prompt == Prompt::peer || prompt == Prompt::disconnect;
    }
    bool routing() const { return browsing || panel.editing(); }
    std::string backend, show, notice;
    std::vector<ChannelSnapshot> channels;
    std::vector<std::string> lines;

    struct LinkRow { std::string name; bool peer; };
    std::vector<LinkRow> links;
    std::vector<int> link_owner; // Session shown on each wrapped line.
    int link_selected = 0;
    PeerPanel peer;

    void open_peer(std::string name)
    {
        tab = links_tab;
        top = 0;
        scanning = browsing = table = false;
        panel.close();
        peer.show(std::move(name));
    }

    void update_links(const std::string& reply, int width)
    {
        const auto prior = link_selected < static_cast<int>(links.size()) ? links[link_selected].name : "";
        links.clear();
        link_owner.clear();
        std::istringstream sessions(reply);
        std::string line;
        while (std::getline(sessions, line)) {
            std::istringstream fields(line);
            std::string kind, name;
            fields >> kind >> name;
            int owner = -1;
            if (kind == "Peer" || kind == "Receive" || kind == "Send") {
                line.replace(0, kind.size(), kind == "Peer" ? "[P2P]" : kind == "Send" ? "[SEND]" : "[PLAY]");
                owner = static_cast<int>(links.size());
                if (name == prior) link_selected = owner;
                links.push_back({name, kind == "Peer"});
            }
            std::istringstream wrapped(wrap_text(line, width - (owner < 0 ? 0 : 2)));
            while (std::getline(wrapped, line)) {
                lines.push_back(clean(line));
                link_owner.push_back(owner);
            }
        }
        link_selected = std::clamp(link_selected, 0, std::max(0, static_cast<int>(links.size()) - 1));
    }

    void peer_key(const TuiRequest& request, int key)
    {
        const auto* row = peer.current();
        if (key == 27) peer = {};
        else if (key == 'x' || key == 'X') {
            text = peer.name;
            prompt = Prompt::disconnect;
        } else if (!row) return;
        else if (key == ' ' || key == '\r' || key == '\n') {
            if (row->remote) { notice = "Route this channel from Inputs"; return; }
            const auto access = row->access;
            send(request, peer.share_command(), clean(row->name) + (access == "off" ? "  Peer can listen and route" :
                access == "route" ? "  Peer can also change gain and mute" : "  No longer shared"));
        } else if (key == '+' || key == '=' || key == '-' || key == 'm' || key == 'M') {
            const auto command = peer.edit_command(key == 'M' ? 'm' : key);
            if (command.empty()) notice = row->remote ? "The peer allows listening only" : "Adjust your channels in Mixer";
            else send(request, command, "Requested change");
        }
    }

    void update_mixer(const std::string& reply)
    {
        std::istringstream in(reply);
        std::string tag;
        unsigned count = 0;
        std::vector<ChannelSnapshot> fresh;
        bool valid = (in >> tag >> backend >> ready >> count >> std::quoted(show)) && tag == "MIXER";
        for (unsigned i = 0; valid && i < count; ++i) {
            ChannelSnapshot c{};
            valid = static_cast<bool>(in >> c.scope >> std::quoted(c.id) >> std::quoted(c.name)
                                     >> c.gain >> c.muted >> c.level.peak >> c.level.rms);
            if (valid) fresh.push_back(std::move(c));
        }
        unsigned index;
        while (valid && in >> tag && tag == "LINK" && in >> index && index < fresh.size())
            in >> std::quoted(fresh[index].link_kind);
        if (!valid) {
            backend.clear();
            show.clear();
            ready = false;
            fresh.clear();
            if (connected) lines.push_back("Mixer snapshot unavailable. Restart the updated engine.");
        } else if (fresh.empty()) {
            lines.push_back(backend == "pipewire" ? "No channels yet. Start playback to see levels."
                                                  : "Live mixing requires PipeWire. Try Inputs, Outputs or Health.");
        }
        // Follow channel identity when hotplug or stream churn changes row order.
        if (selected < static_cast<int>(channels.size())) {
            const auto& prior = channels[selected];
            const auto it = std::find_if(fresh.begin(), fresh.end(), [&](const auto& c) {
                return c.scope == prior.scope && c.id == prior.id;
            });
            if (it != fresh.end()) selected = static_cast<int>(it - fresh.begin());
        }
        channels = std::move(fresh);
        selected = std::min(selected, std::max(0, static_cast<int>(channels.size()) - 1));
    }

    void refresh(const TuiRequest& request, int width)
    {
        std::string reply;
        browsing = false;
        if (tab == settings_tab) return;
        if (tab == links_tab && peer.open()) {
            reply = request("LINK channels " + peer.name);
            if (peer.update(reply)) { connected = true; return; }
            notice = reply.empty() ? "Engine offline" : clean(reply);
            peer = {};
        }
        if (!scanning && (panel.editing() || (!table && (tab == 1 || tab == 2)))) {
            reply = request("ROUTING-LEVELS");
            if (reply.starts_with("ERR ")) reply = request("ROUTING");
            if (panel.update(reply, tab)) {
                browsing = true;
                connected = true;
                if (!select_new.empty()) {
                    for (int i = 0; i < static_cast<int>(panel.items.size()); ++i)
                        if (panel.items[i].scope == "output" && panel.items[i].name == select_new) panel.selected = i;
                    select_new.clear();
                }
                // The send node can arrive one or two refreshes after module creation.
                if (!select_link.empty() && !panel.editing()) {
                    for (int i = 0; i < static_cast<int>(panel.items.size()); ++i) {
                        const auto& item = panel.items[i];
                        if (item.scope == (tab == 1 ? "app" : "device") && item.name == select_link) {
                            panel.selected = i;
                            select_link.clear();
                            break;
                        }
                    }
                    if (Clock::now() >= link_deadline) select_link.clear();
                }
                if (!restore_id.empty()) {
                    for (int i = 0; i < static_cast<int>(panel.items.size()); ++i)
                        if (panel.items[i].scope == restore_scope && panel.items[i].id == restore_id)
                            panel.selected = i;
                    restore_id.clear();
                }
                return;
            }
            if (panel.editing()) notice = "Channel or route list unavailable";
            panel.close();
        }
        if (tab == 0) reply = request("MIXER");
        else if (tab == links_tab || scanning) reply = request(scanning ? "LINK browse" : "LINK list");
        else if (tab == 3) {
            reply = request("STATUS");
            if (!reply.empty()) reply += "\n" + request("HEALTH");
        } else reply = request(std::string(tab == 1 ? "LIST-IN " : "LIST-OUT ") + std::to_string(width));

        if (!connected && !reply.empty()) notice.clear();
        connected = !reply.empty();
        lines.clear();
        if (tab == 0) update_mixer(reply);
        else {
            if (tab == links_tab && !scanning) update_links(reply, width);
            else {
                std::istringstream text(scanning ? reply : wrap_text(reply, width));
                std::string line;
                while (std::getline(text, line)) lines.push_back(clean(line));
            }
            if (scanning) choice_link = std::clamp(choice_link, 0, std::max(0,int(lines.size())-1));
        }
        if (!connected) {
            channels.clear();
            selected = top = 0;
            lines = {"Engine offline", "", "S  Start engine", "Q  Quit"};
        }
    }

    void back()
    {
        if (tab) restore_id = panel.focus_id;
        restore_scope = panel.focus_scope;
        panel.close();
        browsing = false;
    }

    bool current()
    {
        if (routing() && !panel.editing() && !panel.items.empty()) {
            const auto& item = panel.items[panel.selected];
            edit_scope = item.scope;
            edit_id = item.id;
            edit_name = item.name;
        } else if (!routing() && !tab && !channels.empty()) {
            const auto& c = channels[selected];
            edit_scope = c.scope;
            edit_id = c.id;
            edit_name = c.name;
        } else return false;
        return true;
    }

    bool send(const TuiRequest& request, const std::string& command, std::string success)
    {
        const auto response = request(command);
        if (response.starts_with("OK ")) {
            notice = std::move(success);
            return true;
        }
        notice = response.empty() ? "No response from engine" : clean(response);
        return false;
    }

    void activate(const TuiRequest& request)
    {
        if (!panel.editing()) {
            if (current()) panel.open(edit_scope, edit_id);
            return;
        }
        if (panel.items.empty()) return;
        const auto& item = panel.items[panel.selected];
        if (item.command.empty()) notice = clean(item.detail);
        else send(request, item.command, (item.command.find("-UNASSIGN ") == std::string::npos
                   ? "Connected  " : "Disconnected  ") + clean(item.name));
    }

    void begin(Prompt action)
    {
        if (action != Prompt::create && !current()) return;
        if (action == Prompt::rename && edit_scope != "app" && edit_scope != "stream") {
            notice = "Rename an app or playback stream";
            return;
        }
        if (action == Prompt::remove && (edit_scope != "output" || edit_id == "shatter.speakers")) {
            notice = "Only named outputs can be deleted";
            return;
        }
        prompt = action;
        virtual_mic = false;
        text.clear();
    }

    void edit(const TuiRequest& request, int key)
    {
        notice.clear();
        if (key == 27 || (prompt == Prompt::remove && (key == 'n' || key == 'N' || key == 'q'))) {
            prompt = Prompt::none;
            return;
        }
        std::ostringstream command;
        if (prompt == Prompt::remove) {
            if (key != 'y' && key != 'Y') return;
            command << "OUTPUT-DELETE " << std::quoted(edit_name);
        } else if (key == '\t' && (prompt == Prompt::transmit || prompt == Prompt::peer)) {
            encrypt = !encrypt;
            return;
        } else if (key == '\t' && prompt == Prompt::create) {
            virtual_mic = !virtual_mic;
            return;
        } else if (key == 8 || key == 127) {
            if (!text.empty()) {
                auto i = text.size() - 1;
                while (i && (text[i] & 0xc0) == 0x80) --i;
                text.resize(i);
            }
            return;
        } else if (key != '\r' && key != '\n') {
            if (key >= 32 && key <= 255) {
                if (prompt == Prompt::receive && (key < '0' || key > '9' || text.size() >= 8)) return;
                if (text.size() >= 128) notice = "Name is too long";
                else text += static_cast<char>(key);
            }
            return;
        } else if (text.find_first_not_of(' ') == std::string::npos) {
            notice = "Enter a name";
            return;
        } else if (link_prompt()) {
            const auto action = prompt == Prompt::disconnect ? "stop " :
                                prompt == Prompt::receive ? "receive " : prompt == Prompt::peer ? "peer " : "send ";
            const auto reply = request(std::string("LINK ") + action +
                (prompt == Prompt::receive ? offer + " " : "") + text +
                (encrypt && (prompt == Prompt::peer || prompt == Prompt::transmit) ? " --encrypt" : ""));
            if (reply.starts_with("OK ")) {
                const bool console = prompt == Prompt::peer ||
                    (prompt == Prompt::receive && shatter::link::peer_offer(offer));
                if (prompt == Prompt::disconnect) peer = {};
                if (console) open_peer(prompt == Prompt::receive ? offer.substr(0,offer.find('@')) : text);
                else if (tab != links_tab) {
                    table = false;
                    link_deadline = Clock::now()+3s;
                    select_link = prompt == Prompt::receive ? offer.substr(0,offer.find('@')) : text;
                }
                prompt = Prompt::none;
                notice = console || (tab == links_tab && reply.starts_with("OK Code ")) ? "" : clean(reply.substr(3));
                scanning = false;
                top = 0;
            } else notice = reply.empty() ? "Engine offline" : clean(reply);
            text.clear();
            return;
        } else if (prompt == Prompt::create) {
            command << "OUTPUT-MAKE " << std::quoted(text) << (virtual_mic ? " capture" : " playback");
        } else {
            command << "RENAME " << (edit_scope == "app" ? "APP " : "STREAM ")
                    << std::quoted(edit_id) << ' ' << std::quoted(text);
        }
        if (send(request, command.str(), prompt == Prompt::remove ? "Output deleted" :
                 prompt == Prompt::rename ? "Renamed  " + text : "Output created  " + text)) {
            if (prompt == Prompt::create && !panel.editing()) {
                tab = 2;
                table = false;
                panel.close();
                select_new = text;
            }
            prompt = Prompt::none;
        }
    }


    void adjust(const TuiRequest& request, int key)
    {
        if (panel.editing()) {
            if (panel.items.empty() || key == 'm') return;
            const auto& item = panel.items[panel.selected];
            if (item.send_selector.empty()) {
                notice = "Select an enabled input send";
                return;
            }
            send(request, key == '0' ? "SEND-RESET " + item.send_selector :
                "SEND-INC " + item.send_selector + (key == '-' ? " -1" : " 1"), "");
            return;
        }
        if (!current()) return;
        if (edit_scope == "device") {
            notice = "Adjust the feeding mix in Outputs";
            return;
        }
        std::ostringstream command;
        if (key == 'm') {
            // Read live mute state, even when selecting from the routing tabs.
            if (tab) update_mixer(request("MIXER"));
            for (const auto& c : channels) {
                if (c.scope != edit_scope || c.id != edit_id) continue;
                auto scope = c.scope;
                for (char& ch : scope) if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
                command << "MUTE " << scope << ' ' << std::quoted(c.id) << (c.muted ? " off" : " on");
                send(request, command.str(), tab ? (c.muted ? "Unmuted" : "Muted") : "");
                return;
            }
            notice = "Channel unavailable";
            return;
        }
        command << (key == '0' ? "FADER-SET " : "FADER-INC ") << edit_scope << ' ' << std::quoted(edit_id)
                << (key == '0' ? " 0" : key == '-' ? " -1" : " 1");
        send(request, command.str(), !tab ? "" : key == '0' ? "Gain reset to 0 dB" :
             key == '-' ? "Gain -1 dB" : "Gain +1 dB");
    }
};

std::string level(float value)
{
    return value <= 0 ? "-inf" : std::format("{:.1f}", mixer::meter::to_dbfs(value));
}

std::string meter(float peak, int length)
{
    const auto bar = mixer::presentation::peak_bar(mixer::meter::to_dbfs(peak), length);
    std::string result;
    char last = 0;
    for (char cell : bar) {
        if (cell != last) result += cell == '%' ? "\033[32m" : cell == '|' ? cyan :
            cell == '#' ? (peak >= 1 ? "\033[31m" : "\033[33m") : dim;
        result += cell;
        last = cell;
    }
    return result;
}

std::string mixer_row(const ChannelSnapshot* c, int width, bool selected)
{
    const bool rms = width >= 72;
    const int bar = width >= 54 ? std::min(48, width / 3) : 0;
    const int scope = width >= 48 ? 9 : 0;
    const int name = width - 2 - scope - 8 - 8 - (rms ? 8 : 0) - (bar ? bar + 1 : 0);
    std::string row = selected ? "\033[1;7m> " : "  ";
    const auto badge = c ? link_badge(c->link_kind,c->scope) : "";
    if (scope) row += std::format("{:<{}}", !c ? "Type" : badge.empty() ? c->scope : badge, scope);
    const auto prefix = !scope && !badge.empty() ? badge + " " : "";
    row += std::format("{:<{}}", c ? fit_column(prefix + clean(c->name), name) : "Channel", name);
    if (!badge.empty()) row = highlight_link(std::move(row));
    const auto gain = !c ? "Gain" : c->muted ? "MUTE" : c->gain <= 0 ? "-inf" :
        std::format("{:+.1f}", mixer::presentation::gain_db(c->gain));
    row += std::format("{:>8}", gain);
    if (bar) row += c ? std::string(reset) + " " + meter(c->level.peak, bar) + reset
                      : std::format(" {:<{}}", "Peak | -18 dBFS", bar);
    if (c && c->level.peak >= 1.0F) row += "\033[1;31m";
    row += std::format("{:>8}", c ? level(c->level.peak) : "Peak");
    if (rms) row += std::format("{:>8}", c ? level(c->level.rms) : "RMS");
    return row;
}

// Access and level sit in fixed columns so shared channels stand out.
std::string peer_row(const PeerRow& row, int width, bool selected)
{
    const bool shared = row.remote || row.access != "off";
    const int gain = width >= 44 ? 8 : 0;
    const int name = width - 2 - 10 - 9 - gain;
    std::string text = selected ? "\033[1;7m> " : shared ? "  " : std::string(dim) + "  ";
    text += std::format("{:<10}{:<{}}{:>9}", !shared ? "" : row.remote ? "[P2P IN]" : "[P2P OUT]",
                        fit_column(clean(row.name), name), name,
                        row.access == "edit" ? "Edit" : row.access == "route" ? "Listen" : "Private");
    if (gain) text += std::format("{:>8}", row.muted ? "MUTE" : std::format("{:+} dB", row.db));
    return highlight_link(std::move(text));
}

constexpr std::array<std::string_view, 22> shortcuts{
    "% | #       Peak below / above -18 dBFS", "+/- / 0     Adjust / reset active send",
    "Enter / R   Open routes", "Space       Toggle a route", "Esc         Back or cancel",
    "N           Create output", "Tab         Change type while naming",
    "X           Delete named output", "E           Rename app or stream",
    "M           Mute / unmute", "0           Reset gain to 0 dB", "+ / -       Gain by 1 dB",
    tab_count == 6 ? "5 Settings  6 Device links" : "Tab / 1-4   Change view", "V           Table on Inputs / Outputs",
    tab_count == 6 ? "L           Link input / output   P peer" : "Enter       Edit selected channel",
    "[PLAY] incoming   [SEND] outgoing   [P2P] peer",
    "Up / Down   Select or scroll", "PgUp/PgDn   Scroll a page", "Home/End    First or last",
    "S           Start offline engine", "?           Toggle this help", "Q           Quit, keep audio running"};

// Position every line explicitly so redraws never scroll the terminal.
void draw(View& v, int width, int height)
{
    std::string screen;
    auto line = [&](int y, const std::string& text) {
        screen += std::format("\033[{};1H{}\033[0m\033[K", y, text);
    };
    if (width < 30 || height < 8) {
        line(1, fit_column("Resize to 31x8 or Q to quit", width));
        screen += "\033[J";
    } else {
        const auto state = v.tab == settings_tab ? "SETTINGS" : !v.connected ? "OFFLINE" :
            v.tab || v.routing() ? "CONNECTED" : v.ready ? "LIVE" : "DEGRADED";
        const auto detail = v.tab || !v.connected ? "" : "   " + v.backend + "   " + clean(v.show);
        line(1, cyan + std::string("SHATTER") + reset + "   " + fit_column(state + detail, width - 10));
        std::string nav;
        for (int i = 0; i < tab_count; ++i) {
            nav += i == v.tab ? "\033[1;30;46m" : dim;
            if (width < 34 && i != v.tab) nav += std::format(" {} ", i + 1);
            else nav += std::format(" {} {} ", i + 1, width >= 61 || i == v.tab ? tabs[i] : "");
            nav += reset;
        }
        line(2, nav);
        const bool settings = !v.help && v.tab == settings_tab;
        const bool routes = !v.help && v.routing();
        const bool peering = !v.help && v.tab == links_tab && v.peer.open();
        const bool linking = !v.help && !peering && !v.scanning && v.tab == links_tab && !v.links.empty();
        const bool mixing = !routes && !v.help && v.tab == 0 && !v.channels.empty();
        const int rows = height - 5;
        const int count = static_cast<int>(v.help ? shortcuts.size() : routes ? v.panel.items.size() :
                                           peering ? v.peer.rows.size() : mixing ? v.channels.size() : v.lines.size());
        int& top = v.help ? v.help_top : routes ? v.panel.top : peering ? v.peer.top : v.top;
        const int selected = v.scanning ? v.choice_link : peering ? v.peer.selected : routes ? v.panel.selected : v.selected;
        if (linking) {
            // Keep every wrapped line of the selected session on screen.
            const auto first = std::find(v.link_owner.begin(), v.link_owner.end(), v.link_selected);
            const auto last = std::find(first, v.link_owner.end(), v.link_selected + 1);
            top = std::clamp(top, static_cast<int>(last - v.link_owner.begin()) - rows,
                             std::max(static_cast<int>(first - v.link_owner.begin()),
                                      static_cast<int>(last - v.link_owner.begin()) - rows));
        }
        if (mixing || routes || peering || (v.scanning && !v.help)) top = std::clamp(top, selected - rows + 1, selected);
        top = std::clamp(top, 0, std::max(0, count - rows));
        if (settings) {
            line(3, std::string(cyan) + "Bluetooth playback");
            const bool available = v.mode != BluetoothMode::unavailable;
            const auto option = [&](BluetoothMode mode, const char* label) {
                const bool highlight = available && v.choice == mode;
                return std::string(highlight ? "\033[1;7m> " : "  ") +
                       (v.mode == mode ? "[x] " : "[ ] ") + label;
            };
            line(4, available ? option(BluetoothMode::quality, "High quality") : "Preference unavailable");
            line(5, available ? option(BluetoothMode::latency, "Low latency") : "Check WirePlumber and wpctl");
            for (int y = 6; y <= height - 2; ++y) {
                const auto text = y == 7 ? "Applies to all Bluetooth devices in this desktop session." :
                    y == 8 ? "Low latency may trade sound quality for shorter playback delay." :
                    y == 9 ? "Actual delay depends on the headset and supported codecs." : "";
                line(y, fit_column(text, width));
            }
        } else if (v.prompt == Prompt::none) {
            if (v.help) line(3, std::string(cyan) + "Keyboard shortcuts");
            else if (routes) line(3, std::string(cyan) + fit_column(clean(v.panel.title), width));
            else if (peering) line(3, std::string(cyan) + fit_column("Sharing with " + v.peer.name, width));
            else if (v.tab == links_tab || v.scanning) line(3, std::string(cyan) + (v.scanning ? "LAN broadcasts" : "Device links"));
            else if (mixing) line(3, std::string(dim) + mixer_row(nullptr, width, false));
            else line(3, std::string(dim) + std::string(width, '-'));
            for (int i = 0; i < rows; ++i) {
                const int index = top + i;
                std::string content;
                if (index < count) {
                    if (v.help) content = fit_column(shortcuts[index], width);
                    else if (peering) content = peer_row(v.peer.rows[index], width, index == selected);
                    else if (mixing) content = mixer_row(&v.channels[index], width, index == selected);
                    else if (routes) {
                        const auto& item = v.panel.items[index];
                        content = index == selected ? "\033[1;7m> " : item.label.starts_with("[x]") ? "\033[32m  " : "  ";
                        if (item.level.empty()) content += fit_column(clean(item.label), width - 2);
                        else {
                            const int label_width = width - 12;
                            content += std::format("{:<{}} {:>9}", fit_column(clean(item.label), label_width),
                                                   label_width, item.level);
                        }
                        content = highlight_link(std::move(content));
                    } else if (v.scanning && shatter::link::valid_offer(v.lines[index])) {
                        const auto& id = v.lines[index];
                        content = index == selected ? "\033[1;7m> " : "  ";
                        content += fit_column(std::string(shatter::link::encrypted_offer(id) ? "AES " : "") +
                            (shatter::link::peer_offer(id) ? "[P2P] " : "[SEND] ") +
                            id.substr(0,id.find('@')) + "  " + id.substr(id.size()-6), width-2);
                    } else if (linking && v.link_owner[index] >= 0) {
                        content = (v.link_owner[index] == v.link_selected ? "\033[1;7m> " : "  ") +
                            fit_column(v.lines[index], width - 2);
                    } else content = fit_column(v.lines[index], width);
                } else if (peering && !count && i < 3) {
                    const std::string hints[]{v.peer.paired ? "No channels to share yet" :
                        v.peer.status.empty() ? "Connecting" : v.peer.status, "",
                        v.peer.paired ? "Start playback or add an output." : "Channels appear here after pairing."};
                    content = fit_column(clean(hints[i]), width);
                } else if (routes && !count && i == 0)
                    content = fit_column(v.panel.focus_scope == "device" ? "N  Create a playback mix" : "No channels available",width);
                if (!v.help && !routes && !peering && (v.scanning || v.tab == links_tab))
                    content = highlight_link(std::move(content));
                line(4 + i, content);
            }
        }
        std::string info = v.notice;
        std::string keys = width >= 64 ? "Tab views  Enter routes  +/- gain  M mute  N new  ? help  Q quit"
                                       : "Enter routes  Tab  ? help  Q";
        if (settings) {
            if (info.empty()) info = v.mode == BluetoothMode::unavailable ? "R to retry" :
                "[x] Current preference";
            keys = width >= 52 ? "Up/Down select   Enter save   R refresh   Tab views" : "Arrows  Enter save  R  Tab";
        } else if (v.help) {
            info = "Press ? or Esc to return";
            keys = "Up/Down scroll   Q quit";
        } else if (v.prompt != Prompt::none) {
            const bool remove = v.prompt == Prompt::remove;
            const bool create = v.prompt == Prompt::create;
            const bool link = v.link_prompt();
            const bool sharing = v.prompt == Prompt::transmit || v.prompt == Prompt::peer;
            const bool stop = v.prompt == Prompt::disconnect;
            const std::string heading = link ? (stop ? "Stop device link" :
                v.prompt == Prompt::peer ? "Link another console" :
                v.prompt == Prompt::receive ? "Receive from device" : "Send to device") : remove ? "Delete " + clean(v.edit_name) + "?" :
                create ? (v.virtual_mic ? "New virtual mic" : "New playback output") :
                "Rename " + clean(v.edit_name);
            line(3, std::string(remove ? "\033[1;31m" : cyan) + fit_column(heading, width));
            for (int i = 4; i < height - 1; ++i) line(i, "");
            if (remove) {
                line(4, fit_column("All sends to this output will be removed.", width));
                line(5, fit_column("This cannot be undone.", width));
            } else {
                if (create)
                    line(4, v.virtual_mic ? "  Playback   \033[7m Virtual mic " : "\033[7m Playback \033[0m   Virtual mic");
                else if (sharing) line(4, v.encrypt ? "Channel name   Encryption ON" : "Channel name   Encryption OFF");
                else if (link) line(4, v.prompt == Prompt::receive ? "8-digit code for " + v.offer.substr(0,v.offer.find('@')) : "Channel name");
                else line(4, fit_column(clean(v.edit_id), width));
                // Keep the insertion point visible for names longer than the window.
                const std::string visible = v.prompt == Prompt::receive ? std::string(v.text.size(), '*') : v.text;
                std::string_view tail(visible);
                while (fit_column(tail, width - 9) != tail) {
                    tail.remove_prefix(1);
                    while (!tail.empty() && (tail.front() & 0xc0) == 0x80) tail.remove_prefix(1);
                }
                line(5, (link ? "> " : "Name   ") + std::string(tail) + "_");
            }
            if (info.empty() && link) info = stop ? "Enter the exact link name" :
                v.prompt == Prompt::receive ? (shatter::link::encrypted_offer(v.offer) ? "Encrypted link" : "Unencrypted link") :
                "Advertise for two minutes";
            if (info.empty()) info = remove ? "Delete this output?" : !create ? "Type a new display name" :
                v.virtual_mic ? "Select as a microphone in a recording app" : "Route to speakers or headphones";
            keys = sharing ? "Tab encrypt  Enter OK  Esc" : remove ? "Y delete   N cancel" : create ?
                "Tab type  Enter OK  Esc cancel" : "Enter save   Esc cancel";
        } else if (v.scanning) {
            if (info.empty()) info = "Select the sender or peer";
            keys = "Up/Down  Enter pair  Esc back";
        } else if (peering) {
            const auto* row = v.peer.current();
            if (info.empty()) info = !row ? v.peer.paired ? "Paired" : "Nothing is shared until you choose it" :
                !v.peer.status.empty() ? clean(v.peer.status) :
                row->remote ? row->access == "edit" ? "You can route this and change its gain and mute" :
                                                      "You can listen to and route this" :
                row->access == "edit" ? "Peer can route this and change its gain and mute" :
                row->access == "route" ? "Peer can listen to and route this" : "Private to this console";
            keys = !row ? "X stop link   Esc back" : row->remote ?
                (row->access != "edit" ? "2 Inputs to route   X stop link   Esc" :
                 width >= 54 ? "+/- gain   M mute   2 Inputs to route   X stop   Esc" : "+/- gain  M mute  X stop  Esc") :
                width >= 54 ? "Space private / listen / edit   X stop link   Esc back" : "Space access  X stop  Esc";
        } else if (v.tab == links_tab && v.connected) {
            if (v.lines.size() == 1 && v.lines.front().starts_with("No device links")) {
                if (height >= 9) line(6, fit_column("I   Bring phone or PC audio into Mixer", width));
                if (height >= 10) line(7, fit_column("O   Add a destination in Outputs", width));
                if (height >= 11) line(8, fit_column("P   Pair two consoles, then pick channels", width));
            }
            if (info.empty()) info = !v.links.empty() && v.links[v.link_selected].peer ?
                "Enter to choose shared channels" : "Trusted LAN   Tab to encrypt when sharing";
            keys = width >= 50 ? "I browse   O send   P peer   X stop   Tab views" : "I LAN O out  P peer  X stop";
        } else if (routes) {
            if (info.empty() && count) info = std::format("{}/{}  {}", selected + 1, count,
                                                        clean(v.panel.items[selected].detail));
            if (v.panel.editing() && count && !v.panel.items[selected].level.empty())
                keys = width >= 49 ? "+/- send   0 reset   Space disconnect   Esc back" : "+/- send  0 reset  Space  Esc";
            else if (v.panel.editing())
                keys = width >= 54 ? "Space toggle   [x] on   [-] fixed   N new   Esc back" : "Space toggle   Esc back   ?";
            else if (count && v.panel.items[selected].scope == "device")
                keys = width >= 52 ? "Enter mixes  N new mix  L send  P peer  6 manage links" : "Enter mixes  N new  6 links";
            else if (tab_count == 6 && width >= 64) keys = v.tab == 2 ?
                "Enter routes  L send  P peer  N new  X delete  V table  ? help" :
                "Enter routes  L receive  P peer  E rename  V table  ? help";
            else if (tab_count == 6) keys = v.tab == 2 ? "L send  P peer  N new  Enter" : "L receive  P peer  Enter";
            else if (width >= 64) keys = v.tab == 2 ?
                "Enter routes   N new   X delete   V table   ? help   Q quit" :
                "Enter routes   E rename   V table   ? help   Q quit";
        } else if (mixing) {
            const auto& c = v.channels[v.selected];
            if (info.empty()) {
                const auto badge = link_badge(c.link_kind, c.scope);
                info = std::format("{}/{}  {}  {}  {}", v.selected + 1, count,
                                   badge.empty() ? c.scope : badge + " " + c.scope, c.id, clean(c.name));
            }
        } else {
            if (info.empty() && count) info = std::format("{}-{} / {}", top + 1, std::min(count, top + rows), count);
            keys = v.table ? "V routes   Tab view   Q quit" : "Tab view   ? help   Q quit";
            if (v.table && tab_count == 6 && v.connected)
                keys = v.tab == 1 ? "V routes  L receive  P peer" : "V routes  L send  P peer";
        }
        line(height - 1, std::string(cyan) + fit_column(info, width));
        line(height, fit_column(keys, width));
    }
    std::cout << screen << std::flush;
}
} // namespace

int run_tui(const TuiRequest& request, const std::function<void()>& start)
{
    platform::Terminal terminal;
    View view;
    auto next = Clock::time_point{};
    auto previous = std::pair{0, 0};
    auto launch_deadline = Clock::time_point{};
    bool dirty = true;
    for (;;) {
        const auto size = terminal.size();
        const int width = std::max(1, size.first - 1);
        const int height = size.second;
        if (size != previous) {
            previous = size;
            std::cout << "\033[2J";
            next = {};
            dirty = true;
        }
        if (!view.help && view.prompt == Prompt::none && Clock::now() >= next) {
            try {
                view.refresh(request, width);
                if (view.connected) launch_deadline = {};
                else if (launch_deadline != Clock::time_point{} && Clock::now() >= launch_deadline) {
                    view.notice = "Engine unavailable. Press S to retry.";
                    launch_deadline = {};
                }
            } catch (const std::exception& error) {
                view = {};
                view.lines = {"Control service unavailable", clean(error.what()), "Q  Quit"};
            }
            next = Clock::now() + (view.connected && !view.tab && !view.routing() ? 100ms : 500ms);
            dirty = true;
        }
        if (dirty) draw(view, width, height);
        dirty = false;
        const int key = terminal.read_key(50, view.prompt != Prompt::none);
        if (!key) continue;
        if (key == 3) return 0;
        dirty = true;
        if (view.prompt != Prompt::none) {
            if ((width < 30 || height < 8) && key != 27) continue;
            view.edit(request, key);
            next = {};
            continue;
        }
        if (key == 'q' || key == 'Q') return 0;
        if (key == '?' || (key == 27 && view.help)) {
            view.help = !view.help;
            view.help_top = 0;
            next = {};
            continue;
        }
        const bool numbered = key >= '1' && key < '1' + tab_count;
        const bool navigate = numbered || key == '\t' || key == '[';
        if ((width < 30 || height < 8) && !numbered) continue;
        view.notice.clear();
        view.select_link.clear();
#ifndef _WIN32
        if (view.tab == settings_tab && !view.help && !navigate && key != 27) {
            view.settings_key(key);
            continue;
        }
#endif
        if (key == 'j' || key == 'k' || key == 'd' || key == 'u' || key == 'g' || key == 'G') {
            const bool mixer = !view.tab && !view.channels.empty();
            const bool linking = view.tab == links_tab && !view.scanning && !view.links.empty();
            int& position = view.help ? view.help_top : view.routing() ? view.panel.selected :
                            view.peer.open() ? view.peer.selected : linking ? view.link_selected :
                            view.scanning ? view.choice_link : mixer ? view.selected : view.top;
            const auto count = view.help ? shortcuts.size() : view.routing() ? view.panel.items.size() :
                               view.peer.open() ? view.peer.rows.size() : linking ? view.links.size() : mixer ? view.channels.size() : view.lines.size();
            const int last = std::max(0, static_cast<int>(count) - 1);
            const int step = key == 'd' || key == 'u' ? std::max(1, height - 5) : 1;
            position = key == 'g' ? 0 : key == 'G' ? last :
                std::clamp(position + (key == 'k' || key == 'u' ? -step : step), 0, last);
        } else if (view.help) continue;
        else if (navigate || (view.tab == settings_tab && key == 27)) {
            view.scanning = false;
            view.tab = key == 27 ? 0 : key == '\t' ? (view.tab + 1) % tab_count :
                       key == '[' ? (view.tab + tab_count - 1) % tab_count : key - '1';
            view.top = 0;
            view.table = false;
            view.panel.close();
            view.peer = {};
            view.browsing = false;
#ifndef _WIN32
            if (view.tab == settings_tab) view.read_settings();
#endif
            next = {};
        } else if (tab_count == 6 && view.connected && !view.panel.editing() && !view.scanning &&
                   (view.tab == 1 || view.tab == 2) && (key == 'l' || key == 'L' || key == 'p' || key == 'P')) {
            view.encrypt = false;
            view.text.clear();
            if (key == 'p' || key == 'P') view.prompt = Prompt::peer;
            else if (view.tab == 2) view.prompt = Prompt::transmit;
            else {
                view.scanning = true;
                view.choice_link = view.top = 0;
                next = {};
            }
        } else if (view.peer.open()) {
            view.peer_key(request, key);
            next = {};
        } else if ((view.tab == links_tab || view.scanning) && view.connected) {
            view.encrypt = false;
            if (view.scanning) {
                if (key == 27) { view.scanning = false; view.top = 0; next = {}; }
                else if ((key == '\r' || key == '\n') && view.choice_link < int(view.lines.size()) &&
                         shatter::link::valid_offer(view.lines[view.choice_link])) {
                    view.offer = view.lines[view.choice_link];
                    view.prompt = Prompt::receive;
                }
            } else if (key == 'i' || key == 'I') {
                view.scanning = true;
                view.top = view.choice_link = 0;
                next = {};
            }
            else if ((key == '\r' || key == '\n' || key == ' ') && !view.links.empty()) {
                const auto& link = view.links[view.link_selected];
                if (link.peer) view.open_peer(link.name);
                else view.notice = "Route this link from Inputs or Outputs";
                next = {};
            }
            else if (key == 'o' || key == 'O') view.prompt = Prompt::transmit;
            else if (key == 'p' || key == 'P') view.prompt = Prompt::peer;
            else if (key == 'x' || key == 'X') view.prompt = Prompt::disconnect;
            view.text.clear();
        } else if ((key == 27 || key == 'r' || key == 'R') && view.panel.editing()) {
            view.back();
            next = {};
        } else if ((key == 'v' || key == 'V') && (view.tab == 1 || view.tab == 2)) {
            view.table = !view.table;
            view.panel.close();
            view.top = 0;
            next = {};
        } else if (key == 'r' || key == 'R' || key == '\r' || key == '\n' || key == ' ') {
            view.activate(request);
            next = {};
        } else if ((key == 'n' || key == 'N') && view.connected && (view.routing() || !view.channels.empty())) {
            view.begin(Prompt::create);
        } else if (key == 'e' || key == 'E') {
            view.begin(Prompt::rename);
        } else if (key == 'x' || key == 'X') {
            view.begin(Prompt::remove);
        } else if (!view.connected && Clock::now() >= launch_deadline && (key == 's' || key == 'S')) {
            start();
            launch_deadline = Clock::now() + 8s;
            view.notice = "Starting engine...";
            next = {};
        } else if (key == '0' || key == 'm' || key == 'M' || key == '+' || key == '=' || key == '-') {
            view.adjust(request, key == 'M' ? 'm' : key);
            next = {};
        }
    }
}
} // namespace shatter::control
