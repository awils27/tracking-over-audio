// SDI with embedded tracking in, SDI plus tracking over UDP out.
#include "app.h"
#include "audio_codec.h"
#include <memory>

static const char* usage =
    "tracking_extract: recovers camera tracking from SDI audio\n"
    "  --list             list DeckLink devices and exit\n"
    "  --in N             input device (default 0)\n"
    "  --out N            output device (default: same as input)\n"
    "  --freed HOST:PORT  send FreeD D1 here (default 127.0.0.1:40000)\n"
    "  --camera-id N      FreeD camera ID (default 1)\n"
    "  --ct HOST:PORT     also send CT packets here\n"
    "  --channels L,R     audio channels that carry tracking (default 7,8)\n"
    "  --delay N          delay tracking by N video frames (default 0)\n"
    "  --preroll N        output buffer in frames (default 3)";

class Extractor {
public:
    explicit Extractor(const Args& a)
        : channels_(a.channels()), cameraId_(uint8_t(a.num("--camera-id", 0, 255))), delay_(a.num("--delay", 0, 250)), freed_(a["--freed"]) {
        if (!a["--ct"].empty()) ct_ = std::make_unique<UdpSender>(a["--ct"]);
    }
    void onAudio(const AudioFrame& a) {
        int32_t *l = a.data + channels_.first, *r = a.data + channels_.second;
        auto t = decoder_.process(l, r, a.channels, a.samples);
        decoded_ += t.has_value();
        t = delay_.push(t);
        if (t) freed_.send(freed::encode(*t, cameraId_));
        if (t && ct_) ct_->send(ct::encode(*t, sequence_++));
        for (size_t i = 0; i < a.samples; ++i) l[i * a.channels] = r[i * a.channels] = 0;  // keep the data out of speakers
    }
    std::string status() const { return "tracking decoded " + std::to_string(decoded_); }

private:
    std::pair<int, int> channels_;
    uint8_t cameraId_, sequence_ = 0;
    DelayLine<Tracking> delay_;
    UdpSender freed_;
    std::unique_ptr<UdpSender> ct_;
    audio::Decoder decoder_;
    std::atomic<uint64_t> decoded_{0};
};

int main(int argc, char** argv) {
    return runApp<Extractor>(argc, argv, usage, {{"--in", "0"}, {"--out", ""}, {"--freed", "127.0.0.1:40000"}, {"--camera-id", "1"}, {"--ct", ""},
                                                 {"--channels", "7,8"}, {"--delay", "0"}, {"--preroll", "3"}});
}
