"""Offline ABI tests. Requires pefile, unicorn, a linker map and a local GTA SA 1.0 US PE.
Uses in-memory copies only. No Windows loader, mixer, hardware or game session.
"""

import re
import sys
import uuid
from configparser import ConfigParser
from pathlib import Path
from struct import pack, unpack

import pefile
from unicorn import UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_32, Uc
from unicorn.x86_const import (
    UC_X86_REG_CR4,
    UC_X86_REG_EAX,
    UC_X86_REG_ECX,
    UC_X86_REG_EIP,
    UC_X86_REG_ESP,
    UC_X86_REG_FPCW,
    UC_X86_REG_MXCSR,
)

plugin = pefile.PE(str(Path(__file__).resolve().parents[1] / "BitcrushAudio.SA.asi"))
assert plugin.FILE_HEADER.Machine == 0x14C
exports = {
    e.name: plugin.OPTIONAL_HEADER.ImageBase + e.address
    for e in plugin.DIRECTORY_ENTRY_EXPORT.symbols
}
assert set(exports) == {b"InitializeASI"}
assert {d.dll.lower() for d in plugin.DIRECTORY_ENTRY_IMPORT} <= {
    b"ole32.dll",
    b"kernel32.dll",
    b"msvcrt.dll",
    b"user32.dll",
}
mapping = Path(sys.argv[1]).read_text(errors="replace")


def symbol(label):
    return int(re.search(r"(0x[0-9a-f]+)\s+_?" + label + r"\s*$", mapping, re.MULTILINE)[1], 16)


assert symbol("InitializeASI") == exports[b"InitializeASI"]


def page(n):
    return (n + 4095) & ~4095


def test(filename, scenario="default"):
    ini = ConfigParser()
    ini.read(Path(__file__).resolve().parents[1] / "BitcrushAudio.SA.ini")
    settings = ini["PSXAudio"]
    if scenario in ("Mix", "LoopGuard", "Enabled"):
        settings[scenario] = "0"
    game = pefile.PE(filename, fast_load=True)
    u = Uc(UC_ARCH_X86, UC_MODE_32)
    u.reg_write(UC_X86_REG_CR4, 0x600)
    u.reg_write(UC_X86_REG_MXCSR, 0x1F80)
    u.reg_write(UC_X86_REG_FPCW, 0x37F)
    for pe in game, plugin:
        address = pe.OPTIONAL_HEADER.ImageBase
        u.mem_map(address, page(pe.OPTIONAL_HEADER.SizeOfImage))
        for section in pe.sections:
            data = section.get_data()
            if data:
                u.mem_write(address + section.VirtualAddress, data)
    scratch = 0x10000000
    u.mem_map(scratch, 0x200000)
    stack = scratch + 0x1F0000
    end = scratch + 0x180000

    def read(a):
        return unpack("<I", u.mem_read(a, 4))[0]

    def write(a, v):
        u.mem_write(a, pack("<I", v & 0xFFFFFFFF))

    def call(pc, *args, ecx=0, cdecl=False):
        sp = stack - 4 * (1 + len(args))
        u.mem_write(sp, pack("<" + "I" * (len(args) + 1), end, *args))
        u.reg_write(UC_X86_REG_ESP, sp)
        u.reg_write(UC_X86_REG_ECX, ecx)
        try:
            u.emu_start(pc, end, count=500000)
        except Exception:
            print("x86 fault", hex(pc), hex(u.reg_read(UC_X86_REG_EIP)))
            raise
        assert u.reg_read(UC_X86_REG_EIP) == end
        assert u.reg_read(UC_X86_REG_ESP) == stack - (len(args) * 4 if cdecl else 0), hex(pc)
        return u.reg_read(UC_X86_REG_EAX)

    def arg(k):
        return read(u.reg_read(UC_X86_REG_ESP) + k * 4)

    def result(v):
        u.reg_write(UC_X86_REG_EAX, v & 0xFFFFFFFF)

    def stub(n, fn):
        addr = scratch + len(callbacks) * 8
        callbacks[addr] = fn
        u.mem_write(addr, b"\xc2" + pack("<H", 4 * n))
        return addr

    def invoke(uc, addr, size, _):
        if addr not in callbacks:
            return
        ret = callbacks[addr]()
        if ret is not None:
            result(ret)

    callbacks = {}
    u.hook_add(UC_HOOK_CODE, invoke, begin=scratch, end=scratch + 0xFFFF)

    def target(site):
        assert u.mem_read(site, 1) == b"\xe8"
        return (site + 5 + read(site + 1)) & 0xFFFFFFFF

    def method(obj, k):
        return read(read(obj) + k * 4)

    def vt(obj, k, n, fn):
        write(read(obj) + k * 4, stub(n, fn))

    def out(slot, value):
        write(arg(slot), value)
        return 0

    def module_path():
        path = "C:\\mods\\BitcrushAudio.SA.asi"
        u.mem_write(arg(2), (path + "\0").encode("utf-16le"))
        return len(path)

    def query():
        base = arg(1) & ~4095
        image = 0x400000 if 0x400000 <= base < 0xD00000 else base
        u.mem_write(
            arg(2),
            pack(
                "<7I",
                image,
                image,
                0x20,
                0x900000 if image == 0x400000 else 4096,
                0x1000,
                0x20,
                0x1000000,
            ),
        )
        return 28

    def text(ptr):
        size = 0
        while read(ptr + size) & 0xFFFF:
            size += 2
        return bytes(u.mem_read(ptr, size)).decode("utf-16le")

    def profile():
        assert text(arg(1)) == "PSXAudio"
        assert text(arg(6)) == r"C:\mods\BitcrushAudio.SA.ini"
        if scenario == "missing":
            return 0
        value = settings[text(arg(2))]
        assert len(value) < arg(5)
        u.mem_write(arg(4), (value + "\0").encode("utf-16le"))
        return len(value)

    decimal = scratch + 0x80000

    def number():
        value = text(arg(1))
        write(arg(2), arg(1) + 2 * len(value))
        u.mem_write(decimal, pack("<d", float(value)))

    def compare():
        a, b, n = arg(1), arg(2), arg(3)
        return int(u.mem_read(a, n) != u.mem_read(b, n))

    def wcsrchr():
        a = arg(1)
        last = 0
        while read(a) & 65535:
            if read(a) & 65535 == arg(2):
                last = a
            a += 2
        return last

    enum, device, endpoint, client, renderer, ds = [scratch + 0x20000 + i * 512 for i in range(6)]
    for obj in [enum, device, endpoint, client, renderer, ds]:
        write(obj, obj + 16)
    outp = scratch + 0x40000
    pcm = outp + 4096
    refs = {client: 0, renderer: 0, ds: 0}

    def ref(step):
        o = arg(1)
        refs[o] += step
        assert refs[o] >= 0
        return refs[o]

    def give(o, slot):
        if o in refs:
            refs[o] += 1
        return out(slot, o)

    def alloc():
        nonlocal allocated
        assert not allocated and arg(3) < 4096
        allocated = True
        return scratch + 0x60000

    def free():
        nonlocal allocated
        assert allocated and arg(3) == scratch + 0x60000
        allocated = False
        return 1

    allocated = False
    now = 100
    thread = 7
    locked = 0

    def enter():
        nonlocal locked
        assert not locked
        locked = arg(1)
        return 1

    def leave():
        nonlocal locked
        assert locked and locked == arg(1)
        locked = 0
        return 0

    def protect():
        if scenario == "rollback" and arg(1) == 0x85F410:
            return 0
        return out(4, 0x20) or 1

    api = {
        "DeleteCriticalSection": (1, lambda: 0),
        "GetModuleHandleW": (1, lambda: 0x400000),
        "GetModuleFileNameW": (3, module_path),
        "GetModuleHandleExW": (3, lambda: 1),
        "GetLastError": (0, lambda: 0),
        "SetLastError": (1, lambda: 0),
        "GetPrivateProfileStringW": (6, profile),
        "_wcstod_l": (0, number),
        "InitializeCriticalSectionEx": (3, lambda: 1),
        "TryEnterCriticalSection": (1, enter),
        "EnterCriticalSection": (1, enter),
        "LeaveCriticalSection": (1, leave),
        "GetCurrentThreadId": (0, lambda: thread),
        "GetCurrentProcess": (0, lambda: 1),
        "GetCurrentProcessId": (0, lambda: 123),
        "DisableThreadLibraryCalls": (1, lambda: 1),
        "GetTickCount": (0, lambda: now),
        "VirtualQuery": (3, query),
        "VirtualProtect": (4, protect),
        "FlushInstructionCache": (3, lambda: 1),
        "CreateEventW": (4, lambda: 8),
        "CloseHandle": (1, lambda: 1),
        "wcsrchr": (0, wcsrchr),
        "memcmp": (0, compare),
        "wsprintfW": (0, lambda: 0),
        "CoInitializeEx": (2, lambda: 0),
        "CoUninitialize": (0, lambda: 0),
        "CoCreateInstance": (5, lambda: give(enum, 5)),
        "GetProcessHeap": (0, lambda: 3),
        "HeapAlloc": (3, alloc),
        "HeapFree": (3, free),
        "AcquireSRWLockExclusive": (1, lambda: 0),
        "ReleaseSRWLockExclusive": (1, lambda: 0),
    }
    for descriptor in plugin.DIRECTORY_ENTRY_IMPORT:
        for i in descriptor.imports:
            name = i.name.decode()

            def unknown(name=name):
                raise RuntimeError("unmocked " + name)

            addr = stub(*api.get(name, (0, unknown)))
            if name == "_wcstod_l":
                # x86 cdecl double return, FLD qword [decimal]; RET.
                u.mem_write(addr, b"\xdd\x05" + pack("<I", decimal) + b"\xc3")
            write(i.address, addr)
    for obj in (enum, endpoint, device):
        vt(obj, 2, 1, lambda: 0)
    for obj in (client, renderer, ds):
        vt(obj, 1, 1, lambda: ref(1))
        vt(obj, 2, 1, lambda: ref(-1))
    vt(enum, 4, 4, lambda: give(device, 4))
    vt(device, 3, 5, lambda: give(client, 5))
    vt(device, 0, 3, lambda: give(endpoint, 3))
    flow = 0
    vt(endpoint, 3, 2, lambda: out(2, flow))
    vt(client, 0, 3, lambda: give(client, 3))
    vt(client, 3, 9, lambda: 0)
    vt(client, 14, 3, lambda: give(renderer, 3))
    vt(client, 12, 1, lambda: 0)
    vt(client, 20, 5, lambda: 0)
    vt(renderer, 3, 3, lambda: out(3, pcm) if arg(2) else 0)
    releaseHr = 0
    vt(renderer, 4, 3, lambda: releaseHr)
    channel = scratch + 0x70000
    hardware = 0xB5F8B8
    stopSlot = 0x85F3E8
    assert read(stopSlot) == 0x4F0FB0
    assert target(0x4D8749) == 0x4F0C40 and target(0x4F0AB8) == 0x4D9870
    activate = method(device, 3)
    if scenario == "conflict":
        write(stopSlot, 0x12345678)
    if scenario == "fallback":
        write(0x74873A, 0x2000)
    if scenario == "queue_conflict":
        write(0x4F2196, 0x5000)
    if scenario == "replacement":
        write(0x4D874A, 0x3000)
    assert call(symbol("DllMain@12"), plugin.OPTIONAL_HEADER.ImageBase, 1, 0) == 1
    if scenario == "fallback":
        assert target(0x74872D) != 0x7468E0 and read(0x74873A) == 0x2000
        u.mem_write(0x7468E0, b"\x31\xc0\xc3")  # single-instance check succeeded
        assert call(target(0x74872D)) == 0
        assert target(0x74872D) == 0x7468E0 and read(0x74873A) == 0x2000
    else:
        assert target(0x748739) != 0x619B60 and target(0x74872D) == 0x7468E0
        if scenario == "default":
            call(exports[b"InitializeASI"])
        u.mem_write(0x619B60, b"\xb8\x7a\x00\x00\x00\xc3")
        assert call(target(0x748739), 24, 0, cdecl=True) == 122
        assert target(0x748739) == 0x619B60
    if scenario in ("Mix", "Enabled", "LoopGuard"):
        assert target(0x4EEEA8) == 0x4EED10 and read(0x85F410) == 0x4F2060
        assert read(stopSlot) == 0x4F0FB0 and target(0x4F0AB8) == 0x4D9870
        assert (method(device, 3) != activate) == (scenario == "LoopGuard")
        print("PASS:", scenario + "=0")
        return
    assert method(device, 3) != activate
    if scenario == "conflict":
        assert (
            read(stopSlot) == 0x12345678
            and target(0x4F0AB8) == 0x4D9870
            and target(0x507D8E) == 0x4D97A0
        )
        print("PASS: changed channel vtable left intact, WASAPI still installed")
        return
    assert read(stopSlot) != 0x4F0FB0
    if scenario == "rollback":
        assert read(0x85F3EC) == 0x4D7D00 and read(0x85F410) == 0x4F2060
        assert target(0x4EEEA8) == 0x4EED10 and target(0x4F0FD2) == 0x4EEAA0
        print("PASS: rollback after failed vtable write")
        return
    if scenario == "queue_conflict":
        assert target(0x4EEEA8) == 0x4EED10 and read(0x85F410) == 0x4F2060
        assert target(0x4D7D3C) == 0x4EEAA0 and read(0x4F2196) == 0x5000
        print("PASS: partial fade interception refused")
        return
    assert read(0x85F410) != 0x4F2060 and read(0x85F3EC) != 0x4D7D00
    if scenario in ("replacement", "fallback", "missing"):
        if scenario == "replacement":
            assert read(0x4D874A) == 0x3000
        print("PASS:", scenario)
        return

    # Keep the original stop, queue, scaling and worker functions for the scheduling tests.
    def replace_method(pc, fn):
        def forward(uc, a, n, _):
            uc.reg_write(UC_X86_REG_EIP, fn)

        u.hook_add(UC_HOOK_CODE, forward, begin=pc, end=pc)

    for pc in (0x4D9870, 0x4D97A0):
        replace_method(pc, stub(0, lambda: 0))

    replace_method(0x4F0C91, 0x4F0DF8)  # stop after old buffer release, before DS creation
    write(hardware + 0x8E, 2)
    write(hardware + 0x90, 2)
    write(hardware + 0xE64, 0)
    write(hardware + 0xE68, channel)
    write(channel, 0x85F3CC)

    def setup(status):
        nonlocal playing
        refs[ds] = 2  # game and second holder
        playing = 5
        write(channel + 8, ds)
        write(channel + 12, 0)
        write(channel + 0x44, 1)
        write(channel + 0x5C, status)

    def stop():
        nonlocal playing
        playing = 0
        return 0

    playing = 0
    # Execute the actual queue, worker, pause and resume routines. The fake clock
    # jumps directly to the end of each fade, avoiding the game's pow() library.
    queue = 0xB608D0
    replace_method(0x4D9E80, stub(0, lambda: now))
    volume = -1200

    def set_volume():
        nonlocal volume
        volume = arg(2)
        return 0

    def play():
        nonlocal playing
        playing = 5 if arg(4) else 1
        return 0

    vt(ds, 4, 3, lambda: out(2, cursor))
    vt(ds, 6, 2, lambda: out(2, volume))
    vt(ds, 12, 4, play)
    vt(ds, 15, 2, set_volume)
    vt(ds, 17, 2, lambda: 0)
    vt(ds, 9, 2, lambda: out(2, playing))
    vt(ds, 18, 1, stop)
    worker = target(0x4EEEA8)
    # Stop the worker after it decides the old volume fade needs no Stop,
    # just before releasing that slot. Simulate the other thread on a new stack.
    for guarded in (False, True):
        u.mem_write(queue, bytes(0x81C))
        write(queue + 0x808, 0x101)
        write(queue + 0x818, 48)
        write(queue + 0x810, now)
        setup(5)
        volume = -1200
        request = target(0x4F0FD2) if guarded else 0x4EEAA0
        work = worker if guarded else 0x4EED10
        assert call(request, ds, 0xC0400000, 0xFFFFFFFE, 0, ecx=queue) & 255
        now += 50
        sp = stack - 4
        write(sp, end)
        u.reg_write(UC_X86_REG_ESP, sp)
        u.reg_write(UC_X86_REG_ECX, queue)
        pause = u.hook_add(UC_HOOK_CODE, lambda uc, *_: uc.emu_stop(), begin=0x4EEDDC, end=0x4EEDDC)
        u.ctl_flush_tb()
        u.emu_start(work, end, count=50000)
        u.hook_del(pause)
        u.ctl_flush_tb()
        assert u.reg_read(UC_X86_REG_EIP) == 0x4EEDDC
        assert bool(locked) == guarded
        state = u.context_save()
        stack -= 0x10000

        def issue_stop(request=request):
            assert call(request, ds, 0xC2C80000, 0xFFFFFFFF, 1, ecx=queue) & 255

        if not locked:
            issue_stop()
            assert read(queue + 0x1C) & 255
        stack += 0x10000
        u.context_restore(state)
        u.emu_start(0x4EEDDC, end, count=50000)
        assert u.reg_read(UC_X86_REG_EIP) == end and not locked
        if guarded:
            issue_stop()
        now += 50
        call(work, ecx=queue)
        assert refs[ds] == 2 and playing == (0 if guarded else 5)
    print("PASS: lost stop on overlapping fade completion reproduced; serialized stop survives")
    # Real queue pressure from 48 distinct sources, then a 49th stop must
    # immediately fall back to the original direct Stop.
    u.mem_write(queue, bytes(0x81C))
    write(queue + 0x808, 0x101)
    write(queue + 0x818, 48)
    write(queue + 0x810, now)
    setup(5)
    volume = -1200
    buffers = [scratch + 0x110000 + 8 * i for i in range(48)]
    for b in buffers:
        write(b, read(ds))
        refs[b] = 1
        assert call(target(0x4D7CBA), b, 0xC0400000, 0xFFFFFFFE, 0, ecx=queue) & 255
    call(0x4F0FB0, ecx=channel)
    assert not playing and refs[ds] == 1
    now += 40
    call(worker, ecx=queue)
    assert all(refs[b] == 1 for b in buffers)
    print("PASS: 48 occupied fade slots and 49th direct stop")
    for radio, cursor in ((False, 0), (False, 128), (True, 128)):
        for guarded in (False, True):
            for slots in (1, 48):
                u.mem_write(queue, bytes(0x81C))
                write(queue + 0x808, 0x101)
                write(queue + 0x818, slots)
                write(queue + 0x810, now)
                write(channel, 0x85F3F0 if radio else 0x85F3CC)
                write(channel + 0x38, 0)
                write(channel + 0x60074, -1)
                write(channel + 0x34, 0xC1400000)
                write(channel + 0x40, 22050)
                write(channel + 0x3C, 22050)
                setup(0 if guarded and slots == 1 else 5)
                volume = -1200
                scale = method(channel, 8) if guarded else (0x4F2060 if radio else 0x4D7D00)
                call(scale, 0, ecx=channel)
                assert read(queue + 0x20) == 1 and refs[ds] == 3
                volume = -8000
                call(scale, 0x3F800000, ecx=channel)
                now += 45
                call(worker, ecx=queue)
                assert refs[ds] == 2
                assert playing == (5 if guarded else 0), (radio, cursor, guarded, slots, playing)
                if guarded:
                    assert (volume & 0xFFFFFFFF) == (-1200 & 0xFFFFFFFF), (
                        radio,
                        cursor,
                        slots,
                        volume,
                    )
        # Hold the worker back for 64 consecutive pause/resume transitions.
        for _ in range(64):
            call(scale, 0, ecx=channel)
            call(scale, 0x3F800000, ecx=channel)
        now += 50
        call(worker, ecx=queue)
        assert playing == 5 and refs[ds] == 2 and volume & 0xFFFFFFFF == (-1200 & 0xFFFFFFFF)
        if radio:
            decoder = scratch + 0x150000
            write(decoder, decoder + 32)
            vt(decoder, 5, 0, lambda: 22050)
            write(channel + 0x6006C, decoder)
            call(scale, 0, ecx=channel)
            call(method(channel, 5), 0, 0, 0x3F800000, ecx=channel)
            now += 50
            call(worker, ecx=queue)
            assert playing == 5 and refs[ds] == 2
            write(channel + 0x6006C, 0)
        print("PASS: delayed stop reproduced and prevented", "radio" if radio else "SFX", cursor)
    write(channel, 0x85F3CC)

    def fade():
        assert arg(1) == ds and arg(4) == 1
        return 1

    replace_method(0x4EEAA0, stub(4, fade))
    tick = target(0x4F0AB8)
    call(tick, ecx=hardware)
    # Slot lost during reprioritization, then reused. Neither a valid voice
    # nor a paused one may be interrupted by the periodic check.
    manager = 0xB62CB0
    voices = scratch + 0x100000
    write(manager, 0x10001)
    write(manager + 0x87F4, voices)
    write(hardware + 0x90, 0x10001)
    write(channel + 0x38, 0x10000)
    write(manager + 0x5C, 1)

    def audit():
        nonlocal now
        now += 105
        call(tick, ecx=hardware)

    setup(0)
    for voice in (-1, 0, 0, -1):
        write(voices, voice)
        audit()
        assert playing == 5
    write(channel + 0x38, 0x10001)
    audit()
    audit()
    assert playing == 5
    write(channel + 0x38, 0x10000)
    audit()
    assert playing == 5
    audit()
    assert not playing and not read(channel + 8) and refs[ds] == 1
    write(voices, 0)
    setup(0)
    audit()
    audit()
    assert playing == 5
    write(manager + 0x5C, 0)
    audit()
    audit()
    assert not playing
    write(manager, 0)
    write(hardware + 0x90, 2)
    print("PASS: orphan cleanup, assigned voice, quick reuse and paused channel")
    # Reproduce stale playing status on the unmodified routine, then use the real virtual dispatch.
    setup(0)
    call(0x4F0FB0, ecx=channel)
    assert playing == 5 and refs[ds] == 1 and read(channel + 8) == 0
    thread = 11
    setup(0)
    call(0x4D88E0, 0, 1, ecx=hardware)
    assert playing == 5 and refs[ds] == 1
    thread = 7
    setup(0)
    write(channel + 0x44, 0)
    call(0x4D88E0, 0, 1, ecx=hardware)
    assert playing == 5 and refs[ds] == 1
    setup(0)
    call(0x4D88E0, 0, 1, ecx=hardware)
    assert playing == 0 and refs[ds] == 1 and read(channel + 8) == 0
    setup(5)
    call(0x4D88E0, 0, 1, ecx=hardware)
    assert playing == 5 and refs[ds] == 2 and read(channel + 8) == 0
    now += 40
    call(tick, ecx=hardware)
    assert playing == 5
    now += 90
    call(tick, ecx=hardware)
    assert playing == 0 and refs[ds] == 1
    setup(5)
    assign = target(0x4D8749)
    call(assign, pcm, 0, 5, 6, 0xFFFFFFFF, 22050, ecx=channel)
    assert playing == 5 and refs[ds] == 2
    call(assign, pcm, 2048, 5, 6, 0xFFFFFFFF, 22050, ecx=channel)
    assert playing == 0 and refs[ds] == 1 and not read(channel + 8)
    setup(5)
    call(0x4D88E0, 0, 1, ecx=hardware)
    write(channel + 8, ds)
    now += 100
    call(tick, ecx=hardware)
    assert playing == 5 and refs[ds] == 1
    setup(5)
    call(0x4D88E0, 0, 1, ecx=hardware)
    call(target(0x507D8E), ecx=hardware)
    assert refs[ds] == 1
    print(
        "PASS:",
        Path(filename).name,
        "original stale-status loop reproduced, guarded stop, retirement, rebind, swap, shutdown",
    )
    # WASAPI ABI: client, extended client, capture and unsupported paths.
    iid = outp + 16
    service = outp + 32
    fmt = outp + 64
    u.mem_write(iid, uuid.UUID("1cb9ad4c-dbfa-4c32-b178-c2f568a703b2").bytes_le)
    u.mem_write(service, uuid.UUID("f294acfc-3146-4483-a7bf-addca7c260e2").bytes_le)

    def com(obj, slot, *args):
        return call(method(obj, slot), obj, *args)

    def open_client():
        assert com(device, 3, iid, 1, 0, outp) == 0
        return read(outp)

    flow = 1
    assert open_client() == client
    com(client, 2)
    flow = 0
    for flags, tag, shared in [(0x20000, 3, False), (0, 17, False), (0, 3, False), (0, 3, True)]:
        guid = (
            "7ed4ee07-8e67-4cd4-8c1a-2b7a5987ad42"
            if shared
            else "1cb9ad4c-dbfa-4c32-b178-c2f568a703b2"
        )
        u.mem_write(iid, uuid.UUID(guid).bytes_le)
        obj = open_client()
        assert obj != client
        u.mem_write(fmt, pack("<HHIIHHH", tag, 2, 48000, 384000, 8, 32, 0))
        if shared:
            assert com(obj, 20, flags, 480, fmt, 0) == 0
        else:
            assert com(obj, 3, 0, flags, 0, 0, 0, 0, fmt, 0) == 0
        assert com(obj, 14, service, outp) == 0
        sink = read(outp)
        if flags or tag != 3:
            assert sink == renderer
        else:
            assert sink != renderer
            assert com(obj, 14, service, outp) == 0 and read(outp) == sink
            com(sink, 2)
            assert refs[renderer] == 1
            u.mem_write(pcm, pack("<16f", *([0.5, -0.5] * 8)))
            assert com(sink, 3, 8, outp) == 0 and read(outp) == pcm
            releaseHr = 0x88890009
            assert com(sink, 4, 8, 0) == releaseHr
            after = u.mem_read(pcm, 64)
            data = unpack("<16f", after)
            assert 0 < data[0] < 0.5 and data[1] == -data[0] and data[2] == data[0], data
            releaseHr = 0
            assert com(sink, 4, 8, 0) == 0 and u.mem_read(pcm, 64) == after
            assert com(sink, 3, 8, outp) == 0
            assert com(sink, 4, 8, 2) == 0 and u.mem_read(pcm, 64) == after
            assert com(obj, 12) == 0
            u.mem_write(pcm, bytes(64))
            com(sink, 3, 8, outp)
            com(sink, 4, 8, 0)
            assert u.mem_read(pcm, 64) == bytes(64)
        if shared:
            com(obj, 2)
            com(sink, 2)
        else:
            com(sink, 2)
            com(obj, 2)
        assert not allocated and not refs[renderer] and not refs[client]
    print(
        "PASS: x86 WASAPI proxy chain, COM references, capture, loopback, repeated service, retry, silence and reset"
    )


for filename in sys.argv[2:]:
    test(filename)
for scenario in (
    "rollback",
    "queue_conflict",
    "fallback",
    "conflict",
    "replacement",
    "missing",
    "Enabled",
    "Mix",
    "LoopGuard",
):
    test(sys.argv[2], scenario)
