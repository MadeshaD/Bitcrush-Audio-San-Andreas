#pragma once
#include <cstdint>

namespace loops {
// Only game-released static loops enter this bounded FIFO. The normal GTA
// stop fade is 20 or 30 ms. Never expire a sound based on its playback time.
class Retired {
    struct Entry {
        IDirectSoundBuffer* buffer;
        uint32_t since;
    };
    static constexpr unsigned limit = 64;
    static constexpr uint32_t graceMs = 96;
    Entry queue[limit]{};
    uint32_t lastSweep = 0;
    bool swept = false;
    unsigned head = 0, count = 0;

  public:
    static bool running(IDirectSoundBuffer* b) {
        DWORD flags{};
        constexpr DWORD required = DSBSTATUS_PLAYING | DSBSTATUS_LOOPING;
        return SUCCEEDED(b->GetStatus(&flags)) && (flags & (required | DSBSTATUS_BUFFERLOST)) == required;
    }

  private:
    static void stop(IDirectSoundBuffer* b, diag::Count& reason) {
        if (SUCCEEDED(b->Stop())) {
            diag::recovered.add();
            reason.add();
        } else
            diag::stopFailures.add();
    }

  public:
    bool empty() const { return count == 0; }
    // The old buffer is still owned by the channel here and is about to be released
    // without a stop or fade. A replacement has not been installed yet.
    template <class Bound>
    static void beforeRelease(IDirectSoundBuffer* b, Bound inUseElsewhere, diag::Count& reason) {
        if (running(b) && !inUseElsewhere(b))
            stop(b, reason);
    }
    template <class Original, class Bound>
    void fading(IDirectSoundBuffer* b, uint32_t now, Original original, Bound attached) {
        // During channel stealing, make room for the new fade without cutting
        // short a fade still owned by GTA. Keep the FIFO in timestamp order.
        if (count == limit && (!swept || uint32_t(now - lastSweep) >= 16)) {
            lastSweep = now;
            swept = true;
            const unsigned entries = count;
            for (unsigned i = 0; i < entries; ++i) {
                auto entry = queue[head];
                auto* old = pop();
                if (running(old)) {
                    queue[(head + count) % limit] = entry;
                    ++count;
                } else
                    old->Release();
            }
        }
        if (count == limit) {
            diag::skipped.add();
            original();
            return;
        }
        b->AddRef();
        original();
        if (!running(b) || attached(b)) {
            b->Release();
            return;
        }
        queue[(head + count) % limit] = {b, now};
        ++count;
        diag::retired.add();
    }
    template <class Bound> void service(uint32_t now, Bound attached) {
        while (count && uint32_t(now - queue[head].since) >= graceMs) {
            auto* b = pop();
            if (running(b) && !attached(b))
                stop(b, diag::late);
            b->Release();
        }
    }
    void clear() {
        while (count)
            pop()->Release();
        swept = false;
    }

  private:
    IDirectSoundBuffer* pop() {
        auto* b = queue[head].buffer;
        queue[head] = {};
        head = (head + 1) % limit;
        --count;
        return b;
    }
};
} // namespace loops
