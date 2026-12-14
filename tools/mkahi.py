#!/usr/bin/env python3
# ================================================================
# mkahi.py  -  build the UAESND AHI driver for the emulated Amiga
#
#     python3 tools/mkahi.py
#
# Run from the main E-UAE folder. Builds, from amiga/ahi/src:
#     amiga/ahi/Devs/AHI/uaesnd.audio      AmigaOS 68k library (hunk file)
#     amiga/ahi/Devs/AudioModes/UAESND     AHI mode file (IFF AHIM)
#
# Needs the GNU 68k assembler of Linux (Ubuntu/Debian package
# gcc-m68k-linux-gnu). The source is in Devpac/vasm syntax; it is
# translated by tools/devpac2gas.py, the include files are in
# amiga/ahi/include (AHI include files and the needed NDK definitions).
# The built files are committed; the AmigaOS build of E-UAE does not need
# this script.
# ================================================================

import os
import re
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AHI = os.path.join(ROOT, "amiga", "ahi")
INC = os.path.join(AHI, "include")
TOOLS = os.path.join(ROOT, "tools")

AS = "m68k-linux-gnu-as"
OBJCOPY = "m68k-linux-gnu-objcopy"
NM = "m68k-linux-gnu-nm"
READELF = "m68k-linux-gnu-readelf"

HUNK_HEADER = 0x3F3
HUNK_CODE = 0x3E9
HUNK_RELOC32 = 0x3EC
HUNK_END = 0x3F2


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0 or r.stderr.strip():
        sys.stderr.write(r.stdout + r.stderr)
        sys.exit("failed: " + " ".join(cmd))
    return r.stdout


def assemble(src, tmp):
    base = os.path.splitext(os.path.basename(src))[0]
    gas = os.path.join(tmp, base + ".S")
    obj = os.path.join(tmp, base + ".o")
    run([sys.executable, os.path.join(TOOLS, "devpac2gas.py"), src, gas, "-I", INC])
    run([AS, "-m68020", "--register-prefix-optional", "-o", obj, gas])
    undef = run([NM, "-u", obj]).split()
    if undef:
        sys.exit("%s: undefined symbols: %s" % (src, " ".join(u for u in undef if u != "U")))
    binf = os.path.join(tmp, base + ".bin")
    run([OBJCOPY, "-O", "binary", "-j", ".text", obj, binf])
    with open(binf, "rb") as f:
        code = bytearray(f.read())
    relocs = []
    out = run([READELF, "-r", "-W", obj])
    for line in out.splitlines():
        m = re.match(r"^([0-9a-f]{8})\s+[0-9a-f]+\s+(\S+)\s+[0-9a-f]+\s+(\S+)\s*\+\s*([0-9a-f]+)", line)
        if not m:
            continue
        off, typ, sym, add = int(m.group(1), 16), m.group(2), m.group(3), int(m.group(4), 16)
        if typ != "R_68K_32" or sym != ".text":
            sys.exit("%s: unsupported relocation %s against %s" % (src, typ, sym))
        relocs.append((off, add))
    if "Relocation section" in out and not relocs:
        sys.exit("%s: relocations not understood" % src)
    return code, relocs


def hunk_file(code, relocs):
    for off, add in relocs:
        code[off:off + 4] = struct.pack(">I", add)
    while len(code) % 4:
        code.append(0)
    n = len(code) // 4
    h = struct.pack(">IIIIII", HUNK_HEADER, 0, 1, 0, 0, n)
    h += struct.pack(">II", HUNK_CODE, n) + bytes(code)
    if relocs:
        offs = sorted(off for off, add in relocs)
        h += struct.pack(">III", HUNK_RELOC32, len(offs), 0)
        h += b"".join(struct.pack(">I", o) for o in offs)
        h += struct.pack(">I", 0)
    h += struct.pack(">I", HUNK_END)
    return h


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    print("%s: %d bytes" % (os.path.relpath(path, ROOT), len(data)))


def main():
    with tempfile.TemporaryDirectory() as tmp:
        code, relocs = assemble(os.path.join(AHI, "src", "uaesnd.audio.asm"), tmp)
        write(os.path.join(AHI, "Devs", "AHI", "uaesnd.audio"), hunk_file(code, relocs))
        mode, mrel = assemble(os.path.join(AHI, "src", "UAESND.asm"), tmp)
        if mrel:
            sys.exit("UAESND: the mode file must not have relocations")
        write(os.path.join(AHI, "Devs", "AudioModes", "UAESND"), bytes(mode))


if __name__ == "__main__":
    main()
