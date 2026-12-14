#!/usr/bin/env python3
# ================================================================
# test_clipboard.py  -  runs the clipboard sharing (src/clipboard.c and
# the 68k code of amiga/source/clipboard68k.S) in a 68020 emulator
#
#     python3 tools/cliptest/test_clipboard.py <configured E-UAE Linux tree>/src
#
# Needs gcc, python3 with "unicorn" and a copy of the source tree
# configured for Linux (only its sysconfig.h and machdep/osdep links).
# The task and the process of the Amiga side run as cooperative contexts
# (they switch in Wait()); exec, dos and the Amiga clipboard.device are
# Python stand-ins, the AmigaOS 4 clipboard is a C stand-in (harness.c).
#
# Checked: Resident, task start, waiting for dos.library, process start,
# clipboard.device and change hook, host clip -> Amiga at start, Amiga
# copy -> host, no echo in either direction, host copy -> Amiga, a clip
# that is too large is skipped without reading it.
# ================================================================

import ctypes
import os
import re
import struct
import subprocess
import sys
import tempfile

from unicorn import Uc, UC_ARCH_M68K, UC_MODE_BIG_ENDIAN, UC_HOOK_CODE
from unicorn.m68k_const import *

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

RTAREA = 0xF00000
EXECBASE = 0x10000
DOSBASE = 0x12000
CLIPDEV = 0x14000
STUBS = 0x8000
STOP = 0x7000
HEAP = 0x100000
RESADDR = 0x0F0000

REGS = [UC_M68K_REG_D0, UC_M68K_REG_D1, UC_M68K_REG_D2, UC_M68K_REG_D3, UC_M68K_REG_D4,
        UC_M68K_REG_D5, UC_M68K_REG_D6, UC_M68K_REG_D7, UC_M68K_REG_A0, UC_M68K_REG_A1,
        UC_M68K_REG_A2, UC_M68K_REG_A3, UC_M68K_REG_A4, UC_M68K_REG_A5, UC_M68K_REG_A6,
        UC_M68K_REG_A7]
SIGF_D = 0x2000

failures = []


def check(cond, msg):
    print(("ok    " if cond else "FAIL  ") + msg)
    if not cond:
        failures.append(msg)


def build(linuxsrc, tmp):
    so = os.path.join(tmp, "harness.so")
    flags = ["-fPIC", "-O1", "-DHAVE_CONFIG_H", "-DAUTOCONFIG", "-DFILESYS", "-DSUPPORT_THREADS",
             "-D__amigaos4__", "-DREGPARAM=",
             "-Wall", "-Wno-unused", "-Wno-format", "-W", "-Wmissing-prototypes", "-Wstrict-prototypes",
             "-I", os.path.join(HERE, "mock"), "-I", os.path.join(ROOT, "src", "include"),
             "-I", linuxsrc, "-I", os.path.join(ROOT, "src"), "-I", "/usr/include/SDL"]
    objs, out = [], ""
    for src in (os.path.join(HERE, "harness.c"), os.path.join(ROOT, "src", "clipboard.c")):
        obj = os.path.join(tmp, os.path.basename(src) + ".o")
        r = subprocess.run(["gcc", "-c"] + flags + [src, "-o", obj], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True)
        out += r.stdout
        if r.returncode:
            sys.stderr.write(r.stdout)
            sys.exit("build failed")
        objs.append(obj)
    r = subprocess.run(["gcc", "-shared"] + objs + ["-o", so], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout)
        sys.exit("link failed")
    warn = [l for l in out.splitlines() if "clipboard.c" in l and ("warning" in l or "error" in l)]
    check(not warn, "clipboard.c (AmigaOS 4 path) compiles without warnings")
    for l in warn:
        print("      " + l)
    return ctypes.CDLL(so)


class Ctx:
    def __init__(self, name, task):
        self.name, self.task = name, task
        self.regs = None
        self.pc = None
        self.waiting = 0        # wait mask
        self.received = 0
        self.done = False


class Machine:
    def __init__(self, lib):
        self.lib = lib
        self.ram = (ctypes.c_uint8 * (16 << 20)).in_dll(lib, "test_ram")
        self.rt = (ctypes.c_uint8 * 65536).in_dll(lib, "test_rtarea")
        self.uc = Uc(UC_ARCH_M68K, UC_MODE_BIG_ENDIAN)
        self.uc.ctl_set_cpu_model(UC_CPU_M68K_M68020)
        self.uc.mem_map_ptr(0, 0xE00000, 7, ctypes.addressof(self.ram))
        self.uc.mem_map_ptr(RTAREA, 0x10000, 5, ctypes.addressof(self.rt))
        self.heap = HEAP
        self.allocs = {}
        self.funcs = {}
        self.next_stub = STUBS
        self.cur = None
        self.skip_stub = None
        self.pending_hooks = []
        self.dos_ready = False
        self.libs = {}
        self.amiga_clip = b""
        self.amiga_id = 0
        self.amiga_write = None
        self.hooks = []
        self.ctxs = []
        self.added_task = None
        self.created_proc = None
        self.reads = 0
        self.uc.hook_add(UC_HOOK_CODE, self.on_stub, begin=STUBS, end=STUBS + 0x1000)
        self.uc.hook_add(UC_HOOK_CODE, self.on_rtarea, begin=RTAREA, end=RTAREA + 0xFFFF)
        self.w32(4, EXECBASE)
        self.w16(EXECBASE + 20, 40)
        self.w16(CLIPDEV + 20, 40)
        self.make_lib(EXECBASE, {
            -132: self.nop, -138: self.nop, -198: self.AllocMem, -210: self.FreeMem,
            -276: self.FindName, -282: self.AddTask, -294: self.FindTask, -318: self.Wait,
            -324: self.Signal, -414: self.nop, -444: self.OpenDevice, -450: self.nop,
            -456: self.DoIO, -552: self.OpenLibrary, -654: self.CreateIORequest,
            -666: self.CreateMsgPort})
        self.make_lib(DOSBASE, {-138: self.CreateProc, -198: self.nop, -84: self.Lock, -90: self.nop})
        self.w16(STOP, 0x4E71)

    def w8(self, a, v): self.ram[a] = v & 0xff
    def w16(self, a, v): self.uc.mem_write(a, struct.pack(">H", v & 0xffff))
    def w32(self, a, v): self.uc.mem_write(a, struct.pack(">I", v & 0xffffffff))
    def r16(self, a): return struct.unpack(">H", self.uc.mem_read(a, 2))[0]
    def r32(self, a): return struct.unpack(">I", self.uc.mem_read(a, 4))[0]
    def mem(self, a, n): return bytes(self.uc.mem_read(a, n))

    def alloc(self, size):
        a = (self.heap + 7) & ~7
        self.heap = a + size
        self.uc.mem_write(a, bytes(size))
        return a

    def cstr(self, a):
        out = b""
        while self.uc.mem_read(a, 1) != b"\0":
            out += bytes(self.uc.mem_read(a, 1))
            a += 1
        return out.decode()

    def reg(self, r): return self.uc.reg_read(r) & 0xffffffff
    def setreg(self, r, v): self.uc.reg_write(r, v & 0xffffffff)

    def make_lib(self, base, funcs):
        for lvo, fn in funcs.items():
            stub = self.next_stub
            self.next_stub += 2
            self.w16(stub, 0x4E75)
            self.w16(base + lvo, 0x4EF9)
            self.w32(base + lvo + 2, stub)
            self.funcs[stub] = fn

    def on_stub(self, uc, addr, size, user):
        if addr == self.skip_stub:          # resuming after Wait(): only the rts
            self.skip_stub = None
            return
        if addr in self.funcs:
            self.funcs[addr]()

    def on_rtarea(self, uc, addr, size, user):
        op = struct.unpack(">H", uc.mem_read(addr, 2))[0]
        if op & 0xF000 == 0xA000:
            regs = (ctypes.c_uint32 * 16)(*[self.reg(r) for r in REGS])
            v = self.lib.test_trap(op & 0xFFF, regs)
            self.setreg(UC_M68K_REG_D0, v)
            self.setreg(UC_M68K_REG_PC, addr + 2)

    # --- stand-ins
    def nop(self): pass

    def AllocMem(self):
        size = self.reg(UC_M68K_REG_D0)
        if size > 1 << 20:
            self.setreg(UC_M68K_REG_D0, 0)
            return
        a = self.alloc(size)
        self.allocs[a] = size
        self.setreg(UC_M68K_REG_D0, a)

    def FreeMem(self):
        a, size = self.reg(UC_M68K_REG_A1), self.reg(UC_M68K_REG_D0)
        if self.allocs.get(a) != size:
            check(False, "FreeMem(%x,%d) matches an allocation" % (a, size))
        else:
            del self.allocs[a]

    def FindName(self):
        name = self.cstr(self.reg(UC_M68K_REG_A1))
        self.setreg(UC_M68K_REG_D0, DOSBASE if name == "dos.library" and self.dos_ready else 0)

    def AddTask(self):
        self.added_task = (self.reg(UC_M68K_REG_A1), self.reg(UC_M68K_REG_A2))

    def FindTask(self):
        self.setreg(UC_M68K_REG_D0, self.cur.task)

    def Wait(self):
        mask = self.reg(UC_M68K_REG_D0)
        c = self.cur
        if c.received & mask:
            self.setreg(UC_M68K_REG_D0, c.received & mask)
            c.received &= ~mask
            return
        c.waiting = mask
        self.uc.emu_stop()

    def Signal(self):
        self.deliver(self.reg(UC_M68K_REG_A1), self.reg(UC_M68K_REG_D0))

    def deliver(self, task, mask):
        for c in self.ctxs:
            if c.task == task:
                c.received |= mask

    def OpenLibrary(self):
        name = self.cstr(self.reg(UC_M68K_REG_A1))
        self.setreg(UC_M68K_REG_D0, DOSBASE if name == "dos.library" else 0)

    def OpenDevice(self):
        name = self.cstr(self.reg(UC_M68K_REG_A0))
        io = self.reg(UC_M68K_REG_A1)
        ok = name == "clipboard.device" and self.reg(UC_M68K_REG_D0) == 0
        if ok:
            self.w32(io + 20, CLIPDEV)
        self.setreg(UC_M68K_REG_D0, 0 if ok else 0xFF)

    def CreateMsgPort(self):
        self.setreg(UC_M68K_REG_D0, self.alloc(34))

    def CreateIORequest(self):
        self.setreg(UC_M68K_REG_D0, self.alloc(self.reg(UC_M68K_REG_D0)))

    def Lock(self):
        name = self.cstr(self.reg(UC_M68K_REG_D1))
        self.setreg(UC_M68K_REG_D0, 1 if name in ("DEVS:", "DEVS:clipboard.device") else 0)

    def CreateProc(self):
        seg = self.reg(UC_M68K_REG_D3) << 2
        proc = self.alloc(256)
        self.created_proc = (proc, seg + 4, self.cstr(self.reg(UC_M68K_REG_D1)))
        self.setreg(UC_M68K_REG_D0, proc + 92)      # pr_MsgPort, as dos does

    def DoIO(self):
        io = self.reg(UC_M68K_REG_A1)
        cmd = self.r16(io + 28)
        if cmd == 12:                               # CBD_CHANGEHOOK
            if self.r32(io + 36) == 1:
                self.hooks.append(self.r32(io + 40))
        elif cmd == 2:                              # CMD_READ
            if self.r32(io + 48) == 0:
                self.w32(io + 48, self.amiga_id)
                self.reads += 1
            off, ln, data = self.r32(io + 44), self.r32(io + 36), self.r32(io + 40)
            chunk = self.amiga_clip[off:off + ln] if off < len(self.amiga_clip) else b""
            self.uc.mem_write(data, chunk)
            self.w32(io + 32, len(chunk))
            self.w32(io + 44, off + len(chunk))
        elif cmd == 3:                              # CMD_WRITE
            if self.r32(io + 48) == 0:
                self.amiga_write = [self.amiga_id + 1, bytearray()]
                self.w32(io + 48, self.amiga_id + 1)
            off, ln, data = self.r32(io + 44), self.r32(io + 36), self.r32(io + 40)
            buf = self.amiga_write[1]
            buf[off:off + ln] = self.mem(data, ln)
            self.w32(io + 32, ln)
            self.w32(io + 44, off + ln)
        elif cmd == 4:                              # CMD_UPDATE: hooks run afterwards
            self.amiga_id, self.amiga_clip = self.amiga_write[0], bytes(self.amiga_write[1])
            self.pending_hooks.append(self.amiga_id)
        self.w8(io + 31, 0)

    # --- contexts
    def start_ctx(self, c, pc, stack_top):
        sp = stack_top - 4
        self.w32(sp, STOP)
        c.pc, c.regs = pc, [0] * 15 + [sp]
        c.regs[14] = EXECBASE
        self.ctxs.append(c)

    def run(self, c):
        """runs context c until it waits or ends"""
        if c.done or (c.waiting and not (c.received & c.waiting)):
            return False
        self.cur = c
        for r, v in zip(REGS, c.regs):
            self.setreg(r, v)
        if c.waiting:
            got = c.received & c.waiting
            c.received &= ~got
            c.waiting = 0
            self.setreg(UC_M68K_REG_D0, got)
            self.skip_stub = c.pc
        self.uc.emu_start(c.pc, STOP, count=5000000)
        c.regs = [self.reg(r) for r in REGS]
        c.pc = self.reg(UC_M68K_REG_PC)
        if c.pc == STOP:
            c.done = True
        self.run_hooks()
        return True

    def run_hooks(self):
        while self.pending_hooks:
            clipid = self.pending_hooks.pop(0)
            for h in self.hooks:
                msg = self.alloc(12)
                self.w32(msg + 4, 4)
                self.w32(msg + 8, clipid)
                sp = 0x0E0000
                self.w32(sp, STOP)
                for r in REGS:
                    self.setreg(r, 0)
                self.setreg(UC_M68K_REG_A0, h)
                self.setreg(UC_M68K_REG_A1, msg)
                self.setreg(UC_M68K_REG_A7, sp)
                self.uc.emu_start(self.r32(h + 8), STOP, count=100000)

    def vsync(self, n=1):
        for _ in range(n):
            self.lib.clipboard_vsync()
            t, mk = ctypes.c_uint32(), ctypes.c_uint32()
            while self.lib.test_take_signal(ctypes.byref(t), ctypes.byref(mk)):
                self.deliver(t.value, mk.value)
            for c in self.ctxs:
                self.run(c)


def ftxt(text):
    t = text.encode()
    chrs = b"CHRS" + struct.pack(">I", len(t)) + t + (b"\0" if len(t) & 1 else b"")
    body = b"FTXT" + chrs
    return b"FORM" + struct.pack(">I", len(body)) + body


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: test_clipboard.py <configured Linux tree>/src")
    with tempfile.TemporaryDirectory() as tmp:
        lib = build(sys.argv[1], tmp)
        lib.test_trap.restype = ctypes.c_uint32
        lib.test_trap.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_uint32)]
        lib.clipboard_startup.restype = ctypes.c_uint32
        lib.clipboard_startup.argtypes = [ctypes.c_uint32]
        lib.test_host_set.argtypes = [ctypes.c_char_p, ctypes.c_int]
        lib.test_init()
        lib.clipboard_install()
        m = Machine(lib)

        hostbuf = (ctypes.c_uint8 * (1 << 20))()
        def host_clip():
            n = lib.test_host_get(hostbuf)
            return bytes(hostbuf[:n])

        first = ftxt("from AmigaOS 4")
        lib.test_host_set(first, len(first))

        end = lib.clipboard_startup(RESADDR)
        check(end == RESADDR + 0x1A and m.r16(RESADDR) == 0x4AFC and m.r32(RESADDR + 2) == RESADDR,
              "Resident built")
        check(m.r16(RESADDR + 10) == 0x0101, "RTF_COLDSTART, version 1")
        init = m.r32(RESADDR + 22)
        check(RTAREA <= init < RTAREA + 0x10000, "init routine in the rtarea")

        # InitResident
        boot = Ctx("boot", 0x1000)
        m.start_ctx(boot, init, 0x0D0000)
        m.run(boot)
        check(boot.done and m.added_task, "init routine ran and added a task")
        task, initpc = m.added_task
        check(m.cstr(m.r32(task + 10)) == "UAE clipboard task" and m.mem(task + 8, 1) == b"\x01",
              "task struct: NT_TASK 'UAE clipboard task'")
        check(m.r32(task + 54) == m.r32(task + 62) and m.r32(task + 62) - m.r32(task + 58) == 8192,
              "task stack 8 KB, SPReg at the top")
        ml = task + 74
        check(m.r32(ml) == ml + 4 and m.r32(ml + 8) == ml, "tc_MemEntry is an empty list")

        t = Ctx("task", task)
        m.start_ctx(t, initpc, m.r32(task + 54))
        m.run(t)
        check(t.waiting == SIGF_D, "task waits for CTRL-D")
        m.vsync(200)
        check(not t.done and m.created_proc is None, "task keeps waiting without dos.library")
        m.dos_ready = True
        m.vsync(200)
        check(t.done and m.created_proc is not None, "task created the process once dos.library was there")
        proc, entry, pname = m.created_proc
        check(pname == "UAE clipboard sharing" and RTAREA <= entry < RTAREA + 0x10000 and entry % 4 == 0,
              "process '%s' with a segment in the rtarea" % pname)

        p = Ctx("proc", proc)
        m.start_ctx(p, entry, 0x0C0000)
        m.run(p)
        check(m.r32(proc + 184) == 0xFFFFFFFF, "pr_WindowPtr = -1 (no requesters)")
        check(len(m.hooks) == 1, "change hook installed")
        check(p.waiting == SIGF_D, "process waits")

        m.vsync(150)
        check(m.amiga_clip == first, "host clip at start reached the Amiga (%d bytes)" % len(m.amiga_clip))
        reads_before = m.reads

        # an Amiga program copies text
        amiga = ftxt("copied on the Amiga")
        m.amiga_write = [m.amiga_id + 1, bytearray(amiga)]
        m.amiga_id, m.amiga_clip = m.amiga_id + 1, amiga
        m.pending_hooks.append(m.amiga_id)
        m.run_hooks()
        m.vsync(5)
        check(host_clip() == amiga, "Amiga clip reached the host")
        hid = lib.test_host_id()
        aid = m.amiga_id
        m.vsync(200)
        check(m.amiga_id == aid and lib.test_host_id() == hid, "no echo back and forth")

        # a host program copies text
        second = ftxt("second host clip, a bit longer than the first one")
        lib.test_host_set(second, len(second))
        m.vsync(60)
        check(m.amiga_clip == second, "new host clip reached the Amiga")
        hid = lib.test_host_id()
        m.vsync(100)
        check(lib.test_host_id() == hid, "the Amiga write did not come back to the host")

        # a clip larger than the limit on the Amiga is skipped (not read)
        big = b"FORM" + struct.pack(">I", 20000000) + b"FTXT"
        m.amiga_id += 1
        m.amiga_clip = big
        m.pending_hooks.append(m.amiga_id)
        m.run_hooks()
        hid = lib.test_host_id()
        m.vsync(5)
        check(lib.test_host_id() == hid, "too large Amiga clip not sent")
        check(p.waiting == SIGF_D and not p.done, "process still runs")

        # memory
        leftover = [s for a, s in m.allocs.items()]
        check(sorted(leftover) == sorted([8348]), "only the data area stays allocated (%s)" % leftover)

    print()
    if failures:
        print("%d check(s) failed" % len(failures))
        sys.exit(1)
    print("all checks passed")


if __name__ == "__main__":
    main()
