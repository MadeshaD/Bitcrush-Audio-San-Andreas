#pragma once
#include "patch.hpp"
#include "loop_guard.hpp"

// Single-player GTA SA 1.0 US. No sound IDs, engine models, or mod names.
// Redirect only the verified original entries. The endpoint remains independent.
namespace game {
using namespace patch;
constexpr uintptr_t hardware = 0xb5f8b8, table = 0x85f3cc, stopSlot = table + 7 * 4;
constexpr uintptr_t stopTarget = 0x4f0fb0, serviceTarget = 0x4d9870, shutdownTarget = 0x4d97a0,
                    replaceTarget = 0x4f0c40;
constexpr uintptr_t serviceSite = 0x4f0ab8, shutdownSite = 0x507d8e, replaceSite = 0x4d8749;
using Method = void(__thiscall*)(uintptr_t);
using SetBuffer = bool(__thiscall*)(uintptr_t, void*, uint32_t, int16_t, int16_t, int16_t, uint16_t);
inline loops::Retired pending;
inline std::atomic<DWORD> owner{};
inline bool mainThread() {
    return owner.load(std::memory_order_relaxed) == GetCurrentThreadId();
}
inline IDirectSoundBuffer* buffer(uintptr_t channel) {
    return read<IDirectSoundBuffer*>(channel + 8);
}
inline bool attached(IDirectSoundBuffer* b, uintptr_t except = 0) {
    const unsigned count = read<uint16_t>(hardware + 0x8e);
    if (!count || count > 64)
        return true; // Nonstandard pools: never guess ownership.
    for (unsigned i = 0; i < count; ++i) {
        auto ch = read<uintptr_t>(hardware + 0xe64 + i * 4);
        if (ch && ch != except && buffer(ch) == b)
            return true;
    }
    return false;
}
inline IDirectSoundBuffer* loop(uintptr_t channel) {
    if (!channel || read<uintptr_t>(channel) != table || !read<uint8_t>(channel + 0x44) || !mainThread())
        return nullptr;
    return buffer(channel);
}
inline void stopBeforeRelease(IDirectSoundBuffer* b, uintptr_t channel, diag::Count& reason) {
    loops::Retired::beforeRelease(b, [channel](auto* p) { return attached(p, channel); }, reason);
}
inline void __fastcall stop(uintptr_t channel, void*) {
    auto original = [&] { reinterpret_cast<Method>(stopTarget)(channel); };
    if (auto* b = loop(channel)) {
        if (read<uint32_t>(channel + 0x5c) & DSBSTATUS_PLAYING) {
            // Let GTA request its normal fade first. Check only the retired buffer,
            // never the future occupant of this channel.
            pending.fading(b, GetTickCount(), original, [](auto* p) { return attached(p); });
            return;
        }
        // With a stale status GTA skips both the fade and Stop.
        stopBeforeRelease(b, channel, diag::stale);
    }
    original();
}
inline bool __fastcall replace(uintptr_t ch, void*, void* data, uint32_t size, int16_t sound, int16_t bank,
                               int16_t offset, uint16_t rate) {
    // SetAudioBuffer drops its previous references only after validating size/rate.
    if (size && rate) {
        if (auto* b = loop(ch))
            stopBeforeRelease(b, ch, diag::replaced);
    }
    return reinterpret_cast<SetBuffer>(replaceTarget)(ch, data, size, sound, bank, offset, rate);
}
// A play time of -1 can clear a physical slot without a Stop call. Check
// only the manager's own allocation. Never own or dereference a saved pointer.
namespace voices {
constexpr uintptr_t manager = 0xb62cb0;
inline bool enabled = false;
inline uint32_t last = 0;
inline uintptr_t prior[64]{};
inline void clear() {
    std::memset(prior, 0, sizeof prior);
}
inline bool layout() {
    return mapped(manager, 4, false) && mapped(manager + 0x87f4, 4, false) &&
           match(0x4f030f, "\x8b\x96\xf4\x87\x00\x00\x66\xc7\x04\x42\xff\xff") &&
           match(0x4f08a0, "\x8b\x8e\xf4\x87\x00\x00\x66\x8b\x04\x41") &&
           match(0x4f08ba, "\x66\x83\x7c\x32\x5c\x00") && match(0x4f10bf, "\xc6\x46\x62\x00");
}
inline void audit(uint32_t now) {
    if (!enabled || uint32_t(now - last) < 100)
        return;
    last = now;
    const unsigned first = read<uint16_t>(manager + 2), n = read<uint16_t>(manager);
    const auto list = read<uintptr_t>(manager + 0x87f4);
    const unsigned total = read<uint16_t>(hardware + 0x8e);
    if (!first || !n || total > 64 || first + n > total || read<uint16_t>(hardware + 0x90 + 2 * first) != n ||
        !list || !mapped(list, 2 * n, false, false)) {
        clear();
        return;
    }
    for (unsigned i = 0; i < n; ++i) {
        auto slot = first + i;
        auto id = read<int16_t>(list + 2 * i);
        const auto previous = prior[slot];
        prior[slot] = 0;
        if (id != -1 && (id < 0 || id >= 300 || read<uint16_t>(manager + 0x5c + 0x74 * id)))
            continue;
        auto ch = read<uintptr_t>(hardware + 0xe64 + 4 * slot);
        if (!ch || read<uintptr_t>(ch) != table || read<uint16_t>(ch + 0x3a) != slot ||
            read<uint8_t>(ch + 0x38) || read<uint8_t>(ch + 0x62) || !read<uint8_t>(ch + 0x44))
            continue;
        auto b = buffer(ch);
        if (!b)
            continue;
        if (previous != uintptr_t(b)) {
            prior[slot] = uintptr_t(b);
            continue;
        }
        if (loops::Retired::running(b) && !attached(b, ch) && read<uintptr_t>(stopSlot) == uintptr_t(stop)) {
            diag::orphans.add();
            stop(ch, nullptr);
        }
    }
}
} // namespace voices
inline void __fastcall service(uintptr_t self, void*) {
    const DWORD current = GetCurrentThreadId();
    if (self == hardware && !owner.load(std::memory_order_relaxed)) {
        DWORD empty = 0;
        owner.compare_exchange_strong(empty, current, std::memory_order_relaxed);
    }
    reinterpret_cast<Method>(serviceTarget)(self);
    if (self != hardware || owner.load(std::memory_order_relaxed) != current)
        return;
    const auto now = GetTickCount();
    if (!pending.empty())
        pending.service(now, [](auto* p) { return attached(p); });
    voices::audit(now);
}
inline void __fastcall shutdown(uintptr_t self, void*) {
    if (self == hardware) {
        owner.store(0, std::memory_order_relaxed);
        pending.clear();
        voices::clear();
    }
    reinterpret_cast<Method>(shutdownTarget)(self);
}
inline bool layout() {
    return uintptr_t(GetModuleHandleW(nullptr)) == 0x400000 && mapped(hardware + 0x8e, 2, false) &&
           mapped(hardware + 0xe64, 64 * 4, false) && mapped(table, 36, false) &&
           read<uintptr_t>(stopSlot) == stopTarget &&
           match(0x4f0fb0, "\x53\x56\x8b\xf1\x8b\x46\x08\x33\xdb\x3b\xc3\x74\x27\xf6\x46\x5c\x01\x74\x21") &&
           match(0x4f0fd2, "\xe8\xc9\xda\xff\xff\x84\xc0\x75\x09") &&
           match(0x4f0ff6, "\x8b\x10\x50\xff\x52\x08\x8b\x46\x0c\x3b\xc3\x89\x5e\x08") &&
           match(0x4f0cb7, "\xc6\x45\x44\x00\xc6\x45\x60\x00\xc6\x45\x38\x00") &&
           match(0x4d98a3, "\x66\x39\xbe\x8e\x00\x00\x00\x76\x1c\x8d\x9e\x68\x0e\x00\x00") &&
           match(0x4f0ab3, "\xb9\xb8\xf8\xb5\x00") && match(0x507d89, "\xb9\xb8\xf8\xb5\x00") &&
           match(0x4d9870, "\x53\x56\x57\x8b\xf1") && match(0x4d97a0, "\x53\x55\x56\x8b\xf1\x57") &&
           match(0x4eeaa0, "\x83\xec\x10\x53\x55\x56\x57\x8b\xf9") && callTo(serviceSite, serviceTarget) &&
           callTo(shutdownSite, shutdownTarget);
}
inline bool install() {
    if (!layout() || !redirect(shutdownSite, shutdownTarget, uintptr_t(shutdown)))
        return false;
    if (!redirect(serviceSite, serviceTarget, uintptr_t(service))) {
        redirect(shutdownSite, uintptr_t(shutdown), shutdownTarget);
        return false;
    }
    if (!swap(reinterpret_cast<void**>(stopSlot), reinterpret_cast<void*>(stopTarget),
              reinterpret_cast<void*>(stop))) {
        redirect(serviceSite, uintptr_t(service), serviceTarget);
        redirect(shutdownSite, uintptr_t(shutdown), shutdownTarget);
        return false;
    }
    voices::enabled = voices::layout();
    diag::log(voices::enabled ? "Voice audit installed\r\n" : "Voice audit skipped\r\n");
    if (!match(0x4f0c40, "\x83\xec\x30\x53\x55\x56\x57\x8b\x7c\x24\x48") ||
        !match(0x4f0c66, "\x8b\x45\x08\x3b\xc6\x8d\x5d\x08\x74\x06") ||
        !match(0x4d8742, "\x8b\x54\x24\x2c\x55\x52\x50") ||
        !redirect(replaceSite, replaceTarget, uintptr_t(replace)))
        diag::log("Channel replacement hook skipped\r\n");
    return true;
}
} // namespace game
