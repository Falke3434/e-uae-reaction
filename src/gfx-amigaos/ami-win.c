/*
  * UAE - The Un*x Amiga Emulator
  *
  * Amiga interface
  *
  * Copyright 1996,1997,1998 Samuel Devulder.
  * Copyright 2003-2007 Richard Drummond
  * Copyright Nov-Des-2022 Kjetil Hvalstrand
  */

#include <stdlib.h>
#include <stdbool.h>

#include "sysconfig.h"
#include "sysdeps.h"
#include "stdbool.h"

/****************************************************************************/

#include <proto/exec.h>
#include <proto/dos.h>

/*
#include <exec/execbase.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
*/

#include <graphics/gfxbase.h>
#include <graphics/displayinfo.h>

#include <libraries/asl.h>
#include <intuition/pointerclass.h>
#include <intuition/imageclass.h>

/****************************************************************************/

# ifdef __amigaos4__
#  define __USE_BASETYPE__
# endif
# include <proto/intuition.h>
# include <proto/graphics.h>
# include <proto/layers.h>
# include <proto/exec.h>
# include <proto/dos.h>
# include <proto/asl.h>
# include <workbench/workbench.h>
# include <proto/wb.h>
# include <proto/icon.h>

/****************************************************************************/

#include <ctype.h>
#include <strings.h>
#include <signal.h>

/****************************************************************************/

#include "uae.h"
#include "options.h"
#include "custom.h"
#include "xwin.h"
#include "drawing.h"
#include "inputdevice.h"
#include "keyboard.h"
#include "keybuf.h"
#include "gui.h"
#include "debug.h"
#include "hotkeys.h"
#include "version.h"

#ifdef PICASSO96_SUPPORTED
#include "picasso96.h"
#endif

#include "window_icons.h"
#include "video_convert.h"
#include "uae_endian.h"

#if 0
#define DEBUG_LOG(fmt,...) DebugPrintF(fmt, ##__VA_ARGS__)
#else
#define DEBUG_LOG(fmt,...) 
#endif

#undef LockBitMapTags
#undef UnlockBitMap
extern struct GraphicsIFace *IGraphics;

#undef BitMap

extern char remap_scancode[256];

/* Mouse wheel (AmigaOS 4 IDCMP_EXTENDEDMOUSE, intuition/intuition.h) */
#ifndef IDCMP_EXTENDEDMOUSE
#define IDCMP_EXTENDEDMOUSE 0x08000000
#endif
#ifndef IMSGCODE_INTUIWHEELDATA
#define IMSGCODE_INTUIWHEELDATA (1 << 15)
#endif

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"

ULONG CFG_16bit_mode,CFG_32bit_mode;

struct 
{
	BOOL saved;
	int x,y;
	int bw,bh;
	int w,h
} save_window = {FALSE,  0,0,  0,0,  0,0} ;

/*
 * v18: window size per kind of picture (as WinUAE). The chipset picture
 * keeps the window size of the configuration (or the size the user dragged
 * it to); an RTG picture gets a window of the RTG resolution (1:1), at most
 * as large as the screen - before, the RTG picture was scaled into the
 * chipset window (1024x768 into 720x568: small and distorted).
 */
static int aga_win_w, aga_win_h;	/* inner size of the chipset window, 0 = from save_window */
#define WIN_MIN_INNER_W 160
#define WIN_MIN_INNER_H 120

#ifdef PICASSO96

int dx_pal_count;
int dx_rect_count;
int dx_blit_count;
int dx_lock_count;
int dx_pal_sync_count;

void reset_count(void);

void reset_count()
{
	dx_pal_count = 0;
	dx_rect_count = 0;
	dx_blit_count = 0;
	dx_lock_count = 0;
	dx_pal_sync_count = 0;
}

uae_u8 *save_p96 (size_t *len, uae_u8 *dstptr);
uae_u8 *restore_p96( uae_u8 * src );

int screen_is_picasso = 0;
static int screen_was_picasso = 0;
static char *picasso_invalid_lines = NULL;
static int picasso_has_invalid_lines;
static int picasso_invalid_start, picasso_invalid_stop;
static int picasso_maxw = 0, picasso_maxh = 0;
static int mode_count;
extern struct picasso_vidbuf_description picasso_vidinfo;

void output_update_clut( void );
void update_p96_format( void );

static int bitdepth;
static int current_width, current_height, current_depth;

// this needs, to be changed when color is changed !!!!!

static int palette_update_start = 256;
static int palette_update_end   = 0;

extern bool debug_crash;
#define debug_crashed(fmt,...) if (debug_crash) DebugPrintF(fmt,#__VA_ARGS__)

extern bool output_clut_needs_update;

void reset_p96_fn_pointers( void );

void (*p96_conv_fn) (void *src, void *dest, int size) = NULL;

#define conv_fn_cast void (*)(void *, void *, int)

ULONG p96_output_bpr = 0;

static int redbits,  greenbits,  bluebits;
static int redshift, greenshift, blueshift;
static int redmask,  greenmask,  bluemask;
static int byte_swap_16bit = FALSE;

// best if this are alias / unions...

uint8 *vpal = NULL;
uint32 *vpal32 = NULL;
uint16 *vpal16 = NULL;

void (*set_palette_fn)(struct MyCLUTEntry *pal, uint32 num) = NULL;
void (*set_palette_on_vbl_fn)(struct MyCLUTEntry *pal, uint32 num) = NULL;

void init_aga_comp( ULONG output_depth );

void alloc_picasso_invalid_lines( void );
void free_picasso_invalid_lines( void );

void set_p96_output_CLUT( void );
void set_p96_output_R5G6B5( void );
void set_p96_output_R5G6B5PC( void );
void set_p96_output_A8R8G8B8( void );
void set_p96_output_R5G5B5PC( void );
void set_p96_output_R5G5B5( void );

 bool alloc_p96_draw_bitmap( struct BitMap *dest_bm, int w, int h, int depth );

 void set_vpal_8bit_to_16bit_le_2pixels(struct MyCLUTEntry *pal, uint32 num);
 void set_vpal_8bit_to_15bit_le_2pixels(struct MyCLUTEntry *pal, uint32 num);
 void set_vpal_8bit_to_15bit_be_2pixels(struct MyCLUTEntry *pal, uint32 num);
 void set_vpal_8bit_to_16bit_be_2pixels(struct MyCLUTEntry *pal, uint32 num);

 void set_vpal_8bit_to_32bit_be(struct MyCLUTEntry *pal, uint32 num1);
 void set_vpal_8bit_to_32bit_be_2pixels(struct MyCLUTEntry *pal, uint32 num);
 void set_vpal_8bit_to_32bit_le_2pixels(struct MyCLUTEntry *pal, uint32 num);

void gfx_center_window(struct Screen *My_Screen, BOOL BorderMode, ULONG window_width, ULONG window_height, ULONG *win_left, ULONG *win_top);

struct screen_rect
{
	int w;
	int h;
};

ULONG DRAW_FMT_SRC = PIXF_A8R8G8B8;
ULONG COMP_FMT_SRC = PIXF_A8R8G8B8;


struct TagItem tags_any[] = {
							{AVT_Type,MEMF_SHARED},
							{AVT_Alignment,  16},
							{TAG_DONE,0}
						};

struct TagItem tags_public[] = {
							{AVT_Type,MEMF_SHARED},
							{AVT_Alignment,  16},
							{TAG_DONE,0}
						};

#endif

/****************************************************************************/

#define UAEIFF "UAEIFF"		// env: var to trigger iff dump //
#define UAESM "UAESM"		// env: var for screen mode //

static void graphics_subshutdown (void);
static void p96_sprite_free (void);
static void p96_status_free (void);
static int magic_mouse_active (void);

static void open_window(void);
static void close_window(void);
static bool is_uniconifyed(void);
static bool enable_Iconify(void);
static void dispose_Iconify(void);

static int need_dither = 0;		// well.. guess :-) //
static int use_delta_buffer = 0;		// this will redraw only needed places //
static int output_is_true_color = 0;   // this is for truecolor mode //
static int use_approx_color = 0;

extern void write_log(const char *fmt, ... ) ;

extern xcolnr xcolors[4096];

static uae_u8 *oldpixbuf = NULL;

/* Values for amiga_screen_type */
enum {
    UAESCREENTYPE_CUSTOM,
    UAESCREENTYPE_PUBLIC,
    UAESCREENTYPE_ASK,
    UAESCREENTYPE_LAST
};

//****************************************************************************//
//
// prototypes & global vars
//

extern struct IntuitionBase    *IntuitionBase ;
extern struct GfxBase          *GfxBase ;
extern struct Library          *LayersBase ;
extern struct Library          *AslBase ;
extern struct Library          *CyberGfxBase ;
#ifdef USE_CGX_OVERLAY
extern struct Library          *CGXVideoBase;
#endif

extern struct AslIFace *IAsl;
extern struct GraphicsIFace *IGraphics;
extern struct LayersIFace *ILayers;
extern struct IntuitionIFace *IIntuition;
extern struct CyberGfxIFace *ICyberGfx;
extern int comp_keep_aspect;	/* comp.c, v18 */

bool empty_msg_queue(struct MsgPort *port);

unsigned long            frame_num; /* for arexx */

struct RastPort  comp_aga_RP;
struct RastPort *draw_aga_RP = &comp_aga_RP;
struct RastPort  comp_p96_RP;
struct RastPort  conv_p96_RP ;
struct RastPort  *draw_p96_RP = &comp_p96_RP;	// draw direct to the output buffer.

static UBYTE			*Line = NULL;
struct Screen			*S = NULL;;
struct Window			*W = NULL;
static struct RastPort	*TempRPort = NULL;
static struct BitMap		*BitMap = NULL;

extern struct kIcon iconifyIcon;
extern struct kIcon padlockicon;
extern struct kIcon fullscreenicon;

static uae_u8 *CybBuffer = NULL;

static struct ColorMap  *CM = NULL;
static int              XOffset,YOffset;

static int os39;        /* kick 39 present */
static int usepub;      /* use public screen */

/*
 * v16: real fullscreen switches. Which screen is used:
 *  - Amiga display: "Fullscreen (Amiga modes)" (gfx_afullscreen) = own
 *    screen, otherwise the screen type of the Display page;
 *  - RTG display: "Fullscreen (Picasso96 modes)" (gfx_pfullscreen) = own
 *    screen, otherwise the screen type.
 * When the Amiga switches between its own display and the graphics card,
 * gfx_set_picasso_state() reopens the display if the other kind of screen
 * is wanted. The fullscreen gadget / hotkey (toggle_fullscreen()) overrides
 * both until the emulation is restarted.
 */
static int fullscreen_override = -1;   /* UAESCREENTYPE_xxx or -1 */
static int wanted_screen_type (void);
static void reopen_display (void);
static int is_halfbrite;
static int is_ham;

static int   get_color_failed;
static int   maxpen = 0;
static UBYTE pen[256];

#ifdef __amigaos4__
static int mouseGrabbed;
static int grabTicks;
#define GRAB_TIMEOUT 50
#endif

BOOL is_fullscreen_state = FALSE;

/*****************************************************************************/

static void set_title(void);
static LONG ObtainColor(ULONG, ULONG, ULONG);
static void ReleaseColors(void);

//static int  DoSizeWindow(struct Window *,int,int);

static int  init_ham(void);
static void ham_conv(UWORD *src, UBYTE *buf, UWORD len);
static int  RPDepth(struct RastPort *RP);
static int get_nearest_color(int r, int g, int b);

/****************************************************************************/

void main_window_led(int led, int on);
int do_inhibit_frame(int onoff);

extern void initpseudodevices(void);
extern void closepseudodevices(void);
extern void appw_init(struct Window *W);
extern void appw_exit(void);
extern void appw_events(void);

BOOL has_p96_mode( uae_u32 width, uae_u32 height, int depth, int max_modes );

void refresh_aga( void );
void initialize_gfxvidinfo_width_height( void );
void add_native_modes( int depth, int *count );
void p96_conv_all( void );
int init_comp_one( struct Window *W, ULONG output_depth, struct RastPort *rp, int w, int h );
void init_comp( struct Window *W );
static APTR setup_p96_buffer (struct vidbuf_description *gfxinfo);

extern int ievent_alive;

#define max(a,b) ((a)>(b)?(a):(b))

/***************************************************************************
 *
 * Default hotkeys
 *
 * We need a better way of doing this. ;-)
 */
static struct uae_hotkeyseq ami_hotkeys[] =
{
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_Q, -1,       INPUTEVENT_SPC_QUIT) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_R, -1,       INPUTEVENT_SPC_SOFTRESET) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_LSH, AK_R,   INPUTEVENT_SPC_HARDRESET) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_D, -1,       INPUTEVENT_SPC_ENTERDEBUGGER) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_S, -1,       INPUTEVENT_SPC_TOGGLEFULLSCREEN) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_G, -1,       INPUTEVENT_SPC_TOGGLEMOUSEGRAB) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_I, -1,       INPUTEVENT_SPC_INHIBITSCREEN) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_P, -1,       INPUTEVENT_SPC_SCREENSHOT) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_A, -1,       INPUTEVENT_SPC_SWITCHINTERPOL) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NPADD, -1,   INPUTEVENT_SPC_INCRFRAMERATE) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NPSUB, -1,   INPUTEVENT_SPC_DECRFRAMERATE) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_F1, -1,      INPUTEVENT_SPC_FLOPPY0) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_F2, -1,      INPUTEVENT_SPC_FLOPPY1) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_F3, -1,      INPUTEVENT_SPC_FLOPPY2) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_F4, -1,      INPUTEVENT_SPC_FLOPPY3) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_F5, -1,      INPUTEVENT_SPC_STATERESTOREDIALOG) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_LSH, AK_F1,  INPUTEVENT_SPC_EFLOPPY0) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_LSH, AK_F2,  INPUTEVENT_SPC_EFLOPPY1) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_LSH, AK_F3,  INPUTEVENT_SPC_EFLOPPY2) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_LSH, AK_F4,  INPUTEVENT_SPC_EFLOPPY3) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_LSH, AK_F5,  INPUTEVENT_SPC_STATESAVEDIALOG) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP0, -1,     INPUTEVENT_SPC_STATERESTORE) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP1, -1,     INPUTEVENT_SPC_STATERESTORE1) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP2, -1,     INPUTEVENT_SPC_STATERESTORE2) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP3, -1,     INPUTEVENT_SPC_STATERESTORE3) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP4, -1,     INPUTEVENT_SPC_STATERESTORE4) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP5, -1,     INPUTEVENT_SPC_STATERESTORE5) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP6, -1,     INPUTEVENT_SPC_STATERESTORE6) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP7, -1,     INPUTEVENT_SPC_STATERESTORE7) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP8, -1,     INPUTEVENT_SPC_STATERESTORE8) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_NP9, -1,     INPUTEVENT_SPC_STATERESTORE9) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP0, INPUTEVENT_SPC_STATESAVE) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP1, INPUTEVENT_SPC_STATESAVE1) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP2, INPUTEVENT_SPC_STATESAVE2) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP3, INPUTEVENT_SPC_STATESAVE3) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP4, INPUTEVENT_SPC_STATESAVE4) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP5, INPUTEVENT_SPC_STATESAVE5) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP6, INPUTEVENT_SPC_STATESAVE6) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP7, INPUTEVENT_SPC_STATESAVE7) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP8, INPUTEVENT_SPC_STATESAVE8) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_RSH, AK_NP9, INPUTEVENT_SPC_STATESAVE9) },
    { MAKE_HOTKEYSEQ (AK_CTRL, AK_LALT, AK_F, -1,       INPUTEVENT_SPC_FREEZEBUTTON) },
    { HOTKEYS_END }
};

/****************************************************************************
 *
 * Hotkey-Verwaltung fuer die GUI (Seite "Shortcuts")
 *
 * Die Tabelle ami_hotkeys[] oben bleibt die Standardbelegung. Die GUI kann
 * einzelne Eintraege aendern (ami_hk_set); gespeichert wird in
 * PROGDIR:E-UAE.hotkeys, beim Start der Grafikausgabe wird die Datei wieder
 * eingelesen. Eine Sequenz besteht aus bis zu 3 Sondertasten plus einer Taste;
 * die Sondertasten koennen in beliebiger Reihenfolge gedrueckt werden, die
 * Taste kommt zuletzt (match_hotkey_sequence() in hotkeys.c). Geprueft wird
 * die physische Sondertaste (siehe IDCMP_RAWKEY): "LAlt" = Alt-Taste,
 * "LAmiga" = linke Amiga-/Windows-Taste.
 */
#define HK_MAX       64
#define HK_FILE      "PROGDIR:E-UAE.hotkeys"

static struct uae_hotkeyseq ami_hotkeys_default[HK_MAX];

/* Tasten, deren Druck an den emulierten Amiga ging (fuer das Loslassen
 * nach einem Hotkey, siehe IDCMP_RAWKEY) */
static unsigned char hk_key_sent[128];
static int hk_inited, hk_count;

static const struct { const char *token; int code; } hk_mods[] = {
    { "Ctrl", AK_CTRL }, { "LAlt", AK_LALT }, { "RAlt", AK_RALT },
    { "LAmiga", AK_LAMI }, { "RAmiga", AK_RAMI }, { "LShift", AK_LSH }, { "RShift", AK_RSH }
};
#define HK_NMODS ((int)(sizeof hk_mods / sizeof hk_mods[0]))

static const struct { const char *token; const char *label; int event; } hk_actions[] = {
    { "QUIT",        "Quit E-UAE",                  INPUTEVENT_SPC_QUIT },
    { "SOFTRESET",   "Soft reset",                  INPUTEVENT_SPC_SOFTRESET },
    { "HARDRESET",   "Hard reset",                  INPUTEVENT_SPC_HARDRESET },
    { "DEBUGGER",    "Enter debugger",              INPUTEVENT_SPC_ENTERDEBUGGER },
    { "FULLSCREEN",  "Toggle fullscreen",           INPUTEVENT_SPC_TOGGLEFULLSCREEN },
    { "MOUSEGRAB",   "Toggle mouse grab",           INPUTEVENT_SPC_TOGGLEMOUSEGRAB },
    { "INHIBIT",     "Inhibit screen drawing",      INPUTEVENT_SPC_INHIBITSCREEN },
    { "SCREENSHOT",  "Screenshot",                  INPUTEVENT_SPC_SCREENSHOT },
    { "INTERPOL",    "Switch sound interpolation",  INPUTEVENT_SPC_SWITCHINTERPOL },
    { "FRAMESKIP_UP","Increase frame skip",         INPUTEVENT_SPC_INCRFRAMERATE },
    { "FRAMESKIP_DN","Decrease frame skip",         INPUTEVENT_SPC_DECRFRAMERATE },
    { "DF0_INSERT",  "Insert disk in DF0",          INPUTEVENT_SPC_FLOPPY0 },
    { "DF1_INSERT",  "Insert disk in DF1",          INPUTEVENT_SPC_FLOPPY1 },
    { "DF2_INSERT",  "Insert disk in DF2",          INPUTEVENT_SPC_FLOPPY2 },
    { "DF3_INSERT",  "Insert disk in DF3",          INPUTEVENT_SPC_FLOPPY3 },
    { "DF0_EJECT",   "Eject disk from DF0",         INPUTEVENT_SPC_EFLOPPY0 },
    { "DF1_EJECT",   "Eject disk from DF1",         INPUTEVENT_SPC_EFLOPPY1 },
    { "DF2_EJECT",   "Eject disk from DF2",         INPUTEVENT_SPC_EFLOPPY2 },
    { "DF3_EJECT",   "Eject disk from DF3",         INPUTEVENT_SPC_EFLOPPY3 },
    { "LOADDIALOG",  "Load savestate (requester)",  INPUTEVENT_SPC_STATERESTOREDIALOG },
    { "SAVEDIALOG",  "Save savestate (requester)",  INPUTEVENT_SPC_STATESAVEDIALOG },
    { "LOADSTATE0",  "Load state slot 0",           INPUTEVENT_SPC_STATERESTORE },
    { "LOADSTATE1",  "Load state slot 1",           INPUTEVENT_SPC_STATERESTORE1 },
    { "LOADSTATE2",  "Load state slot 2",           INPUTEVENT_SPC_STATERESTORE2 },
    { "LOADSTATE3",  "Load state slot 3",           INPUTEVENT_SPC_STATERESTORE3 },
    { "LOADSTATE4",  "Load state slot 4",           INPUTEVENT_SPC_STATERESTORE4 },
    { "LOADSTATE5",  "Load state slot 5",           INPUTEVENT_SPC_STATERESTORE5 },
    { "LOADSTATE6",  "Load state slot 6",           INPUTEVENT_SPC_STATERESTORE6 },
    { "LOADSTATE7",  "Load state slot 7",           INPUTEVENT_SPC_STATERESTORE7 },
    { "LOADSTATE8",  "Load state slot 8",           INPUTEVENT_SPC_STATERESTORE8 },
    { "LOADSTATE9",  "Load state slot 9",           INPUTEVENT_SPC_STATERESTORE9 },
    { "SAVESTATE0",  "Save state slot 0",           INPUTEVENT_SPC_STATESAVE },
    { "SAVESTATE1",  "Save state slot 1",           INPUTEVENT_SPC_STATESAVE1 },
    { "SAVESTATE2",  "Save state slot 2",           INPUTEVENT_SPC_STATESAVE2 },
    { "SAVESTATE3",  "Save state slot 3",           INPUTEVENT_SPC_STATESAVE3 },
    { "SAVESTATE4",  "Save state slot 4",           INPUTEVENT_SPC_STATESAVE4 },
    { "SAVESTATE5",  "Save state slot 5",           INPUTEVENT_SPC_STATESAVE5 },
    { "SAVESTATE6",  "Save state slot 6",           INPUTEVENT_SPC_STATESAVE6 },
    { "SAVESTATE7",  "Save state slot 7",           INPUTEVENT_SPC_STATESAVE7 },
    { "SAVESTATE8",  "Save state slot 8",           INPUTEVENT_SPC_STATESAVE8 },
    { "SAVESTATE9",  "Save state slot 9",           INPUTEVENT_SPC_STATESAVE9 },
    { "FREEZE",      "Freeze button (cartridge)",   INPUTEVENT_SPC_FREEZEBUTTON },
};
#define HK_NACTIONS ((int)(sizeof hk_actions / sizeof hk_actions[0]))

static const struct { const char *name; int code; } hk_keys[] = {
    { "A", AK_A }, { "B", AK_B }, { "C", AK_C }, { "D", AK_D }, { "E", AK_E }, { "F", AK_F },
    { "G", AK_G }, { "H", AK_H }, { "I", AK_I }, { "J", AK_J }, { "K", AK_K }, { "L", AK_L },
    { "M", AK_M }, { "N", AK_N }, { "O", AK_O }, { "P", AK_P }, { "Q", AK_Q }, { "R", AK_R },
    { "S", AK_S }, { "T", AK_T }, { "U", AK_U }, { "V", AK_V }, { "W", AK_W }, { "X", AK_X },
    { "Y", AK_Y }, { "Z", AK_Z },
    { "0", AK_0 }, { "1", AK_1 }, { "2", AK_2 }, { "3", AK_3 }, { "4", AK_4 },
    { "5", AK_5 }, { "6", AK_6 }, { "7", AK_7 }, { "8", AK_8 }, { "9", AK_9 },
    { "F1", AK_F1 }, { "F2", AK_F2 }, { "F3", AK_F3 }, { "F4", AK_F4 }, { "F5", AK_F5 },
    { "F6", AK_F6 }, { "F7", AK_F7 }, { "F8", AK_F8 }, { "F9", AK_F9 }, { "F10", AK_F10 },
    { "NP0", AK_NP0 }, { "NP1", AK_NP1 }, { "NP2", AK_NP2 }, { "NP3", AK_NP3 }, { "NP4", AK_NP4 },
    { "NP5", AK_NP5 }, { "NP6", AK_NP6 }, { "NP7", AK_NP7 }, { "NP8", AK_NP8 }, { "NP9", AK_NP9 },
    { "NP+", AK_NPADD }, { "NP-", AK_NPSUB }, { "NP*", AK_NPMUL }, { "NP/", AK_NPDIV }, { "NP.", AK_NPDEL },
    { "Up", AK_UP }, { "Down", AK_DN }, { "Left", AK_LF }, { "Right", AK_RT },
    { "Space", AK_SPC }, { "Backspace", AK_BS }, { "Tab", AK_TAB }, { "Enter", AK_ENT },
    { "Return", AK_RET }, { "Esc", AK_ESC }, { "Del", AK_DEL }, { "Help", AK_HELP },
    { "[", AK_LBRACKET }, { "]", AK_RBRACKET }, { ";", AK_SEMICOLON }, { ",", AK_COMMA },
    { ".", AK_PERIOD }, { "/", AK_SLASH }, { "\\", AK_BACKSLASH }, { "'", AK_QUOTE },
    { "#", AK_NUMBERSIGN }, { "<", AK_LTGT }, { "`", AK_BACKQUOTE }, { "-", AK_MINUS }, { "=", AK_EQUAL }
};
#define HK_NKEYS ((int)(sizeof hk_keys / sizeof hk_keys[0]))

static void hk_init (void)
{
    int n = 0;

    if (hk_inited)
	return;
    while (ami_hotkeys[n].event && n < HK_MAX - 1)
	n++;
    memcpy (ami_hotkeys_default, ami_hotkeys, (n + 1) * sizeof ami_hotkeys[0]);
    hk_count  = n;
    hk_inited = 1;
}

static int hk_action_index (int event)
{
    int i;
    for (i = 0; i < HK_NACTIONS; i++)
	if (hk_actions[i].event == event)
	    return i;
    return -1;
}

int ami_hk_count (void)
{
    hk_init ();
    return hk_count;
}

const char *ami_hk_label (int i)
{
    int a;
    hk_init ();
    if (i < 0 || i >= hk_count)
	return "";
    a = hk_action_index (ami_hotkeys[i].event);
    return a >= 0 ? hk_actions[a].label : "?";
}

/* mods: Bitmaske (Bit n = hk_mods[n]); key: Tastencode oder -1 */
void ami_hk_get (int i, int *mods, int *key)
{
    int j, k, m = 0, last = -1;

    hk_init ();
    *mods = 0;
    *key  = -1;
    if (i < 0 || i >= hk_count)
	return;
    for (j = 0; j < HOTKEYSEQ_MAXKEYS; j++) {
	uae_u16 c = ami_hotkeys[i].keyseq[j];
	int is_mod = 0;

	if (c == (uae_u16) -1)
	    break;
	for (k = 0; k < HK_NMODS; k++)
	    if (hk_mods[k].code == c) {
		m |= 1 << k;
		is_mod = 1;
	    }
	if (!is_mod)
	    last = c;
    }
    *mods = m;
    *key  = last;
}

/* 0 = ok, -1 = ungueltig (keine Taste / mehr als 3 Sondertasten),
 * -2 = keine Sondertaste (normale Tasten wuerden dem Amiga weggenommen) */
int ami_hk_set (int i, int mods, int key)
{
    uae_u16 seq[HOTKEYSEQ_MAXKEYS];
    int j, n = 0;

    hk_init ();
    if (i < 0 || i >= hk_count || key < 0)
	return -1;
    if (!(mods & ((1 << HK_NMODS) - 1)))
	return -2;
    for (j = 0; j < HK_NMODS; j++)
	if (mods & (1 << j)) {
	    if (n >= HOTKEYSEQ_MAXKEYS - 1)
		return -1;
	    seq[n++] = hk_mods[j].code;
	}
    seq[n++] = key;
    for (j = n; j < HOTKEYSEQ_MAXKEYS; j++)
	seq[j] = (uae_u16) -1;
    for (j = 0; j < HOTKEYSEQ_MAXKEYS; j++)
	ami_hotkeys[i].keyseq[j] = seq[j];
    reset_hotkeys ();
    return 0;
}

/* Index eines anderen Eintrags mit derselben Kombination oder -1 */
int ami_hk_find (int mods, int key, int exclude)
{
    int i, m, k;

    hk_init ();
    for (i = 0; i < hk_count; i++) {
	if (i == exclude)
	    continue;
	ami_hk_get (i, &m, &k);
	if (m == mods && k == key)
	    return i;
    }
    return -1;
}

void ami_hk_default (int i)
{
    hk_init ();
    if (i < 0 || i >= hk_count)
	return;
    memcpy (ami_hotkeys[i].keyseq, ami_hotkeys_default[i].keyseq, sizeof ami_hotkeys[i].keyseq);
    reset_hotkeys ();
}

void ami_hk_default_all (void)
{
    int i;
    hk_init ();
    for (i = 0; i < hk_count; i++)
	ami_hk_default (i);
}

int ami_hk_nkeys (void)                     { return HK_NKEYS; }
const char *ami_hk_keyname_at (int n)       { return n >= 0 && n < HK_NKEYS ? hk_keys[n].name : ""; }
int ami_hk_keycode_at (int n)               { return n >= 0 && n < HK_NKEYS ? hk_keys[n].code : -1; }

const char *ami_hk_keyname (int code)
{
    int i;
    for (i = 0; i < HK_NKEYS; i++)
	if (hk_keys[i].code == code)
	    return hk_keys[i].name;
    return "?";
}

/* Datei: eine Zeile je Eintrag, z. B.  "QUIT: Ctrl LAlt Q" */
int ami_hk_save (void)
{
    FILE *f;
    int i;

    hk_init ();
    f = fopen (HK_FILE, "w");
    if (!f)
	return -1;
    fprintf (f, "; E-UAE hotkeys (edited on the Shortcuts page of the GUI).\n"
		"; Format:  ACTION: modifiers... key   (modifiers: Ctrl LAlt RAlt LAmiga RAmiga LShift RShift)\n");
    for (i = 0; i < hk_count; i++) {
	int a = hk_action_index (ami_hotkeys[i].event), m, k, j;

	if (a < 0)
	    continue;
	ami_hk_get (i, &m, &k);
	fprintf (f, "%s:", hk_actions[a].token);
	for (j = 0; j < HK_NMODS; j++)
	    if (m & (1 << j))
		fprintf (f, " %s", hk_mods[j].token);
	fprintf (f, " %s\n", ami_hk_keyname (k));
    }
    return fclose (f) == 0 ? 0 : -1;
}

/* Fehlt die Datei, bleibt die Standardbelegung. Ungueltige Zeilen werden ignoriert. */
int ami_hk_load (void)
{
    FILE *f;
    char line[160];

    hk_init ();
    f = fopen (HK_FILE, "r");
    if (!f)
	return 0;
    while (fgets (line, sizeof line, f)) {
	char *p = line, *colon, *word;
	int a, i, mods = 0, key = -1, ok = 1;

	if (*p == ';' || *p == '\n' || *p == '\r' || *p == '#')
	    continue;
	colon = strchr (p, ':');
	if (!colon)
	    continue;
	*colon = '\0';
	while (*p == ' ' || *p == '\t')
	    p++;
	for (a = 0; a < HK_NACTIONS; a++)
	    if (strcasecmp (p, hk_actions[a].token) == 0)
		break;
	if (a == HK_NACTIONS)
	    continue;
	for (i = 0; i < hk_count; i++)
	    if (ami_hotkeys[i].event == hk_actions[a].event)
		break;
	if (i == hk_count)
	    continue;

	p = colon + 1;
	while ((word = strtok (p, " \t\r\n")) != NULL) {
	    int k, found = 0;

	    p = NULL;
	    for (k = 0; k < HK_NMODS && !found; k++)
		if (strcasecmp (word, hk_mods[k].token) == 0) {
		    mods |= 1 << k;
		    found = 1;
		}
	    for (k = 0; k < HK_NKEYS && !found; k++)
		if (strcasecmp (word, hk_keys[k].name) == 0) {
		    key = hk_keys[k].code;
		    found = 1;
		}
	    if (!found)
		ok = 0;
	}
	if (ok && key >= 0)
	    ami_hk_set (i, mods, key);
    }
    fclose (f);
    return 1;
}

/****************************************************************************/

bool p96_gfx_updated = false;
/* v16: composite the RTG picture at the next frame even if nothing changed
 * (window opened, resized, refreshed, screen switched) */
bool p96_force_present = true;
bool p96_palette_updated = false;
bool p96_update_format = false;

int p96_xoffset = 0;
int p96_yoffset = 0;
bool is_p96_dest_offset = false;

void palette_notify(struct MyCLUTEntry *pal, uint32 num)
{
	p96_palette_updated = true;
}

extern UBYTE cidx[4][8*4096];

//
// Dummy buffer locking methods
//

static int dummy_lock (struct vidbuf_description *gfxinfo)
{
	return 1;
}

static void dummy_unlock (struct vidbuf_description *gfxinfo)
{
}

static void dummy_flush_screen (struct vidbuf_description *gfxinfo, int first_line, int last_line)
{
}

/*
 * Buffer methods for planar screens with no dithering.
 *
 * This uses a delta buffer to reduce the overhead of doing the chunky-to-planar
 * conversion required.
 */
STATIC_INLINE void flush_line_planar_nodither (struct vidbuf_description *gfxinfo, int line_no)
{
	int xs = 0;
	int len;
	int offset = line_no * gfxinfo->rowbytes;
	uae_u8 *src = gfxinfo->bufmem + offset;
	uae_u8 *dst = oldpixbuf + offset;

	while (xs < gfxinfo->width && src[xs] == dst[xs])
		xs++;
	if (xs == gfxinfo->width)
		return;

	len = gfxinfo->width - xs;
	while (len > 0 && src[xs + len - 1] == dst[xs + len - 1])
		len--;

	src += xs;
	dst += xs;

	/* Copy changed pixels to delta buffer */
	CopyMem (src, dst, len);

	/* Blit changed pixels to the display */
	WritePixelLine8 (draw_aga_RP, xs + XOffset, line_no + YOffset, len, dst, TempRPort);
}

static void flush_block_planar_nodither (struct vidbuf_description *gfxinfo, int first_line, int last_line)
{
    int line_no;

    for (line_no = first_line; line_no <= last_line; line_no++)
	flush_line_planar_nodither (gfxinfo, line_no);
}

/*
 * Buffer methods for planar screens with dithering.
 *
 * This uses a delta buffer to reduce the overhead of doing the chunky-to-planar
 * conversion required.
 */
STATIC_INLINE void flush_line_planar_dither (struct vidbuf_description *gfxinfo, int line_no)
{
    int xs = 0;
    int len;
    int dither_len;
    int offset = line_no * gfxinfo->rowbytes;
    uae_u16 *src = (uae_u16 *)(gfxinfo->bufmem + offset);
    uae_u16 *dst = (uae_u16 *)(oldpixbuf + offset);

    /* Find first pixel changed on this line */
    while (xs < gfxinfo->width && src[xs] == dst[xs])
	xs++;
    if (xs == gfxinfo->width)
	return;

    len = gfxinfo->width - xs;
    while (len > 0 && src[xs + len - 1] == dst[xs + len - 1])
	len--;

    src += xs;
    dst += xs;

    /* Copy changed pixels to delta buffer */
    CopyMem (src, dst, len * sizeof(*src));

    /* Dither changed pixels to Line buffer */
    dither_len = (len + 3) & ~3;
    DitherLine (Line, src, xs, line_no, dither_len, 8);

    /* Blit dithered pixels from Line buffer to the display */
    WritePixelLine8 ( draw_aga_RP, xs + XOffset, line_no + YOffset, len, Line, TempRPort);
}

static void flush_block_planar_dither (struct vidbuf_description *gfxinfo, int first_line, int last_line)
{
    int line_no;

    for (line_no = first_line; line_no <= last_line; line_no++)
	flush_line_planar_dither (gfxinfo, line_no);
}

/*
 * Buffer methods for HAM screens.
 */
STATIC_INLINE void flush_line_ham (struct vidbuf_description *gfxinfo, int line_no)
{
    int     len = gfxinfo->width;
    uae_u8 *src = gfxinfo->bufmem + (line_no * gfxinfo->rowbytes);

    ham_conv ((void*) src, Line, len);
    WritePixelLine8 (draw_aga_RP, 0, line_no, len, Line, TempRPort);

    return;
}

static void flush_block_ham (struct vidbuf_description *gfxinfo, int first_line, int last_line)
{
    int line_no;
    for (line_no = first_line; line_no <= last_line; line_no++) flush_line_ham (gfxinfo, line_no);
}


static void flush_line_cgx_v41 (struct vidbuf_description *gfxinfo, int line_no)
{
	if (draw_aga_RP -> BitMap)
	{
		WritePixelArray (CybBuffer,
			 0 , line_no,
			 gfxinfo->rowbytes,
			COMP_FMT_SRC,
			 draw_aga_RP,
			 XOffset,
			 YOffset + line_no,
			 gfxinfo->width,
			 1);
	}
}

static void flush_block_cgx_v41 (struct vidbuf_description *gfxinfo, int first_line, int last_line)
{
	if (draw_aga_RP -> BitMap)
	{
		WritePixelArray (CybBuffer,
			0 , first_line,
			gfxinfo->rowbytes,
			COMP_FMT_SRC,
			draw_aga_RP,
			XOffset,
			YOffset + first_line,
			gfxinfo->width,
			last_line - first_line + 1  );
	}
}


/****************************************************************************/

static void flush_clear_screen_gfxlib (struct vidbuf_description *gfxinfo)
{
	if (draw_aga_RP -> BitMap)
	{
		if (output_is_true_color)
		{
			RectFillColor (draw_aga_RP, W->BorderLeft, W->BorderTop,
				    W->Width - W->BorderLeft - W->BorderRight,
				    W->Height - W->BorderTop - W->BorderBottom,
				    0);
		}
		else
		{
			SetAPen  (draw_aga_RP, get_nearest_color (0,0,0));
			RectFill (draw_aga_RP, W->BorderLeft, W->BorderTop, W->Width - W->BorderRight, W->Height - W->BorderBottom);
		}
	}
	if (use_delta_buffer)  memset (oldpixbuf, 0, gfxinfo->rowbytes * gfxinfo->height);
}

/****************************************************************************/


static int RPDepth (struct RastPort *RP)
{
	if (output_is_true_color)
	{
		return GetBitMapAttr (RP->BitMap, (LONG)BMA_DEPTH);
	}
	else
		return RP->BitMap->Depth;
}

/****************************************************************************/

static int get_color (int r, int g, int b, xcolnr *cnp)
{
    int col;

    if (currprefs.amiga_use_grey)
	r = g = b = (77 * r + 151 * g + 29 * b) / 16;
    else {
	r *= 0x11;
	g *= 0x11;
	b *= 0x11;
    }

    r *= 0x01010101;
    g *= 0x01010101;
    b *= 0x01010101;
    col = ObtainColor (r, g, b);

    if (col == -1) {
	get_color_failed = 1;
	return 0;
    }

    *cnp = col;
    return 1;
}

/****************************************************************************/
/*
 * FIXME: find a better way to determine closeness of colors (closer to
 * human perception).
 */
static __inline__ void rgb2xyz (int r, int g, int b,	int *x, int *y, int *z)
{
    *x = r * 1024 - (g + b) * 512;
    *y = 886 * (g - b);
    *z = (r + g + b) * 341;
}

static __inline__ int calc_err (int r1, int g1, int b1, int r2, int g2, int b2)
{
    int x1, y1, z1, x2, y2, z2;

    rgb2xyz (r1, g1, b1, &x1, &y1, &z1);
    rgb2xyz (r2, g2, b2, &x2, &y2, &z2);
    x1 -= x2; y1 -= y2; z1 -= z2;
    return x1 * x1 + y1 * y1 + z1 * z1;
}

/****************************************************************************/

static int get_nearest_color (int r, int g, int b)
{
    int i, best, err, besterr;
    int colors;
    int br=0,bg=0,bb=0;

   if (currprefs.amiga_use_grey)
	r = g = b = (77 * r + 151 * g + 29 * b) / 256;

    best    = 0;
    besterr = calc_err (0, 0, 0, 15, 15, 15);
    colors  = is_halfbrite ? 32 :(1 << RPDepth (draw_aga_RP));

    for (i = 0; i < colors; i++) {
	long rgb;
	int cr, cg, cb;

	rgb = GetRGB4 (CM, i);

	cr = (rgb >> 8) & 15;
	cg = (rgb >> 4) & 15;
	cb = (rgb >> 0) & 15;

	err = calc_err (r, g, b, cr, cg, cb);

	if(err < besterr) {
		best = i;
		besterr = err;
		br = cr; bg = cg; bb = cb;
	}

	if (is_halfbrite) {
		cr /= 2; cg /= 2; cb /= 2;
		err = calc_err (r, g, b, cr, cg, cb);
		if (err < besterr) {
		best = i + 32;
		besterr = err;
		br = cr; bg = cg; bb = cb;
		}
	}
    }
    return best;
}

/****************************************************************************/

static int init_true_colors_output (const struct RastPort *rp)
{
	int pixfmt;
	int found = TRUE;

	if (!rp)
	{
		printf("%s:%d: unexpected rp=NULL, function failed\n");
		return 0;
	}

	if (!rp->BitMap)
	{
		printf("%s:%d: unexpected rp->BitMap=NULL, function failed\n");
		return 0;
	}

	pixfmt = GetBitMapAttr (rp->BitMap, (LONG)BMA_PIXELFORMAT);

	/* v17: only the 16-bit PC formats set this - reset it for every new
	 * output, else it stayed on after a 16-bit PC screen (e.g. fullscreen
	 * on a Radeon) and the next 32-bit window got byte-swapped colours
	 * (blue lost, red/green swapped: everything yellow) */
	byte_swap_16bit = FALSE;

	switch (pixfmt)
	{
#ifdef WORDS_BIGENDIAN
		case PIXF_R5G5B5PC:
			byte_swap_16bit = TRUE;
		case PIXF_R5G5B5:
			redbits  = 5;  greenbits  = 5; bluebits  = 5;
			redshift = 10; greenshift = 5; blueshift = 0;
			break;
		case PIXF_R5G6B5PC:
			byte_swap_16bit = TRUE;
		case PIXF_R5G6B5:
			redbits  = 5;  greenbits  = 6;  bluebits  = 5;
			redshift = 11; greenshift = 5;  blueshift = 0;
			break;
		case PIXF_R8G8B8A8:
			redbits  = 8;  greenbits  = 8;  bluebits  = 8;
			redshift = 24; greenshift = 16; blueshift = 8;
			break;
		case PIXF_B8G8R8A8:
			redbits  = 8;  greenbits  = 8;  bluebits  = 8;
			redshift = 8;  greenshift = 16; blueshift = 24;
			break;
		case PIXF_A8R8G8B8:
			redbits  = 8;  greenbits  = 8;  bluebits  = 8;
			redshift = 16; greenshift = 8;  blueshift = 0;
			break;
#else
		case PIXF_R5G5B5:
			byte_swap_16bit = TRUE;
		case PIXF_R5G5B5PC:
			redbits  = 5;  greenbits  = 5;  bluebits  = 5;
			redshift = 10; greenshift = 5;  blueshift = 0;
			break;
		case PIXF_R5G6B5:
			byte_swap_16bit = TRUE;
		case PIXF_R5G6B5PC:
			redbits  = 5;  greenbits  = 6;  bluebits  = 5;
			redshift = 11; greenshift = 5;  blueshift = 0;
			break;
		case PIXF_B8G8R8A8:
			redbits  = 8;  greenbits  = 8;  bluebits  = 8;
			redshift = 16; greenshift = 8;  blueshift = 0;
			break;
		case PIXF_A8R8G8B8:
			redbits  = 8;  greenbits  = 8;  bluebits  = 8;
			redshift = 8;  greenshift = 16; blueshift = 24;
			break;
#endif
		default:
			redbits  = 0;  greenbits  = 0;  bluebits  = 0;
			redshift = 0;  greenshift = 0;  blueshift = 0;
			found = FALSE;
			break;
	}

	redmask =  ((1<<redbits)-1) << (8 - redbits);
	greenmask = ((1<<greenbits)-1) << (8 - greenbits);
	bluemask = ((1<<bluebits)-1) << (8 - bluebits);

	if (found)
	{
    		alloc_colors64k (redbits,  greenbits,  bluebits,
			 redshift, greenshift, blueshift,
			 0, 0, 0, byte_swap_16bit);

		write_log ("AMIGFX: Using a %d-bit true-colour display.\n", redbits + greenbits + bluebits);
		write_log ("AMIGFX: pixfmt %d, shifts r%d g%d b%d, byteswap %d, COMP_FMT_SRC %lu, linedbl %d\n",
			   pixfmt, redshift, greenshift, blueshift, (int) byte_swap_16bit,
			   (unsigned long) COMP_FMT_SRC, (int) currprefs.gfx_linedbl);
	}
	else write_log ("AMIGFX: Unsupported pixel format.\n");

	return found;
}


static int init_colors (void)
{
	int success = TRUE;

	if (need_dither)
	{
		/* first try color allocation */
		int bitdepth = usepub ? 8 : RPDepth (W -> RPort);
		int maxcol;

		if (!currprefs.amiga_use_grey && bitdepth >= 3)

		do
		{
			get_color_failed = 0;
			setup_dither (bitdepth, get_color);

			if (get_color_failed) ReleaseColors ();
		} while (get_color_failed && --bitdepth >= 3);

		if( !currprefs.amiga_use_grey && bitdepth >= 3)
		{
			write_log ("AMIGFX: Color dithering with %d bits\n", bitdepth);
			return 1;
		}

		// if that fail then try grey allocation //
		maxcol = 1 << (usepub ? 8 : RPDepth (draw_aga_RP));

		do
		{
			get_color_failed = 0;
   			setup_greydither_maxcol (maxcol, get_color);
			if (get_color_failed) ReleaseColors ();
		} while (get_color_failed && --maxcol >= 2);

		// extra pass with approximated colors //
		if (get_color_failed)
		do
		{
			maxcol=2;
			use_approx_color = 1;
			get_color_failed = 0;
			setup_greydither_maxcol (maxcol, get_color);
			if (get_color_failed) ReleaseColors ();
		} while (get_color_failed && --maxcol >= 2);

		if (maxcol >= 2)
		{
			write_log ("AMIGFX: Grey dithering with %d shades.\n", maxcol);
				return 1;
		}

		return 0; // everything failed :-( //
	}

	// No dither //
	switch (RPDepth (W -> RPort))
	{
		case 6:
			if (is_halfbrite)
			{
				static int tab[]= {
				0x000, 0x00f, 0x0f0, 0x0ff, 0x08f, 0x0f8, 0xf00, 0xf0f,
				0x80f, 0xff0, 0xfff, 0x88f, 0x8f0, 0x8f8, 0x8ff, 0xf08,
				0xf80, 0xf88, 0xf8f, 0xff8, /* end of regular pattern */
				0xa00, 0x0a0, 0xaa0, 0x00a, 0xa0a, 0x0aa, 0xaaa,
				0xfaa, 0xf6a, 0xa80, 0x06a, 0x6af
			};

			int i;
			for (i = 0; i < 32; ++i)
				get_color (tab[i] >> 8, (tab[i] >> 4) & 15, tab[i] & 15, xcolors);

			for (i = 0; i < 4096; ++i)
			{
				uae_u32 val = get_nearest_color (i >> 8, (i >> 4) & 15, i & 15);
				xcolors[i] = val * 0x01010101;
			}

			write_log ("AMIGFX: Using 32 colours and half-brite\n");
			break;
		} else if (is_ham) {
			int i;
			for (i = 0; i < 16; ++i)
				get_color (i, i, i, xcolors);
			write_log ("AMIGFX: Using 12 bits pseudo-truecolor (HAM).\n");
			alloc_colors64k (4, 4, 4, 10, 5, 0, 0, 0, 0, 0);
			return init_ham ();
		}
		/* Fall through if !is_halfbrite && !is_ham */
	case 1: case 2: case 3: case 4: case 5: case 7: case 8:

		ReleaseColors ();

		{
			int maxcol;
			maxcol = 1 << RPDepth (W -> RPort);
			maxcol = maxcol > 4096 ? 4096 : maxcol;

			if (maxcol >= 8 && !currprefs.amiga_use_grey)
			{
				do
				{
					get_color_failed = 0;
					setup_maxcol (maxcol);
					alloc_colors256 (get_color);

					if (get_color_failed)	ReleaseColors ();

				} while (get_color_failed && --maxcol >= 8);
			}
			else
			{
				int i;
				for (i = 0; i < maxcol; ++i)
				{
					get_color ((i * 15)/(maxcol - 1), (i * 15)/(maxcol - 1), (i * 15)/(maxcol - 1), xcolors);
				}
			}

			write_log ("AMIGFX: Using %d colours.\n", maxcol);
			for (maxcol = 0; maxcol < 4096; ++maxcol)
			{
				int val = get_nearest_color (maxcol >> 8, (maxcol >> 4) & 15, maxcol & 15);
				xcolors[maxcol] = val * 0x01010101;
			}
		}
		break;

	default:

		success = init_true_colors_output ( draw_aga_RP );
		break;

    }
    return success;
}

/****************************************************************************/

static APTR blank_pointer;

/*
 * Initializes a pointer object containing a blank pointer image.
 * Used for hiding the mouse pointer
 */
static void init_pointer (void)
{
    static struct BitMap bitmap;
    static UWORD	 row[2] = {0, 0};

    InitBitMap (&bitmap, 2, 16, 1);
    bitmap.Planes[0] = (PLANEPTR) &row[0];
    bitmap.Planes[1] = (PLANEPTR) &row[1];

    blank_pointer = NewObject (NULL, POINTERCLASS,
				   POINTERA_BitMap,	(ULONG)&bitmap,
				   POINTERA_WordWidth,	1,
				   TAG_DONE);

    if (!blank_pointer)
	write_log ("Warning: Unable to allocate blank mouse pointer.\n");
}

/*
 * Free up blank pointer object
 */
static void free_pointer (void)
{
	if (blank_pointer)
	{
		DisposeObject (blank_pointer);
		blank_pointer = NULL;
	}
}

/*
 * Hide mouse pointer for window
 */
static void hide_pointer (struct Window *w)
{
	SetWindowPointer (w, WA_Pointer, (ULONG)blank_pointer, TAG_DONE);
}

/*
 * Restore default mouse pointer for window
 */
static void show_pointer (struct Window *w)
{
	SetWindowPointer (w, WA_Pointer, 0, TAG_DONE);
}

#ifdef __amigaos4__
/*
 * Grab mouse pointer under OS4.0. Needs to be called periodically
 * to maintain grabbed status.
 */
static void grab_pointer (struct Window *w)
{
	struct IBox box = {
		W->BorderLeft,
		W->BorderTop,
		W->Width  - W->BorderLeft - W->BorderRight,
		W->Height - W->BorderTop  - W->BorderBottom
	};

	SetWindowAttrs (W, WA_MouseLimits, &box, sizeof box);
	SetWindowAttrs (W, WA_GrabFocus, mouseGrabbed ? GRAB_TIMEOUT : 0, sizeof (ULONG));
}
#endif

/****************************************************************************/

typedef enum {
    DONT_KNOW = -1,
    INSIDE_WINDOW,
    OUTSIDE_WINDOW
} POINTER_STATE;

static POINTER_STATE pointer_state;

static POINTER_STATE get_pointer_state (const struct Window *w, int mousex, int mousey)
{
    POINTER_STATE new_state = OUTSIDE_WINDOW;

    /*
     * Is pointer within the bounds of the inner window?
     */
    if ((mousex >= w->BorderLeft)
     && (mousey >= w->BorderTop)
     && (mousex < (w->Width - w->BorderRight))
     && (mousey < (w->Height - w->BorderBottom))) {
	/*
	 * Yes. Now check whetehr the window is obscured by
	 * another window at the pointer position
	 */
	struct Screen *scr = w->WScreen;
	struct Layer  *layer;

	/* Find which layer the pointer is in */
	LockLayerInfo (&scr->LayerInfo);
	layer = WhichLayer (&scr->LayerInfo, scr->MouseX, scr->MouseY);
	UnlockLayerInfo (&scr->LayerInfo);

	/* Is this layer our window's layer? */
	if (layer == w->WLayer) {
		/*
		 * Yes. Therefore, pointer is inside the window.
		 */
		new_state = INSIDE_WINDOW;
	}
    }
    return new_state;
}

/*
 * v17: middle mouse button in window mode - end the mouse grab, show the
 * Workbench pointer and make another window on the screen active (the
 * backdrop/desktop window if there is one), so UAE no longer gets input.
 * The window is only chosen under the IBase lock; ActivateWindow() is
 * called after unlocking (Intuition functions must not run under it).
 */
static int middle_released;
/* v21: the host sends the wheel as IDCMP_EXTENDEDMOUSE; NewMouse raw keys
 * of the host (0x7A-0x7D) are then ignored, else every turn would count
 * twice. A host that only sends raw keys still works. */
static int wheel_ext_seen;

static void release_window (void)
{
	struct Window *w, *pick = NULL, *other = NULL;
	ULONG lock;

	if (!W)
		return;
#ifdef __amigaos4__
	if (mouseGrabbed) {
		mouseGrabbed = 0;
		grab_pointer (W);
	}
#endif
	show_pointer (W);
	pointer_state = DONT_KNOW;
	setmousebuttonstate (0, 2, 0);

	lock = LockIBase (0);
	for (w = W->WScreen->FirstWindow; w; w = w->NextWindow) {
		if (w == W)
			continue;
		if (w->Flags & WFLG_BACKDROP) {
			pick = w;
			break;
		}
		if (!other)
			other = w;
	}
	if (!pick)
		pick = other;
	UnlockIBase (lock);

	if (pick)
		ActivateWindow (pick);
}

/****************************************************************************/

/*
 * Try to find a CGX/P96 screen mode which suits the requested size and depth
 */

static ULONG find_rtg_mode (ULONG *width, ULONG *height, ULONG depth)
{
	struct DisplayInfo dispi;
	struct DimensionInfo di;

	ULONG ID           = INVALID_ID;
	ULONG best_mode      = INVALID_ID;
	ULONG best_width     = (ULONG) -1L;
	ULONG best_height    = (ULONG) -1L;

	ULONG largest_mode   = INVALID_ID;
	ULONG largest_width  = 0;
	ULONG largest_height = 0;

	while ((ID = NextDisplayInfo (ID)) != (ULONG)INVALID_ID)
	{
		dispi.PixelFormat = PIXF_NONE;
		if (
			(GetDisplayInfoData( NULL, &di, sizeof(di) , DTAG_DIMS, ID)) &&
			(GetDisplayInfoData( NULL, &dispi, sizeof(dispi) ,  DTAG_DISP, ID))
		)
		{
			ULONG cwidth  = di.Nominal.MaxX -di.Nominal.MinX +1;
			ULONG cheight = di.Nominal.MaxY -di.Nominal.MinY +1;;
			ULONG cdepth  = (di.MaxDepth == 24 ?  32 : di.MaxDepth);

			if (cdepth == depth && (depth != 32 || dispi.PixelFormat == PIXF_A8R8G8B8))
			{
				if (cheight >= largest_height && cwidth >= largest_width)
				{
					largest_mode = ID;
					largest_width = cwidth;
					largest_height = cheight;
				}

				if (cwidth >= *width && cheight >= *height)
				{
					if (cwidth <= best_width && cheight <= best_height)
					{
						best_width = cwidth;
						best_height = cheight;
						best_mode = ID;
					}
				}
			}
		}
	}

	if (best_mode != (ULONG)INVALID_ID)
	{
		*height = best_height;
		*width  = best_width;
	}
	else if (largest_mode != (ULONG)INVALID_ID)
	{
		best_mode = largest_mode;
		*height   = largest_height;
		*width    = largest_width;
	}

	return best_mode;
}

STATIC_INLINE int min(int a, int b)
{
	if (a<b)
		return a;
	else
		return b;
}

static int setup_customscreen (void)
{
	ULONG Depth  = 0; // FIXME: Need to add some way of letting user specify preferred depth
	ULONG mode   = INVALID_ID;
	struct Screen *screen;
	ULONG error;
	ULONG width,height;

	static struct NewWindow NewWindowStructure = {
			0, 0, 800, 600, 0, 1,
			IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY | IDCMP_DISKINSERTED | IDCMP_DISKREMOVED
				| IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW | IDCMP_MOUSEMOVE
				| IDCMP_DELTAMOVE | IDCMP_EXTENDEDMOUSE,
			WFLG_SMART_REFRESH | WFLG_BACKDROP | WFLG_RMBTRAP | WFLG_NOCAREREFRESH
				 | WFLG_BORDERLESS | WFLG_ACTIVATE | WFLG_REPORTMOUSE,
			NULL, NULL, NULL, NULL, NULL, 5, 5, 800, 600,
			CUSTOMSCREEN
		};

	if (screen_is_picasso)
	{
		width  = picasso_vidinfo.width;
		height = picasso_vidinfo.height;
	}
	else
	{
		width  = gfxvidinfo.width;
		height = gfxvidinfo.height;
	}

	// just a nasty fix, should re open screen when switching between rtg and aga
	width = max( picasso_vidinfo.width,max( currprefs.gfx_width_win, gfxvidinfo.width));
	height = max( picasso_vidinfo.height,max( currprefs.gfx_height_win, gfxvidinfo.height));

	/* First try to find an RTG screen that matches the requested size  */
	{
		unsigned int i;
		const UBYTE chipset_depths[] = {15, 16};
		const UBYTE rtg_depths[] = {32};
		const UBYTE *preferred_depth = screen_is_picasso ? rtg_depths : chipset_depths;
		unsigned int depth_count = screen_is_picasso ?
			sizeof(rtg_depths) : sizeof(chipset_depths);

		for (i = 0; i < depth_count && mode == (ULONG) INVALID_ID; i++)
		{
			Depth = preferred_depth[i];
			mode = find_rtg_mode (&width, &height, Depth);
		}
	}

	if (mode == (ULONG) INVALID_ID)
	{
		/* No (suitable) RTG screen available. Try a native mode */
		Depth = os39 ? 8 : (currprefs.gfx_lores ? 5 : 4);
		mode = PAL_MONITOR_ID; // FIXME: should check whether to use PAL or NTSC.
		if (currprefs.gfx_lores)
			mode |= (gfxvidinfo.height > 256) ? LORESLACE_KEY : LORES_KEY;
		else
			mode |= (gfxvidinfo.height > 256) ? HIRESLACE_KEY : HIRES_KEY;
	}

	do
	{
		screen = OpenScreenTags (NULL,
				SA_Width,     width,
				SA_Height,    height,
				SA_Depth,     Depth,
				SA_DisplayID, mode,
				SA_Behind,    TRUE,
				SA_ShowTitle, FALSE,
				SA_Quiet,     TRUE,
				SA_ErrorCode, (ULONG)&error,
				TAG_DONE);

		output_is_true_color = (Depth > 8)  ? 1 : 0;

	} while (!screen && error == OSERR_TOODEEP && --Depth > 1); /* Keep trying until we find a supported depth */

	if (!screen) 
	{
		/* TODO; Make this error report more useful based on the error code we got */
		write_log ("Error opening screen:%ld\n", error);
		gui_message ("Cannot open custom screen for UAE.\n");
		return 0;
	}

#if 0
	/* If the screen is larger than requested, centre UAE's display */
	XOffset = max( (screen -> Width - gfxvidinfo.width) /2, 0) ;
	YOffset = max( (screen -> Height - gfxvidinfo.height)/2 , 0);
#else
	// don't think its in use actually...
	XOffset = 0 ;
	YOffset = 0;
#endif

	printf("gfxvidinfo w: %d, h: %d\n",gfxvidinfo.width,gfxvidinfo.height);
	printf("Screen w: %d, h: %d\n",screen -> Width,screen -> Height);
	printf("XOffset: %d, YOffset: %d\n",XOffset,YOffset);


	S  = screen;
	CM = screen->ViewPort.ColorMap;

	NewWindowStructure.Width  = screen->Width;
	NewWindowStructure.Height = screen->Height;
	NewWindowStructure.Screen = screen;	   

	W = (void*)OpenWindow (&NewWindowStructure);
	if (!W)
	{
		write_log ("Cannot open UAE window on custom screen.\n");
		return 0;
	}

	hide_pointer (W);

	is_fullscreen_state = TRUE;

    return 1;
}

/****************************************************************************/

/* inner size of the window for the current picture (v18) */
static int win_inner_w (void)
{
	if (screen_is_picasso && picasso_vidinfo.width > 0)
		return picasso_vidinfo.width;
	if (aga_win_w > 0)
		return aga_win_w;
	return save_window.w - save_window.bw;
}

static int win_inner_h (void)
{
	if (screen_is_picasso && picasso_vidinfo.height > 0)
		return picasso_vidinfo.height;
	if (aga_win_h > 0)
		return aga_win_h;
	return save_window.h - save_window.bh;
}

/* remember the size of the chipset window (before it shows RTG or closes) */
static void win_remember_aga_size (void)
{
	if (W && usepub && !is_fullscreen_state && !screen_is_picasso)
	{
		aga_win_w = W -> Width - W -> BorderLeft - W -> BorderRight;
		aga_win_h = W -> Height - W -> BorderTop - W -> BorderBottom;
	}
}

/*
 * v18: bring the window on the Workbench to the size of the current
 * picture: RTG resolution, or the chipset window size. Limited to the
 * screen (then the picture is scaled with its aspect ratio, comp.c) and
 * moved so that it stays on the screen.
 */
static void win_fit_picture (void)
{
	struct Screen *scr;
	int bw, bh, w, h, l, t, maxw, maxh;

	if (!W || !usepub || is_fullscreen_state)
		return;
	scr = W -> WScreen;
	bw = W -> BorderLeft + W -> BorderRight;
	bh = W -> BorderTop + W -> BorderBottom;
	w = win_inner_w () + bw;
	h = win_inner_h () + bh;
	maxw = scr -> Width;
	maxh = scr -> Height - (scr -> BarHeight + 1);
	if (w > maxw) w = maxw;
	if (h > maxh) h = maxh;
	if (w == W -> Width && h == W -> Height)
		return;
	l = W -> LeftEdge;
	t = W -> TopEdge;
	if (l + w > scr -> Width) l = scr -> Width - w;
	if (t + h > scr -> Height) t = scr -> Height - h;
	if (l < 0) l = 0;
	if (t < scr -> BarHeight + 1 && scr -> Height - h >= scr -> BarHeight + 1) t = scr -> BarHeight + 1;
	if (t < 0) t = 0;
	write_log ("AMIGFX: window %dx%d for the %s picture\n", w - bw, h - bh, screen_is_picasso ? "RTG" : "chipset");
	ChangeWindowBox (W, l, t, w, h);
	p96_force_present = true;
}

static void open_window_as_last(void)
{

	W = OpenWindowTags (NULL,
			WA_Title,        (ULONG)PACKAGE_NAME,
			WA_AutoAdjust,   TRUE,

			WA_Left, save_window.x,
			WA_Top, save_window.y,
			WA_InnerWidth, win_inner_w (),
			WA_InnerHeight, win_inner_h (),

			WA_PubScreen,    (ULONG)S,

			WA_IDCMP,        IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY
					| IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW
					| IDCMP_MOUSEMOVE    | IDCMP_DELTAMOVE
					| IDCMP_CLOSEWINDOW  | IDCMP_REFRESHWINDOW
					| IDCMP_NEWSIZE | IDCMP_INTUITICKS | IDCMP_GADGETUP
					| IDCMP_EXTENDEDMOUSE,

			WA_Flags,	 WFLG_DRAGBAR     | WFLG_DEPTHGADGET
					| WFLG_REPORTMOUSE | WFLG_RMBTRAP
					| WFLG_ACTIVATE    | WFLG_CLOSEGADGET
					| WFLG_SIZEGADGET | WFLG_SIZEBBOTTOM
					| WFLG_SMART_REFRESH,

			WA_MinWidth, WIN_MIN_INNER_W,
			WA_MinHeight, WIN_MIN_INNER_H,

			WA_MaxWidth, ~0,
			WA_MaxHeight, ~0,
			TAG_DONE);

	if (W)
	{
		ULONG Result;

	 	open_icon( W, ICONIFYIMAGE, GID_ICONIFY, &iconifyIcon );
	 	open_icon( W, POPUPIMAGE, GID_FULLSCREEN, &fullscreenicon );
	 	open_icon( W, PADLOCKIMAGE, GID_PADLOCK, &padlockicon );

		if (save_window.bw == 0)
		{
			save_window.bw = W -> BorderLeft + W -> BorderRight;
			save_window.bh = W -> BorderTop + W -> BorderBottom;

			save_window.w += save_window.bw;
			save_window.h += save_window.bh;
		}
		/* v18: small minimum size - the picture is scaled with its aspect
		 * ratio (comp.c); it was the full window size before, so an RTG
		 * window could not be smaller than the chipset window */
		Result = SetWindowAttr( W, WA_MinWidth, WIN_MIN_INNER_W + W -> BorderLeft + W -> BorderRight, sizeof(LONG) );
		Result = SetWindowAttr( W, WA_MinHeight, WIN_MIN_INNER_H + W -> BorderTop + W -> BorderBottom, sizeof(LONG) );
		(void) Result;
	}
}

char *conv_tmp_buffer = NULL;
int conv_tmp_buffer_bpr = 0;

bool alloc_p96_draw_bitmap( struct BitMap *dest_bm, int w, int h, int src_depth )
{
	APTR lock;
	write_log("draw bitmap is %d,%d,%d, 0x%08x\n",w,h,src_depth, DRAW_FMT_SRC);

	if (!dest_bm)
	{
		printf("WTF: dest_bm is not NULL ????\n");
		return false;
	}

	conv_p96_RP.BitMap = AllocBitMapTags( w, h+1, src_depth, 
			BMATags_PixelFormat, DRAW_FMT_SRC,
			BMATags_Displayable, FALSE,
			BMATags_UserPrivate, TRUE,
			BMATags_Alignment, 4,
			TAG_END);

	if (!conv_p96_RP.BitMap) return false;

	lock = IGraphics -> LockBitMapTags( dest_bm, LBM_BytesPerRow, &conv_tmp_buffer_bpr, TAG_END	);
	if ( lock)
	{
		IGraphics -> UnlockBitMap( lock );
		conv_tmp_buffer = malloc( conv_tmp_buffer_bpr *  (h+1) );
	}

	if (!conv_tmp_buffer)
	{
		FreeBitMap(conv_p96_RP.BitMap);
		conv_p96_RP.BitMap = NULL;
		return false;
	}

	RectFillColor(&conv_p96_RP, 0, 0, w,h, 0xFF000000);

	return true;
}


/* Gesetzt von init_aga_comp(): Quelle fuer CompositeTags() immer als 32 Bit ARGB */
static int comp_force_argb32;

int init_comp_one( struct Window *W, ULONG output_depth, struct RastPort *rp, int w, int h )
{
	ULONG dest_fmt = GetBitMapAttr( W -> RPort -> BitMap, BMA_PIXELFORMAT );

	if (comp_force_argb32 && output_depth == 24 && (dest_fmt == PIXF_R8G8B8 || dest_fmt == PIXF_B8G8R8))
	{
		/* Gepacktes 24-Bit-Ziel (3 Byte/Pixel): die Zeichenroutinen kennen nur
		 * 16/32 Bit. Quelle bleibt 32 Bit ARGB, CompositeTags() konvertiert. */
		write_log( "AMIGFX: packed 24 bit screen (pixel format %lu): using 32 bit ARGB source bitmap.\n", (unsigned long) dest_fmt );
		rp -> BitMap = AllocBitMapTags( w, h, 32,
				BMATags_PixelFormat, PIXF_A8R8G8B8,
				BMATags_Displayable, FALSE,
				TAG_DONE );
	}
	else
		rp -> BitMap = AllocBitMap( w,h, output_depth == 32 ? 24 :output_depth , BMF_DISPLAYABLE, W -> RPort -> BitMap);
	
	if (rp -> BitMap)
	{
		RectFillColor(rp, 0, 0, w,h, 0xFF000000);
	}
	else
	{
		printf("init_comp_one failed, no bitmap\n");
		printf("debug: w %d, h %d, depth %d\n",w,h,output_depth);
		return 0;
	}

	 output_is_true_color = (output_depth>8) ? 1 : 0;

	return 1;
}

extern void update_fullscreen_rect( int aspect );

struct vidbuf_description p96_buffer;


const char *rgb_format_to_name( ULONG rgbformat )
{
	switch ( rgbformat )
	{
		case PIXF_CLUT:	return "PIX_CLUT";
		case PIXF_R5G5B5:	return "PIXF_R5G5B5";
		case PIXF_R5G5B5PC:	return "PIXF_R5G5B5PC";
		case PIXF_B8G8R8A8:	return "PIXF_B8G8R8A8";
		case PIXF_R5G6B5:	return "PIXF_R5G6B5";	
		case PIXF_R5G6B5PC:	return "PIXF_R5G6B5PC";	
		case PIXF_A8R8G8B8:	return "PIXF_A8R8G8B8";	
	}
	return "Unknown";
}

void set_p96_output_CLUT()
{
	p96_output_bpr = picasso_vidinfo.width * 1;

	DRAW_FMT_SRC = PIXF_CLUT;
	COMP_FMT_SRC = PIXF_NONE;	

	switch ( picasso_vidinfo.rgbformat )
	{
		case PIXF_CLUT:	p96_conv_fn = NULL;
				set_palette_on_vbl_fn = palette_8bit_update;	// when changing from 32bit to 8bit screen we need to reset palette.
				break;

		case PIXF_R5G5B5:	DRAW_FMT_SRC = PIXF_R5G6B5PC;
				SetPalette_8bit_grayscreen (0, 256);
				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn =palette_8bit_gray_update;
				init_lookup_15bit_be_to_8bit();
				p96_conv_fn = convert_16bit_to_8bit;
				break;

		case PIXF_R5G6B5:	DRAW_FMT_SRC = PIXF_R5G6B5;	
				SetPalette_8bit_grayscreen (0, 256);
				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn =palette_8bit_gray_update;
				init_lookup_16bit_be_to_8bit();
				p96_conv_fn = convert_16bit_to_8bit;  
				break;

		case PIXF_R5G6B5PC:	DRAW_FMT_SRC = PIXF_R5G6B5PC;	
				SetPalette_8bit_grayscreen (0, 256);
				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn =palette_8bit_gray_update;
				init_lookup_16bit_be_to_8bit();
				p96_conv_fn = convert_16bit_to_8bit;  
				break;

		case PIXF_A8R8G8B8:	DRAW_FMT_SRC = PIXF_A8R8G8B8;	
				SetPalette_8bit_grayscreen (0, 256);
				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn =palette_8bit_gray_update;
				p96_conv_fn = (conv_fn_cast) convert_32bit_to_8bit_grayscale; 
				break;
	}
}

void set_p96_output_R5G6B5()
{
	p96_output_bpr = picasso_vidinfo.width * 2;

	switch ( picasso_vidinfo.rgbformat )
	{
		case PIXF_CLUT:	DRAW_FMT_SRC = PIXF_CLUT;

				// create LE table
				vpal16 = (uint16 *) AllocVecTagList ( 2 * 256 , tags_public  );	// 1 input pixel , 256 colors,  1 x 16bit output pixel. (0.5Mb)

				// create 32bit table				
				vpal32 = (uint32 *) AllocVecTagList ( 4 * 256 * 256 , tags_public  );	// 2 input pixel , 256 colors,  2 x 16bit output pixel. (0.5Mb)

				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn = set_vpal_8bit_to_16bit_be_2pixels;
				p96_conv_fn = (conv_fn_cast) convert_8bit_lookup_to_16bit_2pixels; 
				break;

		case PIXF_R5G5B5:	DRAW_FMT_SRC = PIXF_R5G6B5PC;
				init_lookup_15bit_be_to_16bit_be();
				p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit;
				break;

		case PIXF_R5G6B5:	DRAW_FMT_SRC = PIXF_R5G6B5;
				p96_conv_fn = NULL; 
				break;

		case PIXF_R5G6B5PC:	DRAW_FMT_SRC = PIXF_R5G6B5PC;
				init_lookup_16bit_swap();
				p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit; 
				break;

		case PIXF_A8R8G8B8:	DRAW_FMT_SRC = PIXF_A8R8G8B8;
				p96_conv_fn = (conv_fn_cast) convert_32bit_to_16bit_be; 
				break;
	}
}

void set_p96_output_R5G6B5PC()
{
	p96_output_bpr = picasso_vidinfo.width * 2;

	printf("%s:%d\n",__FUNCTION__,__LINE__);

	switch ( picasso_vidinfo.rgbformat )
	{
		case PIXF_CLUT:	DRAW_FMT_SRC = PIXF_CLUT;

				// create LE table
				vpal16 = (uint16 *) AllocVecTagList ( 2 * 256 , tags_public  );	// 1 input pixel , 256 colors,  1 x 16bit output pixel. (0.5Mb)

				// create 32bit table				
				vpal32 = (uint32 *) AllocVecTagList ( 4 * 256 * 256 , tags_public  );	// 2 input pixel , 256 colors,  2 x 16bit output pixel. (0.5Mb)

				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn = set_vpal_8bit_to_16bit_le_2pixels;
				p96_conv_fn = (conv_fn_cast) convert_8bit_lookup_to_16bit_2pixels; 
				break;

		case PIXF_R5G5B5:	DRAW_FMT_SRC = PIXF_R5G5B5;
				init_lookup_15bit_be_to_16bit_le();
				p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit; 
				break;

		case PIXF_R5G6B5:	DRAW_FMT_SRC = PIXF_R5G6B5;
				init_lookup_16bit_swap();
				p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit;
				break;

		case PIXF_R5G6B5PC:	DRAW_FMT_SRC = PIXF_R5G6B5PC;
				p96_conv_fn = NULL;
				break;

		case PIXF_A8R8G8B8:	DRAW_FMT_SRC = PIXF_A8R8G8B8;
				p96_conv_fn = (conv_fn_cast) convert_32bit_to_16bit_le;
				break;
	}
}

/* 15-bit host screens. setup_customscreen() prefers depth 15, so on a
 * graphics card that offers 15-bit modes the window is PIXF_R5G5B5PC (or
 * PIXF_R5G5B5); without a conversion the Picasso96 buffer was shown raw. */

static void set_p96_output_15bit( int le )
{
	p96_output_bpr = picasso_vidinfo.width * 2;

	switch ( picasso_vidinfo.rgbformat )
	{
		case PIXF_CLUT:	DRAW_FMT_SRC = PIXF_CLUT;

				if (vpal16) FreeVec(vpal16);
				vpal16 = (uint16 *) AllocVecTagList ( 2 * 256 , tags_public  );	// 1 input pixel, 256 colors, 1 x 16bit output pixel.

				if (vpal32) FreeVec(vpal32);
				vpal32 = (uint32 *) AllocVecTagList ( 4 * 256 * 256 , tags_public  );	// 2 input pixels, 2 x 16bit output pixels.

				set_palette_fn = palette_notify;
				set_palette_on_vbl_fn = le ? set_vpal_8bit_to_15bit_le_2pixels : set_vpal_8bit_to_15bit_be_2pixels;
				p96_conv_fn = (conv_fn_cast) convert_8bit_lookup_to_16bit_2pixels;
				break;

		case PIXF_R5G5B5:	DRAW_FMT_SRC = PIXF_R5G5B5;
				if (le)
				{
					init_lookup_16bit_swap();
					p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit;
				}
				else p96_conv_fn = NULL;
				break;

		case PIXF_R5G5B5PC:	DRAW_FMT_SRC = PIXF_R5G5B5PC;
				if (le) p96_conv_fn = NULL;
				else
				{
					init_lookup_16bit_swap();
					p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit;
				}
				break;

		case PIXF_R5G6B5:	DRAW_FMT_SRC = PIXF_R5G6B5;
				if (le) init_lookup_16bit_be_to_15bit_le(); else init_lookup_16bit_be_to_15bit_be();
				p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit;
				break;

		case PIXF_R5G6B5PC:	DRAW_FMT_SRC = PIXF_R5G6B5PC;
				if (le) init_lookup_16bit_le_to_15bit_le(); else init_lookup_16bit_le_to_15bit_be();
				p96_conv_fn = (conv_fn_cast) convert_16bit_lookup_to_16bit;
				break;

		case PIXF_A8R8G8B8:	DRAW_FMT_SRC = PIXF_A8R8G8B8;
				p96_conv_fn = le ? (conv_fn_cast) convert_32bit_to_15bit_le : (conv_fn_cast) convert_32bit_to_15bit_be;
				break;
	}
}

void set_p96_output_R5G5B5PC()
{
	set_p96_output_15bit( 1 );
}

void set_p96_output_R5G5B5()
{
	set_p96_output_15bit( 0 );
}


void set_p96_output_A8R8G8B8()
{
	p96_output_bpr = picasso_vidinfo.width * 4;

	switch ( picasso_vidinfo.rgbformat )
	{
		case PIXF_CLUT:	DRAW_FMT_SRC = PIXF_CLUT;
				vpal32 = (uint32 *) AllocVecTagList ( 8 * 256 * 256, tags_public  );	// 2 input pixel , 256 colors,  2 x 32bit output pixel. (0.5Mb)
				set_palette_on_vbl_fn = set_vpal_8bit_to_32bit_be_2pixels;
				set_palette_fn = palette_notify;
				p96_conv_fn = (conv_fn_cast) convert_8bit_lookup_to_32bit_2pixels; 
				break;

		case PIXF_R5G5B5:
				DRAW_FMT_SRC = PIXF_R5G5B5;
				COMP_FMT_SRC = PIXF_A8R8G8B8;
				init_lookup_15bit_be_to_32bit_be();
				p96_conv_fn = (conv_fn_cast) convert_16bit_to_32bit ; 
				break;

		case PIXF_R5G6B5:
				DRAW_FMT_SRC = PIXF_R5G6B5;
				COMP_FMT_SRC = PIXF_A8R8G8B8;
				init_lookup_16bit_be_to_32bit_be();
				p96_conv_fn = (conv_fn_cast) convert_16bit_to_32bit; 
				break;

		case PIXF_R5G6B5PC:	
				DRAW_FMT_SRC = PIXF_R5G6B5PC;
				COMP_FMT_SRC = PIXF_A8R8G8B8;
				init_lookup_16bit_le_to_32bit_be();
				p96_conv_fn = (conv_fn_cast) convert_16bit_to_32bit; 
				break;

		case PIXF_A8R8G8B8:	DRAW_FMT_SRC = PIXF_A8R8G8B8;
				p96_conv_fn = NULL ; 
				break;

		case PIXF_B8G8R8A8:	DRAW_FMT_SRC = PIXF_B8G8R8A8;
				p96_conv_fn = (conv_fn_cast) convert_32bit_swap; 
				break;
	}
}

void set_p96_output_B8G8R8A8()
{
	p96_output_bpr = picasso_vidinfo.width * 4;

	switch ( picasso_vidinfo.rgbformat )
	{
		case PIXF_CLUT:	DRAW_FMT_SRC = PIXF_CLUT;
				vpal32 = (uint32 *) AllocVecTagList ( 8 * 256 * 256, tags_public  );	// 2 input pixel , 256 colors,  2 x 32bit output pixel. (0.5Mb)
				set_palette_on_vbl_fn = set_vpal_8bit_to_32bit_le_2pixels;
				set_palette_fn = palette_notify;
				p96_conv_fn = (conv_fn_cast) convert_8bit_lookup_to_32bit_2pixels; 
				break;

		case PIXF_R5G5B5:	DRAW_FMT_SRC = PIXF_R5G5B5;
						COMP_FMT_SRC = PIXF_B8G8R8A8;

				init_lookup_15bit_be_to_32bit_le();
				p96_conv_fn = (conv_fn_cast) convert_16bit_to_32bit ; 
				break;

		case PIXF_R5G6B5:	DRAW_FMT_SRC = PIXF_R5G6B5;
						COMP_FMT_SRC = PIXF_B8G8R8A8;

				init_lookup_16bit_be_to_32bit_le();
				p96_conv_fn = (conv_fn_cast) convert_16bit_to_32bit; 
				break;

		case PIXF_A8R8G8B8:	DRAW_FMT_SRC = PIXF_A8R8G8B8;
				p96_conv_fn = (conv_fn_cast) convert_32bit_swap; 
				break;

		case PIXF_B8G8R8A8:	DRAW_FMT_SRC = PIXF_B8G8R8A8;
				p96_conv_fn = NULL ; 
				break;
	}
}

void init_aga_comp( ULONG output_depth )
{
	switch ( output_depth )
	{
		case 8:	COMP_FMT_SRC = PIXF_CLUT; break;
		case 16:	COMP_FMT_SRC = PIXF_R5G6B5; break;
		case 24:
		case 32:	COMP_FMT_SRC = PIXF_A8R8G8B8; break;
	}

	comp_force_argb32 = 1;
	init_comp_one( W,  output_depth, &comp_aga_RP, gfxvidinfo.width, gfxvidinfo.height  );
	comp_force_argb32 = 0;

	/* Die Farbwerte werden spaeter fuer das TATSAECHLICHE Pixelformat des
	 * Compositing-Bitmaps berechnet (init_true_colors_output). Das Format fuer
	 * WritePixelArray() muss dazu passen, sonst sind Farbkanaele vertauscht. */
	if (output_depth > 8 && comp_aga_RP.BitMap)
	{
		ULONG f = GetBitMapAttr (comp_aga_RP.BitMap, BMA_PIXELFORMAT);

		write_log ("AMIGFX: comp bitmap pixel format %lu (source format was %lu)\n",
			(unsigned long) f, (unsigned long) COMP_FMT_SRC);
		switch (f)
		{
			case PIXF_A8R8G8B8:
			case PIXF_B8G8R8A8:
			case PIXF_R8G8B8A8:
			case PIXF_R5G6B5:
			case PIXF_R5G6B5PC:
			case PIXF_R5G5B5:
			case PIXF_R5G5B5PC:
				COMP_FMT_SRC = f;
				break;
			default:
				break;
		}
	}

	update_fullscreen_rect( currprefs.gfx_correct_aspect );
}

void reset_p96_fn_pointers( void )
{
	set_palette_on_vbl_fn = NULL;
	set_palette_fn = NULL;	// default.. no special palette function.
	p96_conv_fn = NULL;	// default.. nothing to convert
}

void init_comp( struct Window *W )
{
	reset_p96_fn_pointers() ;
	p96_force_present = true;	/* v16: new window / bitmaps */

	if (W == NULL)
	{
		printf("UNEXPECTED: window is not open!!!\n");
	}
	else
	{
		ULONG output_depth = GetBitMapAttr( W -> RPort -> BitMap, BMA_DEPTH );
		ULONG output_format = GetBitMapAttr( W -> RPort -> BitMap, BMA_PIXELFORMAT );
	
		if (output_depth == 8)
		{
			draw_aga_RP = W -> RPort;
			draw_p96_RP = W -> RPort;
			update_fullscreen_rect( currprefs.gfx_correct_aspect );
			/* drawn into the window directly: drawing.c keeps the
			 * aspect ratio (line map) as before */
			drawing_set_aspect_by_driver (0);
		}
		else
		{
			draw_aga_RP = &comp_aga_RP;
			draw_p96_RP = &comp_p96_RP;
			init_aga_comp(output_depth);
			/* v18 (TODO 4.3): composited - the aspect ratio is kept in
			 * comp.c (same factor for X and Y), no omitted lines */
			drawing_set_aspect_by_driver (1);
		}
		comp_keep_aspect = currprefs.gfx_correct_aspect;

		write_log("screen_is_picasso: %s\n", screen_is_picasso ? "Yes" : "No");

		if (screen_is_picasso) 
		{
			write_log("Picasso96 format %d (%s)\n", picasso_vidinfo.rgbformat, 
				rgb_format_to_name( picasso_vidinfo.rgbformat) );

			write_log("output_depth: %d output format: %d (%s)\n", output_depth, output_format,
				rgb_format_to_name( output_format ) );

			COMP_FMT_SRC = output_format;

			switch ( output_format )
			{
				case PIXF_CLUT: set_p96_output_CLUT(); break;
				case PIXF_R5G6B5PC: set_p96_output_R5G6B5PC(); break;
				case PIXF_R5G6B5: set_p96_output_R5G6B5(); break;
				case PIXF_R5G5B5PC: set_p96_output_R5G5B5PC(); break;
				case PIXF_R5G5B5: set_p96_output_R5G5B5(); break;
				case PIXF_B8G8R8A8:set_p96_output_B8G8R8A8(); break;
				case PIXF_A8R8G8B8: set_p96_output_A8R8G8B8(); break;
			}

			if (output_depth != 8)
			{
				init_comp_one( W, output_depth, &comp_p96_RP, picasso_vidinfo.width, picasso_vidinfo.height );
				draw_p96_RP = &comp_p96_RP;
			}

			if (p96_conv_fn)
			{
				if (alloc_p96_draw_bitmap( comp_p96_RP.BitMap, picasso_vidinfo.width, picasso_vidinfo.height, picasso_vidinfo.depth ))
				{
					draw_p96_RP = &conv_p96_RP;
				}
				else
				{
					write_log("*** Failed to alloc p96 draw buffer ***\n");
					p96_conv_fn = NULL;
				}

				free_picasso_invalid_lines();
				alloc_picasso_invalid_lines();
			}

			p96_palette_updated = true;
		}

		if (W->BorderTop == 0) 	// in fullscreen mode.
		{
			// center only if 8 bit..
			if (output_depth == 8) // if the screen is 8bit!		
			{
				p96_xoffset = (picasso_vidinfo.width<W -> Width) ?
					 W -> Width/2 - picasso_vidinfo.width/2 : 0;

				p96_yoffset =  (picasso_vidinfo.height < W -> Height) ?
					W -> Height/2 - picasso_vidinfo.height/2 : 0;

				if ((p96_xoffset + picasso_vidinfo.width) > (W -> Width)) p96_xoffset = (int) (p96_xoffset + picasso_vidinfo.width) - (int) (W -> Width);
				if ((p96_yoffset + picasso_vidinfo.height) > (W -> Height)) p96_yoffset = (int) (p96_xoffset + picasso_vidinfo.height) - (int) (W -> Height);

				if (p96_xoffset<0) 
				{
					p96_xoffset = 0;
					picasso_vidinfo.width = W -> Width;
				}

				if (p96_yoffset<0)
				{
					p96_yoffset = 0;
					picasso_vidinfo.height = W -> Height;
				}
			}
			else // we picked a screen, so it should be same size????
			{
				p96_xoffset = 0;
				p96_yoffset = 0;
			}

			RectFillColor(W -> RPort, 0, 0, W -> Width, W -> Height, 0xFF000000);
		}
		else
		{
			p96_xoffset = 0;
			p96_yoffset = 0;
		}

		is_p96_dest_offset = (W->BorderTop == 0) && (output_depth == 8) && (p96_conv_fn == NULL);
	}

	if (screen_is_picasso)
	{
		write_log("*** this is a picasso96 screen, (using picasso_vidinfo.width: %d, picasso_vidinfo.height: %d)\n",  
					picasso_vidinfo.width,  
					picasso_vidinfo.height);

//		if (draw_p96_RP) if (draw_p96_RP -> BitMap) picasso_vidinfo.pixbytes = GetBitMapAttr( draw_p96_RP -> BitMap, BMA_BYTESPERPIXEL );
		p96_update_format = true;
	}

	if ((draw_p96_RP != W -> RPort) && (draw_p96_RP != &conv_p96_RP) && (draw_p96_RP != &comp_p96_RP))
	{
		write_log("*** ERROR *** draw_p96_RP is BAD !!!\n");
	}
}


static int setup_publicscreen(void)
{
	char *pubscreen = strlen (currprefs.amiga_publicscreen) ? currprefs.amiga_publicscreen : NULL;

	S = LockPubScreen (pubscreen);
	if (!S)
	{
		gui_message ("Cannot open UAE window on public screen '%s'\n",
			pubscreen ? pubscreen : "default");
			return 0;
	}

	CM = S->ViewPort.ColorMap;

	if ((S->ViewPort.Modes & (HIRES | LACE)) == HIRES)
	{
		if (gfxvidinfo.height + S->BarHeight + 1 >= S->Height)
		{
			gfxvidinfo.height >>= 1;
			currprefs.gfx_correct_aspect = 1;
		}
	}

	open_window_as_last();

	UnlockPubScreen (NULL, S);

	if (!W)
	{
		write_log ("Can't open window on public screen!\n");
		CM = NULL;
		return 0;
	}

	XOffset = 0;
	YOffset = 0;

	is_fullscreen_state = FALSE;

	return 1;
}

/****************************************************************************/

static char *get_num (char *s, int *n)
{
   int i=0;
   while(isspace(*s)) ++s;
   if(*s=='0') {
     ++s;
     if(*s=='x' || *s=='X') {
       do {char c=*++s;
           if(c>='0' && c<='9') {i*=16; i+= c-'0';}    else
           if(c>='a' && c<='f') {i*=16; i+= c-'a'+10;} else
           if(c>='A' && c<='F') {i*=16; i+= c-'A'+10;} else break;
       } while(1);
     } else while(*s>='0' && *s<='7') {i*=8; i+= *s++ - '0';}
   } else {
     while(*s>='0' && *s<='9') {i*=10; i+= *s++ - '0';}
   }
   *n=i;
   while(isspace(*s)) ++s;
   return s;
}

/****************************************************************************/

static void get_displayid (ULONG *DI, LONG *DE)
{
   char *s;
   int di,de;

   *DI=INVALID_ID;
   s=getenv(UAESM);if(!s) return;
   s=get_num(s,&di);
   if(*s!=':') return;
   s=get_num(s+1,&de);
   if(!de) return;
   *DI=di; *DE=de;
}

/****************************************************************************/

static int setup_userscreen (void)
{
    struct ScreenModeRequester *ScreenRequest;
    ULONG DisplayID;

    LONG ScreenWidth = 0, ScreenHeight = 0, Depth = 0;
    UWORD OverscanType = OSCAN_STANDARD;
    BOOL AutoScroll = TRUE;
    int release_asl = 0;

	ScreenRequest = AllocAslRequest (ASL_ScreenModeRequest, NULL);

	if (!ScreenRequest)
	{
		write_log ("Unable to allocate screen mode requester.\n");
		return 0;
	}

    get_displayid (&DisplayID, &Depth);

    if (DisplayID == (ULONG)INVALID_ID) {
	if (AslRequestTags (ScreenRequest,
			ASLSM_TitleText, (ULONG)"Select screen display mode",
			ASLSM_InitialDisplayID,    0,
			ASLSM_InitialDisplayDepth, 8,
			ASLSM_InitialDisplayWidth, gfxvidinfo.width,
			ASLSM_InitialDisplayHeight,gfxvidinfo.height,
			ASLSM_MinWidth,            320, //currprefs.gfx_width_win,
			ASLSM_MinHeight,           200, //currprefs.gfx_height_win,
			ASLSM_DoWidth,             TRUE,
			ASLSM_DoHeight,            TRUE,
			ASLSM_DoDepth,             TRUE,
			ASLSM_DoOverscanType,      TRUE,
			ASLSM_PropertyFlags,       0,
			ASLSM_PropertyMask,        DIPF_IS_DUALPF | DIPF_IS_PF2PRI,
			TAG_DONE)) {
		ScreenWidth  = ScreenRequest->sm_DisplayWidth;
		ScreenHeight = ScreenRequest->sm_DisplayHeight;
		Depth        = ScreenRequest->sm_DisplayDepth;
		DisplayID    = ScreenRequest->sm_DisplayID;
		OverscanType = ScreenRequest->sm_OverscanType;
		AutoScroll   = ScreenRequest->sm_AutoScroll;
	} else
		DisplayID = INVALID_ID;
    }
    FreeAslRequest (ScreenRequest);

    if (DisplayID == (ULONG)INVALID_ID)
	return 0;

    output_is_true_color = (Depth > 8)  ? 1 : 0;

    if ((DisplayID & HAM_KEY) && !output_is_true_color ) Depth = 6; /* only ham6 for the moment */

#if 0
    if(DisplayID & DIPF_IS_HAM) Depth = 6; /* only ham6 for the moment */
#endif

	S = OpenScreenTags (NULL,
			SA_DisplayID,			DisplayID,
			SA_Width,				ScreenWidth,
			SA_Height,			ScreenHeight,
			SA_Depth,			Depth,
			SA_Overscan,			OverscanType,
			SA_AutoScroll,			AutoScroll,
			SA_ShowTitle,			FALSE,
			SA_Quiet,				TRUE,
			SA_Behind,			TRUE,
			SA_PubName,			(ULONG)"UAE",
			/* v39 stuff here: */
			(os39 ? SA_BackFill : TAG_DONE), (ULONG)LAYERS_NOBACKFILL,
			SA_SharePens,			TRUE,
			SA_Interleaved,			TRUE,
			SA_Exclusive,			FALSE,
			TAG_DONE);
	if (!S)
	{
		gui_message ("Unable to open the requested screen.\n");
		return 0;
	}

	CM           =  S->ViewPort.ColorMap;
	is_halfbrite = (S->ViewPort.Modes & EXTRA_HALFBRITE);
	is_ham       = (S->ViewPort.Modes & HAM);

	W = OpenWindowTags (NULL,
			WA_Width,		S -> Width,
			WA_Height,		S -> Height,
			WA_CustomScreen,	(ULONG)S,
			WA_Backdrop,		TRUE,
			WA_Borderless,	TRUE,
			WA_RMBTrap,		TRUE,
			WA_Activate,		TRUE,
			WA_ReportMouse,	TRUE,
			WA_IDCMP,		IDCMP_MOUSEBUTTONS
						 | IDCMP_RAWKEY
						 | IDCMP_DISKINSERTED
						 | IDCMP_DISKREMOVED
						 | IDCMP_ACTIVEWINDOW
						 | IDCMP_INACTIVEWINDOW
						 | IDCMP_MOUSEMOVE
						 | IDCMP_DELTAMOVE
						 | IDCMP_EXTENDEDMOUSE,
			(os39 ? WA_BackFill : TAG_IGNORE),   (ULONG) LAYERS_NOBACKFILL,
			TAG_DONE);

	if(!W)
	{
		write_log ("AMIGFX: Unable to open the window.\n");
		CloseScreen (S);
		S  = NULL;
		CM = NULL;
		return 0;
	}

	RectFillColor(W -> RPort, 
		0, 
		0, 
		W -> Width , 
		W -> Height,
		0xFF000000);

	hide_pointer (W);
	PubScreenStatus (S, 0);

	write_log ("AMIGFX: Using screenmode: 0x%lx: bits: %ld\n",DisplayID, Depth);

	is_fullscreen_state = TRUE;

	return 1;
}

/****************************************************************************/

int graphics_setup (void)
{
	if (((struct ExecBase *)SysBase)->LibNode.lib_Version < 36)
	{
		write_log ("UAE needs OS 2.0+ !\n");
		return 0;
	}

	os39 = (((struct ExecBase *)SysBase)->LibNode.lib_Version >= 39);

	init_pointer ();
	initpseudodevices ();

	{
		/* register only once: graphics_setup() runs on every start */
		static int atexit_done;
		if (!atexit_done) {
			atexit (graphics_leave);
			atexit_done = 1;
		}
	}
	fullscreen_override = -1;

	return 1;
}

static int wanted_screen_type (void)
{
	int fs;

	if (fullscreen_override >= 0)
		return fullscreen_override;
	fs = screen_is_picasso ? currprefs.gfx_pfullscreen : currprefs.gfx_afullscreen;
	if (fs)
		return UAESCREENTYPE_CUSTOM;
	return currprefs.amiga_screen_type;
}

/* Close and open the display again (other kind of screen). */
static void reopen_display (void)
{
	graphics_leave ();
	init_pointer ();
	initpseudodevices ();
	XOffset = 0;
	YOffset = 0;
	if (!graphics_init ())
		write_log ("AMIGFX: could not open the display again\n");
	notice_screen_contents_lost ();
	notice_new_xcolors ();
}

/* After an Amiga <-> RTG switch: is the other kind of screen wanted?
 * "Ask at startup" never opens the screen mode requester here. */
static int display_needs_reopen (void)
{
	int t;

	if (fullscreen_override >= 0)
		return 0;
	t = wanted_screen_type ();
	if (usepub)
		return t == UAESCREENTYPE_CUSTOM;
	return t == UAESCREENTYPE_PUBLIC;
}

/****************************************************************************/

uae_u8 *classic_buffer = NULL;

static struct Window *saved_prWindowPtr;

static void set_prWindowPtr (struct Window *w)
{
	struct Process *self = (struct Process *) FindTask (NULL);

	if (!saved_prWindowPtr)
		saved_prWindowPtr = self->pr_WindowPtr;
	self->pr_WindowPtr = w;
}

static void restore_prWindowPtr (void)
{
   struct Process *self = (struct Process *) FindTask (NULL);

   if (saved_prWindowPtr)
	self->pr_WindowPtr = saved_prWindowPtr;
}


static APTR setup_classic_buffer (struct vidbuf_description *gfxinfo, const struct RastPort *rp)
{
	APTR buffer;

	if ( (rp) && (rp -> BitMap) )
	{
		gfxinfo->pixbytes= GetBitMapAttr( rp -> BitMap, BMA_BYTESPERPIXEL);
	}
	else
	{
		printf("WTF!!! --- no rastport or bitmap, at %s:%d\n",__FUNCTION__,__LINE__);
		gfxinfo->pixbytes= 4;
	}

	int bytes_per_row = gfxinfo->width * gfxinfo->pixbytes;

	// 4 bytes alignment.
	bytes_per_row = bytes_per_row & 3 ? (bytes_per_row & ~3) + 4 : bytes_per_row;

	/* Cleared: rows the Amiga never draws (PAL with line doubling gives 570
	 * lines, a 576 high window leaves 6) were uninitialised memory, and
	 * refresh_aga() flushes the whole buffer at start and on every window
	 * refresh - a light blue (window) or orange (fullscreen) bar at the
	 * bottom. */
	buffer = AllocVecTags ( bytes_per_row  * gfxinfo->height,
				AVT_Type,           MEMF_SHARED,
				AVT_Alignment,      16,
				AVT_ClearWithValue, 0,
				TAG_DONE);
	if (buffer)
	{
		gfxinfo->bufmem = buffer;
		gfxinfo->rowbytes = bytes_per_row;
		gfxinfo->flush_line = flush_line_cgx_v41;
		gfxinfo->flush_block = flush_block_cgx_v41;
	}

	return buffer;
}

void free_picasso_invalid_lines()
{
	if (picasso_invalid_lines)
	{
		FreeVec(picasso_invalid_lines);
		picasso_invalid_lines = NULL;
	}
}

void alloc_picasso_invalid_lines()
{
	picasso_invalid_lines = AllocVecTagList(  picasso_vidinfo.height, tags_any);
	if (picasso_invalid_lines)
	{
		memset (picasso_invalid_lines, 0, picasso_vidinfo.height );
	}
}

static int graphics_subinit_picasso(void)
{
	/* Initialize structure for Picasso96 video modes */

	picasso_vidinfo.rowbytes	= 0;
	picasso_vidinfo.extra_mem = 1;
	picasso_has_invalid_lines	= 0;
	picasso_invalid_start	= picasso_vidinfo.height + 1;
	picasso_invalid_stop	= -1;

	return 1;
}

static int graphics_subinit (void)
{

	if (comp_aga_RP.BitMap)
		printf("WTF!! comp_aga_RP.BitMap is not freed\n");

	if (comp_p96_RP.BitMap)
		printf("WTF!! comp_p96_RP.BitMap is not freed\n");

	init_comp(W);

	appw_init (W);
	set_prWindowPtr (W);

	if (draw_aga_RP -> BitMap)
	{
		write_log("BitMap was allocated with width %d\n",gfxvidinfo.width);

		Line = AllocVecTagList ((gfxvidinfo.width + 15) & ~15, tags_public );
		if (!Line)
		{
			write_log ("Unable to allocate raster buffer.\n");
			return 0;
		}

		BitMap = AllocBitMap (gfxvidinfo.width, 1, 8, BMF_CLEAR | BMF_MINPLANES, draw_aga_RP -> BitMap);
		if (!BitMap)
		{
			printf ("Unable to allocate BitMap.\n");
			return 0;
		}

		TempRPort = AllocVecTagList (sizeof (struct RastPort), tags_public );
		if (!TempRPort)
		{
			printf ("Unable to allocate RastPort.\n");
			return 0;
		}

		CopyMem (draw_aga_RP, TempRPort, sizeof (struct RastPort));
		TempRPort->Layer  = NULL;
		TempRPort->BitMap = BitMap;

	}
	else
	{
		printf ("*** No aga bitmap. ***\n");
		return 0;
	}

	if (usepub) set_title ();

	bitdepth = RPDepth (draw_aga_RP);
	gfxvidinfo.emergmem = 0;
	gfxvidinfo.linemem  = 0;


	CybBuffer = setup_classic_buffer (&gfxvidinfo, draw_aga_RP);
	if (!CybBuffer)
	{
		/*
		 * Failed to allocate bitmap - we need to fall back on gfx.lib rendering
		 */
		gfxvidinfo.bufmem = NULL;
		output_is_true_color = 0;
		if (bitdepth > 8)
		{
			bitdepth = 8;
			write_log ("AMIGFX: Failed to allocate off-screen buffer - falling back on 8-bit mode\n");
	   	}
	}

	if (is_ham)
	{
		// ham 6 
		use_delta_buffer       = 0; /* needless as the line must be fully recomputed */
		need_dither            = 0;
		gfxvidinfo.pixbytes    = 2;
		gfxvidinfo.flush_line  = flush_line_ham;
		gfxvidinfo.flush_block = flush_block_ham;
	}
	else if (bitdepth <= 8)
	{
		// chunk2planar is slow so we define use_delta_buffer for all modes //
		use_delta_buffer       = 1;
		need_dither            = currprefs.amiga_use_dither || (bitdepth <= 1);
		gfxvidinfo.pixbytes    = need_dither ? 2 : 1;
		gfxvidinfo.flush_line  = need_dither ? flush_line_planar_dither  : flush_line_planar_nodither;
		gfxvidinfo.flush_block = need_dither ? flush_block_planar_dither : flush_block_planar_nodither;
	}

	gfxvidinfo.flush_clear_screen = flush_clear_screen_gfxlib;
	gfxvidinfo.flush_screen = dummy_flush_screen;
	gfxvidinfo.lockscr = dummy_lock;
	gfxvidinfo.unlockscr = dummy_unlock;

	if (!output_is_true_color)
	{
		//
		// We're not using GGX/P96 for output, so allocate a dumb
		// display buffer
		//

		gfxvidinfo.rowbytes = gfxvidinfo.pixbytes * gfxvidinfo.width;

		if (classic_buffer)	// no classic buffer;
		{
			free(classic_buffer);
			classic_buffer = NULL;
		}
		
		classic_buffer = (uae_u8 *) calloc (gfxvidinfo.rowbytes, gfxvidinfo.height + 1);
		
		gfxvidinfo.bufmem = classic_buffer;

		//										  ^^^ //
		//					  This is because DitherLine may read one extra row //
	}

	if (!gfxvidinfo.bufmem)
	{
		write_log ("AMIGFX: Not enough memory for video bufmem.\n");
		return 0;
	}

	if (use_delta_buffer)
	{
		if (oldpixbuf)
		{
			free(oldpixbuf);
			oldpixbuf = NULL;
		}

		oldpixbuf = (uae_u8 *) calloc (gfxvidinfo.rowbytes, gfxvidinfo.height);
		if (!oldpixbuf)
		{
			write_log ("AMIGFX: Not enough memory for oldpixbuf.\n");
			return 0;
		}
	}

	gfxvidinfo.maxblocklines = MAXBLOCKLINES_MAX;

	if (!init_colors ())
	{
		write_log ("AMIGFX: Failed to init colors.\n");
		return 0;
	}

	if (screen_is_picasso)
	{
		return graphics_subinit_picasso ();
	}
	else
	{
		reset_drawing ();
		refresh_aga();
	}

	set_default_hotkeys (ami_hotkeys);
	ami_hk_load ();		/* eigene Belegung aus PROGDIR:E-UAE.hotkeys */
	pointer_state = DONT_KNOW;

	if (set_palette_on_vbl_fn) set_palette_on_vbl_fn( picasso96_state.CLUT, 0);
	if (p96_conv_fn)  p96_conv_all();

	return 1;
}

void initialize_gfxvidinfo_width_height()
{
	// 80 pixel overscan width, 40 pixel over scan height

	gfxvidinfo.width  = (currprefs.gfx_width) ? currprefs.gfx_width : 640+80;
	gfxvidinfo.height = (currprefs.gfx_height) ? currprefs.gfx_height : 512+40;

	if (gfxvidinfo.width < 320) gfxvidinfo.width = 320;
	if (gfxvidinfo.height < 200) gfxvidinfo.height = 200;

	if (!currprefs.gfx_correct_aspect && (gfxvidinfo.width < 64)) gfxvidinfo.width = 200;

	gfxvidinfo.width += 7;
	gfxvidinfo.width &= ~7;

	save_window.w = (currprefs.gfx_width_win) ? currprefs.gfx_width_win : gfxvidinfo.width;
	save_window.h = (currprefs.gfx_height_win) ? currprefs.gfx_height_win : gfxvidinfo.height;
	save_window.bh = 0;
	save_window.bw = 0;

	/* v18: a new window size in the configuration replaces the remembered
	 * size of the chipset window */
	{
		static int pref_w = -1, pref_h = -1;
		if (pref_w != currprefs.gfx_width_win || pref_h != currprefs.gfx_height_win)
		{
			pref_w = currprefs.gfx_width_win;
			pref_h = currprefs.gfx_height_win;
			aga_win_w = aga_win_h = 0;
		}
	}

	if (save_window.saved == FALSE)
	{
		struct Screen *screen = LockPubScreen( "Workbench" );

		if (screen)
		{
			gfx_center_window( screen, TRUE, save_window.w, save_window.h, &save_window.x, &save_window.y );
			UnlockPubScreen( NULL, screen );
		}
	}

	save_window.saved = TRUE;
}

static int graphics_init_first_time = 1;

int graphics_init (void)
{
	int i, bitdepth;

	if (graphics_init_first_time)
	{
		graphics_init_first_time = 0;		

		use_delta_buffer = 0;
		need_dither = 0;
		output_is_true_color = 0;
		screen_is_picasso = 0;
	}

	InitRastPort(&comp_aga_RP);
	InitRastPort(&comp_p96_RP);
	InitRastPort(&conv_p96_RP);

	reset_p96_fn_pointers();
	initialize_gfxvidinfo_width_height();

	/* Bei jedem Start neu bestimmen: usepub blieb nach einem Lauf im
	 * Fenster auf 1 stehen, graphics_leave() hielt einen spaeter
	 * geoeffneten eigenen Screen dann fuer die Workbench und schloss ihn
	 * nicht (grauer Screen hinter der WB nach dem Beenden). */
	usepub = 0;

	switch (wanted_screen_type ())
	{
		case UAESCREENTYPE_ASK:

			if (setup_userscreen ()) break;

			write_log ("Trying on public screen...\n");
			/* fall trough */

		case UAESCREENTYPE_PUBLIC:

			is_halfbrite = 0;
			if (setup_publicscreen ())
			{
				usepub = 1;
				break;
			}
			write_log ("Trying on custom screen...\n");
			/* fall trough */

		case UAESCREENTYPE_CUSTOM:

		default:
			if (!setup_customscreen ())
			return 0;
			break;
	}
	
	if (graphics_subinit () == 0) 
	{
		write_log ("AMIGFX: subsystem failed.\n");
		return 0;
	}

	if (S) ScreenToFront (S);

	return 1;
}

/****************************************************************************/

void close_window()
{
	if (W)
	{
		restore_prWindowPtr ();
	 	dispose_icon( W, &iconifyIcon );
	 	dispose_icon( W, &padlockicon );
		dispose_icon( W, &fullscreenicon );

		win_remember_aga_size ();	/* v18 */

		if (is_fullscreen_state == FALSE)
		{
			save_window.x = W -> LeftEdge;
			save_window.y = W -> TopEdge;
			save_window.bw = W -> BorderLeft + W -> BorderRight;
			save_window.bh = W -> BorderTop + W -> BorderBottom;
			save_window.w = W -> Width  ;
			save_window.h = W -> Height  ;
		}

		CloseWindow (W);
		W = NULL;
	}

	free_pointer ();
}

#define sf(fn,var) if (var) { fn(var); var = NULL; }

static void graphics_subshutdown (void)
{
	appw_exit ();

	if (BitMap)
	{
		WaitBlit ();
		FreeBitMap (BitMap);
		BitMap = NULL;
	}

	sf(free,conv_tmp_buffer);

	sf(FreeVec,TempRPort);
	sf(FreeVec,Line);
	sf(FreeVec,CybBuffer);
	sf(FreeVec,vpal16);
	sf(FreeVec,vpal32);

	free_picasso_invalid_lines();

	sf(FreeBitMap,conv_p96_RP.BitMap);
	sf(FreeBitMap,comp_p96_RP.BitMap);
	sf(FreeBitMap,comp_aga_RP.BitMap);
	p96_sprite_free ();
	p96_status_free ();

	draw_p96_RP = NULL;
}

void graphics_leave (void)
{
	sf(free,oldpixbuf);
	sf(free,classic_buffer);


	closepseudodevices ();

	if (CM)
	{
		ReleaseColors();
		CM = NULL;
	}

	graphics_subshutdown();
	close_window();

	if (!usepub && S) 
	{
		if (!CloseScreen (S))
		{
			gui_message ("Please close all opened windows on UAE's screen.\n");
			do
				Delay (50);
			while (!CloseScreen (S));
		}
	}
	/* Auf der Workbench gehoert S nicht uns (nur gesperrt und wieder
	 * freigegeben) - in beiden Faellen vergessen. */
	S = NULL;
	usepub = 0;
}

/****************************************************************************/

int do_inhibit_frame (int onoff)
{
	if (onoff != -1) 
	{
		inhibit_frame = onoff ? 1 : 0;

		if (inhibit_frame)
			write_log ("display disabled\n");
		else
			write_log ("display enabled\n");
		set_title ();
	}
	return inhibit_frame;
}

/***************************************************************************/

void graphics_notify_state (int state)
{
}

/***************************************************************************/

struct MsgPort *iconifyPort = NULL;
struct DiskObject *_dobj = NULL;
struct AppIcon *appicon = NULL;

bool empty_msg_queue(struct MsgPort *port)
{
	struct Message *msg;
	// empty que.
	while ((msg = (struct Message *) GetMsg( port ) ))
	{
		ReplyMsg( (struct Message *) msg );
		return true;
	}
	return false;
}


bool is_uniconifyed()
{
	if (iconifyPort)
	{
		ULONG signal = 1 << iconifyPort->mp_SigBit;
		 if (SetSignal(0L, signal) & signal)
		{
			return empty_msg_queue(iconifyPort);
		}
	}
	return false;
}

bool enable_Iconify()
{
	int n;

	const char *files[]={"progdir:uae","envarc:sys/def_tool",NULL};

	for (n=0;files[n];n++)
	{
		_dobj = GetDiskObjectNew( files[n] );
		if (_dobj) break;
	}

	if (_dobj)
	{
		_dobj -> do_CurrentX = 0;
		_dobj -> do_CurrentY = 0;

		iconifyPort = (struct MsgPort *) AllocSysObject(ASOT_PORT,NULL);

		if (iconifyPort)
		{
			appicon = AddAppIcon(1, 0, "uae", iconifyPort, 0, _dobj, 
					WBAPPICONA_SupportsOpen, TRUE,
					TAG_END);

			if (appicon) return true;
		}
	}

	return false;
}

void dispose_Iconify()
{
	if (_dobj)
	{
		RemoveAppIcon( appicon );
		FreeDiskObject(_dobj);
		appicon = NULL;
		_dobj = NULL;
	}

	if (iconifyPort)
	{
		FreeSysObject ( ASOT_PORT, iconifyPort ); 
		iconifyPort = NULL;
	}
}


void refresh_aga()
{
	if (use_delta_buffer)
	{
		// hack: this forces refresh //
		uae_u8 *ptr = oldpixbuf;
		int i, len = gfxvidinfo.width;
		len *= gfxvidinfo.pixbytes;
		/* v18 (TODO 4.6): the buffer height, not the window height -
		 * in fullscreen the buffer is gfx_height_fs high; a smaller
		 * buffer was read and written past its end */
		for (i=0; i < gfxvidinfo.height; ++i)
		{
			ptr[00000] ^= 255;
			ptr[len-1] ^= 255;
			ptr += gfxvidinfo.rowbytes;
		}
	}
	BeginRefresh (W);
	flush_block (0, gfxvidinfo.height - 1);
	EndRefresh (W, TRUE);
}

void handle_events(void)
{
	struct IntuiMessage *msg;
	int dmx, dmy, mx, my, class, code, qualifier;
	int wheel_y;
	UWORD GadgetID;

   /* this function is called at each frame, so: */

    ++frame_num;       /* increase frame counter */

#if 0
    save_frame();      /* possibly save frame    */
#endif

#ifdef DEBUGGER
    /*
     * This is a hack to simulate ^C as is seems that break_handler
     * is lost when system() is called.
     */

	if (SetSignal (0L, SIGBREAKF_CTRL_C | SIGBREAKF_CTRL_D) & (SIGBREAKF_CTRL_C|SIGBREAKF_CTRL_D)) 
	{
		activate_debugger ();
	}
#endif

	if (iconifyPort)		// iconifyed mode..
	{
		if (is_uniconifyed())
		{
			open_window_as_last();
			dispose_Iconify();
		}

		appw_events();
		return;
	}

	while ( (W) && (msg = (struct IntuiMessage*) GetMsg (W->UserPort)) )
	{
		class     = msg->Class;
		code      = msg->Code;
		dmx       = msg->MouseX;
		dmy       = msg->MouseY;
		mx        = msg->IDCMPWindow->MouseX; // Absolute pointer coordinates
		my        = msg->IDCMPWindow->MouseY; // relative to the window
		qualifier = msg->Qualifier;
		/* IAddress is only a gadget for IDCMP_GADGETUP (with
		 * IDCMP_EXTENDEDMOUSE it is a struct IntuiWheelData) */
	 	GadgetID = (class == IDCMP_GADGETUP && msg -> IAddress)
			? ((struct Gadget *) ( msg -> IAddress)) -> GadgetID : 0 ;
		wheel_y = 0;
		if (class == IDCMP_EXTENDEDMOUSE && code == IMSGCODE_INTUIWHEELDATA
		    && msg->IAddress)
			wheel_y = ((struct IntuiWheelData *) msg->IAddress)->WheelY;

		ReplyMsg ((struct Message*)msg);

		switch (class)
		{
			case IDCMP_NEWSIZE:
//				do_inhibit_frame ((W->Flags & WFLG_ZOOMED) ? 1 : 0);
				p96_force_present = true;
				break;

			case IDCMP_REFRESHWINDOW:

				if (screen_is_picasso == 0) 	refresh_aga();
				p96_force_present = true;
				break;

			case IDCMP_GADGETUP:

				switch (GadgetID)
				{
					case GID_ICONIFY: 
						if (enable_Iconify())
						{
							empty_msg_queue(W->UserPort);
							close_window();
						}
						break;

					case GID_FULLSCREEN:
						toggle_fullscreen();
						break;

					case GID_PADLOCK:
						toggle_mousegrab();
						break;

					default:
						break;
				}
				break;

			case IDCMP_CLOSEWINDOW:

				/* Wie der "Stop"-Knopf der GUI: Emulation beenden und zurueck
				 * zur Konfiguration - NICHT das ganze Programm beenden. */
				uae_restart (-1, NULL);
				break;

			case IDCMP_RAWKEY: 
				{
					int keycode;
					int state   = code & 128 ? 0 : 1;
					int ievent;

					int hkcode;

					keycode = remap_scancode[code];

					/* Hotkeys: Sondertasten (0x60..0x67) nach der physischen
					 * Taste pruefen, nicht nach der Umbelegung oben
					 * (remap_scancode tauscht Alt und Amiga/Windows-Taste fuer
					 * den emulierten Amiga). Sonst waere "Ctrl + Left Alt + Q"
					 * in Wirklichkeit Ctrl + linke Amiga/Windows-Taste + Q. */
					hkcode = code & 0x7f;
					if (hkcode < 0x60 || hkcode > 0x67)
						hkcode = (unsigned char) keycode & 0x7f;

//					printf("pc rawkey %02x, amiga rawkey %02x\n",code,keycode);

					/* v21: wheel already sent through IDCMP_EXTENDEDMOUSE */
					if (wheel_ext_seen && (code & 0x7f) >= 0x7a && (code & 0x7f) <= 0x7d)
						break;

					if ((qualifier & IEQUALIFIER_REPEAT) == 0)
					{
						/* We just want key up/down events - not repeats */

						if ((ievent = match_hotkey_sequence (hkcode, state))) {
							handle_hotkey_event (ievent, state);
							/* Loslassen einer Sondertaste, deren Druck der
							 * Amiga bekommen hat, trotzdem weitergeben -
							 * sonst bleibt z. B. Ctrl im Amiga gedrueckt. */
							if (!state && hk_key_sent[keycode & 0x7f]) {
								hk_key_sent[keycode & 0x7f] = 0;
								inputdevice_do_keyboard (keycode, 0);
							}
						} else {
							hk_key_sent[keycode & 0x7f] = state ? 1 : 0;
							inputdevice_do_keyboard (keycode, state);
						}
					}
				 }
				break;

			case IDCMP_EXTENDEDMOUSE:
				/* v21: mouse wheel as in WinUAE (WM_MOUSEWHEEL): axis 2 of
				 * the mouse, 120 per notch; inputdevice.c sends it to the
				 * Amiga as NewMouse raw key 0x7A (up) or 0x7B (down), which
				 * AmigaOS 3.2 understands without a driver (IControl).
				 * WheelY < 0 = wheel turned up (away from the user). */
				if (code == IMSGCODE_INTUIWHEELDATA) {
					wheel_ext_seen = 1;
					if (wheel_y)
						setmousestate (0, 2, -wheel_y * 120, 0);
				}
				break;

			case IDCMP_MOUSEMOVE:
				/* v18: with Magic Mouse the Amiga pointer follows the
				 * host pointer (magic_mouse_sync()), no relative moves */
				if (!magic_mouse_active ()) {
					setmousestate (0, 0, dmx, 0);
					setmousestate (0, 1, dmy, 0);
				}

				if (usepub)
				{
					POINTER_STATE new_state = get_pointer_state (W, mx, my);
					if (new_state != pointer_state) {
					pointer_state = new_state;
					if (pointer_state == INSIDE_WINDOW)
						hide_pointer (W);
					else
						show_pointer (W);
					}
				}
				break;

			case IDCMP_MOUSEBUTTONS:
				if (code == SELECTDOWN) setmousebuttonstate (0, 0, 1);
				if (code == SELECTUP)   setmousebuttonstate (0, 0, 0);
				/* v17: in window mode the middle button can give the
				 * pointer back to Workbench instead of the Amiga */
				if (code == MIDDLEDOWN && usepub && !is_fullscreen_state
				    && changed_prefs.amiga_middle_release) {
					middle_released = 1;
					release_window ();
				} else if (code == MIDDLEUP && middle_released) {
					middle_released = 0;
				} else {
					if (code == MIDDLEDOWN) setmousebuttonstate (0, 2, 1);
					if (code == MIDDLEUP)   setmousebuttonstate (0, 2, 0);
				}
				if (code == MENUDOWN)   setmousebuttonstate (0, 1, 1);
				if (code == MENUUP)     setmousebuttonstate (0, 1, 0);
				break;

			/* Those 2 could be of some use later. */
			case IDCMP_DISKINSERTED:
				/*printf("diskinserted(%d)\n",code);*/
				break;

			case IDCMP_DISKREMOVED:
				/*printf("diskremoved(%d)\n",code);*/
				break;

			case IDCMP_ACTIVEWINDOW:
				p96_force_present = true;
				/* When window regains focus (presumably after losing focus at some
				 * point) UAE needs to know any keys that have changed state in between.
				 * A simple fix is just to tell UAE that all keys have been released.
				 * This avoids keys appearing to be "stuck" down.
				 */
				inputdevice_acquire ();
				inputdevice_release_all_keys ();
				reset_hotkeys ();
				memset (hk_key_sent, 0, sizeof hk_key_sent);
				break;

			case IDCMP_INACTIVEWINDOW:
				inputdevice_unacquire ();
				break;

			case IDCMP_INTUITICKS:
#ifdef __amigaos4__
				grabTicks--;
				if (grabTicks < 0) {
					grabTicks = GRAB_TIMEOUT;
					#ifdef __amigaos4__
					if (mouseGrabbed)
						grab_pointer (W);
					#endif
				}
#endif
				break;

			default:
				write_log ("Unknown event class: %x\n", class);
				break;
		}
	}

    appw_events();
}

/***************************************************************************/

int debuggable (void)
{
    return 1;
}

/***************************************************************************/

int mousehack_allowed (void)
{
    return 0;
}

/***************************************************************************/

void LED (int on)
{
}

/***************************************************************************/

/* sam: need to put all this in a separate module */

#ifdef PICASSO96

/*
 * Add a screenmode to the emulated P96 display database
 */

static void add_p96_mode (int width, int height, int depth, int *count)
{
	unsigned int i;

	if (*count < MAX_PICASSO_MODES)
	{
		DisplayModes[*count].res.width  = width;
		DisplayModes[*count].res.height = height;
		DisplayModes[*count].depth      = depth >> 3;
		DisplayModes[*count].refresh    = 75;
		(*count)++;

		write_log ("AMIGFX: Added P96 mode: %dx%dx%d\n", width, height, depth);
	}
	else
	{
		static int said;

		if (!said)
		{
			said = 1;
			write_log ("AMIGFX: P96 mode table full (%d modes): %dx%dx%d and later modes are not offered\n",
				MAX_PICASSO_MODES, width, height, depth);
		}
	}
}

BOOL has_p96_mode( uae_u32 width, uae_u32 height, int depth, int max_modes )
{
	struct PicassoResolution *i;

	if (max_modes>MAX_PICASSO_MODES) max_modes = MAX_PICASSO_MODES;
	
	for (i = DisplayModes; i < DisplayModes + max_modes ; i++ )
	{
		if ((i -> res.width == width) &&
			(i -> res.height == height) &&
			((i -> depth << 3) == depth)) return TRUE;
	}

	return FALSE;
}


int DX_Blit (int srcx, int srcy, int dstx, int dsty, int width, int height, BLIT_OPCODE opcode)
{
	DEBUG_LOG ("DX_Blit (sx:%d sy:%d dx:%d dy:%d w:%d h:%d op:%d)\n", srcx, srcy, dstx, dsty, width, height, opcode);

	if (opcode == BLIT_SRC ) 
	{
		if (is_p96_dest_offset)		// if we draw direct into the window, and we center it!
		{
			dstx += p96_xoffset;
			dsty += p96_yoffset;
		}

		ULONG error = BltBitMapTags(
				BLITA_SrcType, BLITT_BITMAP,
				BLITA_DestType, BLITT_BITMAP,
				BLITA_Source, draw_p96_RP->BitMap,
				BLITA_Dest, draw_p96_RP->BitMap,
				BLITA_SrcX, srcx,
				BLITA_SrcY, srcy,
				BLITA_Width,  width,
				BLITA_Height, height,
				BLITA_DestX, dstx,
				BLITA_DestY, dsty,
				TAG_END);

		if (error == 0)
		{
			p96_gfx_updated = true;
			DX_Invalidate (dsty, dsty + height - 1);
			return 1;
		}
	}

	dx_blit_count++;

	return 0;
}

int DX_Fill (int dstx, int dsty, int width, int height, uae_u32 color, RGBFTYPE rgbtype)
{
	DEBUG_LOG ("DX_Fill (x:%d y:%d w:%d h:%d color=%08x)\n", dstx, dsty, width, height, color);

	if (draw_p96_RP -> BitMap)
	{
		unsigned int argb = color;

		switch (picasso_vidinfo.rgbformat)
		{
			case RGBFB_R5G5B5:
				{
					int r,g,b;
					r = (((color  >> 10) & 0x1F) *255) / 0x1F;
					g = (((color >> 5) & 0x1F) * 255) / 0x1F;
					b = ((color & 0x1F) * 255) / 0x1F;
					argb = 0xFF000000 | r * 0x010000 | g * 0x000100 | b * 0x000001;
				}
				break;

			case RGBFB_R5G6B5:
				{
					int r,g,b;
					r = (((color  >> 11) & 0x1F) *255) / 0x1F;
					g = (((color >> 5) & 0x3F) * 255) / 0x3F;
					b = ((color & 0x1F) * 255) / 0x1F;
					argb = 0xFF000000 | r * 0x010000 | g * 0x000100 | b * 0x000001;
				}
				break;

			case RGBFB_R5G6B5PC:
				{
					int rev;
					int r,g,b;
					rev = (color << 8)  | (color >> 8);
					r = (((rev  >> 11) & 0x1F) *255) / 0x1F;
					g = (((rev >> 5) & 0x3F) * 255) / 0x3F;
					b = ((rev & 0x1F) * 255) / 0x1F;
					argb = 0xFF000000 | r * 0x010000 | g * 0x000100 | b * 0x000001;
				}
				break;

			case RGBFB_A8R8G8B8:

				// if you have color problems maybe this... feel free try to remove it.
				// to see if color problem comes back..

				argb = 0xFF000000 | color;	
				break;

			case RGBFB_B8G8R8A8:
				argb = 0xFF000000 | bswap_32 (color);
				break;
		}

		if (is_p96_dest_offset)
		{
			dstx += p96_xoffset;
			dsty += p96_yoffset;
		}

		RectFillColor(draw_p96_RP, dstx, dsty, dstx + width - 1, dsty + height - 1,argb);
		p96_gfx_updated = true;
		DX_Invalidate (dsty, dsty + height - 1);
		return 1;
	}

	dx_rect_count++;

	return 0;
}

#define is_hwsurface true

void DX_Invalidate (int first, int last)
{
//    DEBUG_LOG ("Function: DX_Invalidate %d - %d\n", first, last);

	if (!picasso_invalid_lines) return;
	if (first > last) return;

	picasso_has_invalid_lines = 1;
	if (first < picasso_invalid_start) picasso_invalid_start = first;
	if (last > picasso_invalid_stop) picasso_invalid_stop = last;

	while (first <= last)
	{
		picasso_invalid_lines[first] = 1;
		first++;
	}
}

int DX_BitsPerCannon (void)
{
	return 8;
}

void output_update_clut()
{
	if (output_clut_needs_update == false) return;
	output_clut_needs_update = false;
	
	int _start = 0;
	int _count = 256;

	if (picasso_vidinfo.pixbytes != 1)
	{
		while (_count-- > 0)
		{
			uint32 raw_data;

			int r = picasso96_state.CLUT[_start].Red;
			int g = picasso96_state.CLUT[_start].Green;
			int b = picasso96_state.CLUT[_start].Blue;

			raw_data = (((r & redmask) << redshift) >>(8-redbits)) | 
					(((g & greenmask) << greenshift) >> (8-greenbits)) | 
					(((b & bluemask) << blueshift) >> (8-bluebits));

			if (byte_swap_16bit) raw_data = ((raw_data & 0xFF) << 8) | ((raw_data >> 8) & 0xFF);
			picasso_vidinfo.clut[_start] = raw_data;
			_start++;
		}
	}
}

void DX_SetPalette (int start, int count)
{
	DEBUG_LOG ("Function: DX_SetPalette\n");

	// exit if not valid !!!
	if (! screen_is_picasso) return;

	start &=255;
	if (start + count > 256) count = 256 - start;

	// we need to keep picasso_vidinfo.clut upto date, as used for stuff!
	// update other color tables.

	if (set_palette_fn)	// we need to convert !!
	{
		int n;

		for (n = start ; n<(start+count); n++ ) set_palette_fn( picasso96_state.CLUT, n );
	}
	else if ((S)&&(W -> BorderTop == 0))
	{
		if (picasso96_state.RGBFormat == RGBFB_CHUNKY) 
		{
			SetPalette_8bit_screen(start, count);
		}
	}

	dx_pal_count++;
}

void DX_SetPalette_vsync(void)
{
	if (palette_update_end > palette_update_start)
	{
		DX_SetPalette (palette_update_start, palette_update_end - palette_update_start);
		palette_update_end  = 0;
		palette_update_start = 0;
	}

	dx_pal_sync_count++;
}


void add_native_modes( int depth, int *count )
{
	ULONG ID;
	struct DisplayInfo dispi;
	struct DimensionInfo di;
	int w,h;

	for( ID = NextDisplayInfo( INVALID_ID ) ; ID !=INVALID_ID ;  ID = NextDisplayInfo( ID ) )
	{
		if (
			(GetDisplayInfoData( NULL, &di, sizeof(di) , DTAG_DIMS, ID)) &&
			(GetDisplayInfoData( NULL, &dispi, sizeof(dispi) ,  DTAG_DISP, ID))
		)
		{
			if ( (depth == 15 ? 16: depth) == (di.MaxDepth == 24 ?  32 : di.MaxDepth) )
			{
				w =  di.Nominal.MaxX -di.Nominal.MinX +1;
				h =  di.Nominal.MaxY -di.Nominal.MinY +1;

				if ( has_p96_mode( w,  h, depth, *count ) == FALSE )
				{
					add_p96_mode ( w, h, depth, count);
				}
			}
		}
	}
}

int DX_FillResolutions (uae_u16 *ppixel_format)
{
    int i;
    int count = 0;

    DEBUG_LOG ("Function: DX_FillResolutions\n");

//	CFG_16bit_mode = RGBFB_R5G5B5;
	CFG_16bit_mode = RGBFB_R5G6B5;
//	CFG_16bit_mode = RGBFB_R5G6B5PC;

	CFG_32bit_mode = RGBFB_A8R8G8B8;
//	CFG_32bit_mode = RGBFB_B8G8R8A8;

	*ppixel_format =RGBFF_CHUNKY;
	*ppixel_format |= 1 << CFG_16bit_mode;
	*ppixel_format |= 1 << CFG_32bit_mode;

    /* Check list of standard P96 screenmodes */

	add_native_modes( 8, &count );
	add_native_modes( 16, &count );
	add_native_modes( 32, &count );

	return count;
}

APTR p96_lock = NULL;

uae_u8 *gfx_lock_picasso (void)
{
	uae_u8 * address = NULL;
	ULONG format ;

	if (p96_lock) gfx_unlock_picasso ();

	if (draw_p96_RP -> BitMap)
	{
		p96_lock = IGraphics -> LockBitMapTags(draw_p96_RP -> BitMap,
			LBM_BaseAddress, (APTR *) &address,
			LBM_PixelFormat, (APTR *) &format,
			LBM_BytesPerRow, &picasso_vidinfo.rowbytes,
			TAG_END	);

		if (p96_lock)
		{
			if (is_p96_dest_offset)
			{
				 address += (p96_xoffset + p96_yoffset * picasso_vidinfo.rowbytes);
			}
		}
	}
	
	return (APTR ) address;
}

void gfx_unlock_picasso (void)
{
	DEBUG_LOG ("Function: gfx_unlock_picasso\n");

	if (p96_lock)
	{
		IGraphics -> UnlockBitMap( p96_lock );
		p96_lock = NULL;
		p96_gfx_updated = true;
	}

	dx_lock_count++;
}

static void set_window_for_picasso (void)
{
	write_log ("Function: set_window_for_picasso\n");

 //	if (screen_was_picasso) return;

	if (current_width == picasso_vidinfo.width 
		&& current_height == picasso_vidinfo.height
		&& current_depth == picasso_vidinfo.depth)
		return;

	write_log("---------------------------------------\n");
	write_log("current_width %d,  current_height %d, current_depth %d\n",current_width,current_height,current_depth );
	write_log("new_width %d,  new_height %d, new_p96_depth %d \n",picasso_vidinfo.width,picasso_vidinfo.height,picasso_vidinfo.depth);
	write_log("----------------------------------------\n");


	p96_xoffset = 0;
	p96_yoffset = 0;
	
	picasso96_state.RGBFormat = picasso_vidinfo.rgbformat;

	current_width = picasso_vidinfo.width;
	current_height = picasso_vidinfo.height;
	current_depth = picasso_vidinfo.depth;

	/* own screen for RTG ("Fullscreen (Picasso96 modes)") that is smaller
	 * than the new RTG mode: open a fitting screen */
	if (screen_is_picasso && !usepub && S && fullscreen_override < 0
	    && currprefs.gfx_pfullscreen
	    && (S->Width < picasso_vidinfo.width || S->Height < picasso_vidinfo.height))
	{
		write_log ("AMIGFX: RTG mode %dx%d larger than the screen - reopening\n",
			   picasso_vidinfo.width, picasso_vidinfo.height);
		reopen_display ();
		return;
	}

	graphics_subshutdown();
	graphics_subinit();
	win_fit_picture ();	/* v18: RTG mode changed - window follows */
}

void update_p96_format()
{
	switch (picasso_vidinfo.depth)
	{
		case 8:	picasso_vidinfo.pixbytes = 1;
				picasso_vidinfo.rgbformat = RGBFB_CLUT;
				break;

		case 16:	picasso_vidinfo.pixbytes = 2;
				picasso_vidinfo.rgbformat = CFG_16bit_mode;
				break;

		case 32:	picasso_vidinfo.pixbytes = 4;
				picasso_vidinfo.rgbformat = CFG_32bit_mode;
				break;
	}

	picasso_vidinfo.rowbytes = picasso_vidinfo.width * picasso_vidinfo.pixbytes;
}

void gfx_set_picasso_modeinfo (int w, int h, int depth, int rgbfmt)		// called from picasso96.c
{
	DEBUG_LOG ("Function: gfx_set_picasso_modeinfo w: %d h: %d depth: %d rgbfmt: %d\n", w, h, depth, rgbfmt);

	picasso_vidinfo.width = w;
	picasso_vidinfo.height = h;
	picasso_vidinfo.depth = depth;

	update_p96_format();
	set_window_for_picasso();

}

void gfx_set_picasso_state (int on)
{
	DEBUG_LOG ("Function: gfx_set_picasso_state: %d\n", on);

	p96_force_present = true;	/* v16 */

	if (on == screen_is_picasso)
	{
		return;
	}

	// We can get called by drawing_init() when there's 
	// no window opened yet...

	if ( W == NULL)
	{
		write_log("no window open... so nothing to do?\n");
		return;
	}

	win_remember_aga_size ();	/* v18: chipset window size, before RTG */

	screen_was_picasso = screen_is_picasso;
	screen_is_picasso = on;

	if (on)
	{
		// Set height, width for Picasso gfx
		current_width  = picasso_vidinfo.width;
		current_height = picasso_vidinfo.height;
		current_depth = picasso_vidinfo.depth;
	}
	else
	{
		// Set height, width for Amiga gfx
		current_width  = gfxvidinfo.width;
		current_height = gfxvidinfo.height;
		current_depth = 0;
	}

	if (display_needs_reopen ())
	{
		write_log ("AMIGFX: %s display wants %s - reopening\n", on ? "RTG" : "Amiga",
			   usepub ? "an own screen" : "a window");
		reopen_display ();
	}
	else
	{
		graphics_subshutdown ();
		graphics_subinit ();
		win_fit_picture ();	/* v18: window in RTG resolution / back to chipset size */
	}

	if (on) DX_SetPalette (0, 256);
}
#endif

/***************************************************************************/

static int led_state[5];

#define WINDOW_TITLE PACKAGE_STRING

static void set_title (void)
{
#if 0

	static char title[80];
	static char ScreenTitle[200];

	if (!usepub) return;

	sprintf (title,"%sPower: [%c] Drives: [%c] [%c] [%c] [%c]",
		inhibit_frame? WINDOW_TITLE " (PAUSED) - " : WINDOW_TITLE,
		led_state[0] ? 'X' : ' ',
		led_state[1] ? '0' : ' ',
		led_state[2] ? '1' : ' ',
		led_state[3] ? '2' : ' ',
		led_state[4] ? '3' : ' ');

	sprintf (ScreenTitle,
		"UAE-%d.%d.%d (%s%s%s)  by Bernd Schmidt & contributors, "
                 "Amiga Port by Samuel Devulder.",
		UAEMAJOR, UAEMINOR, UAESUBREV,
		currprefs.cpu_level==0?"68000":
		currprefs.cpu_level==1?"68010":
		currprefs.cpu_level==2?"68020":"68020/68881",
		currprefs.address_space_24?" 24bits":"",
		currprefs.cpu_compatible?" compat":"");

        SetWindowTitles(W, title, ScreenTitle);

#else

	/* v18: only the display switch (hotkey / Scroll Lock). inhibit_frame is a
	 * bit mask; IHF_PICASSO is set while an RTG screen is shown, so the
	 * window said "Display off" over every running RTG picture. */
	const char *title = (inhibit_frame & (1 << IHF_SCROLLLOCK)) ? WINDOW_TITLE " (Display off)" : WINDOW_TITLE;
	SetWindowTitles (W, title, (char*)-1);

#endif
}

/****************************************************************************/

void main_window_led (int led, int on)                /* is used in amigui.c */
{

#if 0
	if (led >= 0 && led <= 4) led_state[led] = on;
#endif

	set_title ();
}


/****************************************************************************/
/*
 * find the best appropriate color. return -1 if none is available
 */
static LONG ObtainColor (ULONG r,ULONG g,ULONG b)
{
	int i, crgb;
	int colors;

	if (os39 && usepub && CM)
	{
		i = ObtainBestPen (CM, r, g, b,
			OBP_Precision, (use_approx_color ? PRECISION_GUI : PRECISION_EXACT),
			OBP_FailIfBad, TRUE,
			TAG_DONE);
		if (i != -1)
		{
			if (maxpen<256) pen[maxpen++] = i;
			else	i = -1;
		}
		return i;
	}

	colors = is_halfbrite ? 32 : (1 << RPDepth (draw_aga_RP));

	// private screen => standard allocation //
	if (!usepub)
	{
		if (maxpen >= colors) return -1; // no more colors available //
	
		if (os39)
			SetRGB32 (&S->ViewPort, maxpen, r, g, b);
		else
			SetRGB4 (&S->ViewPort, maxpen, r >> 28, g >> 28, b >> 28);
		return maxpen++;
	}

	// public => find exact match //
	r >>= 28; g >>= 28; b >>= 28;

	if (use_approx_color) return get_nearest_color (r, g, b);

	crgb = (r << 8) | (g << 4) | b;

	for (i = 0; i < colors; i++ )
	{
		int rgb = GetRGB4 (CM, i);

		if (rgb == crgb) return i;
	}
	return -1;
}

/****************************************************************************/
/*
 * free a color entry
 */
static void ReleaseColors(void)
{
    if (os39 && usepub && CM)
	while (maxpen > 0)
		ReleasePen (CM, pen[--maxpen]);
    else
	maxpen = 0;
}

/****************************************************************************/


/****************************************************************************/
/* Here lies an algorithm to convert a 12bits truecolor buffer into a HAM
 * buffer. That algorithm is quite fast and if you study it closely, you'll
 * understand why there is no need for MMX cpu to subtract three numbers in
 * the same time. I can think of a quicker algorithm but it'll need 4096*4096
 * = 1<<24 = 16Mb of memory. That's why I'm quite proud of this one which
 * only need roughly 64Kb (could be reduced down to 40Kb, but it's not
 * worth as I use cidx as a buffer which is 128Kb long)..
 ****************************************************************************/

static int dist4 (LONG rgb1, LONG rgb2) /* computes distance very quickly */
{
    int d = 0, t;
    t = (rgb1&0xF00)-(rgb2&0xF00); t>>=8; if (t<0) d -= t; else d += t;
    t = (rgb1&0x0F0)-(rgb2&0x0F0); t>>=4; if (t<0) d -= t; else d += t;
    t = (rgb1&0x00F)-(rgb2&0x00F); t>>=0; if (t<0) d -= t; else d += t;
#if 0
    t = rgb1^rgb2;
    if(t&15) ++d; t>>=4;
    if(t&15) ++d; t>>=4;
    if(t&15) ++d;
#endif
    return d;
}

#define d_dst (00000+(UBYTE*)cidx) /* let's use cidx as a buffer */
#define d_cmd (16384+(UBYTE*)cidx)
#define h_buf (32768+(UBYTE*)cidx)

static int init_ham (void)
{
    int i,t,RGB;

    /* try direct color first */
    for (RGB = 0; RGB < 4096; ++RGB) {
	int c,d;
	c = d = 50;
	for (i = 0; i < 16; ++i) {
		t = dist4 (i*0x111, RGB);
		if (t<d) {
		d = t;
		c = i;
		}
	}
	i = (RGB & 0x00F) | ((RGB & 0x0F0) << 1) | ((RGB & 0xF00) << 2);
	d_dst[i] = (d << 2) | 3; /* the "|3" is a trick to speedup comparison */
	d_cmd[i] = c;		 /* in the conversion process */
    }
    /* then hold & modify */
    for (i = 0; i < 32768; ++i) {
	int dr, dg, db, d, c;
	dr = (i>>10) & 0x1F; dr -= 0x10; if (dr < 0) dr = -dr;
	dg = (i>>5)  & 0x1F; dg -= 0x10; if (dg < 0) dg = -dg;
	db = (i>>0)  & 0x1F; db -= 0x10; if (db < 0) db = -db;
	c  = 0; d = 50;
	t = dist4 (0,  0*256 + dg*16 + db); if (t < d) {d = t; c = 0;}
	t = dist4 (0, dr*256 +  0*16 + db); if (t < d) {d = t; c = 1;}
	t = dist4 (0, dr*256 + dg*16 +  0); if (t < d) {d = t; c = 2;}
	h_buf[i] = (d<<2) | c;
    }
    return 1;
}

/* great algorithm: convert trucolor into ham using precalc buffers */
#undef USE_BITFIELDS
static void ham_conv (UWORD *src, UBYTE *buf, UWORD len)
{
	union { struct { ULONG _:17,r:5,g:5,b:5;} _; ULONG all;} rgb, RGB;

	rgb.all = 0;

	while(len--)
	{
		UBYTE c,t;
		RGB.all = *src++;
		c = d_cmd[RGB.all];

		// cowabonga! //
		t = h_buf[16912 + RGB.all - rgb.all];

#ifndef USE_BITFIELDS

		if(t<=d_dst[RGB.all])
		{
			static int ht[]={32+10,48+5,16+0}; ULONG m;
			t &= 3; m = 0x1F<<(ht[t]&15);
			m = ~m; rgb.all &= m;
			m = ~m; m &= RGB.all;rgb.all |= m;
			m >>= ht[t]&15;
			c = (ht[t]&~15) | m;
		}
		else
		{
			rgb.all = c;
			rgb.all <<= 5; rgb.all |= c;
			rgb.all <<= 5; rgb.all |= c;
		}
#else
		if(t<=d_dst[RGB.all])
		{
			t&=3;
			if(!t)
			{
				c = 32; c |= (rgb._.r = RGB._.r);
			}
			else 
			{
				--t; if(!t) {c = 48; c |= (rgb._.g = RGB._.g);
			}
			else
			{
				c = 16; c |= (rgb._.b = RGB._.b);}
			}
		}
		else rgb._.r = rgb._.g = rgb._.b = c;
#endif
		*buf++ = c;
	}
}

/****************************************************************************/

int check_prefs_changed_gfx (void)
{
	return 0;
}

/****************************************************************************/

void toggle_mousegrab (void)
{
#ifdef __amigaos4__
    mouseGrabbed = 1 - mouseGrabbed;
    grabTicks    = GRAB_TIMEOUT;
    if (W)
	grab_pointer (W);
#else
    write_log ("Mouse grab not supported\n");
#endif
}

int is_fullscreen (void)
{
    return is_fullscreen_state ? 1: 0;
}

static inline void conv_WritePixelArray(uint8 *src_buffer_ptr, int src_BytesPerRow, int miny, int maxy, int dst_BytesPerRow, struct RastPort *rp)
{
	int yy;
	for (yy=miny;yy<=maxy;yy++)
	{				
		p96_conv_fn(
			src_buffer_ptr + (yy*src_BytesPerRow), 
			conv_tmp_buffer + (yy*conv_tmp_buffer_bpr), 
			picasso_vidinfo.width );
	}

	WritePixelArray( (void *) conv_tmp_buffer,0, miny,conv_tmp_buffer_bpr, 
		COMP_FMT_SRC, rp, 0, miny, picasso_vidinfo.width, maxy-miny+1 );
}

static inline void conv_WritePixelArray_CLUT(uint8 *src_buffer_ptr, int src_BytesPerRow, int miny, int maxy, int dst_BytesPerRow, struct RastPort *rp )
{
	int yy;

	for (yy=miny;yy<=maxy;yy++)
	{				
		p96_conv_fn(
			src_buffer_ptr + (yy*src_BytesPerRow), 
			conv_tmp_buffer + (yy*conv_tmp_buffer_bpr), 
			picasso_vidinfo.width );
	}

	WritePixelArray( (void *) conv_tmp_buffer, 0, miny, conv_tmp_buffer_bpr, 
		PIXF_CLUT, rp, p96_xoffset, p96_yoffset+miny, picasso_vidinfo.width,  maxy-miny+1 );
}

void p96_conv_all()
{	
	bool failed = false;
	
	APTR lock_src,lock_dest;
	ULONG src_BytesPerRow,dest_BytesPerRow;
	uint8 *src_buffer_ptr;
	char *dest_buffer_ptr;

	int y;
	int dest_bpr;

	if (conv_p96_RP.BitMap != draw_p96_RP -> BitMap)
		{ write_log("conv bitmap is expected to be draw bitmap\n");return; }

	if (draw_p96_RP -> BitMap == NULL)
		{ write_log("draw_p96_RP -> BitMap has no bitmap\n");return; }

	if (picasso_invalid_lines == NULL )
		{ write_log("unexpcted NULL on picasso_invalid_lines\n"); return; }

	if (conv_tmp_buffer == NULL)
		{ write_log("unexpcted NULL on conv_tmp_buffer\n"); return; }

	dest_bpr = comp_p96_RP.BitMap ?
		comp_p96_RP.BitMap -> BytesPerRow : 
		picasso_vidinfo.width * 4;

	src_buffer_ptr = draw_p96_RP -> BitMap -> Planes[0] ;			// <----- WHY THIS WORKS, BECOUSE ITS IN FAST MEM (I HOPE)...
	src_BytesPerRow = draw_p96_RP -> BitMap -> BytesPerRow;

	if (src_buffer_ptr) 
	{
		int miny = picasso_vidinfo.height;
		int maxy = -1;

		if ( COMP_FMT_SRC != PIXF_NONE ) // for true color
		{
			/* count the invalid lines that needs to be updated, and do it in a bulk */

			for (y=0;y<picasso_vidinfo.height;y++)
			{
				if (picasso_invalid_lines[y]) 
				{
					if (y<miny) miny = y;
					if (y>maxy) maxy = y;
					picasso_invalid_lines[y] = 0;
				}
				else
				{
					if (miny<=maxy)
					{
						conv_WritePixelArray(src_buffer_ptr,src_BytesPerRow, miny,  maxy,  dest_bpr,  &comp_p96_RP);
						miny = picasso_vidinfo.height;
						maxy = -1;
					}
				}
			}

			if (miny<=maxy)
			{
				conv_WritePixelArray(src_buffer_ptr,src_BytesPerRow, miny,  maxy, dest_bpr, &comp_p96_RP);
			}
		}
		else		// for 8bit
		{
			for (y=0;y<picasso_vidinfo.height;y++)
			{
				if (picasso_invalid_lines[y]) 
				{
					if (y<miny) miny = y;
					if (y>maxy) maxy = y;
					picasso_invalid_lines[y] = 0;
				}
				else
				{
					if (miny<=maxy)
					{
						conv_WritePixelArray_CLUT(src_buffer_ptr,src_BytesPerRow, miny,  maxy,  dest_bpr,  &comp_p96_RP);
						miny = picasso_vidinfo.height;
						maxy = -1;
					}
				}
			}

			if (miny<=maxy)
			{
				conv_WritePixelArray_CLUT(src_buffer_ptr,src_BytesPerRow, miny,  maxy,  dest_bpr,  &comp_p96_RP);
			}
		}
	}
}

#define debug_vsync_time 0

#if debug_vsync_time
int every = 0;
#endif

/*
 * Present the emulated picture: Picasso96 format/palette update and
 * conversion, then BackFill_Func() (CompositeTags into the window).
 *
 * Called exactly once per frame from vsync_handler() in custom.c, after
 * vsync_handle_redraw() has flushed the last lines of the frame.
 *
 * This used to be the body of is_vsync(). The core calls is_vsync() as a
 * pure query in several places (custom.c, drawing.c, audio.c), so the
 * whole frame was composited twice whenever a frame had no changed lines
 * (e.g. static screen without the LED status line). With the JIT and CPU
 * speed "Maximum" the 68k only gets the host time left over in the frame,
 * so the second composite made the emulation up to ~8x slower.
 */
/*
 * v16: hardware sprite (mouse pointer) of the uaegfx card (picasso96.c keeps
 * image, colours and position). The pointer is mixed into the output by a
 * second composite over the RTG picture (BackFill_Sprite() in comp.c). With
 * an 8 bit (CLUT) host screen there is no composite; the card then does not
 * offer a hardware sprite and Picasso96 draws its software pointer.
 */
extern void BackFill_Sprite (struct BitMap *bm, int w, int h, int x, int y);

static struct BitMap *p96_sprite_bm;
static uae_u32        p96_sprite_serial;
static int            p96_sprite_built;

int gfx_rtg_sprite_supported (void)
{
	return W && W->RPort && W->RPort->BitMap
		&& GetBitMapAttr (W->RPort->BitMap, BMA_DEPTH) > 8;
}

static void p96_sprite_free (void)
{
	if (p96_sprite_bm)
	{
		WaitBlit ();
		FreeBitMap (p96_sprite_bm);
		p96_sprite_bm = NULL;
	}
	p96_sprite_built = 0;
}

static int p96_sprite_build (void)
{
	struct picasso96_sprite *spr = &picasso96_sprite;
	APTR lock;
	uae_u8 *base = NULL;
	ULONG bpr = 0;
	int x, y;

	if (!p96_sprite_bm)
	{
		/* video memory first (hardware composite), else normal memory */
		p96_sprite_bm = AllocBitMapTags (P96_SPRITE_MAXWIDTH, P96_SPRITE_MAXHEIGHT, 32,
				BMATags_PixelFormat, PIXF_A8R8G8B8,
				BMATags_Displayable, TRUE,
				TAG_DONE);
		if (!p96_sprite_bm)
			p96_sprite_bm = AllocBitMapTags (P96_SPRITE_MAXWIDTH, P96_SPRITE_MAXHEIGHT, 32,
					BMATags_PixelFormat, PIXF_A8R8G8B8,
					BMATags_Displayable, FALSE,
					TAG_DONE);
		if (!p96_sprite_bm)
		{
			write_log ("AMIGFX: no bitmap for the RTG mouse pointer\n");
			return 0;
		}
		p96_sprite_built = 0;
	}

	if (p96_sprite_built && p96_sprite_serial == spr->serial)
		return 1;

	lock = IGraphics -> LockBitMapTags (p96_sprite_bm,
			LBM_BaseAddress, (APTR *) &base,
			LBM_BytesPerRow, &bpr,
			TAG_END);
	if (!lock || !base)
	{
		if (lock)
			IGraphics -> UnlockBitMap (lock);
		return 0;
	}
	for (y = 0; y < P96_SPRITE_MAXHEIGHT; y++)
	{
		uae_u8 *d = base + y * bpr;
		for (x = 0; x < P96_SPRITE_MAXWIDTH; x++, d += 4)
		{
			int pen = (x < spr->width && y < spr->height)
				? spr->pixels[y * P96_SPRITE_MAXWIDTH + x] & 3 : 0;
			uae_u32 c = pen ? (0xff000000 | (spr->colors[pen] & 0x00ffffff)) : 0;
			/* PIXF_A8R8G8B8: bytes A, R, G, B */
			d[0] = c >> 24; d[1] = c >> 16; d[2] = c >> 8; d[3] = c;
		}
	}
	IGraphics -> UnlockBitMap (lock);

	p96_sprite_serial = spr->serial;
	p96_sprite_built = 1;
	return 1;
}

static void p96_sprite_draw (void)
{
	struct picasso96_sprite *spr = &picasso96_sprite;
	static int warned;

	if (!spr->enabled || !spr->visible || !spr->valid)
		return;
	if (!gfx_rtg_sprite_supported ())
	{
		if (!warned++)
			write_log ("AMIGFX: RTG mouse pointer not shown on an 8 bit host screen\n");
		return;
	}
	if (p96_sprite_build ())
		BackFill_Sprite (p96_sprite_bm, spr->width, spr->height, spr->x, spr->y);
}

/*
 * v18: status line (LEDs, FPS, JIT) on RTG screens. drawing.c draws it only
 * into the chipset picture; on a Picasso96 screen it is drawn as 32 bit ARGB
 * (draw_status_line_argb()) and composited over the bottom lines of the RTG
 * picture in the window, like the mouse pointer. The picture of the
 * emulated graphics card (and a screenshot of it) stays untouched.
 */
static struct BitMap *p96_status_bm;
static uae_u32       *p96_status_buf;
static uae_u32       *p96_status_prev;
static int            p96_status_w;
static int            p96_status_shown;

static void p96_status_free (void)
{
	if (p96_status_bm)
	{
		WaitBlit ();
		FreeBitMap (p96_status_bm);
		p96_status_bm = NULL;
	}
	if (p96_status_buf)
	{
		free (p96_status_buf);
		p96_status_buf = NULL;
	}
	if (p96_status_prev)
	{
		free (p96_status_prev);
		p96_status_prev = NULL;
	}
	p96_status_w = 0;
	p96_status_shown = 0;
}

/* 1: new status line built, 0: unchanged or off, -1: switched off (redraw the picture) */
static int p96_status_update (void)
{
	int w = picasso_vidinfo.width;
	int h = draw_status_line_height ();
	size_t size;
	APTR lock;
	uae_u8 *base = NULL;
	ULONG bpr = 0;
	int y;

	if (!currprefs.leds_on_screen || !gfx_rtg_sprite_supported () || w <= 0 || picasso_vidinfo.height <= h)
	{
		if (p96_status_shown)
		{
			p96_status_shown = 0;
			return -1;
		}
		return 0;
	}

	size = (size_t) w * h * sizeof (uae_u32);
	if (w != p96_status_w)
	{
		p96_status_free ();
		p96_status_bm = AllocBitMapTags (w, h, 32,
				BMATags_PixelFormat, PIXF_A8R8G8B8,
				BMATags_Displayable, TRUE,
				TAG_DONE);
		if (!p96_status_bm)
			p96_status_bm = AllocBitMapTags (w, h, 32,
					BMATags_PixelFormat, PIXF_A8R8G8B8,
					BMATags_Displayable, FALSE,
					TAG_DONE);
		p96_status_buf = malloc (size);
		p96_status_prev = malloc (size);
		if (!p96_status_bm || !p96_status_buf || !p96_status_prev)
		{
			static int warned;
			if (!warned++)
				write_log ("AMIGFX: no memory for the status line on RTG screens\n");
			p96_status_free ();
			return 0;
		}
		p96_status_w = w;
	}

	draw_status_line_argb (p96_status_buf, w, w);
	if (p96_status_shown && memcmp (p96_status_buf, p96_status_prev, size) == 0)
		return 0;

	lock = IGraphics -> LockBitMapTags (p96_status_bm,
			LBM_BaseAddress, (APTR *) &base,
			LBM_BytesPerRow, &bpr,
			TAG_END);
	if (!lock || !base)
	{
		if (lock)
			IGraphics -> UnlockBitMap (lock);
		return 0;
	}
	/* PIXF_A8R8G8B8 is 0xAARRGGBB in big endian order */
	for (y = 0; y < h; y++)
		memcpy (base + y * bpr, p96_status_buf + y * w, w * sizeof (uae_u32));
	IGraphics -> UnlockBitMap (lock);

	memcpy (p96_status_prev, p96_status_buf, size);
	p96_status_shown = 1;
	return 1;
}

static void p96_status_draw (void)
{
	int h = draw_status_line_height ();

	if (p96_status_shown && p96_status_bm)
		BackFill_Sprite (p96_status_bm, p96_status_w, h, 0, picasso_vidinfo.height - h);
}

/*
 * v18 (TODO 8.17): Magic Mouse. In a window on the Workbench showing an RTG
 * screen with the hardware mouse pointer, the Amiga pointer follows the
 * host pointer: no mouse grab, the host pointer can leave the window at any
 * time. The position of the Amiga pointer is known exactly (SetSpritePosition
 * of the uaegfx card, hot spot from the BoardInfo); E-UAE sends the relative
 * movement that brings it to the host pointer, the next one when the
 * previous one has arrived. The ratio between sent and seen movement (mouse
 * speed, acceleration of the Input preferences) is measured as it goes. Chipset screens and fullscreen keep
 * the normal relative mouse.
 */
extern int comp_window_to_source (int wx, int wy, int *sx, int *sy);
extern void BackFill_Area (int sx, int sy, int w, int h);

static int magic_mouse_active (void)
{
	struct picasso96_sprite *spr = &picasso96_sprite;

	return changed_prefs.amiga_magic_mouse && W && usepub && !is_fullscreen_state
		&& screen_is_picasso && spr->enabled && spr->visible && spr->valid;
}

/* one axis: send a move only when the previous one has arrived (the Amiga
 * shows a move one to three frames later - sending every frame overshot) */
struct magic_axis {
	int inflight;		/* sent, not seen yet (mouse counts) */
	int base;		/* pointer position when it was sent */
	int wait;		/* frames since */
	float gain;		/* pixels per mouse count, measured */
};

static int magic_axis_step (struct magic_axis *a, int pos, int target)
{
	int d, s;

	if (a->inflight) {
		int moved = pos - a->base;
		float expect = a->inflight * a->gain;

		a->wait++;
		if (moved && (moved > 0) == (a->inflight > 0)
		    && (abs (moved) * 2 >= (int) (expect < 0 ? -expect : expect) || a->wait >= 4)) {
			float g = (float) moved / (float) a->inflight;
			if (g < 0.25f) g = 0.25f;
			if (g > 4.0f) g = 4.0f;
			a->gain = a->gain * 0.5f + g * 0.5f;
			a->inflight = 0;
		} else if (a->wait >= 4) {
			a->inflight = 0;	/* lost (pointer at the screen edge, ...) */
		}
		if (a->inflight)
			return 0;
	}
	d = target - pos;
	s = (int) (d / a->gain);
	if (!s && d)
		s = d > 0 ? 1 : -1;
	if (s > 120) s = 120;
	if (s < -120) s = -120;
	if (s) {
		a->inflight = s;
		a->base = pos;
		a->wait = 0;
	}
	return s;
}

static void magic_mouse_sync (void)
{
	static struct magic_axis ax, ay;
	static int active;
	struct picasso96_sprite *spr = &picasso96_sprite;
	int tx, ty, px, py, sx, sy;

	if (!magic_mouse_active ()
	    || get_pointer_state (W, W->MouseX, W->MouseY) != INSIDE_WINDOW
	    || !comp_window_to_source (W->MouseX, W->MouseY, &tx, &ty)) {
		active = 0;
		return;
	}
	if (!active) {
		active = 1;
		memset (&ax, 0, sizeof ax);
		memset (&ay, 0, sizeof ay);
		ax.gain = ay.gain = 1.0f;
	}

	/* pointer position (hot spot) of the Amiga, in RTG pixels */
	px = spr->x - spr->xoffset;
	py = spr->y - spr->yoffset;

	/* setmousestate() applies the mouse speed of the configuration -
	 * the measured gain takes care of it (and of the acceleration of the
	 * Input preferences) */
	sx = magic_axis_step (&ax, px, tx);
	sy = magic_axis_step (&ay, py, ty);
	if (sx)
		setmousestate (0, 0, sx, 0);
	if (sy)
		setmousestate (0, 1, sy, 0);
}

void amiga_gfx_present (void)
{

#if debug_vsync_time
	struct timeval t1, t2;
	double deltaTime;
	gettimeofday(&t1,NULL);
#endif

/*
	printf("DRAW_FMT_SRC: %d:%d, COMP_FMT_SRC: %d\n", 
			DRAW_FMT_SRC ,
			draw_p96_RP ?
				draw_p96_RP -> BitMap ? 
					GetBitMapAttr( draw_p96_RP -> BitMap, BMA_PIXELFORMAT ) 
					: 0
			: 0,
 			COMP_FMT_SRC);
*/

	if (W)
	{
		if (screen_is_picasso)
		{
//			write_log("picasso_vidinfo.rowbytes %d pixbytes: %d\n",picasso_vidinfo.rowbytes,picasso_vidinfo.pixbytes);

			if (p96_update_format)
			{
				gfx_lock_picasso ();
				gfx_unlock_picasso ();
				p96_update_format = false;
			}

			if (p96_palette_updated)
			{
				if (set_palette_on_vbl_fn) 
				{
					int y = 0;

					set_palette_on_vbl_fn( picasso96_state.CLUT, 0);
					p96_gfx_updated = true;
					for (y=0;y<picasso_vidinfo.height;y++) picasso_invalid_lines[y] = 1;
				}
				p96_palette_updated = false;
			}

			{
				/* v16: composite only when something changed: picture,
				 * mouse pointer, window (p96_force_present), or once a
				 * second as a safety net. A static RTG screen (most of
				 * the time on a Workbench) no longer costs a composite of
				 * the whole window every frame. */
				struct picasso96_sprite *spr = &picasso96_sprite;
				static int last_x, last_y, last_w, last_h, last_vis = -1, idle_frames;
				static uae_u32 last_serial;
				int vis = spr->enabled && spr->visible && spr->valid;
				int need = p96_gfx_updated || p96_force_present;
				int moved = 0;
				int status = p96_status_update ();

				magic_mouse_sync ();	/* v18 */

				if (status < 0)
					need = 1;	/* status line switched off */

				if (vis != last_vis || (vis && spr->serial != last_serial))
					need = 1;
				else if (vis && (spr->x != last_x || spr->y != last_y))
					moved = 1;	/* v18: only the pointer moved */
				if (++idle_frames >= 50)
					need = 1;

				if (p96_gfx_updated)
				{
					if (p96_conv_fn) p96_conv_all();
					p96_gfx_updated = false;
				}

				if (need)
				{
					BackFill_Func(NULL, NULL);
					p96_sprite_draw ();
					p96_status_draw ();
					p96_force_present = false;
					idle_frames = 0;
					last_vis = vis;
					last_x = spr->x;
					last_y = spr->y;
					last_w = spr->width;
					last_h = spr->height;
					last_serial = spr->serial;
				}
				else if (moved)
				{
					/* v18: only the mouse pointer moved - composite the
					 * picture under its old and new position instead of
					 * the whole window (it was a full composite for every
					 * pointer move), then the pointer and the status line */
					BackFill_Area (last_x, last_y, last_w, last_h);
					BackFill_Area (spr->x, spr->y, spr->width, spr->height);
					p96_sprite_draw ();
					p96_status_draw ();
					last_x = spr->x;
					last_y = spr->y;
					last_w = spr->width;
					last_h = spr->height;
				}
				else if (status > 0)
				{
					/* only the status line changed (FPS, LEDs): its LED
					 * boxes are opaque, so it is enough to draw it again */
					p96_status_draw ();
				}
			}
		}
		else
		{
			BackFill_Func(NULL, NULL);
		}
	}


#if debug_vsync_time
	gettimeofday(&t2, NULL);
	deltaTime = (t2.tv_sec - t1.tv_sec) * 1000.0f;		// s to ms
	deltaTime += (t2.tv_usec - t1.tv_usec) / 1000.0f;	// us to ms

	if (deltaTime>5.0f)		// 5 ms long delays...
	{
		if (every++ % 30 == 0)		// report high deleys every now and then.
		{
			write_log("DeltaTime: %f ms time, memory free: %lu\n"
				"dx_rect_count: %d "
				"dx_blit_count: %d "
				"dx_lock_count: %d "
				"dx_pal_sync_count: %d"
				"dx_pal_count: %d\n",

				deltaTime,  
				AvailMem(MEMF_TOTAL),

				dx_rect_count,
				dx_blit_count,
				dx_lock_count,
				dx_pal_sync_count,
				dx_pal_count);
		}

		reset_count();
	}

#endif

	return;
}

/* Vsync mode is not supported by this backend; this is a pure query
 * without side effects (see amiga_gfx_present()). */
int is_vsync (void)
{
	return 0;
}

void toggle_fullscreen (void)
{
	/* v16: from a window to an own screen (mode chosen automatically, as for
	 * "Own screen") and back to a window. Before, the screen type was set
	 * to "Ask" for good: every toggle opened the screen mode requester and
	 * there was no way back to the window. */
	fullscreen_override = is_fullscreen_state ? UAESCREENTYPE_PUBLIC : UAESCREENTYPE_CUSTOM;
	reopen_display ();
}

/****************************************************************************
 *
 * v18: screenshot (Ctrl+Alt+P) as PNG
 *
 * The emulated picture (chipset or Picasso96, as shown, without window
 * borders and scaling) is read in its screen pixel format, converted to
 * 24 bit RGB and written as PNG with zlib (linked anyway). The first try
 * went through datatypes.library: png.datatype created with DTST_RAM did
 * not take the pixels (PDTM_WRITEPIXELARRAY returned 0) and saved a black
 * picture. Files: E-UAE_0001.png ... in the folder of the GUI settings
 * ("Screenshots:", default PROGDIR:Screenshots).
 */

#include <zlib.h>

#define SHOT_DIR "PROGDIR:Screenshots"

/* folder from the GUI settings (gui-reaction/gui_settings.c); weak, so a
 * build with another GUI uses SHOT_DIR */
extern const char *gui_screenshot_dir (void) __attribute__ ((weak));

/* "dir" + "/" if needed, so a file name can be appended */
static void shot_dir (char *buf, size_t size)
{
	const char *d = gui_screenshot_dir ? gui_screenshot_dir () : NULL;
	size_t l;

	if (!d || !d[0])
		d = SHOT_DIR;
	snprintf (buf, size, "%s", d);
	l = strlen (buf);
	if (l > 0 && buf[l - 1] == '/')
		buf[l - 1] = '\0';	/* CreateDir()/Lock() without the slash */
}

static int shot_exists (const char *name)
{
	BPTR lock = Lock (name, SHARED_LOCK);
	if (lock)
	{
		UnLock (lock);
		return 1;
	}
	return 0;
}

static void shot_be32 (uae_u8 *p, uae_u32 v)
{
	p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static int shot_chunk (FILE *f, const char *type, const uae_u8 *data, uae_u32 len)
{
	uae_u8 h[8], c[4];
	uLong crc = crc32 (0L, Z_NULL, 0);

	shot_be32 (h, len);
	memcpy (h + 4, type, 4);
	crc = crc32 (crc, h + 4, 4);
	if (len)
		crc = crc32 (crc, data, len);
	shot_be32 (c, (uae_u32) crc);
	return fwrite (h, 8, 1, f) == 1
		&& (!len || fwrite (data, len, 1, f) == 1)
		&& fwrite (c, 4, 1, f) == 1;
}

/* argb: w * h pixels 0xAARRGGBB; PNG truecolour 8 bit, filter "Sub" */
static int shot_write_png (const char *name, const uae_u32 *argb, int w, int h)
{
	static const uae_u8 sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	uae_u8 ihdr[13];
	uLong rawlen = (uLong) (w * 3 + 1) * h, zlen = compressBound (rawlen);
	uae_u8 *raw = malloc (rawlen), *z = malloc (zlen);
	FILE *f = NULL;
	int x, y, ok = 0;

	if (!raw || !z)
		goto out;
	for (y = 0; y < h; y++)
	{
		uae_u8 *d = raw + (uLong) y * (w * 3 + 1);
		const uae_u32 *s = argb + (uLong) y * w;
		uae_u32 prev = 0;

		*d++ = 1;	/* filter Sub: difference to the left pixel, packs better */
		for (x = 0; x < w; x++)
		{
			uae_u32 c = s[x];
			*d++ = (uae_u8) ((c >> 16) - (prev >> 16));
			*d++ = (uae_u8) ((c >> 8) - (prev >> 8));
			*d++ = (uae_u8) (c - prev);
			prev = c;
		}
	}
	if (compress2 (z, &zlen, raw, rawlen, 6) != Z_OK)
		goto out;

	shot_be32 (ihdr, w);
	shot_be32 (ihdr + 4, h);
	ihdr[8] = 8;	/* bits per sample */
	ihdr[9] = 2;	/* truecolour RGB */
	ihdr[10] = ihdr[11] = ihdr[12] = 0;

	f = fopen (name, "wb");
	if (!f)
	{
		write_log ("Screenshot: cannot create %s\n", name);
		goto out;
	}
	ok = fwrite (sig, 8, 1, f) == 1
		&& shot_chunk (f, "IHDR", ihdr, 13)
		&& shot_chunk (f, "IDAT", z, (uae_u32) zlen)
		&& shot_chunk (f, "IEND", NULL, 0);
	if (fclose (f) != 0)
		ok = 0;
	if (!ok)
		remove (name);
out:
	free (raw);
	free (z);
	return ok;
}

/* one pixel of the screen bitmap as 0xFFRRGGBB; 0 bytes per pixel = unknown format */
static int shot_bytes_per_pixel (ULONG fmt)
{
	switch (fmt)
	{
		case PIXF_A8R8G8B8: case PIXF_A8B8G8R8: case PIXF_R8G8B8A8: case PIXF_B8G8R8A8: return 4;
		case PIXF_R8G8B8: case PIXF_B8G8R8: return 3;
		case PIXF_R5G6B5: case PIXF_R5G6B5PC: case PIXF_B5G6R5PC:
		case PIXF_R5G5B5: case PIXF_R5G5B5PC: case PIXF_B5G5R5PC: return 2;
	}
	return 0;
}

static uae_u32 shot_pixel (const uae_u8 *p, ULONG fmt)
{
	uae_u32 r = 0, g = 0, b = 0, v;

	switch (fmt)
	{
		case PIXF_A8R8G8B8: r = p[1]; g = p[2]; b = p[3]; break;
		case PIXF_A8B8G8R8: r = p[3]; g = p[2]; b = p[1]; break;
		case PIXF_R8G8B8A8: r = p[0]; g = p[1]; b = p[2]; break;
		case PIXF_B8G8R8A8: r = p[2]; g = p[1]; b = p[0]; break;
		case PIXF_R8G8B8:   r = p[0]; g = p[1]; b = p[2]; break;
		case PIXF_B8G8R8:   r = p[2]; g = p[1]; b = p[0]; break;
		case PIXF_R5G6B5: case PIXF_R5G6B5PC: case PIXF_B5G6R5PC:
			v = fmt == PIXF_R5G6B5 ? (p[0] << 8) | p[1] : (p[1] << 8) | p[0];
			r = (v >> 11) & 31; g = (v >> 5) & 63; b = v & 31;
			if (fmt == PIXF_B5G6R5PC) { uae_u32 t = r; r = b; b = t; }
			r = (r << 3) | (r >> 2); g = (g << 2) | (g >> 4); b = (b << 3) | (b >> 2);
			break;
		case PIXF_R5G5B5: case PIXF_R5G5B5PC: case PIXF_B5G5R5PC:
			v = fmt == PIXF_R5G5B5 ? (p[0] << 8) | p[1] : (p[1] << 8) | p[0];
			r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31;
			if (fmt == PIXF_B5G5R5PC) { uae_u32 t = r; r = b; b = t; }
			r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
			break;
	}
	return 0xff000000 | (r << 16) | (g << 8) | b;
}

void screenshot (int type)
{
	static int next_number = 1;
	static char last_dir[MAX_DPATH];
	struct BitMap *src = NULL;
	int w, h, n, x, y, bpp;
	ULONG fmt;
	APTR lock;
	uae_u8 *base = NULL;
	uae_u32 *argb;
	ULONG bpr = 0;
	char dir[MAX_DPATH], name[MAX_DPATH + 32];
	const char *sep;
	int ok = 0;

	if (screen_is_picasso)
	{
		src = comp_p96_RP.BitMap;
		w = picasso_vidinfo.width;
		h = picasso_vidinfo.height;
	}
	else
	{
		src = comp_aga_RP.BitMap;
		w = gfxvidinfo.width;
		h = gfxvidinfo.height;
	}
	if (!W || !src || GetBitMapAttr (src, BMA_DEPTH) <= 8)
	{
		write_log ("Screenshot: not possible on a screen with 256 colours or less\n");
		return;
	}
	fmt = GetBitMapAttr (src, BMA_PIXELFORMAT);
	bpp = shot_bytes_per_pixel (fmt);
	if (!bpp)
	{
		write_log ("Screenshot: pixel format %lu not supported\n", (unsigned long) fmt);
		return;
	}
	if (w > (int) GetBitMapAttr (src, BMA_WIDTH))
		w = GetBitMapAttr (src, BMA_WIDTH);
	if (h > (int) GetBitMapAttr (src, BMA_HEIGHT))
		h = GetBitMapAttr (src, BMA_HEIGHT);
	if (w <= 0 || h <= 0)
		return;

	argb = malloc ((size_t) w * h * sizeof (uae_u32));
	if (!argb)
	{
		write_log ("Screenshot: no memory for a %dx%d picture\n", w, h);
		return;
	}

	/* v18: read the picture directly in its screen format and convert it
	 * here. BltBitMap() into a 32 bit bitmap of another format did not
	 * convert (the file contained uninitialised memory). */
	WaitBlit ();
	lock = IGraphics -> LockBitMapTags (src,
			LBM_BaseAddress, (APTR *) &base,
			LBM_BytesPerRow, &bpr,
			TAG_END);
	if (!lock || !base)
	{
		if (lock)
			IGraphics -> UnlockBitMap (lock);
		free (argb);
		write_log ("Screenshot: cannot lock the picture\n");
		return;
	}
	for (y = 0; y < h; y++)
	{
		const uae_u8 *s = base + y * bpr;
		uae_u32 *d = argb + y * w;
		for (x = 0; x < w; x++, s += bpp)
			d[x] = shot_pixel (s, fmt);
	}
	IGraphics -> UnlockBitMap (lock);

	shot_dir (dir, sizeof dir);
	if (strcmp (dir, last_dir))
	{
		/* other folder: count from 1 again */
		snprintf (last_dir, sizeof last_dir, "%s", dir);
		next_number = 1;
	}
	sep = dir[0] && dir[strlen (dir) - 1] != ':' ? "/" : "";
	{
		BPTR l = Lock (dir, SHARED_LOCK);
		if (!l)
			l = CreateDir (dir);
		if (l)
			UnLock (l);
		else
			write_log ("Screenshot: cannot create the folder %s\n", dir);
	}

	for (n = next_number; n <= 9999; n++)
	{
		snprintf (name, sizeof name, "%s%sE-UAE_%04d.png", dir, sep, n);
		if (!shot_exists (name))
			break;
	}
	if (n <= 9999)
	{
		next_number = n + 1;
		snprintf (name, sizeof name, "%s%sE-UAE_%04d.png", dir, sep, n);
		ok = shot_write_png (name, argb, w, h);
	}
	else
		write_log ("Screenshot: no free file name in %s\n", dir);
	free (argb);

	if (ok)
		write_log ("Screenshot: %s (%dx%d, PNG, from pixel format %lu)\n", name, w, h,
				(unsigned long) fmt);
	else
		write_log ("Screenshot: saving failed\n");
}

/****************************************************************************
 *
 * Mouse inputdevice functions
 */

#define MAX_BUTTONS     3
#define MAX_AXES        3
#define FIRST_AXIS      0
#define FIRST_BUTTON    MAX_AXES

static int init_mouse (void)
{
   return 1;
}

static void close_mouse (void)
{
   return;
}

static int acquire_mouse (unsigned int num, int flags)
{
   return 1;
}

static void unacquire_mouse (unsigned int num)
{
   return;
}

static unsigned int get_mouse_num (void)
{
    return 1;
}

static const char *get_mouse_name (unsigned int mouse)
{
    return "Default mouse";
}

static unsigned int get_mouse_widget_num (unsigned int mouse)
{
    return MAX_AXES + MAX_BUTTONS;
}

static int get_mouse_widget_first (unsigned int mouse, int type)
{
    switch (type) {
        case IDEV_WIDGET_BUTTON:
            return FIRST_BUTTON;
        case IDEV_WIDGET_AXIS:
            return FIRST_AXIS;
    }
    return -1;
}

static int get_mouse_widget_type (unsigned int mouse, unsigned int num, char *name, uae_u32 *code)
{
    if (num >= MAX_AXES && num < MAX_AXES + MAX_BUTTONS) {
        if (name)
            sprintf (name, "Button %d", num + 1 + MAX_AXES);
        return IDEV_WIDGET_BUTTON;
    } else if (num < MAX_AXES) {
        if (name)
            sprintf (name, "Axis %d", num + 1);
        return IDEV_WIDGET_AXIS;
    }
    return IDEV_WIDGET_NONE;
}

static void read_mouse (void)
{
    /* We handle mouse input in handle_events() */
}

struct inputdevice_functions inputdevicefunc_mouse = {
    init_mouse,
    close_mouse,
    acquire_mouse,
    unacquire_mouse,
    read_mouse,
    get_mouse_num,
    get_mouse_name,
    get_mouse_widget_num,
    get_mouse_widget_type,
    get_mouse_widget_first
};

/*
 * Default inputdevice config for mouse
 */
void input_get_default_mouse (struct uae_input_device *uid)
{
    /* Supports only one mouse for now */
    uid[0].eventid[ID_AXIS_OFFSET + 0][0]   = INPUTEVENT_MOUSE1_HORIZ;
    uid[0].eventid[ID_AXIS_OFFSET + 1][0]   = INPUTEVENT_MOUSE1_VERT;
    uid[0].eventid[ID_AXIS_OFFSET + 2][0]   = INPUTEVENT_MOUSE1_WHEEL;
    uid[0].eventid[ID_BUTTON_OFFSET + 0][0] = INPUTEVENT_JOY1_FIRE_BUTTON;
    uid[0].eventid[ID_BUTTON_OFFSET + 1][0] = INPUTEVENT_JOY1_2ND_BUTTON;
    uid[0].eventid[ID_BUTTON_OFFSET + 2][0] = INPUTEVENT_JOY1_3RD_BUTTON;
    uid[0].enabled = 1;
}

/****************************************************************************
 *
 * Keyboard inputdevice functions
 */
static unsigned int get_kb_num (void)
{
    return 1;
}

static const char *get_kb_name (unsigned int kb)
{
    return "Default keyboard";
}

static unsigned int get_kb_widget_num (unsigned int kb)
{
    return 128;
}

static int get_kb_widget_first (unsigned int kb, int type)
{
    return 0;
}

static int get_kb_widget_type (unsigned int kb, unsigned int num, char *name, uae_u32 *code)
{
    // fix me
    *code = num;
    return IDEV_WIDGET_KEY;
}

static int keyhack (int scancode, int pressed, int num)
{
    return scancode;
}

static void read_kb (void)
{
}

static int init_kb (void)
{
    return 1;
}

static void close_kb (void)
{
}

static int acquire_kb (unsigned int num, int flags)
{
    return 1;
}

static void unacquire_kb (unsigned int num)
{
}

struct inputdevice_functions inputdevicefunc_keyboard =
{
    init_kb,
    close_kb,
    acquire_kb,
    unacquire_kb,
    read_kb,
    get_kb_num,
    get_kb_name,
    get_kb_widget_num,
    get_kb_widget_type,
    get_kb_widget_first
};

int getcapslockstate (void)
{
    return 0;
}

void setcapslockstate (int state)
{
}

/****************************************************************************
 *
 * Handle gfx specific cfgfile options
 */

static const char *screen_type[] = { "custom", "public", "ask", 0 };

void gfx_default_options (struct uae_prefs *p)
{
	p->amiga_screen_type     = UAESCREENTYPE_PUBLIC;
	p->amiga_publicscreen[0] = '\0';
	p->amiga_use_dither      = 1;
	p->amiga_use_grey        = 0;
	p->amiga_middle_release  = 1;
	p->amiga_magic_mouse     = 0;
}

void gfx_save_options (FILE *f, const struct uae_prefs *p)
{
	cfgfile_write (f, GFX_NAME ".screen_type=%s\n",  screen_type[p->amiga_screen_type]);
	cfgfile_write (f, GFX_NAME ".publicscreen=%s\n", p->amiga_publicscreen);
	cfgfile_write (f, GFX_NAME ".use_dither=%s\n",   p->amiga_use_dither ? "true" : "false");
	cfgfile_write (f, GFX_NAME ".use_grey=%s\n",     p->amiga_use_grey ? "true" : "false");
	cfgfile_write (f, GFX_NAME ".middle_release=%s\n", p->amiga_middle_release ? "true" : "false");
	cfgfile_write (f, GFX_NAME ".magic_mouse=%s\n", p->amiga_magic_mouse ? "true" : "false");
}

int gfx_parse_option (struct uae_prefs *p, const char *option, const char *value)
{
	return (cfgfile_yesno  (option, value, "use_dither",   &p->amiga_use_dither)
		|| cfgfile_yesno  (option, value, "use_grey",	 &p->amiga_use_grey)
		|| cfgfile_yesno  (option, value, "middle_release", &p->amiga_middle_release)
		|| cfgfile_yesno  (option, value, "magic_mouse", &p->amiga_magic_mouse)
		|| cfgfile_strval (option, value, "screen_type",  &p->amiga_screen_type, screen_type, 0)
		|| cfgfile_string (option, value, "publicscreen", &p->amiga_publicscreen[0], 256));
}

/****************************************************************************/

uae_u8 *save_p96 (size_t *len, uae_u8 *dstptr)
{
	uae_u8 *dstbak,*dst;

	if (dstptr)
		dstbak = dst = dstptr;
	else
		dstbak = dst = malloc ( 2 * 3 * 256 + 1000);

	*len = dst - dstbak;
	return dstbak;
}

uae_u8 *restore_p96( uae_u8 * src )
{
	return src;
}
