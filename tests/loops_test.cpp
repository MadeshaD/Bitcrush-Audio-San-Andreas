#include <cassert>
#include <cstdint>
#include <cstdio>
#include <array>
using DWORD = uint32_t;
constexpr DWORD DSBSTATUS_PLAYING = 1, DSBSTATUS_BUFFERLOST = 2, DSBSTATUS_LOOPING = 4;
inline bool SUCCEEDED(int hr) {
    return hr >= 0;
}
namespace diag {
struct Counter {
    unsigned n = 0;
    void add() { ++n; }
};
using Count = Counter;
Counter retired, recovered, skipped, stopFailures, late, stale;
} // namespace diag
struct IDirectSoundBuffer {
    int refs = 1, stops = 0, queries = 0;
    DWORD status = 5;
    bool inUse = false, failQuery = false, failStop = false;
    int GetStatus(DWORD* s) {
        assert(refs);
        ++queries;
        *s = status;
        return failQuery ? -1 : 0;
    }
    void AddRef() {
        assert(refs);
        ++refs;
    }
    void Release() {
        assert(refs > 0);
        --refs;
    }
    int Stop() {
        assert(refs);
        ++stops;
        if (failStop)
            return -1;
        status = 0;
        return 0;
    }
};
#include "../src/loop_guard.hpp"
int main() {
    using loops::Retired;
    auto active = [](IDirectSoundBuffer* b) { return b->inUse; };
    Retired q;
    for (unsigned i = 0; i < 100000; ++i) {
        IDirectSoundBuffer b;
        b.AddRef(); // Another consumer keeps a reference after the game lets go.
        uint32_t now = i % 2 ? i * 100 : 0xffffffed;
        q.fading(&b, now, [&] { b.Release(); }, active);
        assert(b.refs == 2 && !q.empty());
        if (i % 3 == 0)
            b.Stop(); // ordinary GTA fade
        if (i % 3 == 1)
            b.inUse = true;
        q.service(now + 95, active);
        assert(!q.empty() && b.stops == int(i % 3 == 0));
        q.service(now + 96, active);
        assert(b.refs == 1 && q.empty() && b.stops == int(i % 3 != 1));
        b.Release();
    }
    assert(diag::recovered.n == 33333);
    IDirectSoundBuffer dummy;
    for (DWORD state : {0u, 1u, 2u, 4u, 7u}) {
        dummy.status = state;
        Retired::beforeRelease(&dummy, active, diag::stale);
        assert(!dummy.stops);
    }
    dummy.status = 5;
    dummy.failQuery = true;
    Retired::beforeRelease(&dummy, active, diag::stale);
    assert(!dummy.stops);
    dummy.failQuery = false;
    dummy.inUse = true;
    Retired::beforeRelease(&dummy, active, diag::stale);
    assert(!dummy.stops);
    dummy.inUse = false;
    Retired::beforeRelease(&dummy, active, diag::stale);
    assert(dummy.stops == 1 && dummy.refs == 1);
    dummy.status = 5;
    dummy.failStop = true;
    Retired::beforeRelease(&dummy, active, diag::stale);
    assert(diag::stopFailures.n == 1);
    std::array<IDirectSoundBuffer, 65> pool{};
    for (auto& b : pool)
        q.fading(&b, 1, [&] { b.Release(); }, active);
    assert(diag::skipped.n == 1);
    pool[4].status = 0;
    IDirectSoundBuffer extra;
    q.fading(&extra, 20, [&] { extra.Release(); }, active);
    assert(diag::skipped.n == 1 && !pool[4].refs && extra.refs == 1);
    q.clear();
    assert(!extra.refs && diag::late.n == 33333 && diag::stale.n == 1);
    for (auto& b : pool)
        assert(!b.refs && !b.stops);
    puts("PASS 100000 loop retirements, fade/rebind/rollover, release fallback, query failure, full FIFO and "
         "shutdown");
}
