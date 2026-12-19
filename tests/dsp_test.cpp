#include "../src/packets.hpp"
#include <cfloat>
#include <cassert>
#include <vector>
#include <limits>
#include <cstdio>
using namespace psxa;

template <class Codec> unsigned checkFormats(unsigned bits, bool fp = false) {
    unsigned cases = 0;
    for (unsigned channels : {1u, 2u, 8u})
        for (unsigned rate : {8000u, 44100u, 48000u, 96000u, 384000u})
            for (unsigned target : {0u, 4000u, 8000u, 22050u, 48000u})
                for (bool lp : {false, true}) {
                    Format f{rate, channels, bits, fp};
                    Settings s;
                    s.rate = target;
                    s.lowpass = lp;
                    std::vector<unsigned char> a(513 * channels * Codec::size + 2, 0x55);
                    for (unsigned i = 0; i < 513 * channels; i++)
                        Codec::put(a.data() + 1 + i * Codec::size, float(.85 * std::sin(i * .071)));
                    auto b = a;
                    DSP full(f, s), split(f, s);
                    full.process(a.data() + 1, 513);
                    unsigned at = 0;
                    for (unsigned n : {1u, 3u, 117u, 2u, 390u}) {
                        split.process(b.data() + 1 + at * channels * Codec::size, n);
                        at += n;
                    }
                    assert(a == b && a.front() == 0x55 && a.back() == 0x55);
                    for (unsigned i = 0; i < 513 * channels; i++) {
                        float v = Codec::get(a.data() + 1 + i * Codec::size);
                        assert(std::isfinite(v) && v >= -1 && v <= 1);
                    }
                    unsigned char buf[4]{};
                    Codec::put(buf, -1);
                    assert(Codec::get(buf) == -1);
                    Codec::put(buf, 0);
                    assert(Codec::get(buf) == 0);
                    Codec::put(buf, 1);
                    assert(Codec::get(buf) > .99 && Codec::get(buf) <= 1);
                    ++cases;
                }
    return cases;
}

int main() {
    using namespace sample;
    unsigned cases = checkFormats<PCM<8>>(8) + checkFormats<PCM<16>>(16) + checkFormats<PCM<24>>(24) +
                     checkFormats<PCM<32>>(32) + checkFormats<Float32>(32, true);
    assert(cases == 750);
    printf("PASS %u format/rate/channel/filter combinations, unaligned I/O, packet splits and rails\n",
           cases);
    for (int v = -32768; v <= 32767; ++v) {
        unsigned char p[2];
        PCM<16>::put(p, v / 32768.f);
        assert(p[0] == uint8_t(v) && p[1] == uint8_t(uint16_t(v) >> 8) && PCM<16>::get(p) == v / 32768.f);
    }
    unsigned char a[] = {0, 0, 128, 255, 255, 255, 255, 255, 127};
    assert(PCM<24>::get(a) == -1 && PCM<24>::get(a + 3) == -1.f / 8388608 &&
           PCM<24>::get(a + 6) == 1.f - 1.f / 8388608);
    Format stereo{48000, 2, 32, true};
    Settings s;
    s.rate = 12000;
    s.bits = 8;
    s.lowpass = false;
    s.gain = 1;
    std::vector<float> x(32);
    for (unsigned i = 0; i < 16; i++) {
        x[2 * i] = float(i) / 32;
        x[2 * i + 1] = -float(i) / 32;
    }
    DSP d(stereo, s);
    d.process(x.data(), 16);
    for (unsigned i = 0; i < 16; i++) {
        assert(x[2 * i] == float((i / 4) * 4) / 32);
        assert(x[2 * i + 1] == -x[2 * i]);
    }
    auto orig = x;
    s.mix = 0;
    DSP bypass(stereo, s);
    bypass.process(x.data(), 16);
    assert(x == orig);
    s.mix = 1;
    s.enabled = false;
    DSP disabled(stereo, s);
    disabled.process(x.data(), 16);
    assert(x == orig);
    s.enabled = true;
    s.lowpass = true;
    DSP finite(stereo, s);
    x.assign(32, std::numeric_limits<float>::quiet_NaN());
    finite.process(x.data(), 16);
    for (float v : x)
        assert(v == 0);
    for (float v : {INFINITY, -INFINITY, FLT_MAX, -FLT_MAX, 1.e-40f}) {
        x.assign(32, v);
        finite.process(x.data(), 16);
        for (float y : x)
            assert(std::isfinite(y) && y >= -1 && y <= 1);
    }
    x.assign(2048, 0);
    finite.process(x.data(), 1024);
    assert(!x.back());
    assert(!finite.history().a[0] && !finite.history().b[0] && !finite.history().held[0]);
    // Independent quantizer check for exact ties and adjacent representable values.
    for (unsigned bits : {4u, 8u, 12u, 16u, 24u}) {
        s.bits = bits;
        s.rate = 0;
        float levels = float(1u << (bits - 1));
        DSP q({44100, 1, 32, true}, s);
        for (int j = -7; j <= 7; ++j)
            for (float dir : {-1.f, 0.f, 1.f}) {
                float sample = (j + .5f) / levels;
                if (dir)
                    sample = std::nextafter(sample, dir);
                float expected = std::clamp(std::round(sample * levels) / levels, -1.f, 1.f - 1.f / levels);
                q.process(&sample, 1);
                assert(sample == expected);
            }
    }
    puts("PASS quantizer ties, PCM16 exhaustively, stereo separation, bypass, NaN, filter decay");
}
