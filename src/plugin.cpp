#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <ks.h>
#include <ksmedia.h>
#include <dsound.h>
#include "config.hpp"
#include "endpoint.hpp"
#include "game.hpp"
#include "fades.hpp"

static_assert(sizeof(void*) == 4, "GTA SA requires x86");
static HMODULE self;

extern "C" __declspec(dllexport) void InitializeASI() {
    static LONG started = 0;
    if (InterlockedExchange(&started, 1) || !config::read(self))
        return;
    if (!config::settings.enabled || !config::settings.mix) {
        diag::log("BitcrushAudio.SA 0.4 disabled\r\n", true);
        return;
    }
    // A second copy in a different loader directory must not process the same PCM twice.
    wchar_t marker[64];
    wsprintfW(marker, L"Local\\BitcrushAudio.SA.%08lX", GetCurrentProcessId());
    HANDLE token = CreateEventW(nullptr, TRUE, FALSE, marker);
    if (!token)
        return;
    if (GetLastError() == ERROR_ALREADY_EXISTS || !patch::pin(self)) {
        CloseHandle(token);
        return;
    }
    diag::log("BitcrushAudio.SA 0.4 x86\r\n", true);
    const bool active = audio::install();
    diag::log(active ? "WASAPI hook installed\r\n" : "WASAPI hook unavailable\r\n");
    const bool loops = config::loopGuard && game::install();
    diag::log(!config::loopGuard ? "LoopGuard disabled\r\n"
              : loops            ? "LoopGuard installed\r\n"
                                 : "LoopGuard skipped: incompatible audio layout or hooks\r\n");
    const bool sync = config::loopGuard && fades::install();
    if (config::loopGuard)
        diag::log(sync ? "Fade synchronization installed\r\n"
                       : "Fade synchronization skipped: layout or hook conflict\r\n");
    if (active || loops || sync)
        diag::monitor();
    else
        CloseHandle(token);
}

namespace startup {
// Mod Loader can load an ASI without calling InitializeASI. Use one original
// startup call and restore it before initializing COM on the game thread.
struct Entry {
    uintptr_t site, target, handler;
};
static const Entry* armed = nullptr;
static void restore() {
    if (armed) {
        patch::redirect(armed->site, armed->handler, armed->target);
        armed = nullptr;
    }
}
static void start() {
    DWORD error = GetLastError();
    restore();
    InitializeASI();
    SetLastError(error);
}
static int __cdecl enter(int event, void* argument) {
    start();
    return reinterpret_cast<int(__cdecl*)(int, void*)>(0x619b60)(event, argument);
}
static int __cdecl checkInstance() {
    int result = reinterpret_cast<int(__cdecl*)()>(0x7468e0)();
    if (!result)
        start();
    else
        restore();
    return result;
}
static void arm() {
    if (uintptr_t(GetModuleHandleW(nullptr)) != 0x400000 || !GetModuleHandleW(L"modloader.asi"))
        return;
    static const Entry primary{0x748739, 0x619b60, uintptr_t(enter)};
    static const Entry fallback{0x74872d, 0x7468e0, uintptr_t(checkInstance)};
    if (patch::match(0x748736, "\x53\x6a\x18\xe8\x22\x14\xed\xff\x83\xc4\x08\x85\xc0\x75\x0c") &&
        patch::redirect(primary.site, primary.target, primary.handler))
        armed = &primary;
    else if (patch::match(0x748727, "\xff\x15\x6c\x82\x85\x00\xe8\xae\xe1\xff\xff\x85\xc0\x75\x0f") &&
             patch::match(fallback.target, "\xa1\x24\x62\x8d\x00\x50\x6a\x01") &&
             patch::redirect(fallback.site, fallback.target, fallback.handler))
        armed = &fallback;
}
} // namespace startup

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void* reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        self = module;
        DisableThreadLibraryCalls(module);
        startup::arm();
    } else if (reason == DLL_PROCESS_DETACH && !reserved)
        startup::restore();
    return TRUE;
}
