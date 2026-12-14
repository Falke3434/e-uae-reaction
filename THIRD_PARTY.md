# Third-party code

The whole tree is distributed under the GPL (see `COPYING`) as E-UAE. The parts below
come from other projects; the file headers are authoritative for authorship and terms.
Please check them yourself before redistributing outside this repository.

| Files | Origin | Note |
|---|---|---|
| `src/akiko.c` | WinUAE `akiko.cpp` and `flashrom.cpp` (Toni Wilen), C2P algorithm by Mequa | CD32 Akiko chip, ported in v17 |
| `src/lha_*.c`, `src/include/lha*.h` | LHa for UNIX (Y. Tagawa, M. Oki, N. Watazaki, T. Okamoto and others) | as used by WinUAE; global names prefixed `lha_x_` |
| `src/archive_lzx.c` | `unlzx.c` 1.0 (Oliver Gantert, Erik Meusel, Stefano Coletta), via WinUAE (Toni Wilen) | decrunch code; extraction glue is new |
| `src/archive_lha.c` | glue for the LHa decoder | new |
| `src/sndboard.c` | WinUAE `sndboard.cpp` (Toni Wilen), UAESND part | sound card, ported in v21 |
| `src/clipboard.c`, `amiga/source/clipboard68k.S` | after WinUAE's clipboard sharing (`clipboard_win32.cpp`, `filesys.asm`, Toni Wilen) | rewritten for AmigaOS 4, v21 |
| `amiga/ahi/src/` | UAESND AHI driver v2 of Amiberry's host-tools (github.com/BlitterStudio/host-tools, Dimitris Panokostas), based on Toni Wilen's `uaesnd_ahi.s`; GPL-3.0-or-later | unchanged; `amiga/ahi/Devs/` is built from it |
| `amiga/ahi/include/devices/ahi.i`, `amiga/ahi/include/libraries/ahi_sub.i` | AHI 6 include files (Martin Blom), via the AROS repository; LGPL | unchanged |
| `src/dms/` | xDMS 1.3 (Andre Rodrigues de la Rocha), public domain per its header | unchanged from upstream |
| `src/` (rest, `docs/`) | UAE / E-UAE (Bernd Schmidt, Richard Drummond, Almos Rajnai, Kjetil Hvalstrand and others) | upstream, see `README_original`, `ChangeLog_original` |
