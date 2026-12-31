// Tracking sample plus the two network formats: the CT packet (SPEC.md) and FreeD D1.
// Assumes a little-endian host (x86/ARM).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

struct Tracking {
    float pan = 0, tilt = 0, roll = 0;  // degrees
    float x = 0, y = 0, z = 0;          // cm
    float zoom = 0, focus = 0;          // FOV degrees / cm, or raw counts if lensRaw
    bool lensRaw = false;               // zoom and focus are uncalibrated encoder counts
};

namespace ct {
constexpr uint8_t kVersion = 1;
constexpr uint8_t kVersionMask = 0x0F;
constexpr uint8_t kFlagLensRaw = 0x10;
constexpr size_t kSize = 36;

inline std::array<uint8_t, kSize> encode(const Tracking& t, uint8_t sequence) {
    std::array<uint8_t, kSize> p{'C', 'T', uint8_t(kVersion | (t.lensRaw ? kFlagLensRaw : 0)), sequence};
    const float v[8] = {t.pan, t.tilt, t.roll, t.x, t.y, t.z, t.zoom, t.focus};
    std::memcpy(p.data() + 4, v, sizeof v);
    return p;
}

inline std::optional<Tracking> decode(const uint8_t* p, size_t size) {
    if (size != kSize || p[0] != 'C' || p[1] != 'T' || (p[2] & ~kFlagLensRaw) != kVersion) return {};
    float v[8];
    std::memcpy(v, p + 4, sizeof v);
    return Tracking{v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], (p[2] & kFlagLensRaw) != 0};
}
}  // namespace ct

namespace freed {
constexpr size_t kSize = 29;
constexpr double kAngleScale = 32768.0;  // counts per degree
constexpr double kPositionScale = 640.0; // counts per cm (1/64 mm)

inline uint8_t checksum(const uint8_t* p) {
    uint8_t c = 0x40;
    for (size_t i = 0; i < kSize - 1; ++i) c = uint8_t(c - p[i]);
    return c;
}

inline std::optional<Tracking> decode(const uint8_t* p, size_t size) {
    if (size != kSize || p[0] != 0xD1 || checksum(p) != p[kSize - 1]) return {};
    auto u24 = [&](int i) { return int32_t(p[i] << 16 | p[i + 1] << 8 | p[i + 2]); };
    auto s24 = [&](int i) { int32_t v = u24(i); return v & 0x800000 ? v - 0x1000000 : v; };
    Tracking t;
    t.pan = float(s24(2) / kAngleScale);
    t.tilt = float(s24(5) / kAngleScale);
    t.roll = float(s24(8) / kAngleScale);
    t.x = float(s24(11) / kPositionScale);
    t.y = float(s24(14) / kPositionScale);
    t.z = float(s24(17) / kPositionScale);
    t.zoom = float(u24(20));  // every 24-bit integer is exact in a float32
    t.focus = float(u24(23));
    t.lensRaw = true;
    return t;
}

// Unavailable values, and calibrated lens values (FreeD has no agreed unit for them), become 0.
inline std::array<uint8_t, kSize> encode(const Tracking& t, uint8_t cameraId) {
    std::array<uint8_t, kSize> p{0xD1, cameraId};
    auto put = [&](int i, double v, double lo, double hi) {
        const int32_t n = std::isnan(v) ? 0 : int32_t(std::llround(std::clamp(v, lo, hi)));
        p[i] = uint8_t(n >> 16); p[i + 1] = uint8_t(n >> 8); p[i + 2] = uint8_t(n);
    };
    auto s24 = [&](int i, double v) { put(i, v, -8388608.0, 8388607.0); };
    s24(2, t.pan * kAngleScale);
    s24(5, t.tilt * kAngleScale);
    s24(8, t.roll * kAngleScale);
    s24(11, t.x * kPositionScale);
    s24(14, t.y * kPositionScale);
    s24(17, t.z * kPositionScale);
    put(20, t.lensRaw ? t.zoom : 0, 0, 16777215.0);
    put(23, t.lensRaw ? t.focus : 0, 0, 16777215.0);
    p[kSize - 1] = checksum(p.data());
    return p;
}
}  // namespace freed
