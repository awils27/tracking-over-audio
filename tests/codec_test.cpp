// codec_test                 run the self tests
// codec_test write FILE N S  write S frames of N samples as raw s32le, 8 channels, tracking on 7/8
// codec_test read FILE N S   decode it back and check that every frame's tracking is exact
#include "../src/audio_codec.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static Tracking sample(uint32_t i) {  // deterministic full-range FreeD content
    std::mt19937 rng(i);
    std::array<uint8_t, freed::kSize> p{0xD1, 1};
    for (int k = 2; k < 26; ++k) p[k] = uint8_t(rng());
    p[28] = freed::checksum(p.data());
    return *freed::decode(p.data(), p.size());
}
static bool same(const Tracking& a, const Tracking& b) { return ct::encode(a, 0) == ct::encode(b, 0); }

static std::vector<int32_t> render(int frames, double samplesPerFrame) {
    audio::Encoder e;
    std::vector<int32_t> v;
    for (int f = 0; f < frames; ++f) {
        const size_t at = v.size() / 2, n = size_t(samplesPerFrame * (f + 1)) - at;
        v.resize((at + n) * 2);
        e.render(sample(f), &v[at * 2], &v[at * 2 + 1], 2, n);
    }
    return v;
}
// Decode in odd-sized chunks; returns how many packets arrived, all required to be correct and in order.
static int decodeAll(const std::vector<int32_t>& v, bool swap = false) {
    audio::Decoder d;
    int got = 0; uint32_t next = 0;
    for (size_t i = 0; i < v.size() / 2; i += 97) {
        const size_t n = std::min<size_t>(97, v.size() / 2 - i);
        if (auto t = d.process(&v[i * 2 + swap], &v[i * 2 + !swap], 2, n)) {
            uint32_t k = next;
            while (k < next + 200 && !same(*t, sample(k))) ++k;
            CHECK(k < next + 200);
            next = k + 1; ++got;
        }
    }
    return got;
}

static void selfTest() {
    // SPEC.md example packet
    const uint8_t spec[36] = {0x43,0x54,1,0x2A,0,0,0x36,0x42,0,0,0x24,0xC1,0,0,0,0,0,0,0x16,0x43,
                              0,0x40,0xA0,0xC3,0,0,0x2F,0x43,0,0,0x70,0x42,0,0,0x80,0x7F};
    const Tracking ex{45.5f, -10.25f, 0, 150, -320.5f, 175, 60, INFINITY, false};
    CHECK(std::memcmp(ct::encode(ex, 42).data(), spec, 36) == 0);
    CHECK(ct::decode(spec, 36) && same(*ct::decode(spec, 36), ex));
    CHECK(!ct::decode(spec, 35));
    CHECK(audio::crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);

    // Every possible 24-bit FreeD count survives conversion to float units and back
    int bad = 0;
    for (int32_t n = -8388608; n <= 8388607; ++n) {
        const float a = float(n / freed::kAngleScale), p = float(n / freed::kPositionScale);
        bad += std::llround(a * freed::kAngleScale) != n || std::llround(p * freed::kPositionScale) != n;
    }
    CHECK(bad == 0);
    for (int i = 0; i < 1000; ++i) {
        auto p = freed::encode(sample(i), 7);
        CHECK(p[1] == 7 && same(*freed::decode(p.data(), p.size()), sample(i)));
        p[5] ^= 1;
        CHECK(!freed::decode(p.data(), p.size()));
    }

    // Every frame rate: each packet must be complete inside its own frame
    for (double spf : {800.0, 800.8, 960.0, 1600.0, 1601.6, 1920.0, 2000.0, 2002.0}) {
        audio::Encoder e; audio::Decoder d;
        size_t at = 0;
        for (int f = 0; f < 300; ++f) {
            const size_t n = size_t(spf * (f + 1)) - at; at += n;
            std::vector<int32_t> v(n * 2);
            e.render(sample(f), &v[0], &v[1], 2, n);
            auto t = d.process(&v[0], &v[1], 2, n);
            CHECK(t && same(*t, sample(f)));
        }
    }

    const int N = 300;
    const auto clean = render(N, 800.8);
    auto with = [&](auto fn) { auto v = clean; for (auto& s : v) s = fn(s); return v; };
    CHECK(decodeAll(clean) == N);
    CHECK(decodeAll(clean, true) == N);
    CHECK(decodeAll(with([](int32_t s) { return -s; })) == N);
    CHECK(decodeAll(with([](int32_t s) { return s / 16; })) == N);          // -24 dB
    CHECK(decodeAll(with([](int32_t s) { return s & ~0xFFFF; })) == N);     // 16-bit
    std::mt19937 rng(1);
    std::normal_distribution<double> noise(0, audio::kAmplitude * 0.05);
    CHECK(decodeAll(with([&](int32_t s) { return int32_t(s + noise(rng)); })) == N);

    // Linear-interpolated resampling with a 0.1% clock error, plus a drop-out
    std::vector<int32_t> r;
    for (double t = 0; t + 1 < clean.size() / 2; t += 1.001) {
        const size_t i = size_t(t); const double f = t - i;
        for (int c = 0; c < 2; ++c) r.push_back(int32_t(clean[i * 2 + c] * (1 - f) + clean[i * 2 + 2 + c] * f));
    }
    CHECK(decodeAll(r) >= N - 1);  // the final packet can lose its last edge
    auto cut = clean;
    cut.erase(cut.begin() + 20000, cut.begin() + 20000 + 2 * 333);
    CHECK(decodeAll(cut) >= N - 2);

    // Random audio must never produce a packet
    audio::Decoder d;
    for (int i = 0; i < 20000000; ++i) { const int32_t s[2] = {int32_t(rng()), int32_t(rng())}; if (d.process(s, s + 1, 2, 1)) CHECK(false); }
}

int main(int argc, char** argv) {
    if (argc == 5) {
        const std::string mode = argv[1];
        const int spf = std::atoi(argv[3]), frames = std::atoi(argv[4]);
        std::FILE* f = std::fopen(argv[2], mode == "write" ? "wb" : "rb");
        if (!f) return 2;
        std::vector<int32_t> v(size_t(spf) * 8);
        audio::Encoder e; audio::Decoder d;
        int good = 0;
        for (int i = 0; i < frames; ++i) {
            if (mode == "write") {
                e.render(sample(i), &v[6], &v[7], 8, spf);
                std::fwrite(v.data(), 4, v.size(), f);
            } else if (std::fread(v.data(), 4, v.size(), f) == v.size()) {
                auto t = d.process(&v[6], &v[7], 8, spf);
                good += t && same(*t, sample(i));
            }
        }
        std::fclose(f);
        if (mode == "write") return 0;
        std::printf("%d of %d frames exact\n", good, frames);
        return good == frames ? 0 : 1;
    }
    selfTest();
    std::puts(failures ? "FAILED" : "all codec tests passed");
    return failures != 0;
}
