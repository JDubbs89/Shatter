#pragma once

#include <memory>
#include <utility>

namespace shatter::control::platform {

class Terminal {
public:
    Terminal();
    ~Terminal();
    std::pair<int, int> size() const noexcept;
    // Map navigation keys to the equivalent single-character shortcuts.
    int read_key(int timeout_ms, bool editing) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace shatter::control::platform
