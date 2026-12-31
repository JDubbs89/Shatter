#pragma once

// Common wire format for the native companions. Network calls belong on
// worker threads. The Shatter host delegates this protocol to PipeWire.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace shatter::link {

constexpr int header = 28;
constexpr int max_frames = 256;
constexpr int frame_bytes = 4; // S16LE, stereo
using Packet = std::array<unsigned char, header + max_frames * frame_bytes + 1>;

struct Codec {
    std::array<char, 16> name{};
    std::uint32_t sequence = 0;
    bool received = false;

    explicit Codec(const std::string& key)
    {
        if (key.empty() || key.size() > 15 || key.front() == '-' ||
            key.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != std::string::npos)
            throw std::invalid_argument("Invalid VBAN stream name");
        std::memcpy(name.data(), key.data(), key.size());
    }

    int encode(Packet& packet, const void* pcm, int frames)
    {
        if (frames < 1 || frames > max_frames) return 0;
        std::memcpy(packet.data(), "VBAN", 4);
        packet[4] = 3; // audio, 48 kHz
        packet[5] = static_cast<unsigned char>(frames - 1);
        packet[6] = 1; // two channels
        packet[7] = 1; // signed 16-bit PCM
        std::memcpy(packet.data() + 8, name.data(), name.size());
        for (int i = 0; i < 4; ++i) packet[24+i] = static_cast<unsigned char>(sequence >> (8*i));
        ++sequence;
        if (pcm) std::memcpy(packet.data() + header, pcm, frames * frame_bytes);
        else std::memset(packet.data() + header, 0, frames * frame_bytes);
        return header + frames * frame_bytes;
    }

    int decode(const Packet& packet, int bytes)
    {
        if (bytes < header || std::memcmp(packet.data(), "VBAN", 4) ||
            packet[4] != 3 || packet[6] != 1 || packet[7] != 1 ||
            std::memcmp(packet.data() + 8, name.data(), name.size())) return 0;
        const int frames = packet[5] + 1;
        if (bytes != header + frames * frame_bytes) return 0;
        std::uint32_t next = 0;
        for (int i = 0; i < 4; ++i) next |= std::uint32_t(packet[24+i]) << (8*i);
        if (received && (next == sequence || next - sequence >= 0x80000000u)) return 0;
        sequence = next;
        received = true;
        return frames;
    }
};

} // namespace shatter::link
