#pragma once

namespace shatter::control::platform {

enum class BluetoothMode { unavailable, quality, latency };

// These operations are invoked from the terminal only, never by the mixer.
BluetoothMode bluetooth_mode();
bool save_bluetooth_mode(BluetoothMode mode);

} // namespace shatter::control::platform
