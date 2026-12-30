#include "control/platform/bluetooth.hpp"

#include <cstdio>
#include <sstream>
#include <iomanip>
#include <string>

namespace shatter::control::platform {
namespace {
// Only fixed commands are used. Bound the wait if the session manager hangs.
bool wpctl(const char* command, std::string& reply)
{
    auto* pipe = popen(command, "r");
    if (!pipe) return false;
    char buffer[512];
    while (fgets(buffer, sizeof(buffer), pipe)) reply += buffer;
    return pclose(pipe) == 0;
}
} // namespace

BluetoothMode bluetooth_mode()
{
    std::string reply;
    if (!wpctl("LC_ALL=C timeout 2s wpctl settings bluetooth.profile-preference 2>/dev/null", reply))
        return BluetoothMode::unavailable;
    std::istringstream fields(reply);
    std::string word, value;
    while (fields >> word) {
        if (word != "Value:" || !(fields >> std::quoted(value))) continue;
        if (value == "latency") return BluetoothMode::latency;
        if (value == "quality") return BluetoothMode::quality;
    }
    return BluetoothMode::unavailable;
}

bool save_bluetooth_mode(BluetoothMode mode)
{
    std::string reply;
    if (mode == BluetoothMode::unavailable) return false;
    return wpctl(mode == BluetoothMode::latency
        ? R"(LC_ALL=C timeout 2s wpctl settings --save bluetooth.profile-preference '"latency"' 2>/dev/null)"
        : R"(LC_ALL=C timeout 2s wpctl settings --save bluetooth.profile-preference '"quality"' 2>/dev/null)", reply);
}
} // namespace shatter::control::platform
