// LTC-style biphase-mark audio transport. See "Audio transport" in SPEC.md.
// Samples are 32-bit signed PCM; only the top 24 bits are ever set.
#pragma once
#include "tracking_packet.h"

namespace audio {
constexpr size_t kBlockSize = 24;       // bytes per channel per packet
constexpr int kSamplesPerBit = 4;       // 12 kbit/s at 48 kHz
constexpr uint8_t kFlagRightHalf = 0x20;
constexpr int32_t kAmplitude = 0x20000000;   // -12 dBFS
constexpr int32_t kThreshold = 0x00800000;   // -48 dBFS squelch
using Block = std::array<uint8_t, kBlockSize>;

inline uint32_t crc32(const uint8_t* p, size_t n) {  // IEEE 802.3 / zlib
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

inline Block makeBlock(const Tracking& t, uint8_t sequence, bool right) {
    Block b{0xFC, 0xBF,  // LTC sync word 0011111111111101 when sent LSB first
            uint8_t(ct::kVersion | (t.lensRaw ? ct::kFlagLensRaw : 0) | (right ? kFlagRightHalf : 0)), sequence};
    const float left4[4] = {t.pan, t.tilt, t.roll, t.zoom};
    const float right4[4] = {t.x, t.y, t.z, t.focus};
    std::memcpy(&b[4], right ? right4 : left4, 16);
    const uint32_t crc = crc32(&b[2], 18);
    std::memcpy(&b[20], &crc, 4);
    return b;
}

// Free-running biphase-mark modulator. Sends zero bits when idle, so the waveform never stops.
class Modulator {
public:
    void send(const Block& b) { next_ = b; }  // starts at the next free bit cell
    void render(int32_t* dst, size_t stride, size_t count) {
        for (size_t i = 0; i < count; ++i, dst += stride) {
            if (phase_ == 0) { high_ = !high_; bit_ = nextBit(); }
            else if (phase_ == kSamplesPerBit / 2 && bit_) high_ = !high_;
            phase_ = (phase_ + 1) % kSamplesPerBit;
            *dst = high_ ? kAmplitude : -kAmplitude;
        }
    }
private:
    bool nextBit() {
        if (pos_ == kBlockSize * 8 && next_) { block_ = *next_; next_.reset(); pos_ = 0; }
        if (pos_ == kBlockSize * 8) return false;
        const bool bit = block_[pos_ / 8] >> (pos_ % 8) & 1;
        ++pos_;
        return bit;
    }
    std::optional<Block> next_;
    Block block_{};
    size_t pos_ = kBlockSize * 8;
    int phase_ = 0;
    bool high_ = false, bit_ = false;
};

// Recovers blocks from one channel. Independent of level and polarity.
class Demodulator {
public:
    std::optional<Block> push(int32_t s) {
        sinceEdge_ += 1;
        const int32_t prev = prev_;
        prev_ = s;
        if (high_ ? s >= -kThreshold : s <= kThreshold) return {};
        high_ = !high_;
        // Interpolate the zero crossing so resampled or filtered audio still times correctly.
        const double after = std::clamp(double(s) / (double(s) - double(prev)), 0.0, 1.0);
        const double run = sinceEdge_ - after;
        sinceEdge_ = after;
        if (run < kSamplesPerBit * 0.25 || run > kSamplesPerBit * 1.5) { half_ = false; return {}; }
        if (run >= kSamplesPerBit * 0.75) { half_ = false; return bit(false); }
        half_ = !half_;
        return half_ ? std::nullopt : bit(true);
    }
private:
    // The last 192 bits are kept as a sliding window and tested at every bit,
    // so a false sync can never hide a real one.
    std::optional<Block> bit(bool b) {
        w_[0] = w_[0] >> 1 | w_[1] << 63;
        w_[1] = w_[1] >> 1 | w_[2] << 63;
        w_[2] = w_[2] >> 1 | uint64_t(b) << 63;
        if ((w_[0] & 0xFFFF) != 0xBFFC) return {};
        Block out;
        std::memcpy(out.data(), w_, kBlockSize);
        uint32_t crc;
        std::memcpy(&crc, &out[20], 4);
        if (crc != crc32(&out[2], 18) || (out[2] & ct::kVersionMask) != ct::kVersion) return {};
        return out;
    }
    uint64_t w_[3] = {};
    double sinceEdge_ = 0;
    int32_t prev_ = 0;
    bool high_ = false, half_ = false;
};

class Encoder {
public:
    // Call once per video frame. The packet, if any, starts within 3 samples of the first sample.
    void render(const std::optional<Tracking>& t, int32_t* left, int32_t* right, size_t stride, size_t count) {
        if (t) {
            l_.send(makeBlock(*t, sequence_, false));
            r_.send(makeBlock(*t, sequence_, true));
            ++sequence_;
        }
        l_.render(left, stride, count);
        r_.render(right, stride, count);
    }
private:
    Modulator l_, r_;
    uint8_t sequence_ = 0;
};

class Decoder {
public:
    // Returns the last complete packet that finished within these samples.
    std::optional<Tracking> process(const int32_t* left, const int32_t* right, size_t stride, size_t count) {
        std::optional<Tracking> out;
        for (size_t i = 0; i < count; ++i, left += stride, right += stride) {
            if (auto b = l_.push(*left)) if (auto t = accept(*b)) out = t;
            if (auto b = r_.push(*right)) if (auto t = accept(*b)) out = t;
        }
        return out;
    }
private:
    // The half flag, not the channel, says which half this is, so swapped channels still work.
    std::optional<Tracking> accept(const Block& b) {
        half_[(b[2] & kFlagRightHalf) != 0] = b;
        const auto &l = half_[0], &r = half_[1];
        if (!l || !r || (*l)[3] != (*r)[3] || ((*l)[2] ^ (*r)[2]) != kFlagRightHalf) return {};
        float a[4], c[4];
        std::memcpy(a, &(*l)[4], 16);
        std::memcpy(c, &(*r)[4], 16);
        const Tracking t{a[0], a[1], a[2], c[0], c[1], c[2], a[3], c[3], (b[2] & ct::kFlagLensRaw) != 0};
        half_[0].reset();
        half_[1].reset();
        return t;
    }
    Demodulator l_, r_;
    std::optional<Block> half_[2];
};
}  // namespace audio
