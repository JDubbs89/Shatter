#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../network.hpp"
#include "link.hpp"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>

#include <atomic>
#include <iostream>

namespace shatter::link {
using Microsoft::WRL::ComPtr;
namespace {
std::atomic<bool> running{true};
BOOL WINAPI stop_link(DWORD event)
{
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    running.store(false);
    return TRUE;
}

void check(HRESULT hr)
{
    if (FAILED(hr)) throw hr;
}

void stream(const mixer::DeviceLink& link)
{
    const bool sending = link.action == mixer::DeviceLink::Action::send;
    Endpoint network(sending ? link.name : link.offer, link.code, false, nullptr, link.encrypted);
    std::cout << link.name << "  " << network.state() << ". Ctrl+C stops the link." << std::endl;
    while (running && network.alive() && !network.paired()) Sleep(50);
    if (!running) return;
    if (!network.alive()) throw std::runtime_error(network.state());
    ComPtr<IMMDeviceEnumerator> devices;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)));
    ComPtr<IMMDevice> device;
    check(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &device));
    ComPtr<IAudioClient> client;
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void**>(client.GetAddressOf())));
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (sending) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 600000, 0, &format, nullptr));
    std::cout << network.state() << std::endl;
    if (sending) {
        ComPtr<IAudioCaptureClient> capture;
        check(client->GetService(IID_PPV_ARGS(&capture)));
        check(client->Start());
        while (running.load() && network.alive()) {
            UINT32 frames = 0;
            check(capture->GetNextPacketSize(&frames));
            if (!frames) { Sleep(2); continue; }
            BYTE* pcm = nullptr;
            DWORD status = 0;
            check(capture->GetBuffer(&pcm, &frames, &status, nullptr, nullptr));
            const bool sent = network.write(status & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : pcm, frames);
            check(capture->ReleaseBuffer(frames));
            if (!sent) throw std::runtime_error("UDP send failed");
        }
    } else {
        ComPtr<IAudioRenderClient> render;
        check(client->GetService(IID_PPV_ARGS(&render)));
        UINT32 capacity = 0;
        check(client->GetBufferSize(&capacity));
        check(client->Start());
        std::array<std::int16_t, max_frames * 2> samples{};
        // The link has its own buffer. Keep only enough here for timer jitter.
        capacity = std::min<UINT32>(capacity, 1440);
        while (running.load() && network.alive()) {
            const UINT32 frames = network.read(samples.data());
            if (!frames) continue;
            if (frames > capacity) throw std::runtime_error("WASAPI buffer too small");
            UINT32 used;
            check(client->GetCurrentPadding(&used));
            while (running.load() && frames > capacity - used) {
                Sleep(1);
                check(client->GetCurrentPadding(&used));
            }
            if (!running.load()) break;
            BYTE* dest = nullptr;
            check(render->GetBuffer(frames, &dest));
            std::memcpy(dest, samples.data(), frames * frame_bytes);
            check(render->ReleaseBuffer(frames, 0));
        }
    }
    client->Stop();
    if (!network.alive()) throw std::runtime_error(network.state());
}
} // namespace

int run_windows_link(const mixer::DeviceLink& link)
{
    if (link.action != mixer::DeviceLink::Action::browse && link.action != mixer::DeviceLink::Action::send && link.action != mixer::DeviceLink::Action::receive) {
        std::cerr << "Windows supports foreground send and receive. Stop with Ctrl+C.\n";
        return 1;
    }
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 1;
    int result = 1;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        SetConsoleCtrlHandler(stop_link, TRUE);
        try {
            if (link.action == mixer::DeviceLink::Action::browse) {
                auto found = scan();
                std::cout << (found.empty() ? "No broadcasts found\n" : found);
            } else stream(link);
            result = 0;
        } catch (HRESULT hr) {
            std::cerr << "WASAPI error 0x" << std::hex << hr << '\n';
        } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
        }
        SetConsoleCtrlHandler(stop_link, FALSE);
        CoUninitialize();
    }
    WSACleanup();
    return result;
}
} // namespace shatter::link
