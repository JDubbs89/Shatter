#include "../../companions/network.hpp"
#include <pipewire/pipewire.h>
#include <spa/param/audio/raw-utils.h>
#include <cmath>
#include <iostream>
#include <random>

// Act as a phone on poor Wi-Fi. Pairs with the console, sends a tone with a
// marker every half second and listens at the speakers in the same process, so
// dropouts and the delay from here to there can be measured.
//   lossy-phone <sink> <loss %> <stall ms> <clock ppm> <seconds>
// Prints its invitation and code for the console, then the result.
using namespace shatter::link;
static double loss = 0;
static int stall = 0;

// Loses audio at random in both directions. Once a second it also holds all
// packets back and then releases them together, as power saving does.
struct Lossy : Socket {
    using Socket::Socket;
    std::mt19937 random{7};
    std::deque<std::pair<Address,std::string>> held;
    bool lost(const std::string& data) {
        return !data.compare(0,4,"DATA") || !data.compare(0,4,"SEAL") || !data.compare(0,4,"MISS") ?
            std::uniform_real_distribution<>(0,100)(random) < loss : false;
    }
    bool stalled() const {
        return Clock::now().time_since_epoch() % 1000ms < std::chrono::milliseconds(stall);
    }
    void release() {
        if (stalled()) return;
        for (; !held.empty(); held.pop_front()) Socket::send(held.front().first,held.front().second);
    }
    bool send(const Address& to, const std::string& data) {
        release();
        if (lost(data)) return true;
        if (stalled() && (!data.compare(0,4,"DATA") || !data.compare(0,4,"SEAL"))) { held.emplace_back(to,data); return true; }
        return Socket::send(to,data);
    }
    bool read(Address& from, std::string& data) {
        release();
        while (Socket::read(from,data)) if (!lost(data)) return true;
        return false;
    }
};

struct Recorder {
    pw_stream* stream = nullptr;
    pw_thread_loop* loop = nullptr;
    std::mutex mutex;
    std::deque<Clock::time_point> marks; // When each marker was sent.
    std::vector<double> delays;
    size_t blocks = 0, silent = 0, gaps = 0, quiet = 48000;
    double energy = 0;
    int count = 0;
    bool muted = false, measuring = false;

    static void process(void* data) {
        auto& r = *static_cast<Recorder*>(data);
        auto* b = pw_stream_dequeue_buffer(r.stream);
        if (!b) return;
        auto& d = b->buffer->datas[0];
        const auto* pcm = static_cast<const float*>(d.data);
        const size_t n = d.chunk->size/8;
        const auto now = Clock::now();
        std::lock_guard lock(r.mutex);
        for (size_t i=0; pcm && r.measuring && i<n; ++i) {
            const float s = pcm[2*i];
            if (std::abs(s) > .5f) {
                if (r.quiet > 9600) {
                    const auto heard = now-std::chrono::microseconds((n-i)*1000000/48000);
                    // The newest marker that could already have arrived.
                    while (r.marks.size() > 1 && r.marks[1]+3ms < heard) r.marks.pop_front();
                    if (!r.marks.empty() && r.marks[0] < heard) {
                        r.delays.push_back(std::chrono::duration<double,std::milli>(heard-r.marks[0]).count());
                        r.marks.pop_front();
                    }
                }
                r.quiet = 0;
            } else ++r.quiet;
            r.energy += s*s;
            if (++r.count < 48) continue;
            const bool silence = r.energy/r.count < .1*.1; // The tone is .21 RMS.
            ++r.blocks;
            r.silent += silence;
            r.gaps += silence && !r.muted;
            r.muted = silence;
            r.energy = 0;
            r.count = 0;
        }
        pw_stream_queue_buffer(r.stream,b);
    }
    explicit Recorder(const char* sink) {
        loop = pw_thread_loop_new("recorder",nullptr);
        static pw_stream_events events{};
        events.version = PW_VERSION_STREAM_EVENTS;
        events.process = process;
        stream = pw_stream_new_simple(pw_thread_loop_get_loop(loop),"quality",
            pw_properties_new(PW_KEY_MEDIA_TYPE,"Audio",PW_KEY_MEDIA_CATEGORY,"Capture",PW_KEY_STREAM_CAPTURE_SINK,"true",
                PW_KEY_TARGET_OBJECT,sink,PW_KEY_NODE_NAME,"shatter-test-quality",PW_KEY_NODE_LATENCY,"256/48000",nullptr),&events,this);
        uint8_t space[512];
        spa_pod_builder pod = SPA_POD_BUILDER_INIT(space,sizeof space);
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = 48000;
        info.channels = 2;
        const spa_pod* params[]{spa_format_audio_raw_build(&pod,SPA_PARAM_EnumFormat,&info)};
        pw_stream_connect(stream,PW_DIRECTION_INPUT,PW_ID_ANY,
            pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT|PW_STREAM_FLAG_MAP_BUFFERS|PW_STREAM_FLAG_RT_PROCESS),params,1);
        pw_thread_loop_start(loop);
    }
    ~Recorder() { pw_thread_loop_stop(loop); pw_stream_destroy(stream); pw_thread_loop_destroy(loop); }
};

int main(int argc, char** argv)
{
    if (argc != 6) return 2;
    loss = std::atof(argv[2]);
    stall = std::atoi(argv[3]);
    const double rate = 48000*(1+std::atof(argv[4])/1e6);
    const auto length = std::chrono::seconds(std::atoi(argv[5]));
    pw_init(nullptr,nullptr);
    AudioEndpoint<Lossy> phone("Phone","");
    std::cout << phone.id() << ' ' << phone.state().substr(5,8) << std::endl;
    for (const auto end=Clock::now()+15s; !phone.paired(); std::this_thread::sleep_for(20ms))
        if (Clock::now() > end || !phone.alive()) { std::cerr << phone.state() << '\n'; return 1; }
    Recorder recorder(argv[1]);
    const auto start = Clock::now();
    int64_t frame = 0;
    int drops = 0;
    bool connected = true;
    while (Clock::now()-start < length+3s) {
        std::array<int16_t,480> pcm{};
        for (int i=0; i<240; ++i, ++frame) {
            const bool mark = frame%24000 < 240;
            pcm[2*i] = pcm[2*i+1] = int16_t(32767*(mark ? .9*std::sin(frame*.7) : .3*std::sin(frame*2*M_PI*997/48000)));
        }
        {
            std::lock_guard lock(recorder.mutex);
            if ((frame-240)%24000 == 0) recorder.marks.push_back(Clock::now());
            recorder.measuring = Clock::now()-start > 3s; // Skip connecting and settling.
        }
        phone.write(pcm.data(),240);
        if (connected && !phone.paired()) ++drops;
        connected = phone.paired();
        std::this_thread::sleep_until(start+std::chrono::microseconds(int64_t(frame*1e6/rate)));
    }
    std::lock_guard lock(recorder.mutex);
    auto& d = recorder.delays;
    std::sort(d.begin(),d.end());
    std::printf("dropouts %zu silent_ms %zu of %zu delay_ms %.0f max %.0f disconnects %d\n",recorder.gaps,recorder.silent,
        recorder.blocks,d.empty()?-1:d[d.size()/2],d.empty()?-1:d.back(),drops);
    return recorder.blocks ? 0 : 1;
}
