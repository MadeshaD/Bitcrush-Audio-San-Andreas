#pragma once
#include "dsp.hpp"
#include <atomic>
#include <cwchar>

namespace config {
inline psxa::Settings settings;
inline bool logging = false, loopGuard = true;
static wchar_t path[32768];
inline float number(const wchar_t* key, float fallback) {
    wchar_t text[64]{};
    DWORD length = GetPrivateProfileStringW(L"PSXAudio", key, L"", text, 64, path);
    if (!length || length == 63)
        return fallback;
    wchar_t* end;
    double value = _wcstod_l(text, &end, nullptr);
    // Some hosts set a comma decimal locale. Do not change the process locale.
    if (*end == L'.' || *end == L',') {
        *end = *end == L'.' ? L',' : L'.';
        value = _wcstod_l(text, &end, nullptr);
    }
    if (end == text || !std::isfinite(value) || std::abs(value) > 1.e30)
        return fallback;
    while (*end == ' ' || *end == '\t')
        ++end;
    return (!*end || *end == ';' || *end == '#') ? float(value) : fallback;
}

inline bool read(HMODULE module) {
    DWORD count = GetModuleFileNameW(module, path, 32768);
    if (!count || count >= 32768)
        return false;
    wchar_t* name = wcsrchr(path, L'\\');
    if (!name)
        return false;
    auto dir = name - path + 1;
    constexpr wchar_t iniName[] = L"BitcrushAudio.SA.ini", logName[] = L"BitcrushAudio.SA.log";
    if (dir + sizeof(logName) / sizeof(wchar_t) > 32768)
        return false;
    memcpy(path + dir, iniName, sizeof(iniName));
    logging = number(L"Logging", 0) != 0;
    loopGuard = number(L"LoopGuard", 1) != 0;
    settings.enabled = number(L"Enabled", 1) != 0;
    auto rate = std::clamp(number(L"SampleRate", 22050), 0.f, 48000.f);
    settings.rate = rate > 0 ? unsigned(std::max(4000.f, rate)) : 0u;
    settings.bits = unsigned(std::clamp(number(L"BitDepth", 12), 4.f, 24.f));
    settings.mix = std::clamp(number(L"Mix", 1), 0.f, 1.f);
    settings.gain = std::clamp(number(L"OutputGain", .9f), 0.f, 1.f);
    settings.lowpass = number(L"LowPass", 1) != 0;
    memcpy(path + dir, logName, sizeof(logName));
    return true;
}
} // namespace config

namespace diag {
// No files, timers or shared counter updates in the default configuration.
struct Count {
    std::atomic<unsigned> value{0};
    void add(unsigned n = 1) {
        if (config::logging)
            value.fetch_add(n, std::memory_order_relaxed);
    }
    unsigned get() const { return value.load(std::memory_order_relaxed); }
};
inline Count streams, frames, errors, resets, retired, recovered, stopFailures, skipped;
inline Count fadeTicks, fadeBusy, pauseRefresh, sfxResumes, radioResumes, directStops, orphans, stale,
    replaced, late;
inline void log(const char* line, bool truncate = false) {
    if (!config::logging)
        return;
    HANDLE file = CreateFileW(config::path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              truncate ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written;
    WriteFile(file, line, DWORD(strlen(line)), &written, nullptr);
    CloseHandle(file);
}
inline VOID CALLBACK status(void*, BOOLEAN) {
    char line[448];
    wsprintfA(line,
              "streams=%u framesSinceLog=%u errors=%u resets=%u retired=%u recovered=%u stopFailures=%u "
              "fadeTicks=%u fadeBusy=%u pauseRefresh=%u sfxResumes=%u radioResumes=%u directStops=%u "
              "orphans=%u stale=%u replaced=%u "
              "late=%u skipped=%u\r\n",
              streams.get(), frames.value.exchange(0, std::memory_order_relaxed), errors.get(), resets.get(),
              retired.get(), recovered.get(), stopFailures.get(), fadeTicks.get(), fadeBusy.get(),
              pauseRefresh.get(), sfxResumes.get(), radioResumes.get(), directStops.get(), orphans.get(),
              stale.get(), replaced.get(), late.get(), skipped.get());
    log(line);
}
inline void monitor() {
    if (!config::logging)
        return;
    HANDLE timer{};
    if (!CreateTimerQueueTimer(&timer, nullptr, status, nullptr, 10000, 10000, WT_EXECUTEDEFAULT))
        log("Status timer unavailable\r\n");
}
} // namespace diag
