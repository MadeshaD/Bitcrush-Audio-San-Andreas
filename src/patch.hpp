#pragma once
#include <cstdint>
#include <cstring>

namespace patch {
constexpr DWORD executable =
    PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
inline bool mapped(uintptr_t address, size_t n, bool code = true, bool game = true,
                   DWORD* protection = nullptr) {
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(reinterpret_cast<void*>(address), &m, sizeof m) || m.State != MEM_COMMIT ||
        (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !n || n > m.RegionSize ||
        address - reinterpret_cast<uintptr_t>(m.BaseAddress) > m.RegionSize - n)
        return false;
    if (game && m.AllocationBase != GetModuleHandleW(nullptr))
        return false;
    if (protection)
        *protection = m.Protect;
    return !code || (m.Protect & executable);
}
template <size_t N> inline bool match(uintptr_t at, const char (&bytes)[N]) {
    return mapped(at, N - 1) && !std::memcmp(reinterpret_cast<void*>(at), bytes, N - 1);
}
template <class T> inline T read(uintptr_t at) {
    T value;
    std::memcpy(&value, reinterpret_cast<void*>(at), sizeof value);
    return value;
}
inline bool pin(const void* ptr) {
    HMODULE keep{};
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                              reinterpret_cast<LPCWSTR>(ptr), &keep) != FALSE;
}
// Publish a vtable change only if our predecessor is still current.
inline bool swap(void** slot, void* expected, void* value) {
    auto at = reinterpret_cast<uintptr_t>(slot);
    DWORD protection, old, tmp;
    if (at % alignof(void*) || !expected || expected == value ||
        !mapped(at, sizeof(void*), false, false, &protection))
        return false;
    // Some modules keep read-only tables on a page shared with running code.
    DWORD writable = (protection & executable) ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
    if (!VirtualProtect(slot, sizeof(void*), writable, &old))
        return false;
    bool ok = InterlockedCompareExchangePointer(slot, value, expected) == expected;
    VirtualProtect(slot, sizeof(void*), old, &tmp);
    return ok;
}
inline bool callTo(uintptr_t at, uintptr_t target) {
    return mapped(at, 5) && read<uint8_t>(at) == 0xe8 &&
           uint32_t(at + 5 + read<uint32_t>(at + 1)) == uint32_t(target);
}
// These direct calls are installed only during early startup on the game thread.
inline bool redirect(uintptr_t at, uintptr_t expected, uintptr_t target) {
    if (!callTo(at, expected))
        return false;
    auto* operand = reinterpret_cast<void*>(at + 1);
    DWORD old, tmp;
    if (!VirtualProtect(operand, 4, PAGE_EXECUTE_READWRITE, &old))
        return false;
    bool ok = callTo(at, expected);
    if (ok) {
        uint32_t offset = uint32_t(target - at - 5);
        std::memcpy(operand, &offset, 4);
        FlushInstructionCache(GetCurrentProcess(), operand, 4);
    }
    VirtualProtect(operand, 4, old, &tmp);
    return ok;
}
} // namespace patch
