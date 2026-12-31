#pragma once

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace shatter::control {

// One channel in a console peer session. Local rows are ours to share. Remote
// rows were shared by the peer and are only editable if it granted access.
struct PeerRow {
    bool remote = false, muted = false;
    std::string key, access, name;
    int db = 0;
    // A remote revision changes with its permission. Follow the channel itself.
    std::string identity() const { return remote ? key.substr(0, key.find('.')) : key; }
};

struct PeerPanel {
    std::string name, status;
    std::vector<PeerRow> rows;
    bool paired = false;
    int selected = 0, top = 0;

    bool open() const { return !name.empty(); }
    void show(std::string peer) { *this = {}; name = std::move(peer); }
    const PeerRow* current() const { return rows.empty() ? nullptr : &rows[selected]; }

    bool update(const std::string& reply)
    {
        std::istringstream in(reply);
        std::string tag, line;
        in >> tag;
        if (tag == "WAIT") {
            std::getline(in >> std::ws, status);
            paired = false;
            rows.clear();
            selected = top = 0;
            return true;
        }
        if (tag != "PAIRED" || !(in >> line) || line != name) return false;
        std::string message;
        std::getline(in, message);
        message.erase(0, message.find_first_not_of(' '));
        std::vector<PeerRow> fresh;
        while (std::getline(in, line)) {
            if (line.empty()) continue;
            std::istringstream fields(line);
            PeerRow row;
            if (!(fields >> tag >> row.key >> row.access >> row.db >> row.muted >> std::quoted(row.name)) ||
                (tag != "local" && tag != "remote")) return false;
            row.remote = tag == "remote";
            fresh.push_back(std::move(row));
        }
        // What the peer offers comes first, then the channels we can share.
        std::stable_partition(fresh.begin(), fresh.end(), [](const auto& row) { return row.remote; });
        // Start on the first channel to share. Afterwards keep the selection.
        const auto* prior = current();
        const auto it = std::find_if(fresh.begin(), fresh.end(), [&](const auto& row) {
            return prior ? row.remote == prior->remote && row.identity() == prior->identity() : !row.remote;
        });
        if (it != fresh.end()) selected = static_cast<int>(it - fresh.begin());
        rows = std::move(fresh);
        selected = std::clamp(selected, 0, std::max(0, static_cast<int>(rows.size()) - 1));
        status = std::move(message);
        paired = true;
        return true;
    }

    std::string share_command() const
    {
        const auto* row = current();
        if (!row || row->remote) return {};
        return "LINK share " + name + ' ' + row->key +
            (row->access == "off" ? " route" : row->access == "route" ? " edit" : " off");
    }

    std::string edit_command(int key) const
    {
        const auto* row = current();
        if (!row || !row->remote || row->access != "edit") return {};
        return "LINK edit " + name + ' ' + row->key +
            (key == 'm' ? row->muted ? " unmute" : " mute" : key == '-' ? " down" : " up");
    }
};

} // namespace shatter::control
