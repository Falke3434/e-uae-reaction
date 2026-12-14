#!/usr/bin/env python3
# ================================================================
# test_uaesnd.py  -  runs the AHI driver uaesnd.audio (68k) against the
# UAESND board of E-UAE (src/sndboard.c + the stream mixer of audio.c)
#
#     python3 tools/uaesndtest/test_uaesnd.py <configured E-UAE Linux tree>/src
#
# Needs: gcc, python3 with the module "unicorn" (pip install unicorn) and a
# copy of this source tree configured for Linux (configure.autoconf-2.71
# --with-sdl ...; only its sysconfig.h and the machdep/osdep links are
# used). The 68k side runs in unicorn as a 68020; exec.library,
# utility.library and expansion.library are small Python stand-ins.
#
# Checked: library init (RomTag, finds the board), AllocAudio, LoadSound,
# Start, SetVol/SetFreq/SetSound (16 bit mono and stereo, 8 bit), the
# samples that reach the output (values and pitch), the PlayerFunc timer,
# SoundFunc on sample start/loop, Stop, FreeAudio, Expunge.
# ================================================================

import ctypes
import os
import re
import struct
import subprocess
import sys
import tempfile

from unicorn import Uc, UC_ARCH_M68K, UC_MODE_BIG_ENDIAN, UC_HOOK_CODE, UcError
from unicorn.m68k_const import *

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
DRIVER = os.path.join(ROOT, "amiga", "ahi", "Devs", "AHI", "uaesnd.audio")

RAMSIZE = 16 << 20
BOARD = 0xE90000
EXECBASE = 0x10000
UTILBASE = 0x12000
EXPBASE = 0x14000
STUBS = 0x8000          # one rts per stand-in function
CODE = 0x40000
HEAP = 0x100000
STACK_TOP = 0x0F0000
STOP = 0x7000           # return address of calls from Python
CYCLE_UNIT = 512
PAL_CLOCK = 227 * 312 * 50

failures = []


def check(cond, msg):
    print(("ok    " if cond else "FAIL  ") + msg)
    if not cond:
        failures.append(msg)


# ---------------------------------------------------------------- build

def build_harness(linuxsrc, tmp):
    with open(os.path.join(ROOT, "src", "audio.c")) as f:
        audio = f.read()
    a = audio.index("/*\n * v21: extra sound streams")
    b = audio.index("/* This computes the 1st order low-pass filter term b0.")
    with open(os.path.join(tmp, "streams.inc"), "w") as f:
        f.write(audio[a:b])
    so = os.path.join(tmp, "harness.so")
    flags = ["-fPIC", "-O1", "-DHAVE_CONFIG_H", "-DAUTOCONFIG", "-DREGPARAM=",
             "-Wall", "-Wno-unused", "-Wno-format", "-W", "-Wmissing-prototypes", "-Wstrict-prototypes",
             "-I", tmp, "-I", os.path.join(ROOT, "src", "include"), "-I", linuxsrc,
             "-I", os.path.join(ROOT, "src")]
    out = ""
    objs = []
    for src in (os.path.join(HERE, "harness.c"), os.path.join(ROOT, "src", "sndboard.c")):
        obj = os.path.join(tmp, os.path.basename(src) + ".o")
        r = subprocess.run(["gcc", "-c"] + flags + [src, "-o", obj],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        out += r.stdout
        if r.returncode:
            sys.stderr.write(r.stdout)
            sys.exit("harness build failed")
        objs.append(obj)
    r = subprocess.run(["gcc", "-shared"] + objs + ["-o", so], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout)
        sys.exit("harness link failed")
    warn = [l for l in out.splitlines()
            if ("sndboard.c" in l or "streams.inc" in l) and ("warning" in l or "error" in l)]
    check(not warn, "sndboard.c and the stream code compile without warnings")
    for l in warn:
        print("      " + l)
    return ctypes.CDLL(so)


# ---------------------------------------------------------------- hunk loader

def load_hunk(path, base):
    data = open(path, "rb").read()
    w = lambda o: struct.unpack_from(">I", data, o)[0]
    assert w(0) == 0x3F3 and w(4) == 0 and w(8) == 1
    pos = 24
    assert w(pos) == 0x3E9
    n = w(pos + 4)
    code = bytearray(data[pos + 8:pos + 8 + n * 4])
    pos += 8 + n * 4
    nrel = 0
    while True:
        t = w(pos)
        if t == 0x3F2:
            break
        assert t == 0x3EC
        pos += 4
        while True:
            cnt = w(pos)
            pos += 4
            if cnt == 0:
                break
            assert w(pos) == 0
            pos += 4
            for i in range(cnt):
                off = w(pos)
                pos += 4
                v = struct.unpack_from(">I", code, off)[0]
                struct.pack_into(">I", code, off, v + base)
                nrel += 1
    return bytes(code), nrel


# ---------------------------------------------------------------- 68k machine

class Machine:
    def __init__(self, lib):
        self.lib = lib
        self.ram = (ctypes.c_uint8 * RAMSIZE).in_dll(lib, "test_ram")
        self.uc = Uc(UC_ARCH_M68K, UC_MODE_BIG_ENDIAN)
        self.uc.ctl_set_cpu_model(UC_CPU_M68K_M68020)
        self.uc.mem_map_ptr(0, 0xE00000, 7, ctypes.addressof(self.ram))   # board at $E90000
        self.uc.mmio_map(BOARD, 0x10000, self.mmio_read, None, self.mmio_write, None)
        self.heap = HEAP
        self.allocs = {}
        self.funcs = {}
        self.calls = []
        self.intservers = []
        self.next_stub = STUBS
        self.uc.hook_add(UC_HOOK_CODE, self.on_stub, begin=STUBS, end=STUBS + 0x1000)
        self.w32(4, EXECBASE)
        self.w16(EXECBASE + 20, 40)        # exec V40
        self.make_lib(EXECBASE, {
            -132: ("Forbid", lambda: None),
            -138: ("Permit", lambda: None),
            -198: ("AllocMem", self.AllocMem),
            -210: ("FreeMem", self.FreeMem),
            -252: ("Remove", lambda: None),
            -168: ("AddIntServer", self.AddIntServer),
            -174: ("RemIntServer", self.RemIntServer),
            -414: ("CloseLibrary", lambda: None),
            -552: ("OpenLibrary", self.OpenLibrary),
        })
        self.make_lib(UTILBASE, {
            -36: ("GetTagData", self.GetTagData),
        })
        self.make_lib(EXPBASE, {
            -72: ("FindConfigDev", self.FindConfigDev),
        })
        self.w16(STOP, 0x4E71)             # nop (emu_start stops here)
        self.configdev = self.alloc(68)
        self.w32(self.configdev + 32, BOARD)

    # memory
    def w8(self, a, v): self.ram[a] = v & 0xff
    def w16(self, a, v): self.uc.mem_write(a, struct.pack(">H", v & 0xffff))
    def w32(self, a, v): self.uc.mem_write(a, struct.pack(">I", v & 0xffffffff))
    def r8(self, a): return self.ram[a]
    def r16(self, a): return struct.unpack(">H", self.uc.mem_read(a, 2))[0]
    def r32(self, a): return struct.unpack(">I", self.uc.mem_read(a, 4))[0]
    def s16(self, a): return struct.unpack(">h", self.uc.mem_read(a, 2))[0]

    def alloc(self, size):
        a = (self.heap + 7) & ~7
        self.heap = a + size
        self.uc.mem_write(a, bytes(size))
        return a

    def string(self, s):
        a = self.alloc(len(s) + 1)
        self.uc.mem_write(a, s.encode() + b"\0")
        return a

    def cstr(self, a):
        out = b""
        while self.ram[a]:
            out += bytes([self.ram[a]])
            a += 1
        return out.decode()

    # board
    def mmio_read(self, uc, off, size, user):
        return self.lib.test_get(BOARD + off, size)

    def mmio_write(self, uc, off, size, value, user):
        self.lib.test_put(BOARD + off, size, value)

    # stand-in libraries: JMP to an rts, the code hook runs the function
    def make_lib(self, base, funcs):
        for lvo, (name, fn) in funcs.items():
            stub = self.next_stub
            self.next_stub += 2
            self.w16(stub, 0x4E75)
            self.w16(base + lvo, 0x4EF9)
            self.w32(base + lvo + 2, stub)
            self.funcs[stub] = (name, fn)

    def stub_func(self, fn):
        stub = self.next_stub
        self.next_stub += 2
        self.w16(stub, 0x4E75)
        self.funcs[stub] = (fn.__name__, fn)
        return stub

    def on_stub(self, uc, addr, size, user):
        if addr in self.funcs:
            name, fn = self.funcs[addr]
            self.calls.append(name)
            fn()

    def reg(self, r): return self.uc.reg_read(r) & 0xffffffff
    def setreg(self, r, v): self.uc.reg_write(r, v & 0xffffffff)

    def AllocMem(self):
        size, flags = self.reg(UC_M68K_REG_D0), self.reg(UC_M68K_REG_D1)
        a = self.alloc(size)
        self.allocs[a] = size
        self.setreg(UC_M68K_REG_D0, a)

    def FreeMem(self):
        a, size = self.reg(UC_M68K_REG_A1), self.reg(UC_M68K_REG_D0)
        if a not in self.allocs or self.allocs[a] != size:
            failures.append("FreeMem(%x, %d) does not match an allocation" % (a, size))
            print("FAIL  FreeMem(%x, %d) does not match an allocation" % (a, size))
        else:
            del self.allocs[a]

    def AddIntServer(self):
        self.intservers.append((self.reg(UC_M68K_REG_D0), self.reg(UC_M68K_REG_A1)))

    def RemIntServer(self):
        n, i = self.reg(UC_M68K_REG_D0), self.reg(UC_M68K_REG_A1)
        self.intservers.remove((n, i))

    def OpenLibrary(self):
        name = self.cstr(self.reg(UC_M68K_REG_A1))
        self.setreg(UC_M68K_REG_D0, {"utility.library": UTILBASE,
                                     "expansion.library": EXPBASE}.get(name, 0))

    def GetTagData(self):
        tag, default, tl = self.reg(UC_M68K_REG_D0), self.reg(UC_M68K_REG_D1), self.reg(UC_M68K_REG_A0)
        v = default
        while tl:
            t = self.r32(tl)
            if t == 0:
                break
            if t == tag:
                v = self.r32(tl + 4)
                break
            tl += 8
        self.setreg(UC_M68K_REG_D0, v)

    def FindConfigDev(self):
        man, prod = self.reg(UC_M68K_REG_D0) & 0xffffffff, self.reg(UC_M68K_REG_D1)
        ok = self.lib.test_board_enabled() and (man & 0xffff) == 6502 and prod == 2
        self.setreg(UC_M68K_REG_D0, self.configdev if ok else 0)

    # calls into 68k code
    def call(self, addr, regs):
        sp = STACK_TOP - 4
        self.w32(sp, STOP)
        self.setreg(UC_M68K_REG_A7, sp)
        for r, v in regs.items():
            self.setreg(r, v)
        self.uc.emu_start(addr, STOP, count=2000000)
        if self.reg(UC_M68K_REG_A7) != STACK_TOP:
            failures.append("stack not balanced after call %x" % addr)
            print("FAIL  stack not balanced after call %x" % addr)
        return self.reg(UC_M68K_REG_D0)

    def libcall(self, base, lvo, regs):
        regs = dict(regs)
        regs[UC_M68K_REG_A6] = base
        return self.call(base + lvo, regs)


# ---------------------------------------------------------------- AHI constants

AHI_TagBase = 0x80000000
AHIST_SAMPLE = 0
AHIST_M8S, AHIST_M16S, AHIST_S16S = 0, 1, 3
AHISF_KNOWSTEREO, AHISF_KNOWHIFI, AHISF_KNOWMULTICHANNEL, AHISF_ERROR = 8, 16, 128, 1
AHISF_PLAY = 1
AHISF_IMM = 1
AHIE_OK = 0

# struct AHIAudioCtrlDrv (ahi_sub.i): AHIAudioCtrl (ahiac_UserData) 4 bytes
AC_FLAGS, AC_SOUNDFUNC, AC_PLAYERFUNC, AC_PLAYERFREQ = 4, 8, 12, 16
AC_MIXFREQ, AC_CHANNELS, AC_SOUNDS, AC_DRIVERDATA = 28, 32, 34, 36
AC_SIZE = 200

LVO = dict(AllocAudio=-30, FreeAudio=-36, Disable=-42, Enable=-48, Start=-54, Update=-60,
           Stop=-66, SetVol=-72, SetFreq=-78, SetSound=-84, SetEffect=-90, LoadSound=-96,
           UnloadSound=-102, GetAttr=-108, HardwareControl=-114)


def init_library(m, code_base, code):
    m.uc.mem_write(code_base, code)
    # RomTag
    rt = None
    for o in range(0, len(code) - 26, 2):
        if code[o:o + 2] == b"\x4a\xfc" and struct.unpack_from(">I", code, o + 2)[0] == code_base + o:
            rt = code_base + o
            break
    check(rt is not None, "RomTag found")
    flags, version, ntype = m.r8(rt + 10), m.r8(rt + 11), m.r8(rt + 12)
    name = m.cstr(m.r32(rt + 14))
    check(flags & 0x80 and ntype == 9 and name == "uaesnd.audio",
          "RomTag: RTF_AUTOINIT library '%s' version %d" % (name, version))
    init = m.r32(rt + 22)
    possize, functable, datatable, initfunc = (m.r32(init), m.r32(init + 4), m.r32(init + 8), m.r32(init + 12))
    funcs = []
    a = functable
    while m.r32(a) != 0xFFFFFFFF:
        funcs.append(m.r32(a))
        a += 4
    check(len(funcs) == 4 + 15, "function table: %d vectors" % len(funcs))
    negsize = len(funcs) * 6
    mem = m.alloc(negsize + possize)
    m.allocs[mem] = negsize + possize      # Expunge frees it
    base = mem + negsize
    for i, f in enumerate(funcs):
        m.w16(base - 6 * (i + 1), 0x4EF9)
        m.w32(base - 6 * (i + 1) + 2, f)
    m.w16(base + 16, negsize)
    m.w16(base + 18, possize)
    # InitStruct
    a = datatable
    while True:
        cmd = m.r8(a)
        if cmd == 0:
            break
        off = m.r16(a + 2)
        if cmd == 0xE0:
            m.w8(base + off, m.r8(a + 4)); a += 6
        elif cmd == 0xD0:
            m.w16(base + off, m.r16(a + 4)); a += 6
        elif cmd == 0xC0:
            m.w32(base + off, m.r32(a + 4)); a += 8
        else:
            raise Exception("InitStruct command %02x" % cmd)
    r = m.call(initfunc, {UC_M68K_REG_D0: base, UC_M68K_REG_A0: 0, UC_M68K_REG_A6: EXECBASE})
    return r, base


def run_audio(m, lib, seconds, outbuf):
    """runs the board for some time; interrupts at line granularity"""
    sample_evtime = PAL_CLOCK * CYCLE_UNIT // 44100
    total = int(PAL_CLOCK * seconds)
    out = []
    buf = (ctypes.c_short * 8192)()
    done = 0
    line = 227
    while done < total:
        n = lib.test_run(ctypes.c_ulong(line * CYCLE_UNIT), ctypes.c_ulong(sample_evtime), buf, 4096)
        out.extend(buf[i] for i in range(n * 2))
        done += line
        while lib.test_take_irq6():
            for num, intr in list(m.intservers):
                m.call(m.r32(intr + 18), {UC_M68K_REG_A1: m.r32(intr + 14), UC_M68K_REG_A6: EXECBASE})
    outbuf.extend(out)


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: test_uaesnd.py <configured Linux tree>/src")
    with tempfile.TemporaryDirectory() as tmp:
        lib = build_harness(sys.argv[1], tmp)
        lib.test_get.restype = ctypes.c_uint32
        lib.test_get.argtypes = [ctypes.c_uint32, ctypes.c_int]
        lib.test_put.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
        lib.test_run.argtypes = [ctypes.c_ulong, ctypes.c_ulong, ctypes.POINTER(ctypes.c_short), ctypes.c_int]
        lib.test_init()
        lib.test_board_map(BOARD)

        m = Machine(lib)
        code, nrel = load_hunk(DRIVER, CODE)
        check(nrel > 0, "hunk file: code hunk with %d relocations" % nrel)

        # board identification registers
        check(m.r32(BOARD + 0x8c) >> 24 == 8 and (m.r32(BOARD + 0x8c) >> 8) & 0xff == 8,
              "board: 8 channels, 8 streams")

        libbase, base = init_library(m, CODE, code)
        check(libbase == base, "library init returns the base")
        # UAESNDBase: LIB_SIZE 34: ub_Flags, pad, pad2, SysLib 38, SegList 42, Base 46, ConfigDev 50
        check(m.r32(base + 46) == BOARD, "library found the board at $%x" % BOARD)

        # sound function hooks
        soundcalls, playercalls = [], []
        def soundfunc():
            soundcalls.append(m.r16(m.reg(UC_M68K_REG_A1)))
            m.setreg(UC_M68K_REG_D0, 0)
        def playerfunc():
            playercalls.append(1)
            m.setreg(UC_M68K_REG_D0, 0)
        sfhook = m.alloc(20)
        m.w32(sfhook + 8, m.stub_func(soundfunc))
        pfhook = m.alloc(20)
        m.w32(pfhook + 8, m.stub_func(playerfunc))

        actrl = m.alloc(AC_SIZE)
        m.w32(actrl + AC_FLAGS, 4 | 8)          # stereo, hifi
        m.w32(actrl + AC_SOUNDFUNC, sfhook)
        m.w32(actrl + AC_PLAYERFUNC, pfhook)
        m.w32(actrl + AC_PLAYERFREQ, 50 << 16)
        m.w32(actrl + AC_MIXFREQ, 44100)
        m.w16(actrl + AC_CHANNELS, 2)
        m.w16(actrl + AC_SOUNDS, 3)
        tags = m.alloc(8)

        r = m.libcall(base, LVO["AllocAudio"], {UC_M68K_REG_A1: tags, UC_M68K_REG_A2: actrl})
        check(r & AHISF_ERROR == 0 and r & AHISF_KNOWSTEREO and r & AHISF_KNOWHIFI,
              "AllocAudio ok (flags %x, no record support: %s)" % (r, "yes" if not r & 32 else "NO"))
        check(len(m.intservers) == 1 and m.intservers[0][0] == 13, "EXTER interrupt server added")
        check(lib.test_get(BOARD + 0xe0, 4) == 3, "streams 0 and 1 allocated")

        # samples: 16 bit mono ramp, 16 bit stereo, 8 bit mono
        frames = 512
        s16 = m.alloc(frames * 2)
        for i in range(frames):
            m.w16(s16 + 2 * i, (i * 64) - 16384)
        s16s = m.alloc(frames * 4)
        for i in range(frames):
            m.w16(s16s + 4 * i, 8000)
            m.w16(s16s + 4 * i + 2, -8000)
        s8 = m.alloc(frames)
        for i in range(frames):
            m.w8(s8 + i, 64)
        for snd, (typ, addr) in enumerate([(AHIST_M16S, s16), (AHIST_S16S, s16s), (AHIST_M8S, s8)]):
            info = m.alloc(12)
            m.w32(info, typ)
            m.w32(info + 4, addr)
            m.w32(info + 8, frames)
            r = m.libcall(base, LVO["LoadSound"], {UC_M68K_REG_D0: snd, UC_M68K_REG_D1: AHIST_SAMPLE,
                                                   UC_M68K_REG_A0: info, UC_M68K_REG_A2: actrl})
            check(r == AHIE_OK, "LoadSound %d" % snd)

        r = m.libcall(base, LVO["Start"], {UC_M68K_REG_D0: AHISF_PLAY, UC_M68K_REG_A2: actrl})
        check(r == AHIE_OK, "Start")

        # channel 0: sound 0 at 44100 Hz (one frame per output sample), full volume, centre
        m.libcall(base, LVO["SetVol"], {UC_M68K_REG_D0: 0, UC_M68K_REG_D1: 0x10000, UC_M68K_REG_D2: 0x8000,
                                        UC_M68K_REG_D3: AHISF_IMM, UC_M68K_REG_A2: actrl})
        m.libcall(base, LVO["SetFreq"], {UC_M68K_REG_D0: 0, UC_M68K_REG_D1: 44100,
                                         UC_M68K_REG_D2: AHISF_IMM, UC_M68K_REG_A2: actrl})
        m.libcall(base, LVO["SetSound"], {UC_M68K_REG_D0: 0, UC_M68K_REG_D1: 0, UC_M68K_REG_D2: 0,
                                          UC_M68K_REG_D3: 0, UC_M68K_REG_D4: AHISF_IMM, UC_M68K_REG_A2: actrl})
        check(lib.test_streams_active() & 1, "stream 0 plays")

        out = []
        run_audio(m, lib, 0.2, out)
        left = out[0::2]
        right = out[1::2]
        nz = [v for v in left if v]
        check(len(nz) > 1000, "channel 0 reaches the output (%d non-zero samples)" % len(nz))
        check(left == right, "mono sound centred: left == right")
        # driver: volume 0x10000 -> ch_volume 32767, output volume halved: set volume 16383
        exp = set(((i * 64 - 16384) * 16383) // 32768 for i in range(frames))
        exp |= set(int(((i * 64 - 16384) * 16383) / 32768) for i in range(frames))
        inset = sum(1 for v in nz if any(abs(v - e) <= 1 for e in (v,)) and min(abs(v - e) for e in exp) <= 2)
        check(inset >= len(nz) * 0.95, "sample values = data * volume (%d of %d)" % (inset, len(nz)))
        # the ramp rises by 64*16383/32768 = 32 per frame and repeats every 512 frames
        steps = [b - a for a, b in zip(left, left[1:]) if 0 < b - a < 100]
        avg = sum(steps) / max(1, len(steps))
        check(28 <= avg <= 36, "pitch: one frame per output sample at 44100 Hz (step %.1f)" % avg)
        check(len(soundcalls) >= 1 and soundcalls[0] == 0, "SoundFunc called for channel 0 (%d times)" % len(soundcalls))
        check(8 <= len(playercalls) <= 12, "PlayerFunc at 50 Hz: %d calls in 0.2 s" % len(playercalls))

        # channel 1: stereo sound at 22050 Hz, volume 0.5
        m.libcall(base, LVO["SetVol"], {UC_M68K_REG_D0: 1, UC_M68K_REG_D1: 0x8000, UC_M68K_REG_D2: 0x8000,
                                        UC_M68K_REG_D3: AHISF_IMM, UC_M68K_REG_A2: actrl})
        m.libcall(base, LVO["SetFreq"], {UC_M68K_REG_D0: 1, UC_M68K_REG_D1: 22050,
                                         UC_M68K_REG_D2: AHISF_IMM, UC_M68K_REG_A2: actrl})
        m.libcall(base, LVO["SetSound"], {UC_M68K_REG_D0: 1, UC_M68K_REG_D1: 1, UC_M68K_REG_D2: 0,
                                          UC_M68K_REG_D3: 0, UC_M68K_REG_D4: AHISF_IMM, UC_M68K_REG_A2: actrl})
        # silence channel 0
        m.libcall(base, LVO["SetSound"], {UC_M68K_REG_D0: 0, UC_M68K_REG_D1: 0xFFFF, UC_M68K_REG_D2: 0,
                                          UC_M68K_REG_D3: 0, UC_M68K_REG_D4: AHISF_IMM, UC_M68K_REG_A2: actrl})
        out = []
        run_audio(m, lib, 0.05, out)
        tail = out[2 * (len(out) // 4):]
        l, r = tail[0::2], tail[1::2]
        # SetVol 0x8000 -> ch_volume 16384, halved by the driver: 8192
        exp = (8000 * 8192) // 32768
        check(all(abs(v - exp) <= 2 for v in l) and all(abs(v + exp) <= 2 for v in r),
              "stereo sound: left %d, right %d (expected +-%d)" % (l[-1], r[-1], exp))

        # channel 0: 8 bit sound
        m.libcall(base, LVO["SetSound"], {UC_M68K_REG_D0: 1, UC_M68K_REG_D1: 0xFFFF, UC_M68K_REG_D2: 0,
                                          UC_M68K_REG_D3: 0, UC_M68K_REG_D4: AHISF_IMM, UC_M68K_REG_A2: actrl})
        m.libcall(base, LVO["SetSound"], {UC_M68K_REG_D0: 0, UC_M68K_REG_D1: 2, UC_M68K_REG_D2: 0,
                                          UC_M68K_REG_D3: 0, UC_M68K_REG_D4: AHISF_IMM, UC_M68K_REG_A2: actrl})
        out = []
        run_audio(m, lib, 0.05, out)
        tail = out[2 * (len(out) // 4):]
        exp = (0x4040 * 16383) // 32768
        check(all(abs(v - exp) <= 2 for v in tail), "8 bit sound: %d (expected %d)" % (tail[-1], exp))

        r = m.libcall(base, LVO["Stop"], {UC_M68K_REG_D0: AHISF_PLAY, UC_M68K_REG_A2: actrl})
        check(r == AHIE_OK, "Stop")
        out = []
        run_audio(m, lib, 0.02, out)
        check(not any(out[len(out) // 2:]) and lib.test_streams_active() == 0, "silent and no stream after Stop")
        m.libcall(base, LVO["FreeAudio"], {UC_M68K_REG_A2: actrl})
        check(not m.intservers, "interrupt server removed")
        check(lib.test_get(BOARD + 0xe0, 4) == 0, "streams released")
        check(len(m.allocs) == 1, "all audio memory freed (%d blocks left besides the library)" % (len(m.allocs) - 1))
        # Open/Close/Expunge
        check(m.libcall(base, -6, {}) == base, "Open")
        m.libcall(base, -12, {})
        m.libcall(base, -18, {})
        check(not m.allocs, "Expunge freed the library")

    print()
    if failures:
        print("%d check(s) failed" % len(failures))
        sys.exit(1)
    print("all checks passed")


if __name__ == "__main__":
    main()
