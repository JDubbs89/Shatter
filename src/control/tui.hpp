#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace shatter::control {

bool interactive_terminal() noexcept;
using TuiRequest = std::function<std::string(std::string_view)>;
int run_tui(const TuiRequest& request, const std::function<void()>& start);

} // namespace shatter::control
