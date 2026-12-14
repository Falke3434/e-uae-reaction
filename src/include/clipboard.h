 /*
  * E-UAE - The portable Amiga Emulator
  *
  * Clipboard sharing between the emulated Amiga and AmigaOS 4 (v21)
  */

#ifndef CLIPBOARD_H
#define CLIPBOARD_H

/* writes the Amiga side code into the rtarea (do_init_machine) */
extern void clipboard_install (void);
/* builds its Resident in the DiagEntry of the filesys board */
extern uaecptr clipboard_startup (uaecptr resaddr);
/* once per frame (vsync_handler) */
extern void clipboard_vsync (void);
/* Amiga reset: the Amiga side is gone */
extern void clipboard_reset (void);
/* end of the emulation: closes the host clipboard */
extern void clipboard_free (void);

#endif
