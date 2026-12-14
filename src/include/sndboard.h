 /*
  * E-UAE - The portable Amiga Emulator
  *
  * UAESND sound board (v21), see sndboard.c
  */

#ifndef SNDBOARD_H
#define SNDBOARD_H

/* board wanted and possible (sound emulation on) */
extern int uaesnd_enabled (void);
/* the Kickstart configured the board at start (expansion.c) */
extern void uaesnd_map (uaecptr start);
extern void uaesnd_reset (void);
/* once per raster line (custom.c) */
extern void uaesnd_hsync (void);

#endif
