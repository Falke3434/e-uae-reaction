 /*
  * E-UAE - The portable Amiga Emulator
  *
  * Clipboard sharing between the emulated Amiga and AmigaOS 4 (v21)
  *
  * After WinUAE (od-win32/clipboard_win32.cpp, od-generic/clipboard.cpp,
  * the clipboard part of filesys.asm), Toni Wilen. Both sides keep their
  * clips in clipboard.device unit 0 as IFF (FTXT text, ILBM pictures, ...),
  * so the data is passed through unchanged; no conversion is needed.
  *
  * Amiga side: amiga/source/clipboard68k.S (assembled into
  * clipboard_68k.h). A Resident built by the DiagEntry of the filesys board
  * starts a task, the task starts the process "UAE clipboard sharing" once
  * dos.library is there, the process opens clipboard.device and installs
  * a change hook. Needs Kickstart 2.04 or newer (exec and clipboard.device
  * V37), like WinUAE.
  *
  * Host side: clipboard.device unit 0 of AmigaOS 4. Its current clip ID is
  * checked twice a second; a new clip (not our own) is handed to the Amiga
  * process. Clips of the Amiga are written to the host clipboard at once.
  */

#include "sysconfig.h"
#include "sysdeps.h"

#include "options.h"
#include "memory.h"
#include "custom.h"
#include "newcpu.h"
#include "autoconf.h"
#include "traps.h"
#include "threaddep/thread.h"
#include "native2amiga.h"
#include "clipboard.h"

#ifdef __amigaos4__
#include <exec/exec.h>
#include <devices/clipboard.h>
#include <proto/exec.h>
#endif

#ifdef AUTOCONFIG

#include "clipboard_68k.h"

#define CLIP_SIZE_LIMIT       10000000 /* largest clip in either direction */
#define CLIP_SIZE_LIMIT_INIT  30000    /* host clip handed over at boot */
#define CLIP_SIGNAL_DELAY     50       /* frames between CTRL-D to the task */
#define CLIP_POLL_DELAY       25       /* frames between host clipboard checks */
#define CLIP_UNSAFE_DELAY     100      /* frames after a reset */
#define CLIP_SIGF_CTRL_D      (1 << 13)

/* Amiga side traps, same order as T_xxx in clipboard68k.S */
enum {
    CT_INIT, CT_TASKSTART, CT_DIE, CT_PROCSTART, CT_READY, CT_WANTDATA, CT_GOTDATA,
    CT_COUNT
};

static uaecptr clip_resname, clip_resid, clip_code;

static uaecptr guest_data;      /* data area of the Amiga side, 0 = not running */
static uaecptr sig_task;        /* task that waits for dos.library */
static int signaling, sig_delay;
static int initialized;         /* the process is ready */
static int unsafe_delay, poll_delay;
static int phase;               /* 0 idle, 1 clip waits for the Amiga, 2 announced */
static uae_u8 *pending;         /* host clip for the Amiga */
static uae_u32 pending_size;

/* ---------------------------------------------------------------------- */
/* Host clipboard (AmigaOS 4 clipboard.device unit 0)                     */
/* ---------------------------------------------------------------------- */

#ifdef __amigaos4__

static struct MsgPort *host_port;
static struct IOClipReq *host_io;
static int host_open_failed;
static ULONG host_seen_id;      /* last clip ID looked at */
static ULONG host_written_id;   /* our own last write (not sent back) */

static int host_clip_open (void)
{
    if (host_io)
	return 1;
    if (host_open_failed)
	return 0;
    host_port = AllocSysObjectTags (ASOT_PORT, TAG_END);
    if (host_port)
	host_io = AllocSysObjectTags (ASOT_IOREQUEST,
				      ASOIOR_Size,      sizeof (struct IOClipReq),
				      ASOIOR_ReplyPort, host_port,
				      TAG_END);
    if (!host_io || OpenDevice ("clipboard.device", PRIMARY_CLIP, (struct IORequest *)host_io, 0) != 0) {
	write_log ("clipboard: cannot open the clipboard.device of the host\n");
	if (host_io)
	    FreeSysObject (ASOT_IOREQUEST, host_io);
	if (host_port)
	    FreeSysObject (ASOT_PORT, host_port);
	host_io = NULL;
	host_port = NULL;
	host_open_failed = 1;
	return 0;
    }
    return 1;
}

static void host_clip_close (void)
{
    if (host_io) {
	CloseDevice ((struct IORequest *)host_io);
	FreeSysObject (ASOT_IOREQUEST, host_io);
    }
    if (host_port)
	FreeSysObject (ASOT_PORT, host_port);
    host_io = NULL;
    host_port = NULL;
    host_open_failed = 0;
}

static ULONG host_clip_current_id (void)
{
    host_io->io_Command = CBD_CURRENTREADID;
    host_io->io_ClipID = 0;
    DoIO ((struct IORequest *)host_io);
    return host_io->io_ClipID;
}

static LONG host_clip_read_part (void *buf, ULONG len)
{
    host_io->io_Command = CMD_READ;
    host_io->io_Data = buf;
    host_io->io_Length = len;
    host_io->io_Actual = 0;
    DoIO ((struct IORequest *)host_io);
    return (LONG)host_io->io_Actual;
}

/* reads the current host clip (an IFF FORM); NULL when there is none or
 * it is larger than limit */
static uae_u8 *host_clip_read (uae_u32 limit, uae_u32 *sizep)
{
    static uae_u8 skip[4096];
    uae_u8 head[8], *data = NULL;
    uae_u32 size;

    *sizep = 0;
    host_io->io_Offset = 0;
    host_io->io_ClipID = 0;
    host_io->io_Error = 0;
    if (host_clip_read_part (head, 8) == 8 && !memcmp (head, "FORM", 4)) {
	size = ((uae_u32)head[4] << 24) | (head[5] << 16) | (head[6] << 8) | head[7];
	if (size > 0 && size <= CLIP_SIZE_LIMIT && size + 8 <= limit)
	    data = malloc (size + 8);
	if (data) {
	    memcpy (data, head, 8);
	    if ((uae_u32)host_clip_read_part (data + 8, size) == size) {
		*sizep = size + 8;
	    } else {
		free (data);
		data = NULL;
	    }
	} else if (size > 0 && size < 0x7ffffff0) {
	    host_io->io_Offset = size + 8;      /* not taken: continue at its end */
	}
    }
    /* clipboard.device needs a read to the end (io_Actual == 0) */
    while (host_io->io_Actual > 0 && host_io->io_Error == 0)
	host_clip_read_part (skip, sizeof skip);
    return data;
}

static void host_clip_write (const uae_u8 *data, uae_u32 size)
{
    host_io->io_Command = CMD_WRITE;
    host_io->io_Data = (APTR)data;
    host_io->io_Length = size;
    host_io->io_Offset = 0;
    host_io->io_ClipID = 0;
    host_io->io_Error = 0;
    DoIO ((struct IORequest *)host_io);
    if (host_io->io_Error) {
	write_log ("clipboard: writing the host clipboard failed (%d)\n", host_io->io_Error);
	return;
    }
    host_written_id = host_io->io_ClipID;
    host_io->io_Command = CMD_UPDATE;
    DoIO ((struct IORequest *)host_io);
    host_seen_id = host_written_id;
}

#else /* no host clipboard */

static int host_clip_open (void) { return 0; }
static void host_clip_close (void) { }
static uae_u8 *host_clip_read (uae_u32 limit, uae_u32 *sizep) { *sizep = 0; return NULL; }
static void host_clip_write (const uae_u8 *data, uae_u32 size) { }

#endif

/* takes the current host clip as the next clip for the Amiga */
static void host_to_pending (uae_u32 limit)
{
    uae_u8 *data;
    uae_u32 size;

    data = host_clip_read (limit, &size);
    if (!data)
	return;
    free (pending);
    pending = data;
    pending_size = size;
    phase = 1;
}

static void clear_pending (void)
{
    free (pending);
    pending = NULL;
    pending_size = 0;
    phase = 0;
}

/* ---------------------------------------------------------------------- */
/* Traps of the Amiga side                                                */
/* ---------------------------------------------------------------------- */

/* Resident init: D0 = 1 when the Amiga side shall start */
static uae_u32 REGPARAM2 clip_trap_init (TrapContext *context)
{
    clipboard_reset ();
    return currprefs.clipboard_sharing ? 1 : 0;
}

/* the task runs: A0 = data area, D0 = task */
static uae_u32 REGPARAM2 clip_trap_taskstart (TrapContext *context)
{
    guest_data = m68k_areg (&context->regs, 0);
    sig_task = m68k_dreg (&context->regs, 0);
    signaling = 1;
    sig_delay = CLIP_SIGNAL_DELAY;
    write_log ("clipboard: Amiga task started (data %08x)\n", guest_data);
    return 0;
}

static uae_u32 REGPARAM2 clip_trap_die (TrapContext *context)
{
    write_log ("clipboard: Amiga side gave up (Kickstart 2.04 or newer and DEVS:clipboard.device needed)\n");
    clipboard_reset ();
    return 0;
}

/* the process runs: -> D0 = data area */
static uae_u32 REGPARAM2 clip_trap_procstart (TrapContext *context)
{
    signaling = 0;
    sig_task = 0;
    return guest_data;
}

/* clipboard.device open, hook installed: hand over the host clip */
static uae_u32 REGPARAM2 clip_trap_ready (TrapContext *context)
{
    if (!guest_data)
	return 0;
    initialized = 1;
    poll_delay = CLIP_POLL_DELAY;
    write_log ("clipboard: sharing active\n");
    if (host_clip_open ()) {
#ifdef __amigaos4__
	host_seen_id = host_clip_current_id ();
#endif
	/* a large clip is not pushed into a booting Amiga */
	host_to_pending (CLIP_SIZE_LIMIT_INIT);
    }
    return 0;
}

/* the Amiga allocated CLIP_WRITE_SIZE bytes at CLIP_WRITE_ALLOC: copy the
 * clip there; -> D0 = 1 when the data is there */
static uae_u32 REGPARAM2 clip_trap_wantdata (TrapContext *context)
{
    uaecptr addr;
    uae_u32 size, result = 0;

    if (!guest_data)
	return 0;
    size = get_long (guest_data + CLIP68K_CLIPOFF_WRITE_SIZE);
    addr = get_long (guest_data + CLIP68K_CLIPOFF_WRITE_ALLOC);
    if (pending && size == pending_size && addr && valid_address (addr, size)) {
	memcpy (get_real_address (addr), pending, size);
	result = 1;
    } else if (pending) {
	write_log ("clipboard: %u bytes could not be passed to the Amiga\n", pending_size);
    }
    clear_pending ();
    return result;
}

/* a clip of the Amiga: A0 = IFF data, D0 = length */
static uae_u32 REGPARAM2 clip_trap_gotdata (TrapContext *context)
{
    uaecptr addr = m68k_areg (&context->regs, 0);
    uae_u32 size = m68k_dreg (&context->regs, 0);

    if (size < 12 || size > CLIP_SIZE_LIMIT + 8 || !valid_address (addr, size))
	return 0;
    if (host_clip_open ())
	host_clip_write (get_real_address (addr), size);
    return 0;
}

/* ---------------------------------------------------------------------- */

void clipboard_install (void)
{
    TrapHandler handlers[CT_COUNT];
    uae_u32 traps[CT_COUNT];
    unsigned int i;

    handlers[CT_INIT]      = clip_trap_init;
    handlers[CT_TASKSTART] = clip_trap_taskstart;
    handlers[CT_DIE]       = clip_trap_die;
    handlers[CT_PROCSTART] = clip_trap_procstart;
    handlers[CT_READY]     = clip_trap_ready;
    handlers[CT_WANTDATA]  = clip_trap_wantdata;
    handlers[CT_GOTDATA]   = clip_trap_gotdata;
    for (i = 0; i < CT_COUNT; i++)
	traps[i] = deftrap (handlers[i]);

    clip_resname = ds ("uae clipboard");
    clip_resid = ds ("UAE clipboard sharing 1.0");

    /* the process segment must be long aligned (BPTR) */
    align (4);
    clip_code = here ();
    for (i = 0; i < sizeof clip68k_code; i++)
	db (clip68k_code[i]);
    for (i = 0; i < sizeof clip68k_traps / sizeof clip68k_traps[0]; i++) {
	uae_u32 a = clip_code + clip68k_traps[i].offset - RTAREA_BASE;
	uae_u16 op = 0xA000 + traps[clip68k_traps[i].trap];
	rtarea[a] = op >> 8;
	rtarea[a + 1] = (uae_u8)op;
    }
}

uaecptr clipboard_startup (uaecptr resaddr)
{
    if (!currprefs.clipboard_sharing || !clip_code)
	return resaddr;
    put_word (resaddr + 0x0, 0x4AFC);                /* RTC_MATCHWORD */
    put_long (resaddr + 0x2, resaddr);               /* rt_MatchTag */
    put_long (resaddr + 0x6, resaddr + 0x1A);        /* rt_EndSkip */
    put_word (resaddr + 0xA, 0x0101);                /* RTF_COLDSTART, version 1 */
    put_word (resaddr + 0xC, 0x0000);                /* NT_UNKNOWN, pri 0 */
    put_long (resaddr + 0xE, clip_resname);
    put_long (resaddr + 0x12, clip_resid);
    put_long (resaddr + 0x16, clip_code + CLIP68K_CLIP_RESINIT);
    return resaddr + 0x1A;
}

void clipboard_vsync (void)
{
    if (!guest_data)
	return;

    /* wakes the task until dos.library is there */
    if (signaling && sig_task) {
	if (--sig_delay <= 0) {
	    if (uae_Signal_ifroom (sig_task, CLIP_SIGF_CTRL_D))
		sig_delay = CLIP_SIGNAL_DELAY;
	}
	return;
    }
    if (!initialized)
	return;
    if (unsafe_delay > 0)
	unsafe_delay--;

#ifdef __amigaos4__
    /* new clip on the host? */
    if (phase != 2 && --poll_delay <= 0) {
	poll_delay = CLIP_POLL_DELAY;
	if (host_clip_open ()) {
	    ULONG id = host_clip_current_id ();
	    if (id != host_seen_id) {
		host_seen_id = id;
		if (id != host_written_id)
		    host_to_pending (CLIP_SIZE_LIMIT);
	    }
	}
    }
#endif

    /* the process cleared CLIP_WRITE_SIZE without taking the clip (it was
     * still busy with the one before when it got the signal): again */
    if (phase == 2 && get_long (guest_data + CLIP68K_CLIPOFF_WRITE_SIZE) == 0)
	phase = 1;

    /* hand it to the Amiga process: size, then CTRL-D */
    if (phase == 1 && unsafe_delay <= 0) {
	uaecptr task = get_long (guest_data + CLIP68K_CLIPOFF_TASK);
	uae_u32 size = get_long (guest_data + CLIP68K_CLIPOFF_WRITE_SIZE);
	if (size == 0) {
	    put_long (guest_data + CLIP68K_CLIPOFF_WRITE_SIZE, pending_size);
	    size = pending_size;
	}
	if (size == pending_size && task && uae_Signal_ifroom (task, CLIP_SIGF_CTRL_D))
	    phase = 2;
    }
}

void clipboard_reset (void)
{
    guest_data = 0;
    sig_task = 0;
    signaling = 0;
    initialized = 0;
    unsafe_delay = CLIP_UNSAFE_DELAY;
    clear_pending ();
}

void clipboard_free (void)
{
    clipboard_reset ();
    host_clip_close ();
}

#endif /* AUTOCONFIG */
