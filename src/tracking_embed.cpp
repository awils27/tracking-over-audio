// SDI + tracking over UDP in, SDI with tracking embedded as audio out.
#include "app.h"
#include "audio_codec.h"
#include <thread>

static const char* usage =
    "tracking_embed: embeds camera tracking into SDI audio\n"
    "  --list            list DeckLink devices and exit\n"
    "  --in N            input device (default 0)\n"
    "  --out N           output device (default: same as input)\n"
    "  --port N          UDP port for FreeD D1 or CT packets (default 40000)\n"
    "  --channels L,R    audio channels that carry tracking (default 7,8)\n"
    "  --delay N         delay tracking by N video frames (default 0)\n"
    "  --preroll N       output buffer in frames (default 3)";

class Embedder {
    using Clock = std::chrono::steady_clock;
public:
    explicit Embedder(const Args& a) : channels_(a.channels()), udp_(a.num("--port", 1, 65535)), delay_(a.num("--delay", 0, 250)) {}

    void onAudio(const AudioFrame& a) {
        std::optional<Tracking> t;
        {
            std::lock_guard lock(m_);
            // Stop embedding if the source goes away, rather than freezing on its last value.
            if (latest_ && Clock::now() - when_ < std::chrono::milliseconds(500)) t = latest_;
        }
        t = delay_.push(t);
        embedded_ += t.has_value();
        encoder_.render(t, a.data + channels_.first, a.data + channels_.second, a.channels, a.samples);
    }
    std::string status() const { return "tracking in " + std::to_string(received_) + "  embedded " + std::to_string(embedded_); }

private:
    void receive(std::stop_token stop) {
        uint8_t buf[2048];
        while (!stop.stop_requested()) {
            const int n = udp_.receive(buf, sizeof buf);
            if (n <= 0) continue;
            auto t = freed::decode(buf, size_t(n));
            if (!t) t = ct::decode(buf, size_t(n));
            if (!t) continue;
            ++received_;
            std::lock_guard lock(m_);
            latest_ = t;
            when_ = Clock::now();
        }
    }
    std::pair<int, int> channels_;
    UdpReceiver udp_;
    DelayLine<Tracking> delay_;
    audio::Encoder encoder_;
    std::mutex m_;
    std::optional<Tracking> latest_;
    Clock::time_point when_;
    std::atomic<uint64_t> received_{0}, embedded_{0};
    std::jthread thread_{[this](std::stop_token s) { receive(s); }};  // last: starts after everything it uses exists
};

int main(int argc, char** argv) {
    return runApp<Embedder>(argc, argv, usage, {{"--in", "0"}, {"--out", ""}, {"--port", "40000"}, {"--channels", "7,8"}, {"--delay", "0"}, {"--preroll", "3"}});
}
