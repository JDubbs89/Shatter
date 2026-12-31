#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace shatter::link {

// Turns packets that arrive unevenly into steady 48 kHz stereo playback.
// One network thread pushes and one audio thread pulls. Neither blocks.
//
// It watches how close the buffer came to running out in the last 15 seconds
// and plays up to 0.3% faster or slower to keep that at a small margin. This
// follows both the network and the difference between the two device clocks.
// After a stall it keeps enough audio to cover another one like it.
class Playout {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr int rate = 48000, ms = rate / 1000;
    static constexpr int least_margin = 8*ms, first_margin = 20*ms, most_margin = 60*ms;

    Playout() : ring(size*2) {}
    Playout(const Playout&) = delete;

    // Network thread. Frames follow the previous ones without a gap.
    void push(const std::int16_t* pcm, int frames) {
        auto at = written.load(std::memory_order_relaxed);
        if (at + frames - position.load(std::memory_order_acquire) > size - history) {
            stale.store(true, std::memory_order_release); // Nobody is listening.
            return;
        }
        for (int i = 0; i < frames; ++i, ++at) {
            // Blend out of a concealed gap instead of clicking.
            const float in = patch < 0 || patch - patched >= blend ? 1.f : float(patch - patched + 1) / (blend + 1);
            for (int c = 0; c < 2; ++c)
                slot(at)[c] = in == 1.f ? pcm[2*i+c] : std::int16_t(std::lround(pcm[2*i+c]*in + filler(patch,c)*(1-in)));
            if (in != 1.f) ++patch;
        }
        if (patch - patched >= blend) patch = -1;
        written.store(at, std::memory_order_release);
    }
    // Network thread. Stands in for frames that never arrived.
    void conceal(int frames) {
        auto at = written.load(std::memory_order_relaxed);
        if (at < history || at + frames - position.load(std::memory_order_acquire) > size - history) return;
        if (patch < 0) { patch = 0; origin = at; }
        for (int i = 0; i < frames; ++i, ++at, ++patch)
            for (int c = 0; c < 2; ++c) slot(at)[c] = std::int16_t(filler(patch,c));
        patched = patch;
        written.store(at, std::memory_order_release);
    }
    // Network thread. A packet came after its place had been filled.
    void late() { too_late.fetch_add(1, std::memory_order_relaxed); }
    // Network thread. Whether waiting any longer for a packet would be heard.
    bool starving(Clock::time_point now) const {
        const int block = pulled.load(std::memory_order_acquire);
        if (!block || waiting.load(std::memory_order_relaxed)) return false;
        const auto level = std::max<std::int64_t>(0, written.load(std::memory_order_relaxed) - position.load(std::memory_order_relaxed) - ahead);
        const auto runs_out = Clock::time_point(Clock::duration(pulled_at.load(std::memory_order_relaxed))) +
            std::chrono::microseconds((level/block + 1)*block*1000000/rate);
        return now + std::chrono::milliseconds(4) >= runs_out;
    }

    int delay_ms() const {
        return int(std::max<std::int64_t>(0, written.load() - position.load())/ms);
    }
    unsigned underruns() const { return dry.load(std::memory_order_relaxed); }

    // Audio thread. Always fills the block, with silence if there is nothing.
    template<class Sample>
    void pull(Sample* out, int frames, Clock::time_point now = Clock::now()) {
        const auto end = written.load(std::memory_order_acquire);
        auto at = position.load(std::memory_order_relaxed);
        if (stale.exchange(false, std::memory_order_acq_rel)) {
            at = end;
            fraction = 0;
            faded = tail;
            rest(true);
        }
        if (const int count = too_late.exchange(0, std::memory_order_relaxed)) raise(2*ms*std::min(count,5));
        const double step = 1 + speed;
        const int need = int(std::ceil(frames*step)) + 1;
        auto ready = end - at - ahead;
        int done = 0;
        if (waiting.load(std::memory_order_relaxed)) {
            if (ready >= need + margin) {
                // Skip what piled up, except for what the stall showed is needed.
                int cushion = 0;
                if (started && now - dried < std::chrono::milliseconds(500)) {
                    cushion = std::min(150*ms, int(usual) + int(std::chrono::duration_cast<std::chrono::milliseconds>(now - dried).count()*ms));
                    raise(2*ms);
                }
                const auto skip = std::max<std::int64_t>(0, ready - need - margin - cushion);
                at += skip;
                ready -= skip;
                fraction = 0;
                started = true;
                risen = 0;
                forget();
                waiting.store(false, std::memory_order_relaxed);
            } else {
                fade_out(out, at, frames);
                return publish(at, frames, now);
            }
        }
        const bool enough = ready >= need;
        const int play = enough ? frames : std::max(0, int((ready - 1)/step));
        std::int64_t jump = 0;
        const int low = lowest();
        if (enough && steady > windows*rate && low - margin > 40*ms) jump = low - margin;
        for (; done < play; ++done) {
            float s[2];
            sample(at, s);
            if (jump) {
                float next[2];
                sample(at + jump, next);
                const float mix = std::min(1.f, float(done + 1)/float(std::min(play,blend)));
                for (int c = 0; c < 2; ++c) s[c] += (next[c]-s[c])*mix;
            }
            const float gain = risen < blend ? float(++risen)/blend : 1.f;
            for (int c = 0; c < 2; ++c) put(out[2*done+c], s[c]*gain);
            fraction += step;
            const int whole = int(fraction);
            fraction -= whole;
            at += whole;
        }
        if (jump) { at += jump; shift(-jump); }
        if (!enough) {
            dry.fetch_add(1, std::memory_order_relaxed);
            dried = now;
            faded = 0;
            fraction = 0;
            rest(false);
            fade_out(out + 2*done, at, frames - done);
            return publish(at, frames, now);
        }
        steer(int(end - at) - ahead, frames);
        publish(at, frames, now);
    }

private:
    static constexpr std::int64_t size = 32768, history = 1024;
    static constexpr int taps = 16, ahead = taps/2, phases = 128, blend = 96, tail = 5*ms, windows = 15;

    std::vector<std::int16_t> ring;
    std::atomic<std::int64_t> written{0}, position{0}, pulled_at{0};
    std::atomic<int> pulled{0}, too_late{0};
    std::atomic<unsigned> dry{0};
    std::atomic<bool> stale{false}, waiting{true};
    // Network thread
    std::int64_t origin = 0;
    int patch = -1, patched = 0;
    // Audio thread
    double fraction = 0, speed = 0, owed = 0, usual = 0; // Usual is what a pull leaves behind.
    int margin = first_margin, risen = 0, faded = tail, steady = 0, elapsed = 0, calm = 0;
    bool started = false;
    std::array<int,windows> lows{};
    Clock::time_point dried{};

    std::int16_t* slot(std::int64_t at) { return &ring[(at & (size-1))*2]; }

    // The last sound played backwards joins without a step and fades in 10 ms.
    float filler(int i, int c) {
        return i >= 10*ms ? 0.f : slot(origin-1-i)[c]*(1 - float(i)/(10*ms));
    }
    template<class Sample>
    void fade_out(Sample* out, std::int64_t at, int frames) {
        for (int i = 0; i < frames; ++i) {
            const float gain = faded < tail && at > history ? 1 - float(faded)/tail : 0;
            for (int c = 0; c < 2; ++c) put(out[2*i+c], gain ? slot(at-1-faded)[c]*gain : 0.f);
            if (faded < tail) ++faded;
        }
    }
    static void put(std::int16_t& out, float s) { out = std::int16_t(std::lround(std::clamp(s,-32768.f,32767.f))); }
    static void put(float& out, float s) { out = s/32768.f; }

    // Windowed sinc, so correcting the clock does not dull the sound.
    using Table = std::array<std::array<float,taps>,phases+1>;
    static const Table& table() {
        static const Table values = [] {
            Table t{};
            const auto bessel = [](double x) {
                double sum = 1, term = 1;
                for (int k = 1; k < 24; ++k) sum += term *= x*x/(4.0*k*k);
                return sum;
            };
            for (int p = 0; p <= phases; ++p) {
                double sum = 0, h[taps];
                for (int k = 0; k < taps; ++k) {
                    const double x = k - (ahead-1) - double(p)/phases, w = x/ahead;
                    const double s = std::abs(x) < 1e-9 ? 1 : std::sin(3.14159265358979*x)/(3.14159265358979*x);
                    sum += h[k] = std::abs(w) >= 1 ? 0 : s*bessel(6*std::sqrt(1-w*w))/bessel(6);
                }
                for (int k = 0; k < taps; ++k) t[p][k] = float(h[k]/sum);
            }
            return t;
        }();
        return values;
    }
    const Table& kernel = table();
    void sample(std::int64_t at, float* out) {
        const float phase = float(fraction)*phases;
        const int p = std::min(int(phase), phases-1);
        const float mix = phase - p;
        out[0] = out[1] = 0;
        for (int k = 0; k < taps; ++k) {
            const float h = kernel[p][k] + (kernel[p+1][k]-kernel[p][k])*mix;
            const auto* s = slot(at + k - (ahead-1));
            out[0] += s[0]*h;
            out[1] += s[1]*h;
        }
    }

    void raise(int frames) { margin = std::min(margin + frames, +most_margin); calm = 0; }
    void rest(bool idle) {
        if (idle) dried = {};
        speed = 0;
        waiting.store(true, std::memory_order_relaxed);
    }
    void forget() { lows.fill(size); steady = elapsed = 0; owed = 0; }
    int lowest() const { return *std::min_element(lows.begin(), lows.end()); }
    void shift(std::int64_t frames) { for (int& low : lows) low += int(frames); }

    // What is left after a pull shows how much later a packet could have come.
    void steer(int left, int frames) {
        lows[0] = std::min(lows[0], left);
        usual += (left - usual)*std::min(1.0, double(frames)/rate);
        steady = std::min(steady + frames, 1 << 30);
        if ((elapsed += frames) >= rate) {
            elapsed = 0;
            std::rotate(lows.begin(), lows.end()-1, lows.end());
            lows[0] = left;
            if (++calm > 5 && margin > least_margin) margin -= ms/2;
        }
        if (steady < rate/2) return;
        // Shrink the buffer only once a full period has shown it is too large.
        const double most = steady > windows*rate ? 0.003 : 0;
        const double wanted = std::clamp(double(lowest()-margin)/ms*0.0003, -0.003, most);
        speed += (wanted - speed)*std::min(1.0, frames/4800.0);
        // Earlier measurements move with the correction made since.
        owed -= speed*frames;
        const int whole = int(owed);
        owed -= whole;
        shift(whole);
    }
    void publish(std::int64_t at, int frames, Clock::time_point now) {
        position.store(at, std::memory_order_release);
        pulled_at.store(now.time_since_epoch().count(), std::memory_order_relaxed);
        pulled.store(frames, std::memory_order_release);
    }
};
} // namespace shatter::link
