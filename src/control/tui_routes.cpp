#include "control/tui_routes.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iomanip>
#include <sstream>

namespace shatter::control {

std::string link_badge(std::string_view kind, std::string_view scope)
{
    if (kind == "peer link") return scope == "device" ? "[P2P OUT]" : "[P2P IN]";
    if (kind == "device link") return scope == "device" ? "[SEND]" : "[PLAY]";
    return {};
}

namespace {
using mixer::RouteNode;
using mixer::RoutingSnapshot;

bool parse(const std::string& reply, RoutingSnapshot& nodes)
{
    std::istringstream in(reply);
    std::string tag, extra;
    unsigned count;
    if (!(in >> tag >> count) || (tag != "ROUTING" && tag != "ROUTING-LEVELS") || !count) return false;
    for (unsigned i = 0; i < count; ++i) {
        RouteNode node;
        unsigned edges;
        if (!(in >> node.scope >> std::quoted(node.id) >> std::quoted(node.name)
              >> std::quoted(node.kind) >> std::quoted(node.parent) >> edges)) return false;
        for (unsigned j = 0; j < edges; ++j) {
            std::string id;
            if (!(in >> std::quoted(id))) return false;
            node.targets.push_back(std::move(id));
        }
        if (tag == "ROUTING-LEVELS" && node.scope != "output" && node.scope != "device") {
            node.send_db.resize(edges);
            for (auto& db : node.send_db) if (!(in >> db)) return false;
        }
        nodes.push_back(std::move(node));
    }
    return !(in >> extra);
}

bool feeds(const RouteNode& source, const std::string& id)
{
    return std::find(source.targets.begin(), source.targets.end(), id) != source.targets.end();
}

const RouteNode* find(const RoutingSnapshot& nodes, std::string_view scope, const std::string& id)
{
    if (id.empty()) return nullptr;
    // Most lookups are output sends. Outputs and devices follow the inputs.
    for (auto it = nodes.rbegin(); it != nodes.rend(); ++it)
        if (it->scope == scope && it->id == id) return &*it;
    return nullptr;
}

std::string toggle(const RouteNode& source, const RouteNode& target)
{
    std::ostringstream cmd;
    const bool input = source.scope == "capture" || source.scope == "stream";
    cmd << (input ? "INPUT-OUTPUT-" : source.scope == "app" ? "APP-OUTPUT-" : "OUTPUT-DEVICE-")
        << (feeds(source, target.id) ? "UNASSIGN " : "ASSIGN ");
    if (input) cmd << source.scope << ' ';
    cmd << std::quoted(source.id) << ' ' << std::quoted(target.id);
    return cmd.str();
}

std::string type_label(const RouteNode& node)
{
    const auto badge = link_badge(node.kind,node.scope);
    if (badge.empty()) return node.kind;
    return node.scope == "stream" ? badge + " stream" : badge;
}

RouteItem summary(const RoutingSnapshot& nodes, const RouteNode& node)
{
    std::string sends;
    if (node.scope == "device") {
        for (const auto& mix : nodes) {
            if (mix.scope != "output" || mix.kind != "playback" || !feeds(mix,node.id)) continue;
            if (!sends.empty()) sends += ", ";
            sends += mix.name;
        }
        if (sends.empty()) sends = "No playback mix";
        return {node.scope, node.id, node.name, type_label(node) + "   " + node.name + "  <-  " + sends,
                "Enter to select playback mixes", {}};
    }
    for (const auto& id : node.targets) {
        const auto* to = find(nodes, node.scope == "output" ? "device" : "output", id);
        if (!to) continue;
        if (!sends.empty()) sends += ", ";
        const auto badge = link_badge(to->kind,to->scope);
        if (!badge.empty()) sends += badge + " ";
        sends += to->name;
        if (to->kind == "offline") sends += " (reconnecting)";
    }
    if (const auto* app = find(nodes, "app", node.parent)) {
        if (!sends.empty()) sends += " + ";
        sends += "via " + app->name + (app->targets.empty() ? " (no sends)" : "");
    }
    if (node.kind == "virtual mic") sends = "Select in recording app";
    if (sends.empty()) sends = "Not routed";
    return {node.scope, node.id, node.name, type_label(node) + "   " + node.name + "  ->  " + sends,
            node.id + "   " + sends, {}};
}

RouteItem choice(const RoutingSnapshot& nodes, const RouteNode& focus, const RouteNode& other)
{
    const bool reverse = focus.scope == "device" ||
                         (focus.scope == "output" && other.scope != "device");
    const auto& from = reverse ? other : focus;
    const auto& to = reverse ? focus : other;
    const bool on = feeds(from, to.id);
    std::string mark = on ? "[x] " : "[ ] ";
    std::string note;
    std::string command;
    if (from.kind == "default") note = "Follows system default";
    else if (other.kind == "offline") note = "Waiting for reconnection";
    else {
        command = toggle(from, to);
        if (const auto* parent = find(nodes, "app", from.parent); parent && feeds(*parent, to.id))
            note = "via " + parent->name + (on ? " + direct" : " (direct off)");
    }
    if (command.empty()) mark = "[-] ";
    const auto label = mark + (reverse ? "From " : "To ") + type_label(other) + "   " + other.name;
    RouteItem item{other.scope, other.id, other.name, label + (note.empty() ? "" : "   " + note),
            (note.empty() ? "" : note + "   ") + other.id, command};
    if (on && !from.send_db.empty()) {
        const auto index = std::find(from.targets.begin(), from.targets.end(), to.id) - from.targets.begin();
        std::ostringstream selector;
        selector << from.scope << ' ' << std::quoted(from.id) << ' ' << std::quoted(to.id);
        item.send_selector = selector.str();
        const float db = from.send_db[index];
        item.level = std::format("{:+.1f} dB", std::abs(db) < 0.05F ? 0.0F : db);
        item.detail = "Send " + item.level + "   " + item.detail;
    }
    return item;
}
} // namespace

void RoutePanel::open(std::string scope, std::string id)
{
    focus_scope = std::move(scope);
    focus_id = std::move(id);
    items.clear();
    selected = top = 0;
}

void RoutePanel::close()
{
    focus_id.clear();
    focus_scope.clear();
    items.clear();
    selected = top = 0;
}

bool RoutePanel::update(const std::string& reply, int tab)
{
    RoutingSnapshot nodes;
    if (!parse(reply, nodes)) return false;
    const auto* focus = find(nodes, focus_scope, focus_id);
    if (editing() && !focus) return false;
    std::vector<RouteItem> fresh;
    if (!focus) {
        title = tab == 1 ? "Input channels   ->   Outputs" : "Outputs   ->   Playback sinks";
        for (const auto& n : nodes) {
            const bool output = n.scope == "output" || (n.scope == "device" && !link_badge(n.kind,n.scope).empty());
            const bool input = n.scope != "output" && n.scope != "device";
            if (tab == 2 ? output : input) fresh.push_back(summary(nodes, n));
        }
    } else {
        const auto badge = link_badge(focus->kind,focus->scope);
        title = "Routes  /  " + (badge.empty() ? "" : badge + " ") + focus->name;
        if (focus->scope == "device") {
            for (const auto& n : nodes)
                if (n.scope == "output" && n.kind == "playback")
                    fresh.push_back(choice(nodes, *focus, n));
        } else if (focus->scope != "output") {
            for (const auto& n : nodes)
                if (n.scope == "output") fresh.push_back(choice(nodes, *focus, n));
        } else {
            for (const auto& n : nodes) {
                if (n.scope != "device") continue;
                if (feeds(*focus, n.id) || (focus->kind == "playback" && n.kind != "offline"))
                    fresh.push_back(choice(nodes, *focus, n));
            }
            if (focus->kind == "default") title += "  /  System default";
            if (focus->kind == "virtual mic") title += "  /  Virtual microphone";
            for (const auto& n : nodes)
                if (n.scope != "device" && n.scope != "output") fresh.push_back(choice(nodes, *focus, n));
        }
    }
    if (!items.empty()) {
        const auto& prev = items[selected];
        const auto it = std::find_if(fresh.begin(), fresh.end(), [&](const auto& item) {
            return item.scope == prev.scope && item.id == prev.id;
        });
        if (it != fresh.end()) selected = static_cast<int>(it - fresh.begin());
    }
    items = std::move(fresh);
    selected = std::min(selected, std::max(0, static_cast<int>(items.size()) - 1));
    return true;
}
} // namespace shatter::control
