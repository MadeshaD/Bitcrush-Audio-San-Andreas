// Build from the project root with -I<path to 0.2>/src. Only used for a release comparison.
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>
#define psxa previous_version
#include <dsp.hpp>
#undef psxa
#include "../src/dsp.hpp"

namespace {
constexpr unsigned frames = 480;
constexpr unsigned repeats = 2200;
double checksum = 0;
template <class DSP, class T> double measure(DSP& dsp, const std::vector<T>& src) {
    using Clock = std::chrono::steady_clock;
    std::vector<T> buf(src.size());
    const auto start = Clock::now();
    for (unsigned i = 0; i < repeats; ++i) {
        std::memcpy(buf.data(), src.data(), src.size() * sizeof(T));
        dsp.process(buf.data(), frames);
        checksum += buf[i % buf.size()];
    }
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count() / repeats;
}
template <class T> void compare(bool silence) {
    constexpr bool fp = sizeof(T) == 4;
    previous_version::DSP a({48000, 2, fp ? 32u : 16u, fp}, {});
    psxa::DSP b({48000, 2, fp ? 32u : 16u, fp}, {});
    std::vector<T> src(frames * 2);
    double maxDifference = 0;
    for (unsigned block = 0; block < 1000; block++) {
        for (unsigned i = 0; i < src.size(); ++i)
            src[i] = T((fp ? .82 : 27000.) * std::sin(.0256 * (i + block * src.size())));
        auto older = src, newer = src;
        a.process(older.data(), frames);
        b.process(newer.data(), frames);
        for (unsigned i = 0; i < src.size(); ++i) {
            auto diff = std::abs(double(older[i]) - newer[i]);
            assert(diff <= (fp ? 1.2e-7 : 0));
            maxDifference = std::max(maxDifference, diff);
        }
    }
    if (silence)
        std::fill(src.begin(), src.end(), T{});
    double before = 1e6, after = 1e6;
    for (unsigned i = 0; i < 6; i++) {
        if (i % 2)
            before = std::min(before, measure(a, src));
        after = std::min(after, measure(b, src));
        if (!(i % 2))
            before = std::min(before, measure(a, src));
    }
    std::printf("%s %s %.3f => %.3f us, %.2fx, max delta %g\n", fp ? "float" : "pcm16",
                silence ? "silence" : "signal", before, after, before / after, maxDifference);
}
} // namespace
int main() {
    for (bool silence : {false, true}) {
        compare<float>(silence);
        compare<int16_t>(silence);
    }
    std::printf("checksum %f\n", checksum);
}
