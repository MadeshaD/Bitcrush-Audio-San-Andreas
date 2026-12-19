#include "../src/packets.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
#include <thread>
using namespace psxa;
int main() {
    Settings s;
    s.rate = 12000;
    s.lowpass = false;
    s.bits = 8;
    s.gain = 1;
    Format f{48000, 1, 32, true};
    Packets packets(f, s);
    float buf[4] = {.5f, .3f, .6f, .2f};
    auto* p = reinterpret_cast<unsigned char*>(buf);
    packets.acquire(p, 4);
    packets.acquire(nullptr, 0);
    packets.prepare(5, 0);
    assert(buf[1] == .3f);
    packets.prepare(2, 0);
    assert(buf[1] == .5f && buf[2] == .6f);
    buf[0] = .8f; // Native retry must never read or write the submitted pointer.
    packets.prepare(2, 0);
    assert(buf[0] == .8f);
    assert(packets.commit(2, 0) == 2);
    packets.acquire(p, 4);
    packets.prepare(4, 0); // fail then discard
    assert(packets.commit(0, 0) == 0);
    buf[0] = 0;
    packets.acquire(p, 1);
    packets.prepare(1, 0);
    assert(buf[0] == .5f);
    assert(packets.commit(1, 0) == 1);
    auto poison = reinterpret_cast<unsigned char*>(uintptr_t(1));
    packets.acquire(poison, 4);
    packets.prepare(4, 2);
    assert(packets.commit(4, 2) == 0);
    buf[0] = 0;
    packets.acquire(p, 1);
    packets.prepare(1, 0);
    assert(!buf[0]);
    packets.commit(1, 0);
    packets.acquire(poison, 8);
    packets.invalidate();
    packets.prepare(8, 0);
    assert(!packets.commit(8, 0));
    packets.acquire(poison, 8);
    packets.discard();
    packets.prepare(8, 0);
    assert(!packets.commit(8, 0));
    packets.acquire(p, 1);
    buf[0] = .75f;
    packets.prepare(1, 0);
    packets.acquire(p, 1);
    buf[0] = .25f;
    packets.prepare(1, 0);
    assert(buf[0] == .25f);
    packets.commit(1, 0);
    // A reset on the control thread only invalidates a generation, never writes the audio history.
    std::thread control([&] {
        for (unsigned i = 0; i < 100000; ++i)
            packets.invalidate();
    });
    for (unsigned i = 0; i < 100000; ++i) {
        packets.acquire(p, 4);
        packets.prepare(4, 0);
        packets.commit(4, 0);
    }
    control.join();
    puts("PASS failed release/retry, cancellation, zero/partial/oversized/silent packets, invalidation and "
         "concurrent resets");
    // Burst followed by digital zero on two independent streams, repeated across irregular packets.
    Settings defaults;
    Packets left(f, defaults), right(f, defaults);
    std::vector<float> samples(512);
    for (unsigned i = 0; i < 20000; ++i) {
        const unsigned length = 1 + (i * 137) % 511;
        auto send = [&](Packets& dest, float value, unsigned n) {
            std::fill(samples.begin(), samples.end(), value);
            dest.acquire(reinterpret_cast<unsigned char*>(samples.data()), n);
            dest.prepare(n, 0);
            assert(dest.commit(n, 0) == n);
        };
        send(left, .5f, length);
        send(right, 0.f, length);
        for (float t : samples)
            assert(t == 0);
        send(left, 0.f, 512);
        for (unsigned k = 128; k < 512; k++)
            assert(samples[k] == 0);
        if (i % 13 == 0)
            left.invalidate();
    }
    puts("PASS 20000 burst/silence cycles, no persistent output and no inter-stream leakage");
}
