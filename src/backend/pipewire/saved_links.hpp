#pragma once

#include "../../../companions/saved.hpp"
#include <filesystem>
#include <map>
#include <vector>

namespace shatter::backend {

// Paired devices and their reconnect secrets. Kept apart from shows, which
// people copy and share. Readable by the owner only.
class SavedLinks {
public:
    struct Share { std::string access, name; };
    struct Item {
        link::Saved link;
        std::string id;
        std::map<std::string, Share> shares; // Console peers, by stable source.
    };
    explicit SavedLinks(std::filesystem::path file);

    const link::Device& self() const { return self_; }
    const std::vector<Item>& items() const { return items_; }
    std::vector<link::Saved> links() const;
    Item* find(const std::string& id);
    // Accepts an id, or an unambiguous device or channel name.
    Item* resolve(const std::string& selector, std::string& error);
    bool put(const link::Saved& link);
    bool erase(const std::string& id);
    bool write() const;

private:
    std::filesystem::path file_;
    link::Device self_;
    std::vector<Item> items_;
};

} // namespace shatter::backend
