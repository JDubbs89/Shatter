#include "backend/pipewire/saved_links.hpp"

#include <fcntl.h>
#include <fstream>
#include <unistd.h>

namespace shatter::backend {
namespace {
constexpr auto header = "SHATTER-DEVICES 1 ";
}

SavedLinks::SavedLinks(std::filesystem::path file) : file_(std::move(file))
{
    char host[256]{};
    gethostname(host, sizeof host - 1);
    self_ = {link::nonce().substr(0, 16), link::device_name(host)};
    std::ifstream in(file_);
    std::string line;
    if (!std::getline(in, line) || !line.starts_with(header)) return;
    if (const auto id = line.substr(std::string_view(header).size()); link::valid_hex(id, 16)) self_.id = id;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string type;
        row >> type;
        if (type == "D") {
            link::Saved link;
            if (link::Saved::parse(line.substr(2), link)) items_.push_back({link, link.id(), {}});
        } else if (type == "G") {
            std::string id, source;
            Share share;
            if (!(row >> id >> share.access >> std::quoted(source) >> std::quoted(share.name)) ||
                (share.access != "route" && share.access != "edit")) continue;
            if (auto* item = find(id)) item->shares[source] = share;
        }
    }
}

std::vector<link::Saved> SavedLinks::links() const
{
    std::vector<link::Saved> all;
    for (const auto& item : items_) all.push_back(item.link);
    return all;
}

SavedLinks::Item* SavedLinks::find(const std::string& id)
{
    for (auto& item : items_) if (item.id == id) return &item;
    return nullptr;
}

SavedLinks::Item* SavedLinks::resolve(const std::string& selector, std::string& error)
{
    if (auto* item = find(selector)) return item;
    Item* match = nullptr;
    for (auto& item : items_) {
        if (item.link.name != selector && item.link.device.name != selector) continue;
        if (match) { error = "Several saved links match. Use the ID from link saved"; return nullptr; }
        match = &item;
    }
    if (!match) error = "Unknown saved device";
    return match;
}

bool SavedLinks::put(const link::Saved& link)
{
    for (auto& item : items_) {
        if (item.link.secret != link.secret && !link.replaces(item.link)) continue;
        if (item.link.format() == link.format()) return true;
        item.link = link;
        item.id = link.id();
        return write();
    }
    // Drop the oldest entry rather than refusing a new device.
    if (items_.size() >= 32) items_.erase(items_.begin());
    items_.push_back({link, link.id(), {}});
    return write();
}

bool SavedLinks::erase(const std::string& id)
{
    std::erase_if(items_, [&](const auto& item) { return item.id == id; });
    return write();
}

bool SavedLinks::write() const
{
    std::ostringstream out;
    out << header << self_.id << '\n';
    for (const auto& item : items_) {
        out << "D " << item.link.format() << '\n';
        for (const auto& [source, share] : item.shares)
            out << "G " << item.id << ' ' << share.access << ' ' << std::quoted(source) << ' '
                << std::quoted(link::device_name(share.name)) << '\n';
    }
    std::error_code failed;
    std::filesystem::create_directories(file_.parent_path(), failed);
    const auto temporary = file_.string() + ".tmp";
    // Never expose the secrets, not even while writing them.
    unlink(temporary.c_str());
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const auto text = out.str();
    const bool written = ::write(fd, text.data(), text.size()) == ssize_t(text.size()) && fsync(fd) == 0;
    if (close(fd) != 0 || !written) { unlink(temporary.c_str()); return false; }
    std::filesystem::rename(temporary, file_, failed);
    return !failed;
}
} // namespace shatter::backend
