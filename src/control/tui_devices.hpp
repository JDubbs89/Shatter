#pragma once

#include "../../companions/offer.hpp"
#include "mixer/presentation.hpp"
#include <algorithm>
#include <format>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace shatter::control {

// Pairing codes read more easily as 0123 4567.
inline std::string group_code(std::string text)
{
    const auto at = text.find("Code ");
    if (at != std::string::npos && shatter::link::valid_code(text.substr(at + 5, 8))) text.insert(at + 9, " ");
    return text;
}

// One row of the Devices tab: an open session, a saved device that can be
// opened again without a code, or an invitation another device is showing.
struct DeviceRow {
    enum class Type { session, saved, offer } type = Type::session;
    std::string id, name, kind, phase, detail, device;
    bool encrypted = false;

    bool peer() const { return kind == "peer"; }
    std::string badge() const { return peer() ? "[P2P]" : kind == "send" ? "[SEND]" : "[PLAY]"; }
    std::string section() const {
        return type == Type::session ? "Open" : type == Type::saved ? "Saved devices" : "Nearby, needs a code";
    }
    std::string code() const { return detail.size() < 8 ? "" : detail.substr(0, 4) + " " + detail.substr(4, 4); }
    std::string state() const {
        if (type == Type::offer) return "ID " + detail;
        if (type == Type::saved) return phase == "online" ? "Online" : "Offline";
        return phase == "paired" ? detail.ends_with(" ms") ? "Connected  " + detail : "Connected" : phase == "code" ? "Code " + code() : detail;
    }
    std::string hint() const {
        const std::string mode = encrypted ? "   Encrypted" : "   Not encrypted";
        if (type == Type::offer) return "Enter to pair, then match ID " + detail + mode;
        if (type == Type::saved) return (phase == "online" ? "Enter to connect" : "Open Shatter on that device, or Enter to call it") + mode;
        if (phase == "code") return "Enter " + code() + " on the other device   ID " + detail.substr(std::min<size_t>(9, detail.size())) + mode;
        if (phase == "paired") return (peer() ? "Enter to choose shared channels" : kind == "send" ?
            "Enter to choose what to send" : "Enter to choose where it plays") + mode;
        return phase == "failed" ? "Enter to dismiss" : "Waiting for the other device" + mode;
    }
};

struct DevicePanel {
    std::vector<DeviceRow> rows;
    int selected = 0, top = 0;
    const DeviceRow* current() const { return rows.empty() ? nullptr : &rows[selected]; }

    bool update(const std::string& reply, const std::string& focus)
    {
        std::istringstream in(reply);
        std::string line, type, mode;
        if (!std::getline(in, line) || line != "LINKS") return false;
        std::vector<DeviceRow> fresh;
        while (std::getline(in, line)) {
            std::istringstream fields(line);
            DeviceRow row;
            fields >> type;
            if (type == "session") {
                if (!(fields >> row.name >> row.kind >> mode >> row.phase >> std::quoted(row.detail) >> std::quoted(row.device))) return false;
                row.id = row.name;
            } else if (type == "saved") {
                row.type = DeviceRow::Type::saved;
                if (!(fields >> row.id >> row.name >> row.kind >> mode >> row.phase >> std::quoted(row.device))) return false;
            } else if (type == "offer") {
                row.type = DeviceRow::Type::offer;
                if (!(fields >> row.id) || !shatter::link::valid_offer(row.id)) continue;
                row.name = row.id.substr(0, row.id.find('@'));
                row.kind = shatter::link::peer_offer(row.id) ? "peer" : "receive";
                row.detail = row.id.substr(row.id.size() - 6);
                mode = shatter::link::encrypted_offer(row.id) ? "aes" : "plain";
            } else continue;
            row.encrypted = mode == "aes";
            fresh.push_back(std::move(row));
        }
        // What can be opened now comes before devices that are away.
        std::stable_sort(fresh.begin(), fresh.end(), [](const auto& a, const auto& b) {
            return a.type != b.type ? a.type < b.type : a.phase == "online" && b.phase != "online";
        });
        const auto* prior = current();
        const auto it = std::find_if(fresh.begin(), fresh.end(), [&](const auto& row) {
            return !focus.empty() ? row.type == DeviceRow::Type::session && row.name == focus :
                prior && row.type == prior->type && row.id == prior->id;
        });
        if (it != fresh.end()) selected = static_cast<int>(it - fresh.begin());
        rows = std::move(fresh);
        selected = std::clamp(selected, 0, std::max(0, static_cast<int>(rows.size()) - 1));
        return true;
    }
};

inline std::string device_row(const DeviceRow& row, int width, bool selected)
{
    using mixer::presentation::fit_column;
    std::string text = std::format("{:<7}", row.badge());
    if (width >= 60) {
        const int device = width - 2 - 7 - 17 - 24;
        text += std::format("{:<17}{:<{}}{:<24}", fit_column(row.name, 16), fit_column(row.device, device - 1), device,
                            fit_column(row.state(), 24));
    } else text += (row.device.empty() ? row.name : row.device + " / " + row.name) + "  " + row.state();
    return (selected ? "\033[1;7m> " : row.type == DeviceRow::Type::saved && row.phase != "online" ? "\033[90m  " : "  ") +
        fit_column(text, width - 2);
}
} // namespace shatter::control
