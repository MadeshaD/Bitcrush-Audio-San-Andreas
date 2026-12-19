#pragma once
#include "patch.hpp"

// The game owns fade entries and their references. Keep its interpolation,
// timing, queue limits and immediate fallback when RequestFade returns false.
namespace fades {
using namespace patch;
constexpr uintptr_t manager = 0xb608d0, requestFn = 0x4eeaa0, cancelFn = 0x4eea50, volumeFn = 0x4eec80,
                    workerFn = 0x4eed10;
using Buffer = IDirectSoundBuffer*;
using Request = bool(__thiscall*)(uintptr_t, Buffer, float, int16_t, bool);
using Cancel = void(__thiscall*)(uintptr_t, Buffer);
using Volume = void(__thiscall*)(uintptr_t, Buffer, float);
using Worker = void(__thiscall*)(uintptr_t);
using Scale = void(__thiscall*)(uintptr_t, float);
using Play = void(__thiscall*)(uintptr_t, int16_t, int8_t, float);
inline CRITICAL_SECTION mutex;
struct Guard {
    Guard() { EnterCriticalSection(&mutex); }
    ~Guard() { LeaveCriticalSection(&mutex); }
};
inline bool __fastcall request(uintptr_t self, void*, Buffer b, float volume, int16_t duration, bool stop) {
    Guard guard;
    bool ok = reinterpret_cast<Request>(requestFn)(self, b, volume, duration, stop);
    if (!ok && stop)
        diag::directStops.add();
    return ok;
}
inline void __fastcall cancel(uintptr_t self, void*, Buffer b) {
    Guard guard;
    reinterpret_cast<Cancel>(cancelFn)(self, b);
}
inline void __fastcall setVolume(uintptr_t self, void*, Buffer b, float volume) {
    Guard guard;
    reinterpret_cast<Volume>(volumeFn)(self, b, volume);
}
inline void __fastcall service(uintptr_t self, void*) {
    // The existing worker retries after Sleep(1). Don't block it on a producer.
    if (TryEnterCriticalSection(&mutex)) {
        reinterpret_cast<Worker>(workerFn)(self);
        LeaveCriticalSection(&mutex);
        diag::fadeTicks.add();
    } else
        diag::fadeBusy.add();
}
// CancelFade marks all matching old requests cancelled. Only the original
// worker may drop their references. This must happen BEFORE Play, including
// the zero-cursor path where the game never requests a fade-in.
inline void resume(Buffer b, bool stream) {
    if (!b)
        return;
    cancel(manager, nullptr, b);
    (stream ? diag::radioResumes : diag::sfxResumes).add();
}
template <bool Stream> void __fastcall scale(uintptr_t ch, void*, float factor) {
    const bool paused = Stream ? read<int32_t>(ch + 0x60074) == -7 : read<uint8_t>(ch + 0x38) != 0;
    if (factor > 0 && paused) {
        auto* b = read<Buffer>(ch + 8);
        resume(b, Stream);
        if constexpr (!Stream) {
            DWORD cursor;
            const float db = read<float>(ch + 0x34);
            // At cursor zero the original resume skips both volume writes.
            if (b && db >= -100.f && db <= 0 && SUCCEEDED(b->GetCurrentPosition(&cursor, nullptr)) && !cursor)
                b->SetVolume(LONG(db * 100.f));
        }
    } else if (factor == 0 && !paused && !(read<DWORD>(ch + 0x5c) & DSBSTATUS_PLAYING)) {
        // A newly started loop may not have reached the first status refresh.
        // Leave streams being prepared or stopped entirely to the game.
        auto* b = read<Buffer>(ch + 8);
        DWORD flags = 0;
        if (b && read<uint8_t>(ch + 0x44) && (!Stream || read<int32_t>(ch + 0x60074) == -1) &&
            SUCCEEDED(b->GetStatus(&flags)) &&
            (flags & (DSBSTATUS_PLAYING | DSBSTATUS_BUFFERLOST)) == DSBSTATUS_PLAYING) {
            std::memcpy(reinterpret_cast<void*>(ch + 0x5c), &flags, sizeof flags);
            diag::pauseRefresh.add();
        }
    }
    reinterpret_cast<Scale>(Stream ? 0x4f2060 : 0x4d7d00)(ch, factor);
}
inline void __fastcall play(uintptr_t ch, void*, int16_t offset, int8_t flags, float factor) {
    if (read<int32_t>(ch + 0x60074) == -7 && read<uintptr_t>(ch + 0x6006c))
        resume(read<Buffer>(ch + 8), true);
    reinterpret_cast<Play>(0x4f1d40)(ch, offset, flags, factor);
}
struct Hook {
    uintptr_t site, original, wrapper;
    bool slot = false;
    bool matches() const {
        return slot ? mapped(site, 4, false) && read<uintptr_t>(site) == original : callTo(site, original);
    }
    bool apply(bool undo = false) const {
        auto from = undo ? wrapper : original, to = undo ? original : wrapper;
        return slot ? swap(reinterpret_cast<void**>(site), reinterpret_cast<void*>(from),
                           reinterpret_cast<void*>(to))
                    : redirect(site, from, to);
    }
};
inline bool install() {
    if (uintptr_t(GetModuleHandleW(nullptr)) != 0x400000 || !mapped(manager, 8, false) ||
        !mapped(manager + 0x808, 0x14, false) || !match(requestFn, "\x83\xec\x10\x53\x55\x56\x57\x8b\xf9") ||
        !match(cancelFn, "\x8a\x81\x14\x08\x00\x00\x84\xc0\x75") ||
        !match(volumeFn, "\x8a\x81\x14\x08\x00\x00\x84\xc0\x56\x57") ||
        !match(workerFn, "\x83\xec\x14\x53\x55\x56\x57\x8b\xf9") ||
        !match(0x4eee66, "\x89\x1e\x89\x5e\x18") || !match(0x4d7d00, "\x51\xd9\x44\x24\x08\x53") ||
        !match(0x4d7d8b, "\x8a\x46\x38\x84\xc0") || !match(0x4f2060, "\x51\xd9\x44\x24\x08\x56") ||
        !match(0x4f20f2, "\x83\xbe\x74\x00\x06\x00\xf9") ||
        !match(0x4f1d40, "\x56\x8b\xf1\x8b\x8e\x6c\x00\x06\x00") ||
        !match(0x4f1d65, "\x8b\x86\x74\x00\x06\x00\x83\xf8\xf9"))
        return false;
    auto req = [](uintptr_t at) { return Hook{at, requestFn, uintptr_t(request)}; };
    const Hook hooks[] = {req(0x4d7cba),
                          req(0x4d7cce),
                          req(0x4d7d3c),
                          req(0x4d7df8),
                          req(0x4f0fd2),
                          req(0x4f107c),
                          req(0x4f1aa5),
                          req(0x4f20b3),
                          req(0x4f2137),
                          req(0x4f2195),
                          req(0x4f21d5),
                          req(0x4f223c),
                          req(0x4f2418),
                          {0x4f1d88, cancelFn, uintptr_t(cancel)},
                          {0x4f2005, cancelFn, uintptr_t(cancel)},
                          {0x4d7ce9, volumeFn, uintptr_t(setVolume)},
                          {0x4eeea8, workerFn, uintptr_t(service)},
                          {0x85f3ec, 0x4d7d00, uintptr_t(scale<false>), true},
                          {0x85f410, 0x4f2060, uintptr_t(scale<true>), true},
                          {0x85f404, 0x4f1d40, uintptr_t(play), true}};
    for (auto& hook : hooks)
        if (!hook.matches())
            return false;
    if (!InitializeCriticalSectionEx(&mutex, 0, 0))
        return false;
    unsigned done = 0;
    for (auto& hook : hooks) {
        if (!hook.apply()) {
            bool restored = true;
            while (done)
                restored &= hooks[--done].apply(true);
            if (restored)
                DeleteCriticalSection(&mutex);
            else
                diag::log("Fade rollback incomplete\r\n");
            return false;
        }
        ++done;
    }
    return true;
}
} // namespace fades
