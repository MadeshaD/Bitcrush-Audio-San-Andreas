#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace psxa {
struct Settings {
    bool enabled = true, lowpass = true;
    unsigned rate = 22050, bits = 12;
    float mix = 1, gain = .9f;
};
struct Format {
    unsigned rate = 0, channels = 0, bits = 0;
    bool floating = false;
    bool valid() const {
        return rate >= 8000 && rate <= 384000 && channels >= 1 && channels <= 8 &&
               (floating ? bits == 32 : (bits == 8 || bits == 16 || bits == 24 || bits == 32));
    }
    unsigned bytes() const { return bits / 8; }
};

namespace sample {
template <class T> inline T load(const unsigned char* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}
template <class T> inline void store(unsigned char* p, T v) {
    std::memcpy(p, &v, sizeof v);
}

// Inspect IEEE bits before using a possible signalling NaN. Very small numbers
// are below the precision of every output setting and can slow filter decay.
inline float clean(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    auto magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u || magnitude < 0x20000000u)
        return 0.f;
    return std::clamp(v, -16.f, 16.f); // Guard malformed float streams from filter overflow.
}
struct Float32 {
    static constexpr unsigned size = 4;
    static float get(const unsigned char* p) { return clean(load<float>(p)); }
    static void put(unsigned char* p, float x) { store(p, std::clamp(x, -1.f, 1.f)); }
};
template <unsigned Bits> struct PCM {
    static constexpr unsigned size = Bits / 8;
    static constexpr int64_t scale = int64_t(1) << (Bits - 1);
    static float get(const unsigned char* p) {
        if constexpr (Bits == 8)
            return (int(*p) - 128) * (1.f / 128.f);
        if constexpr (Bits == 16)
            return load<int16_t>(p) * (1.f / 32768.f);
        if constexpr (Bits == 24)
            return (int(p[0]) + int(p[1]) * 256 + (int(p[2]) - ((p[2] & 128) ? 256 : 0)) * 65536) *
                   (1.f / 8388608.f);
        return float(load<int32_t>(p)) * (1.f / 2147483648.f);
    }
    static void put(unsigned char* p, float x) {
        // The largest positive float below 1 maps inside int32. Handle the two rails separately.
        double y = double(x) * double(scale);
        int32_t n = x >= 1.f    ? int32_t(scale - 1)
                    : x <= -1.f ? int32_t(-scale)
                                : std::min(int32_t(scale - 1), int32_t(y + (y < 0 ? -.5 : .5)));
        if constexpr (Bits == 8)
            *p = static_cast<uint8_t>(n + 128);
        if constexpr (Bits == 16)
            store(p, static_cast<int16_t>(n));
        if constexpr (Bits == 24) {
            store(p, static_cast<uint16_t>(n));
            p[2] = uint8_t(uint32_t(n) >> 16);
        }
        if constexpr (Bits == 32)
            store(p, n);
    }
};
} // namespace sample

// Only these values travel between packets. No retained audio blocks or device pointers.
struct History {
    unsigned phase = 0;
    float a[8]{}, b[8]{}, held[8]{};
};

class DSP {
    Format f;
    Settings s;
    unsigned target;
    float alpha, levels, inverse;
    History h{};
    float quantize(float value) const {
        float scaled = std::clamp(value, -1.f, 1.f) * levels;
        // Half-away-from-zero, including values just below a half.
        int whole = int(double(scaled) + (scaled < 0 ? -.5 : .5));
        return std::min(float(whole), levels - 1.f) * inverse;
    }
    template <class Codec, unsigned Channels = 0> void run(unsigned char* p, unsigned frames) {
        const unsigned channels = Channels ? Channels : f.channels;
        const bool filter = alpha < 1.f;
        const bool wetOnly = s.mix == 1.f;
        for (unsigned i = 0; i < frames; ++i) {
            const bool take = h.phase >= f.rate;
            if (take)
                h.phase -= f.rate;
            h.phase += target;
            for (unsigned c = 0; c < channels; ++c, p += Codec::size) {
                const float dry = Codec::get(p);
                if (filter) {
                    h.a[c] += alpha * (dry - h.a[c]);
                    h.b[c] += alpha * (h.a[c] - h.b[c]);
                    if (dry == 0 && std::abs(h.b[c]) + std::abs(h.a[c]) < 1e-20f)
                        h.a[c] = h.b[c] = 0;
                }
                if (take)
                    h.held[c] = quantize(filter ? h.b[c] : dry);
                const float wet = h.held[c];
                Codec::put(p, (wetOnly ? wet : dry + (wet - dry) * s.mix) * s.gain);
            }
        }
    }

  public:
    DSP(Format format, Settings settings)
        : f(format), s(settings), target(std::min(f.rate, s.rate ? s.rate : f.rate)),
          alpha(s.lowpass && target < f.rate ? float(1 - std::exp(-6.283185307179586 * .45 * target / f.rate))
                                             : 1.f),
          levels(float(1u << (std::clamp(s.bits, 4u, 24u) - 1))), inverse(1.f / levels) {
        reset();
    }
    void reset() {
        h = {};
        h.phase = f.rate;
    }
    const History& history() const { return h; }
    void restore(const History& state) { h = state; }
    void process(void* data, unsigned frames) {
        if (!frames || !data || !f.valid() || !s.enabled || s.mix <= 0)
            return;
        auto* p = static_cast<unsigned char*>(data);
        // One dispatch per packet. Stereo float and PCM16 are the common game paths.
        using namespace sample;
        if (f.floating) {
            if (f.channels == 2)
                run<Float32, 2>(p, frames);
            else
                run<Float32>(p, frames);
        } else
            switch (f.bits) {
            case 8:
                run<PCM<8>>(p, frames);
                break;
            case 16:
                if (f.channels == 2)
                    run<PCM<16>, 2>(p, frames);
                else
                    run<PCM<16>>(p, frames);
                break;
            case 24:
                run<PCM<24>>(p, frames);
                break;
            case 32:
                run<PCM<32>>(p, frames);
                break;
            }
    }
};
} // namespace psxa
