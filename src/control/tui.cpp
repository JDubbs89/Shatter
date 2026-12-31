#include "control/tui.hpp"
#include "control/tui_routes.hpp"
#include "control/tui_peers.hpp"
#include "control/tui_devices.hpp"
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
#ifdef _WIN32
constexpr std::string_view tabs[]{"Mixer", "Inputs", "Outputs", "Health"};
constexpr int devices_tab = -1, health_tab = 3, settings_tab = -1;
#else
constexpr std::string_view tabs[]{"Mixer", "Inputs", "Outputs", "Devices", "Health", "Settings"};
constexpr int devices_tab = 3, health_tab = 4, settings_tab = 5;
#endif
constexpr int tab_count = std::size(tabs);
constexpr bool has_devices = devices_tab > 0;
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

enum class Prompt { none, create, rename, remove, receive, transmit, peer, forget };

struct View {
    int tab = 0;
    int selected = 0;
    int top = 0;
    bool encrypt = false;
    std::string offer;
    bool connected = false;
    bool ready = false;
    bool help = false;
    int help_top = 0;
    enum Web { closed, menu, user, password, confirm, issued, rotate, disable };
    Web web = closed;
    std::vector<std::string> web_details;
    std::string web_status, web_mode, login, secret, entry, token;

    void web_key(const TuiRequest& request, int key)
    {
        notice.clear();
        if (web == issued && (key == 'c' || key == 'C')) {
            // OSC 52 keeps the key out of process arguments and shell history.
            constexpr std::string_view alphabet =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string encoded;
            unsigned bits = 0;
            int count = 0;
            for (unsigned char c : token) {
                bits = (bits << 8) | c;
                count += 8;
                while (count >= 6) {
                    count -= 6;
                    encoded += alphabet[(bits >> count) & 63];
                }
            }
            if (count) encoded += alphabet[(bits << (6-count)) & 63];
            while (encoded.size()%4) encoded += '=';
            std::cout << "\033]52;c;" << encoded << "\a" << std::flush;
            notice = "Copy requested. Check terminal clipboard support.";
            return;
        }
        if (key == 27 || web == issued) {
            web = closed;
            entry.clear();
            login.clear();
            secret.clear();
            token.clear();
            return;
        }
        if (web == menu) {
            if (key == 'l' || key == 'L' || key == 'n' || key == 'N') {
                web_mode = key == 'l' || key == 'L' ? "local" : "lan";
                web = user;
            } else if (key == 'd' || key == 'D') web = disable;
            else if ((key == 'k' || key == 'K') && (web_status == "LAN" || web_status == "Local")) web = rotate;
            return;
        }
        if (web == rotate || web == disable) {
            if (key != 'y' && key != 'Y') return;
        } else if (key == 127 || key == 8) {
            if (!entry.empty()) entry.pop_back();
            return;
        } else if (key != '\r' && key != '\n') {
            if (key >= (web == user ? 33 : 32) && key <= 126 && entry.size() < (web == user ? 48u : 128u))
                entry.push_back(static_cast<char>(key));
            return;
        } else if (web == user) {
            if (entry.empty()) { notice = "Choose a username"; return; }
            login = entry;
            entry.clear();
            web = password;
            return;
        } else if (web == password) {
            if (entry.size() < 12) { notice = "Use at least 12 characters"; return; }
            secret = entry;
            entry.clear();
            web = confirm;
            return;
        } else if (entry != secret) {
            entry.clear();
            notice = "Passwords differ. Try again";
            return;
        }
        auto reply = request(web == disable ? "WEB off" : web == rotate ? "WEB rotate" :
                             "WEB " + web_mode + " " + login + " " + secret);
        entry.clear();
        secret.clear();
        login.clear();
        std::istringstream parsed(reply);
        std::string tag;
        web = menu;
        web_details.clear();
        if (!(parsed >> tag >> web_status) || tag != "OK") {
            notice = reply.empty() ? "Engine unavailable" : clean(reply);
            web_status = clean(request("WEB status"));
        } else if (parsed >> token) web = issued;
        else notice = "Portal stopped and credentials revoked";
    }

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
    std::string restore_id, restore_scope, select_new;
    // A device channel to open in Inputs or Outputs, which can appear a moment
    // after the session. In Devices, the session to select.
    std::string open_channel, select_session;
    Clock::time_point open_deadline{};

    bool link_prompt() const {
        return prompt == Prompt::transmit || prompt == Prompt::receive ||
               prompt == Prompt::peer;
    }
    bool routing() const { return browsing || panel.editing(); }
    std::string backend, show, notice;
    std::vector<ChannelSnapshot> channels;
    std::vector<std::string> lines;

    DevicePanel devices;
    PeerPanel peer;

    void open_peer(std::string name)
    {
        tab = devices_tab;
        top = 0;
        browsing = table = false;
        panel.close();
        peer.show(std::move(name));
    }

    void show_session(std::string name)
    {
        tab = devices_tab;
        top = 0;
        browsing = table = false;
        panel.close();
        select_session = std::move(name);
    }

    // Enter does the one useful thing for the selected device.
    void open_device(const TuiRequest& request)
    {
        const auto* row = devices.current();
        if (!row) return;
        if (row->type == DeviceRow::Type::offer) {
            offer = row->id;
            prompt = Prompt::receive;
            text.clear();
        } else if (row->type == DeviceRow::Type::saved) {
            const auto name = row->name;
            const auto target = clean(row->device);
            const bool console = row->peer();
            if (!send(request, "LINK open " + row->id, "Calling " + target)) return;
            if (console) open_peer(name);
            else show_session(name);
        } else if (row->phase == "failed") {
            send(request, "LINK stop " + row->name, "");
        } else if (row->peer()) {
            open_peer(row->name);
        } else if (row->phase == "paired") {
            tab = row->kind == "send" ? 2 : 1;
            table = false;
            open_channel = row->name;
            open_deadline = Clock::now() + 3s;
        } else notice = "Waiting for the other device";
    }

    void remove_device(const TuiRequest& request)
    {
        const auto* row = devices.current();
        if (!row || row->type == DeviceRow::Type::offer) return;
        if (row->type == DeviceRow::Type::session) {
            send(request, "LINK stop " + row->name, "Stopped " + row->name);
            return;
        }
        edit_id = row->id;
        edit_name = row->device + " / " + row->name;
        prompt = Prompt::forget;
        text.clear();
    }

    void peer_key(const TuiRequest& request, int key)
    {
        const auto* row = peer.current();
        if (key == 27) peer = {};
        else if (key == 'x' || key == 'X') {
            if (send(request, "LINK stop " + peer.name, "Stopped " + peer.name)) peer = {};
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

    static int section_rank(const ChannelSnapshot& c)
    {
        const bool device = !link_badge(c.link_kind, c.scope).empty();
        return c.scope == "output" ? device ? 4 : 3 : device ? 2 : c.scope == "capture" ? 1 : 0;
    }
    static std::string section(const ChannelSnapshot& c)
    {
        constexpr std::string_view names[]{"Apps", "Microphones and line inputs", "From other devices",
                                           "Outputs", "To other devices"};
        return std::string(names[section_rank(c)]);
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
        std::stable_sort(fresh.begin(), fresh.end(), [](const auto& a, const auto& b) {
            return section_rank(a) < section_rank(b);
        });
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
        if (tab == devices_tab && peer.open()) {
            reply = request("LINK channels " + peer.name);
            if (peer.update(reply)) { connected = true; return; }
            notice = reply.empty() ? "Engine offline" : clean(reply);
            peer = {};
        }
        if (tab == devices_tab) {
            reply = request("LINK overview");
            lines.clear();
            if (devices.update(reply, select_session)) {
                if (!connected) notice.clear();
                connected = true;
                select_session.clear();
                return;
            }
            devices = {};
            if (reply.starts_with("ERR ")) {
                connected = true;
                lines = {"This engine cannot show devices.", "Restart it to use the updated version."};
                if (reply.find("Device link") != std::string::npos) lines = {clean(reply.substr(4))};
                return;
            }
        } else if (panel.editing() || (!table && (tab == 1 || tab == 2))) {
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
                if (!open_channel.empty() && !panel.editing()) {
                    for (const auto& item : panel.items)
                        if ((tab == 1 ? item.scope == "app" : item.scope == "output" || item.scope == "device") &&
                            item.name == open_channel) {
                            panel.open(item.scope, item.id);
                            open_channel.clear();
                            panel.update(reply, tab);
                            break;
                        }
                    if (Clock::now() >= open_deadline) open_channel.clear();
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
        else if (tab == devices_tab) reply.clear();
        else if (tab == health_tab) {
            reply = request("STATUS");
            if (!reply.empty()) reply += "\n" + request("HEALTH");
        } else reply = request(std::string(tab == 1 ? "LIST-IN " : "LIST-OUT ") + std::to_string(width));

        if (!connected && !reply.empty()) notice.clear();
        connected = !reply.empty();
        lines.clear();
        if (tab == 0) update_mixer(reply);
        else {
            std::istringstream text(wrap_text(reply, width));
            std::string line;
            while (std::getline(text, line)) lines.push_back(clean(line));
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
        if (key == 27 || ((prompt == Prompt::remove || prompt == Prompt::forget) && (key == 'n' || key == 'N' || key == 'q'))) {
            prompt = Prompt::none;
            return;
        }
        std::ostringstream command;
        if (prompt == Prompt::forget) {
            if ((key == 'y' || key == 'Y') && send(request, "LINK forget " + edit_id, "Forgot " + clean(edit_name)))
                prompt = Prompt::none;
            return;
        }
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
            const auto action = prompt == Prompt::receive ? "receive " : prompt == Prompt::peer ? "peer " : "send ";
            const auto reply = request(std::string("LINK ") + action +
                (prompt == Prompt::receive ? offer + " " : "") + text +
                (encrypt && prompt != Prompt::receive ? " --encrypt" : ""));
            if (reply.starts_with("OK ")) {
                const auto name = prompt == Prompt::receive ? offer.substr(0,offer.find('@')) : text;
                // The pairing code stays on screen there until the other device joins.
                if (prompt == Prompt::peer || (prompt == Prompt::receive && shatter::link::peer_offer(offer))) open_peer(name);
                else show_session(name);
                prompt = Prompt::none;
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

constexpr auto shortcuts = std::to_array<std::string_view>({
    "% | #       Peak below / above -18 dBFS", "+/- / 0     Adjust / reset active send",
    "Enter / R   Open routes", "Space       Toggle a route", "Esc         Back or cancel",
    "N           Create output", "Tab         Change type while naming",
    "X           Delete named output", "E           Rename app or stream",
    "M           Mute / unmute", "0           Reset gain to 0 dB", "+ / -       Gain by 1 dB",
    has_devices ? "Tab / 1-6   Change view" : "Tab / 1-4   Change view", "V           Table on Inputs / Outputs",
    has_devices ? "L           Add a device from Inputs or Outputs" : "Enter       Edit selected channel",
    has_devices ? "S / P       In Devices, send to a device / pair a console" : "[x]         Connected route",
    has_devices ? "X           In Devices, stop or forget" : "[-]         Fixed route",
    "[PLAY] incoming   [SEND] outgoing   [P2P] console",
    "Up / Down   Select or scroll", "PgUp/PgDn   Scroll a page", "Home/End    First or last",
    "S           Start offline engine", "?           Toggle this help", "Q           Quit, keep audio running"});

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
        const bool peering = !v.help && v.tab == devices_tab && v.peer.open();
        const bool linking = !v.help && !peering && v.tab == devices_tab && v.connected && v.lines.empty();
        const bool mixing = !routes && !v.help && v.tab == 0 && !v.channels.empty();
        const int rows = height - 5;
        const int items = static_cast<int>(v.help ? shortcuts.size() : routes ? v.panel.items.size() : linking ? v.devices.rows.size() :
                                           peering ? v.peer.rows.size() : mixing ? v.channels.size() : v.lines.size());
        const int selected = linking ? v.devices.selected : peering ? v.peer.selected : routes ? v.panel.selected : v.selected;
        const auto section = [&](int i) {
            return mixing ? View::section(v.channels[i]) : routes ? v.panel.items[i].section : linking ? v.devices.rows[i].section() :
                peering ? std::string(v.peer.rows[i].remote ? "Shared with you" : "Your channels") : std::string();
        };
        // Screen lines: an item, or -1 for the heading above the next item.
        std::vector<int> layout;
        const bool headings = rows >= 8 && items && (linking || peering || section(0) != section(items - 1));
        int selected_line = 0;
        for (int i = 0; i < items; ++i) {
            if (headings && (!i || section(i) != section(i - 1))) layout.push_back(-1);
            if (i == selected) selected_line = static_cast<int>(layout.size());
            layout.push_back(i);
        }
        const int count = static_cast<int>(layout.size());
        int& top = v.help ? v.help_top : routes ? v.panel.top : linking ? v.devices.top : peering ? v.peer.top : v.top;
        if (mixing || routes || peering || linking) {
            const int first = selected_line && layout[selected_line - 1] < 0 ? selected_line - 1 : selected_line;
            top = std::clamp(top, selected_line - rows + 1, first);
        }
        top = std::clamp(top, 0, std::max(0, count - rows));
        if (settings && v.web != View::closed) {
            std::vector<std::string> body;
            if (v.web == View::menu) {
                body = {"Web access   /   " + v.web_status, "L Local   N LAN (all IPv4)",
                        "K Rotate key   D Revoke",
                        "L or N replaces both credentials."};
                for (const auto& detail : v.web_details)
                    for (size_t i=0; i<detail.size(); i+=width) body.push_back(detail.substr(i,width));
            } else if (v.web == View::issued) {
                body = {"Copy API key now. Shown once."};
                for (size_t i=0; i<v.token.size(); i+=width) body.push_back(v.token.substr(i,width));
                body.push_back("https://localhost:8743   /   " + v.web_status);
            } else if (v.web == View::disable || v.web == View::rotate) {
                body = {v.web == View::rotate ? "Replace key and sign out?" : "Disable and revoke access?", "Y  Confirm"};
            } else {
                body = {"Portal setup   /   " + v.web_mode,
                        v.web == View::user ? "Username" : v.web == View::password ? "Password (12+ characters)" : "Repeat password",
                        (v.web == View::user ? v.entry : std::string(v.entry.size(), '*')) + "_"};
            }
            for (int y=3; y<=height-2; ++y)
                line(y, y-3 < static_cast<int>(body.size()) ? fit_column(body[y-3],width) : "");
        } else if (settings) {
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
                const auto text = y == 6 ? "A  Web portal and API access" : y == 7 ? "Applies to all Bluetooth devices in this desktop session." :
                    y == 8 ? "Low latency may trade sound quality for shorter playback delay." :
                    y == 9 ? "Actual delay depends on the headset and supported codecs." : "";
                line(y, fit_column(text, width));
            }
        } else if (v.prompt == Prompt::none) {
            if (v.help) line(3, std::string(cyan) + "Keyboard shortcuts");
            else if (routes) line(3, std::string(cyan) + fit_column(clean(v.panel.title), width));
            else if (peering) line(3, std::string(cyan) + fit_column("Sharing with " + v.peer.name, width));
            else if (v.tab == devices_tab) line(3, std::string(cyan) + "Other devices");
            else if (mixing) line(3, std::string(dim) + mixer_row(nullptr, width, false));
            else line(3, std::string(dim) + std::string(width, '-'));
            for (int i = 0; i < rows; ++i) {
                const int at = top + i;
                std::string content;
                if (at < count && layout[at] < 0) {
                    content = dim + fit_column(section(layout[at + 1]), width);
                } else if (at < count) {
                    const int index = layout[at];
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
                    } else if (linking) {
                        content = highlight_link(device_row(v.devices.rows[index], width, index == selected));
                    } else content = fit_column(v.lines[index], width);
                } else if (peering && !count && i < 3) {
                    const std::string hints[]{v.peer.paired ? "No channels to share yet" :
                        v.peer.status.empty() ? "Connecting" : group_code(v.peer.status), "",
                        v.peer.paired ? "Start playback or add an output." : "Channels appear here after pairing."};
                    content = fit_column(clean(hints[i]), width);
                } else if (linking && !count && i < 5) {
                    constexpr std::string_view hints[]{"No devices yet", "",
                        "S   Send audio to a phone, PC or console", "P   Pair another console and share channels",
                        "    Devices that start sharing appear here"};
                    content = fit_column(hints[i], width);
                } else if (routes && !count && i == 0)
                    content = fit_column(v.panel.focus_scope == "device" ? "N  Create a playback mix" : "No channels available",width);
                line(4 + i, content);
            }
        }
        std::string info = v.notice;
        std::string keys = width >= 64 ? "Tab views  Enter routes  +/- gain  M mute  N new  ? help  Q quit"
                                       : "Enter routes  Tab  ? help  Q";
        if (settings && v.web != View::closed) {
            keys = v.web == View::issued ? "C copy   Esc hide" : "Esc cancel   Enter continue";
            if (info.empty() && v.web == View::menu) info = "HTTPS on port 8743. Use a trusted network.";
        } else if (settings) {
            if (info.empty()) info = v.mode == BluetoothMode::unavailable ? "R to retry" :
                "[x] Current preference";
            keys = width >= 52 ? "A web access   Arrows select   Enter save   R refresh" : "A web  Arrows  Enter save";
        } else if (v.help) {
            info = "Press ? or Esc to return";
            keys = "Up/Down scroll   Q quit";
        } else if (v.prompt != Prompt::none) {
            const bool forget = v.prompt == Prompt::forget;
            const bool remove = v.prompt == Prompt::remove || forget;
            const bool create = v.prompt == Prompt::create;
            const bool link = v.link_prompt();
            const bool sharing = v.prompt == Prompt::transmit || v.prompt == Prompt::peer;
            const std::string heading = link ? (v.prompt == Prompt::peer ? "Link another console" :
                v.prompt == Prompt::receive ? "Receive from device" : "Send to device") : remove ? (forget ? "Forget " : "Delete ") + clean(v.edit_name) + "?" :
                create ? (v.virtual_mic ? "New virtual mic" : "New playback output") :
                "Rename " + clean(v.edit_name);
            line(3, std::string(remove ? "\033[1;31m" : cyan) + fit_column(heading, width));
            for (int i = 4; i < height - 1; ++i) line(i, "");
            if (remove) {
                line(4, fit_column(forget ? "It needs a new pairing code to connect again." : "All sends to this output will be removed.", width));
                line(5, fit_column(forget ? "Your channel routes stay." : "This cannot be undone.", width));
            } else {
                if (create)
                    line(4, v.virtual_mic ? "  Playback   \033[7m Virtual mic " : "\033[7m Playback \033[0m   Virtual mic");
                else if (sharing) line(4, v.encrypt ? "Channel name   Encryption ON" : "Channel name   Encryption OFF");
                else if (link) line(4, v.prompt == Prompt::receive ? "8-digit code for " + v.offer.substr(0,v.offer.find('@')) : "Channel name");
                else line(4, fit_column(clean(v.edit_id), width));
                // Keep the insertion point visible for names longer than the window.
                std::string visible = v.prompt == Prompt::receive ? std::string(v.text.size(), '*') : v.text;
                if (v.prompt == Prompt::receive && visible.size() > 4) visible.insert(4, " ");
                std::string_view tail(visible);
                while (fit_column(tail, width - 9) != tail) {
                    tail.remove_prefix(1);
                    while (!tail.empty() && (tail.front() & 0xc0) == 0x80) tail.remove_prefix(1);
                }
                line(5, (link ? "> " : "Name   ") + std::string(tail) + "_");
            }
            if (info.empty() && link) info = v.prompt == Prompt::receive ? (shatter::link::encrypted_offer(v.offer) ? "Encrypted link" : "Unencrypted link") :
                "A code appears next. You only need it once.";
            if (info.empty()) info = remove ? forget ? "Forget this device?" : "Delete this output?" : !create ? "Type a new display name" :
                v.virtual_mic ? "Select as a microphone in a recording app" : "Route to speakers or headphones";
            keys = v.prompt == Prompt::receive ? "Enter pair   Esc cancel" : sharing ? "Tab encrypt  Enter OK  Esc" : remove ? (forget ? "Y forget   N cancel" : "Y delete   N cancel") : create ?
                "Tab type  Enter OK  Esc cancel" : "Enter save   Esc cancel";
        } else if (peering) {
            const auto* row = v.peer.current();
            if (info.empty()) info = !row ? v.peer.paired ? "Paired" : "Nothing is shared until you choose it" :
                !v.peer.status.empty() ? group_code(clean(v.peer.status)) :
                row->remote ? row->access == "edit" ? "You can route this and change its gain and mute" :
                                                      "You can listen to and route this" :
                row->access == "edit" ? "Peer can route this and change its gain and mute" :
                row->access == "route" ? "Peer can listen to and route this" : "Private to this console";
            keys = !row ? "X stop link   Esc back" : row->remote ?
                (row->access != "edit" ? "2 Inputs to route   X stop link   Esc" :
                 width >= 54 ? "+/- gain   M mute   2 Inputs to route   X stop   Esc" : "+/- gain  M mute  X stop  Esc") :
                width >= 54 ? "Space private / listen / edit   X stop link   Esc back" : "Space access  X stop  Esc";
        } else if (linking) {
            const auto* row = v.devices.current();
            if (info.empty()) info = row ? clean(row->hint()) : "Searching the local network";
            const auto type = row ? row->type : DeviceRow::Type::offer;
            const std::string enter = !row ? "" : type == DeviceRow::Type::offer ? "Enter pair   " :
                type == DeviceRow::Type::saved ? "Enter connect   X forget   " : "Enter open   X stop   ";
            keys = enter + (width >= 60 ? "S send to device   P pair console" : "S send  P pair");
        } else if (routes) {
            if (info.empty() && count) info = std::format("{}/{}  {}", selected + 1, items,
                                                        clean(v.panel.items[selected].detail));
            if (v.panel.editing() && count && !v.panel.items[selected].level.empty())
                keys = width >= 49 ? "+/- send   0 reset   Space disconnect   Esc back" : "+/- send  0 reset  Space  Esc";
            else if (v.panel.editing())
                keys = width >= 54 ? "Space toggle   [x] on   [-] fixed   N new   Esc back" : "Space toggle   Esc back   ?";
            else if (width >= 64) keys = v.tab == 2 ?
                std::string("Enter routes   N new   X delete   ") + (has_devices ? "L send to device   " : "") + "? help" :
                std::string("Enter routes   E rename   ") + (has_devices ? "L add device   " : "") + "? help   Q quit";
            else keys = v.tab == 2 ? "Enter routes  N new  L send  ?" : "Enter routes  E rename  ?";
        } else if (mixing) {
            const auto& c = v.channels[v.selected];
            if (info.empty()) {
                const auto badge = link_badge(c.link_kind, c.scope);
                info = std::format("{}/{}  {}  {}  {}", v.selected + 1, items,
                                   badge.empty() ? c.scope : badge + " " + c.scope, c.id, clean(c.name));
            }
        } else {
            if (info.empty() && count) info = std::format("{}-{} / {}", top + 1, std::min(count, top + rows), count);
            keys = v.table ? "V routes   Tab view   Q quit" : "Tab view   ? help   Q quit";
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
        const int key = terminal.read_key(50, view.prompt != Prompt::none || view.web != View::closed);
        if (!key) continue;
        if (key == 3) return 0;
        dirty = true;
        if (view.web != View::closed) {
            if ((width >= 30 && height >= 8) || key == 27) view.web_key(request,key);
            continue;
        }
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
        view.open_channel.clear();
#ifndef _WIN32
        if (view.tab == settings_tab && !view.help && !navigate && key != 27) {
            if (key == 'a' || key == 'A') {
                view.web = View::menu;
                view.web_details.clear();
                std::istringstream state(request("WEB info"));
                if (!std::getline(state,view.web_status)) view.web_status = "Unavailable";
                view.web_status = clean(view.web_status);
                for (std::string detail; std::getline(state,detail);)
                    view.web_details.push_back(clean(detail));
            } else view.settings_key(key);
            continue;
        }
#endif
        if (key == 'j' || key == 'k' || key == 'd' || key == 'u' || key == 'g' || key == 'G') {
            const bool mixer = !view.tab && !view.channels.empty();
            const bool linking = view.tab == devices_tab;
            int& position = view.help ? view.help_top : view.routing() ? view.panel.selected :
                            view.peer.open() ? view.peer.selected : linking ? view.devices.selected : mixer ? view.selected : view.top;
            const auto count = view.help ? shortcuts.size() : view.routing() ? view.panel.items.size() :
                               view.peer.open() ? view.peer.rows.size() : linking ? view.devices.rows.size() : mixer ? view.channels.size() : view.lines.size();
            const int last = std::max(0, static_cast<int>(count) - 1);
            const int step = key == 'd' || key == 'u' ? std::max(1, height - 5) : 1;
            position = key == 'g' ? 0 : key == 'G' ? last :
                std::clamp(position + (key == 'k' || key == 'u' ? -step : step), 0, last);
        } else if (view.help) continue;
        else if (navigate || (view.tab == settings_tab && key == 27)) {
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
        } else if (has_devices && view.connected && !view.panel.editing() &&
                   (view.tab == 1 || view.tab == 2) && (key == 'l' || key == 'L')) {
            if (view.tab == 2) {
                view.encrypt = false;
                view.text.clear();
                view.prompt = Prompt::transmit;
            } else {
                view.show_session({});
                view.notice = "Choose a saved device or a nearby one";
                next = {};
            }
        } else if (view.peer.open()) {
            view.peer_key(request, key);
            next = {};
        } else if (view.tab == devices_tab && view.connected) {
            if (key == '\r' || key == '\n' || key == ' ') view.open_device(request);
            else if (key == 'x' || key == 'X') view.remove_device(request);
            else if (key == 's' || key == 'S' || key == 'p' || key == 'P') {
                view.encrypt = false;
                view.text.clear();
                view.prompt = key == 'p' || key == 'P' ? Prompt::peer : Prompt::transmit;
            } else if (key == 27) view.tab = 0;
            next = {};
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
