#pragma once

#include "mixer/audio_ring.hpp"
#include "mixer/realtime_access_gate.hpp"
#include "mixer/meter/meter_bus.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <memory>

namespace shatter::mixer {

inline constexpr std::size_t max_app_channels = 1024;
inline constexpr std::size_t max_playback_streams = 128;
inline constexpr std::size_t max_output_channels = 8;
inline constexpr std::size_t max_capture_channels = 32;
inline constexpr std::uint32_t sample_rate = 48000;
inline constexpr std::uint32_t channels = 2;

// Portable channel state. Native adapters may extend these records with endpoint
// handles; those handles are never visible to the processor. Records have stable
// addresses for their entire processing lifetime. Control changes use atomics or
// close/wait/reopen the appropriate gates before resetting or reusing a record.

// One target per output. Only that output's callback owns its ramp history.
struct SendLevel {
    std::atomic<float> target{1.0F};
    float previous = -1.0F; // Start at the restored level on first use.
};
using SendLevels = std::array<SendLevel, max_output_channels>;

struct AppChannel {
    bool link_peer = false; // Control thread metadata, independent of display aliases.
    bool allocated = false;
    std::string identity;
    std::string id;
    std::string name;
    std::atomic<float> target_gain{1.0F};
    std::atomic<bool> muted{false};
    SendLevels sends;
    std::atomic<std::uint32_t> output_mask{1};
    std::array<float, max_output_channels> smoothed_gain{};
    std::array<meter::PeakRmsMeter, max_output_channels> meters;
};

// One producer per native stream. The control loop drains each tap once
// and fans the samples out to the peers explicitly subscribed to that source.
struct PeerTap {
    std::atomic<bool> enabled{false};
    RealtimeAccessGate gate;
    std::unique_ptr<AudioRingBuffer> audio;
    std::uint64_t generation = 0;

    void enable(bool on) {
        if (on == enabled.load()) return;
        if (on) {
            audio = std::make_unique<AudioRingBuffer>();
            enabled.store(true);
        } else {
            enabled.store(false);
            gate.close();
            gate.wait_for_quiescence();
            audio.reset();
            gate.reopen();
        }
    }
    void reset() { enable(false); ++generation; }
    void push(const float* data, std::size_t frames, float gain, float increment) noexcept {
        if (!enabled.load(std::memory_order_acquire)) return;
        RealtimeAccessGate::Guard guard(gate);
        if (guard && enabled.load(std::memory_order_acquire)) audio->write_with_gain_ramp(data,frames,gain,increment);
    }
};

struct PlaybackStream {
    PeerTap peer_tap;
    bool in_use = false;
    std::atomic<bool> active{false};
    RealtimeAccessGate process_gate;
    RealtimeAccessGate mixer_gate;
    std::size_t channel_index = 0;
    std::string name;
    std::string original_name;
    std::string selector_id;
    std::string application;
    std::atomic<float> target_gain{1.0F};
    std::atomic<bool> muted{false};
    SendLevels sends;
    std::atomic<std::uint32_t> output_mask{0};
    float smoothed_gain = 1.0F;
    std::array<AudioRingBuffer, max_output_channels> audio;
    std::array<AudioRingBuffer, max_output_channels> send_audio;
    meter::PeakRmsMeter meter;
};

struct PlaybackRouteState {
    std::string name;
    float gain = 1.0F;
    bool muted = false;
    std::uint32_t output_mask = 0;
    std::array<float, max_output_channels> send_gains{};
};

struct CaptureChannel {
    PeerTap peer_tap;
    std::atomic<bool> in_use{false};
    std::string name;
    std::string identity;
    std::string selector_id;
    std::atomic<bool> active{false};
    RealtimeAccessGate process_gate;
    RealtimeAccessGate mixer_gate;
    std::atomic<float> target_gain{1.0F};
    std::atomic<bool> muted{false};
    SendLevels sends;
    std::atomic<std::uint32_t> output_mask{0};
    float smoothed_gain = 1.0F;
    std::array<AudioRingBuffer, max_output_channels> audio;
    meter::PeakRmsMeter meter;
};

struct OutputChannel {
    PeerTap peer_tap;
    std::string identity;
    bool in_use = false;
    std::atomic<bool> active{false};
    std::atomic<bool> linked{false};
    std::atomic<std::uint32_t> input_generation{0};
    RealtimeAccessGate process_gate;
    RealtimeAccessGate input_gate;
    std::string name;
    bool capture_source = false;
    bool link_send = false; // Control thread metadata. Feeds the device link of the same name.
    std::atomic<float> target_gain{1.0F};
    std::atomic<bool> muted{false};
    float smoothed_gain = 1.0F;
    meter::PeakRmsMeter meter;
    float shutdown_fade_gain = 1.0F;
    std::uint32_t shutdown_fade_frames_remaining = 0;
};

} // namespace shatter::mixer
