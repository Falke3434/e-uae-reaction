 /*
  * E-UAE - The portable Amiga Emulator
  *
  * UAESND sound board (v21)
  *
  * C port of the UAESND part of WinUAE sndboard.cpp,
  * Copyright 2014-2015 Toni Wilen (GPL). Playback, stream interrupts,
  * timers, latches and the diagnostic counters as in WinUAE; differences:
  *   - Zorro II board only (64 KB: registers, 32 KB RAM at $8000)
  *   - no recording: the capability bits do not offer capture, the capture
  *     status register says "unavailable" (the AHI driver then reports no
  *     record support)
  *   - the streams are mixed by audio.c (audio_stream_enable/_state), the
  *     timers run in the hsync handler (WinUAE: event2 events, at most one
  *     raster line later here)
  *   - a frequency in Paula periods ($FFFFxxxx) counts color clocks
  *     (WinUAE took the period as the raw event time, 1/512 of a clock)
  *
  * Amiga side: AHI driver uaesnd.audio (DEVS:AHI) with the mode file
  * DEVS:AudioModes/UAESND, see amiga/ahi/. The board is found by
  * expansion.library: manufacturer 6502, product 2. See WinUAE sndboard.cpp
  * for the register description.
  */

#include "sysconfig.h"
#include "sysdeps.h"

#include "options.h"
#include "memory.h"
#include "custom.h"
#include "events.h"
#include "newcpu.h"
#include "audio.h"
#include "sndboard.h"
#include "version.h"

#ifdef AUTOCONFIG

#define MAX_UAE_CHANNELS 8
#define MAX_UAE_STREAMS 8
#define UAESND_CAP_24_32BIT 1
#define UAESND_CAP_MONO_HPAN 2
#define UAESND_CAP_DIAGNOSTICS 4
#define UAESND_DIAG_VERSION 1
#define UAESND_ERR_NONE 0
#define UAESND_ERR_INVALID_SET 1
#define UAESND_ERR_STREAM_ALLOC 2
#define UAESND_CAPTURE_REG_DATA 0xc0
#define UAESND_CAPTURE_REG_STATUS 0xd4
#define UAESND_CAPTURE_STATUS_UNAVAILABLE 1

#define UAESND_MAX_FREQ 200000
#define STREAM_STRUCT_SIZE 40
#define UAESND_RAM_OFFSET 0x8000
#define UAESND_RAM_SIZE 0x8000

#define UAESND_MAX_EV (~0ul)

struct uaesndboard_stream
{
    int streamid;
    int play;
    int ch;
    int bitmode;
    int volume;
    uae_u32 flags;
    uae_u16 format;
    uae_u32 freq;
    unsigned long event_time;
    uaecptr baseaddr;
    uaecptr setaddr;
    uaecptr address, original_address;
    uaecptr next;
    uaecptr repeat;
    uaecptr indirect_ptr;
    uaecptr indirect_address;
    int indirect_len;
    int lastlen;
    int len, original_len;
    int replen;
    int repcnt;
    int first;
    int repeating;
    uae_u8 chmode;
    uae_s16 panx, pany;
    uae_u8 intenamask;
    uae_u8 intreqmask;
    uae_u8 masterintenamask;
    int framesize;
    uae_u8 io[256];
    uae_u16 wordlatch;
    int timer_cnt;
    uae_s64 timer_event_time;   /* cycles * CYCLE_UNIT */
    uae_s64 timer_left;
    int sample[MAX_UAE_CHANNELS];
};

struct uaesndboard_data
{
    int enabled;
    int configured;
    uae_u32 streammask;
    uae_u32 streamallocmask;
    uae_u32 streamintenamask;
    uae_u32 streamintreqmask;
    int streamcnt;
    int volume[MAX_UAE_CHANNELS];
    struct uaesndboard_stream stream[MAX_UAE_STREAMS];
    uae_u8 info[256];
    uae_u32 invalid_set_count;
    uae_u32 stream_alloc_failure_count;
    uae_u32 stream_start_count;
    uae_u32 stream_stop_count;
    uae_u32 stream_irq_count;
    uae_u32 timer_irq_count;
    uae_u32 last_error_code;
};

static struct uaesndboard_data uaesndboard;
static uaecptr uaesnd_start;
static uae_u8 uaesnd_ram[UAESND_RAM_SIZE];
static unsigned long uaesnd_last_cycles;

/* big endian access to the host side register copies */
STATIC_INLINE void put_long_host (uae_u8 *p, uae_u32 v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}
STATIC_INLINE void put_word_host (uae_u8 *p, uae_u16 v)
{
    p[0] = v >> 8; p[1] = (uae_u8)v;
}
STATIC_INLINE uae_u32 get_long_host (const uae_u8 *p)
{
    return ((uae_u32)p[0] << 24) | ((uae_u32)p[1] << 16) | ((uae_u32)p[2] << 8) | p[3];
}
STATIC_INLINE uae_u16 get_word_host (const uae_u8 *p)
{
    return (uae_u16)((p[0] << 8) | p[1]);
}

static int iabs (int v)
{
    return v < 0 ? -v : v;
}

/* chipset clock in cycles per second, the same as the sound output uses
 * (audio.c, update_sound()). Before, it was taken from vblank_hz with a
 * fixed 312 lines: in a chipset mode with another refresh rate (e.g.
 * 59 Hz, 264 lines) the streams then played up to 18% too slow. */
static uae_u64 base_event_clock (void)
{
    return audio_base_clock ();
}

static uae_u64 uaesnd_last_base;   /* clock the stream periods were computed with */

static void uaesnd_update_info (struct uaesndboard_data *data)
{
    put_long_host (data->info + 24, UAESND_CAP_24_32BIT | UAESND_CAP_MONO_HPAN | UAESND_CAP_DIAGNOSTICS);
    put_long_host (data->info + 28, UAESND_DIAG_VERSION);
    put_long_host (data->info + 32, data->invalid_set_count);
    put_long_host (data->info + 36, data->stream_alloc_failure_count);
    put_long_host (data->info + 40, data->stream_start_count);
    put_long_host (data->info + 44, data->stream_stop_count);
    put_long_host (data->info + 48, data->stream_irq_count);
    put_long_host (data->info + 52, data->timer_irq_count);
    put_long_host (data->info + 56, data->last_error_code);
    put_long_host (data->info + 60, 0); /* capture frames */
    put_long_host (data->info + 64, 0); /* capture dropped bytes */
}

static void uaesnd_set_error (struct uaesndboard_data *data, uae_u32 error_code)
{
    data->last_error_code = error_code;
}

/* capture registers $C0-$DF: no recording */
static int uaesnd_capture_addr (uaecptr addr)
{
    addr &= 65535;
    return addr >= UAESND_CAPTURE_REG_DATA && addr < 0xe0;
}

static uae_u8 uaesnd_capture_bget (uaecptr addr)
{
    addr &= 65535;
    if (addr == UAESND_CAPTURE_REG_STATUS + 3)
	return UAESND_CAPTURE_STATUS_UNAVAILABLE;
    return 0;
}

/* ---------------------------------------------------------------------- */

static int audio_state_sndboard_uae (int streamid);

static void uaesnd_rethink (void)
{
    struct uaesndboard_data *data = &uaesndboard;
    int i, irq = 0;

    if (!data->enabled)
	return;
    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	if (data->streamintenamask & (1 << i)) {
	    struct uaesndboard_stream *s = &data->stream[i];
	    if (s->intreqmask & 0x80) {
		data->streamintreqmask |= 1 << i;
		irq = 1;
		continue;
	    }
	}
	data->streamintreqmask &= ~(1 << i);
    }
    /* level 6, level triggered: set again while it is pending */
    if (irq)
	INTREQ_0 (0x8000 | 0x2000);
}

static void uaesndboard_stop (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    if (!s->play)
	return;

    data->stream_stop_count++;
    s->play = 0;
    s->next = 0;
    /* the set pointer ($0180) "also clears automatically when stream ends" */
    s->setaddr = 0;
    put_long_host (s->io + 0x80, 0);
    data->streammask &= ~(1 << (s - data->stream));
    if (s->streamid)
	audio_stream_enable (0, s->streamid, NULL);
    s->streamid = 0;
    data->streamcnt--;
}

static void uaesndboard_maybe_alloc_stream (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    if (!s->play)
	return;
    if (s->streamid > 0)
	return;
    if (s->event_time == UAESND_MAX_EV || s->ch == 0) {
	uaesndboard_stop (data, s);
	return;
    }
    data->streamcnt++;
    s->streamid = audio_stream_enable (1, -1, audio_state_sndboard_uae);
    if (!s->streamid) {
	data->stream_alloc_failure_count++;
	uaesnd_set_error (data, UAESND_ERR_STREAM_ALLOC);
	uaesndboard_stop (data, s);
    }
}

static void uaesnd_setfreq (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    if (s->freq == 0) {
	s->event_time = UAESND_MAX_EV;
    } else if ((s->freq >> 16) == 0xffff) {
	/* Paula period: color clocks per sample */
	s->event_time = (unsigned long)(s->freq & 65535) * CYCLE_UNIT;
    } else {
	if (s->freq < 1 * 256)
	    s->freq = 1 * 256;
	if (s->freq > UAESND_MAX_FREQ * 256)
	    s->freq = UAESND_MAX_FREQ * 256;
	s->event_time = (unsigned long)(base_event_clock () * CYCLE_UNIT * 256 / s->freq);
    }
    uaesndboard_maybe_alloc_stream (data, s);
}

static struct uaesndboard_stream *uaesnd_addr (uaecptr addr)
{
    int stream;

    if (addr < 0x100)
	return NULL;
    stream = (addr - 0x100) / 0x100;
    if (stream >= MAX_UAE_STREAMS)
	return NULL;
    if (!(uaesndboard.streamallocmask & (1 << stream)))
	return NULL;
    return &uaesndboard.stream[stream];
}

static struct uaesndboard_stream *uaesnd_get (uaecptr addr)
{
    struct uaesndboard_stream *s = uaesnd_addr (addr);
    if (!s)
	return NULL;

    put_word_host (s->io +  0, s->flags);
    put_word_host (s->io +  2, s->format);
    put_long_host (s->io +  4, s->address);
    put_long_host (s->io +  8, s->len);
    put_long_host (s->io + 12, s->freq);
    put_long_host (s->io + 16, s->repeat);
    put_long_host (s->io + 20, s->replen);
    put_word_host (s->io + 24, s->repcnt);
    put_word_host (s->io + 26, s->volume);
    put_long_host (s->io + 28, s->next);
    s->io[32] = s->ch;
    s->io[33] = s->bitmode;
    s->io[34] = s->intenamask;
    s->io[35] = s->chmode;
    put_word_host (s->io + 36, s->panx);
    put_word_host (s->io + 38, s->pany);
    put_long_host (s->io + 0x80, s->setaddr);
    put_long_host (s->io + 0x84, s->intreqmask);
    put_long_host (s->io + 0x88, s->intreqmask);
    put_long_host (s->io + 0x8c, s->masterintenamask);

    return s;
}

static void uaesndboard_start (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    int i;

    if (s->play)
	return;
    if (!(data->streammask & (1 << (s - data->stream))))
	return;

    s->play = 1;
    data->stream_start_count++;
    for (i = 0; i < MAX_UAE_CHANNELS; i++)
	s->sample[i] = 0;
    uaesnd_setfreq (data, s);
}

static int get_indirect (struct uaesndboard_stream *s, uaecptr saddr)
{
    if (!valid_address (saddr, 8)) {
	write_log ("UAESND: invalid indirect pointer %08x\n", saddr);
	return 0;
    }
    s->indirect_ptr = saddr;
    s->indirect_address = get_long (saddr);
    s->indirect_len = get_long (saddr + 4);
    if (!s->indirect_address)
	return 1;
    if (!valid_address (s->indirect_address, iabs (s->indirect_len) * s->framesize)) {
	write_log ("UAESND: invalid indirect sample pointer range %08x - %08x\n",
		   s->indirect_address, s->indirect_address + s->indirect_len * s->framesize);
	return 0;
    }
    return 1;
}

static int uaesnd_sample_bytes (uae_u8 bitmode)
{
    switch (bitmode & 7) {
    case 3: return 4;
    case 2: return 3;
    case 1: return 2;
    default: return 1;
    }
}

static int uaesnd_validate (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    uaecptr saddr;
    int i;

    s->framesize = uaesnd_sample_bytes (s->bitmode) * s->ch;

    if (s->flags != 0) {
	write_log ("UAESND: Flags must be zero (%08x)\n", s->flags);
	return 0;
    }
    if (s->format != 0) {
	write_log ("UAESND: Only format=0 supported (%04x)\n", s->format);
	return 0;
    }
    if (s->ch < 0 || s->ch > MAX_UAE_CHANNELS || s->ch == 3 || s->ch == 5 || s->ch == 7) {
	write_log ("UAESND: unsupported number of channels %d\n", s->ch);
	return 0;
    }
    if (s->freq != 0) {
	if ((s->freq >> 16) == 0xffff) {
	    if ((s->freq & 65535) == 0) {
		write_log ("UAESND: zero period is not allowed\n");
		return 0;
	    }
	} else if (s->freq < 1 * 256 || s->freq > UAESND_MAX_FREQ * 256) {
	    write_log ("UAESND: unsupported frequency %d\n", s->freq);
	    return 0;
	}
    }
    if (s->volume < 0 || s->volume > 32768) {
	write_log ("UAESND: unsupported volume %d\n", s->volume);
	return 0;
    }
    if (s->next && ((s->next & 1) || !valid_address (s->next, 32))) {
	write_log ("UAESND: invalid next sample set pointer %08x\n", s->next);
	return 0;
    }
    saddr = s->address;
    if ((uae_u32)s->len == 0x80000000) {
	if (!get_indirect (s, saddr))
	    return 0;
    } else {
	if (s->len < 0)
	    saddr -= iabs (s->len) * s->framesize;
	if (!valid_address (saddr, iabs (s->len) * s->framesize)) {
	    write_log ("UAESND: invalid sample pointer range %08x - %08x\n", saddr, saddr + s->len * s->framesize);
	    return 0;
	}
    }
    if (s->repcnt) {
	uaecptr repeat = s->repeat;
	if (s->replen < 0)
	    repeat -= iabs (s->replen) * s->framesize;
	if (s->repeat && !valid_address (repeat, iabs (s->replen) * s->framesize)) {
	    write_log ("UAESND: invalid sample repeat pointer range %08x - %08x\n", repeat, repeat + s->replen * s->framesize);
	    return 0;
	}
    }
    if (s->pany) {
	write_log ("UAESND: depth panning must be zero\n");
	return 0;
    }
    uaesnd_setfreq (data, s);
    for (i = s->ch; i < MAX_UAE_CHANNELS; i++)
	s->sample[i] = 0;
    return 1;
}

static void uaesnd_apply_mono_pan (struct uaesndboard_stream *s, int *highestch)
{
    int smp;

    if (s->ch != 1 || !s->panx)
	return;
    smp = s->sample[0];
    s->sample[0] = smp * (32768 - s->panx) / 32768;
    s->sample[1] = smp * (32768 + s->panx) / 32768;
    if (*highestch < 2)
	*highestch = 2;
}

static void uaesnd_load (struct uaesndboard_stream *s, uaecptr addr)
{
    s->flags      = get_word (addr +  0);
    s->format     = get_word (addr +  2);
    s->address    = get_long (addr +  4);
    s->len        = get_long (addr +  8);
    s->freq       = get_long (addr + 12);
    s->repeat     = get_long (addr + 16);
    s->replen     = get_long (addr + 20);
    s->repcnt     = get_word (addr + 24);
    s->volume     = get_word (addr + 26);
    s->next       = get_long (addr + 28);
    s->ch         = get_byte (addr + 32);
    s->bitmode    = get_byte (addr + 33);
    s->intenamask = get_byte (addr + 34);
    s->chmode     = get_byte (addr + 35);
    s->panx       = get_word (addr + 36);
    s->pany       = get_word (addr + 38);

    if (s->len)
	s->lastlen = s->len;

    s->original_address = s->address;
    s->original_len = s->len;
    put_long_host (s->io + 40, s->original_address);
    put_long_host (s->io + 44, s->original_len);
}

static int uaesnd_directload (struct uaesndboard_data *data, struct uaesndboard_stream *s, int reg)
{
    if (reg < 0 || reg == 4)
	s->address = get_long_host (s->io + 4);
    if (reg < 0 || reg == 8) {
	s->len = get_long_host (s->io + 8);
	if (s->len)
	    s->lastlen = s->len;
    }
    if (reg < 0 || reg == 12)
	s->freq = get_long_host (s->io + 12);
    if (reg < 0 || reg == 16)
	s->repeat = get_long_host (s->io + 16);
    if (reg < 0 || reg == 20)
	s->replen = get_long_host (s->io + 20);
    if (reg < 0 || reg == 24 || reg == 26) {
	/* repeat count + volume share a long word; reload volume so
	 * current-set volume writes take effect while playing */
	s->volume = get_word_host (s->io + 26);
    }
    if (reg < 0 || reg == 36 || reg == 38) {
	s->panx = get_word_host (s->io + 36);
	s->pany = get_word_host (s->io + 38);
    }
    if (!uaesnd_validate (data, s)) {
	data->invalid_set_count++;
	uaesnd_set_error (data, UAESND_ERR_INVALID_SET);
	return 0;
    }
    return 1;
}

static int uaesnd_next (struct uaesndboard_data *data, struct uaesndboard_stream *s, uaecptr addr)
{
    if ((addr & 3) || !valid_address (addr, STREAM_STRUCT_SIZE) || addr < 0x100) {
	write_log ("UAESND: invalid sample set pointer %08x\n", addr);
	data->invalid_set_count++;
	uaesnd_set_error (data, UAESND_ERR_INVALID_SET);
	return 0;
    }

    s->setaddr = addr;
    uaesnd_load (s, addr);
    s->first = 10;
    s->repeating = 0;

    if (!uaesnd_validate (data, s)) {
	data->invalid_set_count++;
	uaesnd_set_error (data, UAESND_ERR_INVALID_SET);
	return 0;
    }
    return 1;
}

static void uaesnd_stream_start (struct uaesndboard_data *data, struct uaesndboard_stream *s, int always)
{
    if ((!s->play || always) && s->next) {
	if (data->streammask & (1 << (s - data->stream))) {
	    if (uaesnd_next (data, s, s->next)) {
		uaesndboard_start (data, s);
		return;
	    }
	}
    }
    if (s->play && !s->next)
	uaesndboard_stop (data, s);
}

static void uaesnd_irq (struct uaesndboard_stream *s, uae_u8 mask)
{
    struct uaesndboard_data *data = &uaesndboard;
    uae_u8 enablemask = s->masterintenamask;
    uae_u8 intenamask = s->intenamask | 0x10 | 0x20 | 0x40;

    data->stream_irq_count++;
    if (mask & 0x10)
	data->timer_irq_count++;
    s->intreqmask |= mask;
    if ((intenamask & mask) && (enablemask & mask)) {
	s->intreqmask |= 0x80;
	uaesnd_rethink ();
    }
}

static void uaesnd_streammask (struct uaesndboard_data *data, uae_u32 m)
{
    uae_u32 old = data->streammask;
    int i;

    data->streammask = m;
    data->streammask &= (1 << MAX_UAE_STREAMS) - 1;
    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	if ((old ^ data->streammask) & (1 << i)) {
	    struct uaesndboard_stream *s = &data->stream[i];
	    s->intreqmask = 0;
	    if (data->streammask & (1 << i))
		uaesnd_stream_start (data, s, 0);
	    else
		uaesndboard_stop (data, s);
	}
    }
}

/* next frame of a stream, called by update_audio() (audio.c) */
static int audio_state_sndboard_uae (int streamid)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s = NULL;
    int i, highestch, streamnum;

    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	if (data->stream[i].streamid == streamid) {
	    s = &data->stream[i];
	    break;
	}
    }
    if (!s)
	return 0;
    highestch = s->ch;
    streamnum = (int)(s - data->stream);
    if (s->play && (data->streammask & (1 << streamnum))) {
	uaecptr addr;
	int len, st, le, sign, len_nonzero;

	if (s->indirect_ptr) {
	    addr = s->indirect_address;
	    len = s->indirect_len;
	} else {
	    len = s->repeating ? s->replen : s->len;
	    addr = s->repeating ? s->repeat : s->address;
	}
	st = (s->bitmode & 7);
	le = (s->bitmode & 0x80) != 0;
	sign = (s->bitmode & 0x40) != 0;
	len_nonzero = len != 0;
	if (len_nonzero) {
	    if (len < 0)
		addr -= s->framesize;
	    for (i = 0; i < s->ch; i++) {
		uae_u16 sample = 0;
		uae_s16 samples;
		switch (st) {
		case 3: /* 32-bit (last 2 bytes ignored) */
		    sample = get_word (le ? (addr + 2) : (addr + 0));
		    addr += 4;
		    break;
		case 2: /* 24-bit (last byte ignored) */
		    sample = get_word (le ? (addr + 1) : (addr + 0));
		    addr += 3;
		    break;
		case 1: /* 16-bit */
		    sample = get_word (addr);
		    addr += 2;
		    break;
		case 0: /* 8-bit */
		    sample = get_byte (addr);
		    sample = (sample << 8) | sample;
		    addr += 1;
		    break;
		}
		if (le)
		    sample = (uae_u16)((sample >> 8) | (sample << 8));
		if (sign)
		    sample -= 0x8000;
		samples = (uae_s16)sample;
		/* scale by set volume and board channel volume multiplicatively
		 * so volume 0 is silent */
		s->sample[i] = samples * s->volume / 32768 * data->volume[i] / 32768;
	    }
	    if (len < 0)
		addr -= s->framesize;
	    if (s->repeating) {
		s->repeat = addr;
		if (s->replen > 0)
		    s->replen--;
		else
		    s->replen++;
		len = s->replen;
	    } else {
		s->address = addr;
		if (s->indirect_len) {
		    if (s->indirect_len > 0)
			s->indirect_len--;
		    else
			s->indirect_len++;
		    len = s->indirect_len;
		} else {
		    if (s->len > 0)
			s->len--;
		    else
			s->len++;
		    len = s->len;
		}
	    }
	    uaesnd_irq (s, 8);
	}
	if (s->first > 0) {
	    s->first--;
	    if (!s->first)
		uaesnd_irq (s, 1);
	}
	/* if len was zero when called: do nothing. */
	if (len == 0 && len_nonzero) {
	    int end = 1;
	    /* sample ended */
	    if (s->repcnt) {
		if (s->repcnt != 0xffff)
		    s->repcnt--;
		s->repeat = get_long (s->setaddr + 16);
		if (s->repeat) {
		    s->replen = get_long (s->setaddr + 20);
		    if (s->replen == 0)
			s->replen = s->lastlen;
		    else
			s->lastlen = s->replen;
		} else {
		    s->repeat = 0;
		}
		s->repeating = 1;
		uaesnd_irq (s, 4);
		end = 0;
	    } else if (s->indirect_ptr) {
		s->indirect_ptr += 8;
		if (!get_indirect (s, s->indirect_ptr))
		    uaesndboard_stop (data, s);
		if (!s->indirect_address)
		    s->indirect_ptr = 0;
	    }
	    if (end) {
		/* set ended */
		uaesnd_irq (s, 2);
		s->next = get_long (s->setaddr + 28);
		if (s->next) {
		    if (!uaesnd_next (data, s, s->next))
			uaesndboard_stop (data, s);
		} else {
		    uaesndboard_stop (data, s);
		}
	    }
	}
    }
    if (s->ch == 1 && s->chmode) {
	int smp = s->sample[0];
	for (i = 1; i < MAX_UAE_CHANNELS; i++) {
	    if ((1 << i) & s->chmode) {
		s->sample[i] = smp;
		if (i + 1 > highestch)
		    highestch = i + 1;
	    }
	}
    } else if (s->ch == 4 && s->chmode == 1) {
	s->sample[2] = s->sample[4];
	s->sample[3] = s->sample[5];
    } else if (s->ch == 6 && s->chmode == 1) {
	int c = s->sample[2];
	int lfe = s->sample[3];
	s->sample[2] = s->sample[4];
	s->sample[3] = s->sample[5];
	s->sample[4] = c;
	s->sample[5] = lfe;
    } else if (s->ch == 8 && s->chmode == 1) {
	int c = s->sample[2];
	int lfe = s->sample[3];
	s->sample[2] = s->sample[4];
	s->sample[3] = s->sample[5];
	s->sample[4] = s->sample[6];
	s->sample[5] = s->sample[7];
	s->sample[6] = c;
	s->sample[7] = lfe;
    }
    /* The set may have ended in this call: uaesndboard_stop() has then
     * released the mixer stream (s->streamid = 0). */
    if (s->streamid != streamid)
	return 0;
    uaesnd_apply_mono_pan (s, &highestch);
    audio_stream_state (streamid, s->sample, highestch, s->event_time);
    return 1;
}

static void uaesnd_latch (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    memcpy (s->io + 0x40, s->io + 0x00, 0x40);
}

static void uaesnd_latch_back (struct uaesndboard_data *data, struct uaesndboard_stream *s)
{
    memcpy (s->io + 0x00, s->io + 0x40, 0x40);
    if (!uaesnd_directload (data, s, -1))
	uaesndboard_stop (data, s);
    else if (!s->play)
	uaesndboard_start (data, s);
}

static void uaesnd_latch_mask (struct uaesndboard_data *data, uae_u32 mask)
{
    int i;
    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	if ((mask & (1 << i)) && (data->streammask & (1 << i)))
	    uaesnd_latch (data, &data->stream[i]);
    }
}

static void uaesnd_unlatch_mask (struct uaesndboard_data *data, uae_u32 mask)
{
    int i;
    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	if ((mask & (1 << i)) && (data->streammask & (1 << i)))
	    uaesnd_latch_back (data, &data->stream[i]);
    }
}

/* timer period in cycles * CYCLE_UNIT (0 = off) */
static uae_s64 uaesnd_timer_period (uae_u32 v)
{
    if (v == 0)
	return 0;
    if ((v >> 16) == 0xffff)
	return (uae_s64)(v & 65535) * CYCLE_UNIT;
    return (uae_s64)(base_event_clock () * CYCLE_UNIT * 256 / v);
}

static void uaesnd_put (struct uaesndboard_data *data, struct uaesndboard_stream *s, int reg)
{
    if (reg == 0x80) { /* set pointer write */
	s->next = get_long_host (s->io + 0x80);
	uaesnd_stream_start (data, s, 0);
    } else if (reg == 0xa0) { /* force set pointer write */
	s->next = get_long_host (s->io + 0xa0);
	uaesnd_stream_start (data, s, 1);
    } else if (reg >= 0x8c && reg <= 0x8f) {
	s->masterintenamask = get_long_host (s->io + 0x8c);
    } else if (reg == 0x94) { /* timer */
	int timer_cnt = get_long_host (s->io + 0x94);
	if (timer_cnt != s->timer_cnt) {
	    s->timer_cnt = 0;
	    if (timer_cnt > 0) {
		s->timer_event_time = uaesnd_timer_period (timer_cnt);
		if (s->timer_event_time > 0) {
		    s->timer_cnt = timer_cnt;
		    s->timer_left = s->timer_event_time;
		}
	    }
	}
    } else if (reg == 0x93) { /* status strobe */
	uae_u8 b = s->io[0x93];
	if (b & 1) {
	    /* new sample queued, do not repeat or if already repeating: start immediately */
	    s->repcnt = 0;
	    if (s->repeating)
		s->replen = 1;
	}
    } else if (reg < 0x40) {
	if (!uaesnd_directload (data, s, reg))
	    uaesndboard_stop (data, s);
    }
}

/* ---------------------------------------------------------------------- */
/* Memory bank: registers $0000-$7FFF, RAM $8000-$FFFF                     */
/* ---------------------------------------------------------------------- */

static uae_u32 uaesndboard_bget2 (uaecptr addr)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s;
    uae_u8 v = 0;

    if (!data->configured)
	return 0;
    s = uaesnd_get (addr);
    if (s) {
	int reg = addr & 255;
	if (reg == 0x87)
	    s->intreqmask = 0;
	s->io[0x93] = (s->play ? 1 : 0) | (s->streamid > 0 ? 2 : 0) | (s->repeating ? 4 : 0);
	v = s->io[reg];
    } else if (uaesnd_capture_addr (addr)) {
	v = uaesnd_capture_bget (addr);
    } else if (addr >= 0x80 && addr < 0xe0) {
	uaesnd_update_info (data);
	v = data->info[addr & 0x7f];
    } else if (addr >= 0xe0 && addr <= 0xe3) {
	v = data->streamallocmask >> (8 * (3 - (addr - 0xe0)));
    } else if (addr >= 0xf0 && addr <= 0xf3) {
	v = data->streammask >> ((3 - (addr - 0xf0)) * 8);
    } else if (addr >= 0xf4 && addr <= 0xf7) {
	v = data->streamintenamask >> ((3 - (addr - 0xf4)) * 8);
    } else if (addr >= 0xf8 && addr <= 0xfb) {
	v = data->streamintreqmask >> ((3 - (addr - 0xf8)) * 8);
    }
    return v;
}

static uae_u32 uaesndboard_wget2 (uaecptr addr)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s;
    uae_u16 v = 0;

    if (!data->configured)
	return 0;
    if (addr & 1)
	return 0xffff;
    s = uaesnd_get (addr);
    if (s) {
	int reg = addr & 255;
	int reg4 = reg / 4;
	/* a long read with two word reads (68000/010): the high word
	 * copies the low word, which the second read returns */
	if (reg4 <= 4 || reg4 == 6) {
	    if (!(reg & 2))
		s->wordlatch = get_word_host (s->io + ((reg + 2) & 255));
	    else
		return s->wordlatch;
	}
	if (reg == 0x86)
	    s->intreqmask = 0;
	s->io[0x93] = (s->play ? 1 : 0) | (s->streamid > 0 ? 2 : 0) | (s->repeating ? 4 : 0);
	v = get_word_host (s->io + reg);
    } else if (uaesnd_capture_addr (addr)) {
	v = (uaesnd_capture_bget (addr) << 8) | uaesnd_capture_bget (addr + 1);
    } else if (addr >= 0x80 && addr < 0xe0 - 1) {
	uaesnd_update_info (data);
	v = get_word_host (data->info + (addr & 0x7f));
    } else if (addr == 0xe0) {
	v = data->streamallocmask >> 16;
    } else if (addr == 0xe2) {
	v = data->streamallocmask;
    } else if (addr == 0xf0) {
	v = data->streammask >> 16;
    } else if (addr == 0xf2) {
	v = data->streammask;
    } else if (addr == 0xf4) {
	v = data->streamintenamask >> 16;
    } else if (addr == 0xf6) {
	v = data->streamintenamask;
    } else if (addr == 0xf8) {
	v = data->streamintreqmask >> 16;
    } else if (addr == 0xfa) {
	v = data->streamintreqmask;
    }
    return v;
}

static uae_u32 uaesndboard_lget2 (uaecptr addr)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s;
    uae_u32 v = 0;

    if (!data->configured)
	return 0;
    if (addr & 3)
	return 0xffffffff;
    s = uaesnd_get (addr);
    if (s) {
	int reg = addr & 255;
	if (reg == 0x84)
	    s->intreqmask = 0;
	s->io[0x93] = (s->play ? 1 : 0) | (s->streamid > 0 ? 2 : 0) | (s->repeating ? 4 : 0);
	v = get_long_host (s->io + reg);
    } else if (uaesnd_capture_addr (addr)) {
	v = ((uae_u32)uaesnd_capture_bget (addr) << 24) | ((uae_u32)uaesnd_capture_bget (addr + 1) << 16)
	  | ((uae_u32)uaesnd_capture_bget (addr + 2) << 8) | uaesnd_capture_bget (addr + 3);
    } else if (addr >= 0x80 && addr < 0xe0 - 3) {
	uaesnd_update_info (data);
	v = get_long_host (data->info + (addr & 0x7f));
    } else if (addr == 0xe0) {
	v = data->streamallocmask;
    } else if (addr == 0xf0) {
	v = data->streammask;
    } else if (addr == 0xf4) {
	v = data->streamintenamask;
    } else if (addr == 0xf8) {
	v = data->streamintreqmask;
    }
    return v;
}

static void uaesndboard_bput2 (uaecptr addr, uae_u32 b)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s;

    if (!data->configured)
	return;
    b &= 0xff;
    s = uaesnd_addr (addr);
    if (s) {
	int reg = addr & 255;
	s->io[reg] = b;
	uaesnd_put (data, s, reg);
    } else if (addr >= 0xe0 && addr <= 0xe3) {
	uae_u32 v = data->streamallocmask;
	int shift = 8 * (3 - (addr - 0xe0));
	uae_u32 mask = 0xff;
	v &= ~(mask << shift);
	v |= b << shift;
	uaesnd_streammask (data, data->streammask & v);
	data->streamallocmask = v;
    } else if (addr >= 0xf0 && addr <= 0xf3) {
	b <<= 8 * (3 - (addr - 0xf0));
	uaesnd_streammask (data, b);
    }
}

static void uaesndboard_wput2 (uaecptr addr, uae_u32 b)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s;

    if (!data->configured)
	return;
    if (addr & 1)
	return;
    b &= 0xffff;
    s = uaesnd_addr (addr);
    if (s) {
	int reg = addr & 255;
	put_word_host (s->io + reg, b);
	uaesnd_put (data, s, reg);
    } else if (addr == 0xe4 + 2) {
	uaesnd_latch_mask (data, b);
    } else if (addr == 0xe8 + 2) {
	uaesnd_unlatch_mask (data, b);
    } else if (addr == 0xf0) {
	uaesnd_streammask (data, b << 16);
    } else if (addr == 0xf2) {
	uaesnd_streammask (data, b);
    }
}

static void uaesndboard_lput2 (uaecptr addr, uae_u32 b)
{
    struct uaesndboard_data *data = &uaesndboard;
    struct uaesndboard_stream *s;

    if (!data->configured)
	return;
    if (addr & 3)
	return;
    s = uaesnd_addr (addr);
    if (s) {
	int reg = addr & 255;
	put_long_host (s->io + reg, b);
	uaesnd_put (data, s, reg);
    } else if (addr == 0xe0) {
	uaesnd_streammask (data, data->streammask & b);
	data->streamallocmask = b;
    } else if (addr == 0xe4) {
	uaesnd_latch_mask (data, b);
    } else if (addr == 0xe8) {
	uaesnd_unlatch_mask (data, b);
    } else if (addr == 0xf0) {
	uaesnd_streammask (data, b);
    } else if (addr == 0xf4) {
	data->streamintenamask = b;
    } else if (addr == 0xf8) {
	data->streamintreqmask = b;
    }
}

static uae_u32 uaesnd_lget (uaecptr) REGPARAM;
static uae_u32 uaesnd_wget (uaecptr) REGPARAM;
static uae_u32 uaesnd_bget (uaecptr) REGPARAM;
static void uaesnd_lput (uaecptr, uae_u32) REGPARAM;
static void uaesnd_wput (uaecptr, uae_u32) REGPARAM;
static void uaesnd_bput (uaecptr, uae_u32) REGPARAM;
static int uaesnd_check (uaecptr addr, uae_u32 size) REGPARAM;
static uae_u8 *uaesnd_xlate (uaecptr addr) REGPARAM;

/* offset in the board; RAM accesses are plain memory (big endian) */
#define BOARD_OFFSET(a) (((a) - uaesnd_start) & 0xffff)

static uae_u32 REGPARAM2 uaesnd_lget (uaecptr addr)
{
#ifdef JIT
    special_mem |= SPECIAL_MEM_READ;
#endif
    addr = BOARD_OFFSET (addr);
    if (addr >= UAESND_RAM_OFFSET) {
	if (addr > 0xfffc)
	    return 0;
	return get_long_host (uaesnd_ram + addr - UAESND_RAM_OFFSET);
    }
    return uaesndboard_lget2 (addr);
}

static uae_u32 REGPARAM2 uaesnd_wget (uaecptr addr)
{
#ifdef JIT
    special_mem |= SPECIAL_MEM_READ;
#endif
    addr = BOARD_OFFSET (addr);
    if (addr >= UAESND_RAM_OFFSET) {
	if (addr > 0xfffe)
	    return 0;
	return get_word_host (uaesnd_ram + addr - UAESND_RAM_OFFSET);
    }
    return uaesndboard_wget2 (addr);
}

static uae_u32 REGPARAM2 uaesnd_bget (uaecptr addr)
{
#ifdef JIT
    special_mem |= SPECIAL_MEM_READ;
#endif
    addr = BOARD_OFFSET (addr);
    if (addr >= UAESND_RAM_OFFSET)
	return uaesnd_ram[addr - UAESND_RAM_OFFSET];
    return uaesndboard_bget2 (addr);
}

static void REGPARAM2 uaesnd_lput (uaecptr addr, uae_u32 l)
{
#ifdef JIT
    special_mem |= SPECIAL_MEM_WRITE;
#endif
    addr = BOARD_OFFSET (addr);
    if (addr >= UAESND_RAM_OFFSET) {
	if (addr <= 0xfffc)
	    put_long_host (uaesnd_ram + addr - UAESND_RAM_OFFSET, l);
	return;
    }
    uaesndboard_lput2 (addr, l);
}

static void REGPARAM2 uaesnd_wput (uaecptr addr, uae_u32 w)
{
#ifdef JIT
    special_mem |= SPECIAL_MEM_WRITE;
#endif
    addr = BOARD_OFFSET (addr);
    if (addr >= UAESND_RAM_OFFSET) {
	if (addr <= 0xfffe)
	    put_word_host (uaesnd_ram + addr - UAESND_RAM_OFFSET, w);
	return;
    }
    uaesndboard_wput2 (addr, w);
}

static void REGPARAM2 uaesnd_bput (uaecptr addr, uae_u32 b)
{
#ifdef JIT
    special_mem |= SPECIAL_MEM_WRITE;
#endif
    addr = BOARD_OFFSET (addr);
    if (addr >= UAESND_RAM_OFFSET) {
	uaesnd_ram[addr - UAESND_RAM_OFFSET] = b;
	return;
    }
    uaesndboard_bput2 (addr, b);
}

/* only the RAM can hold sample sets and samples */
static int REGPARAM2 uaesnd_check (uaecptr addr, uae_u32 size)
{
    addr = BOARD_OFFSET (addr);
    return addr >= UAESND_RAM_OFFSET && addr + size <= 0x10000;
}

static uae_u8 REGPARAM2 *uaesnd_xlate (uaecptr addr)
{
    addr = BOARD_OFFSET (addr);
    if (addr < UAESND_RAM_OFFSET)
	addr = UAESND_RAM_OFFSET;
    return uaesnd_ram + addr - UAESND_RAM_OFFSET;
}

static addrbank uaesnd_bank = {
    uaesnd_lget, uaesnd_wget, uaesnd_bget,
    uaesnd_lput, uaesnd_wput, uaesnd_bput,
    uaesnd_xlate, uaesnd_check, NULL
};

/* ---------------------------------------------------------------------- */

static void uaesnd_clear (void)
{
    struct uaesndboard_data *data = &uaesndboard;
    int i;

    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	if (data->stream[i].streamid)
	    audio_stream_enable (0, data->stream[i].streamid, NULL);
    }
    memset (data, 0, sizeof *data);
}

int uaesnd_enabled (void)
{
    /* without sound emulation the streams would never run and AHI would
     * wait for their interrupts forever: then there is no board */
    return currprefs.uaesnd && currprefs.produce_sound > 0;
}

/* the board got its address (expansion.c) */
void uaesnd_map (uaecptr start)
{
    struct uaesndboard_data *data = &uaesndboard;
    int i;

    uaesnd_clear ();
    uaesnd_start = start;
    memset (uaesnd_ram, 0, sizeof uaesnd_ram);
    map_banks (&uaesnd_bank, start >> 16, 1, 0);

    data->enabled = 1;
    data->configured = 1;
    for (i = 0; i < MAX_UAE_CHANNELS; i++)
	data->volume[i] = 32768;
    for (i = 0; i < MAX_UAE_STREAMS; i++)
	data->stream[i].baseaddr = start + 0x100 + 0x100 * i;
    put_long_host (data->info + 0, (UAEMAJOR << 16) | (UAEMINOR << 8) | UAESUBREV);
    put_long_host (data->info + 4, (1 << 16) | 0);
    put_long_host (data->info + 8, currprefs.sound_freq);
    data->info[12] = MAX_UAE_CHANNELS;
    data->info[13] = currprefs.sound_stereo ? 2 : 1;
    data->info[14] = MAX_UAE_STREAMS;
    put_long_host (data->info + 16, UAESND_RAM_OFFSET);
    put_long_host (data->info + 20, UAESND_RAM_SIZE);
    uaesnd_update_info (data);
    uaesnd_last_cycles = get_cycles ();
    write_log ("UAESND: sound board at $%08x\n", start);
}

/* reset: the board is configured again by the Kickstart */
void uaesnd_reset (void)
{
    uaesnd_clear ();
}

/* once per raster line: timers and the level 6 interrupt */
void uaesnd_hsync (void)
{
    struct uaesndboard_data *data = &uaesndboard;
    unsigned long now, elapsed;
    int i;

    if (!data->enabled || !data->configured)
	return;
    now = get_cycles ();
    elapsed = now - uaesnd_last_cycles;
    uaesnd_last_cycles = now;
    if (base_event_clock () != uaesnd_last_base) {
	/* the output clock has changed (other display mode, vsync):
	 * compute the stream periods again (timers read theirs anew) */
	uaesnd_last_base = base_event_clock ();
	for (i = 0; i < MAX_UAE_STREAMS; i++) {
	    struct uaesndboard_stream *s = &data->stream[i];
	    if (s->freq != 0 && (s->freq >> 16) != 0xffff)
		s->event_time = (unsigned long)(uaesnd_last_base * CYCLE_UNIT * 256 / s->freq);
	}
    }
    for (i = 0; i < MAX_UAE_STREAMS; i++) {
	struct uaesndboard_stream *s = &data->stream[i];
	int n = 0;
	if (s->timer_cnt <= 0 || s->timer_event_time <= 0)
	    continue;
	s->timer_left -= elapsed;
	while (s->timer_left <= 0) {
	    /* as WinUAE uaesnd_timer(): the period is read again */
	    s->timer_cnt = get_long_host (s->io + 0x94);
	    s->timer_event_time = uaesnd_timer_period (s->timer_cnt);
	    if (s->timer_cnt <= 0 || s->timer_event_time <= 0) {
		s->timer_cnt = 0;
		break;
	    }
	    uaesnd_irq (s, 0x10);
	    s->timer_left += s->timer_event_time;
	    if (++n >= 4 && s->timer_left <= 0) {
		s->timer_left = s->timer_event_time;   /* fell behind: skip */
		break;
	    }
	}
    }
    uaesnd_rethink ();
}

#endif /* AUTOCONFIG */
