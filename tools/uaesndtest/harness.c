/*
 * Test harness for the UAESND board (src/sndboard.c) and the stream mixer
 * of src/audio.c, used by test_uaesnd.py: the real sndboard.c and the
 * stream code cut out of audio.c, around them just enough of E-UAE
 * (memory banks, cycle counter, INTREQ) to run the AHI driver uaesnd.audio
 * in a 68020 emulator (unicorn). See README.
 */
#include "sysconfig.h"
#include "sysdeps.h"
#include <stdarg.h>
#include "options.h"
#include "memory.h"
#include "custom.h"
#include "events.h"
#include "audio.h"
#include "sndboard.h"

struct uae_prefs currprefs, changed_prefs;
int vblank_hz = 50;
unsigned long currcycle;
addrbank *mem_banks[MEMORY_BANKS];
uae_u8 *baseaddr[MEMORY_BANKS];
int irq6_requests;
int log_lines;

/* audio.c: output clock (PAL, no vsync) */
uae_u64 audio_base_clock (void)
{
    return (uae_u64)227 * 312 * 50;
}

void INTREQ_0 (uae_u16 v)
{
    if ((v & 0x8000) && (v & 0x2000))
	irq6_requests++;
}

void write_log (const char *fmt, ...)
{
    va_list ap;
    va_start (ap, fmt);
    vprintf (fmt, ap);
    va_end (ap);
    log_lines++;
}

void map_banks (addrbank *bank, int start, int size, int realsize)
{
    int i;
    for (i = 0; i < size; i++)
	mem_banks[(start + i) & (MEMORY_BANKS - 1)] = bank;
}

/* 16 MB RAM, big endian (shared with the 68k emulator) */
#define RAMSIZE (16 << 20)
uae_u8 test_ram[RAMSIZE];

static uae_u32 REGPARAM2 ram_lget (uaecptr a) { a &= RAMSIZE - 1; return ((uae_u32)test_ram[a] << 24) | (test_ram[a + 1] << 16) | (test_ram[a + 2] << 8) | test_ram[a + 3]; }
static uae_u32 REGPARAM2 ram_wget (uaecptr a) { a &= RAMSIZE - 1; return (test_ram[a] << 8) | test_ram[a + 1]; }
static uae_u32 REGPARAM2 ram_bget (uaecptr a) { return test_ram[a & (RAMSIZE - 1)]; }
static void REGPARAM2 ram_lput (uaecptr a, uae_u32 v) { a &= RAMSIZE - 1; test_ram[a] = v >> 24; test_ram[a + 1] = v >> 16; test_ram[a + 2] = v >> 8; test_ram[a + 3] = v; }
static void REGPARAM2 ram_wput (uaecptr a, uae_u32 v) { a &= RAMSIZE - 1; test_ram[a] = v >> 8; test_ram[a + 1] = v; }
static void REGPARAM2 ram_bput (uaecptr a, uae_u32 v) { test_ram[a & (RAMSIZE - 1)] = v; }
static uae_u8 *REGPARAM2 ram_xlate (uaecptr a) { return test_ram + (a & (RAMSIZE - 1)); }
static int REGPARAM2 ram_check (uaecptr a, uae_u32 size) { return a < RAMSIZE && a + size <= RAMSIZE; }
static uae_u32 REGPARAM2 none_get (uaecptr a) { return 0; }
static void REGPARAM2 none_put (uaecptr a, uae_u32 v) { }
static int REGPARAM2 none_check (uaecptr a, uae_u32 size) { return 0; }
static uae_u8 *REGPARAM2 none_xlate (uaecptr a) { return test_ram; }

static addrbank ram_bank = { ram_lget, ram_wget, ram_bget, ram_lput, ram_wput, ram_bput, ram_xlate, ram_check, NULL };
static addrbank none_bank = { none_get, none_get, none_get, none_put, none_put, none_put, none_xlate, none_check, NULL };

/* the stream code of audio.c (cut out by test_uaesnd.py) */
#define MAX_EV ~0ul
#include "streams.inc"

/* ---------------------------------------------------------------------- */

void test_init (void)
{
    int i;
    for (i = 0; i < MEMORY_BANKS; i++)
	mem_banks[i] = i < (RAMSIZE >> 16) ? &ram_bank : &none_bank;
    memset (&currprefs, 0, sizeof currprefs);
    currprefs.uaesnd = 1;
    currprefs.produce_sound = 2;
    currprefs.sound_stereo = 1;
    currprefs.sound_freq = 44100;
    currcycle = 0;
    irq6_requests = 0;
}

int test_board_enabled (void) { return uaesnd_enabled (); }
void test_board_map (uae_u32 addr) { uaesnd_map (addr); }
void test_board_reset (void) { uaesnd_reset (); }
int test_streams_active (void) { return (int)audio_streams_active; }

uae_u32 test_get (uae_u32 addr, int size)
{
    if (size == 4) return get_long (addr);
    if (size == 2) return get_word (addr);
    return get_byte (addr);
}

void test_put (uae_u32 addr, int size, uae_u32 v)
{
    if (size == 4) put_long (addr, v);
    else if (size == 2) put_word (addr, v);
    else put_byte (addr, v);
}

int test_take_irq6 (void)
{
    int n = irq6_requests;
    irq6_requests = 0;
    return n;
}

/*
 * Runs the streams and the board for "cycles" chipset cycles (* CYCLE_UNIT),
 * as update_audio() and the hsync handler do it: output samples every
 * "sample_evtime", hsync every 227 * CYCLE_UNIT. Stores up to max stereo
 * output samples (mixing silence with the streams). Returns their number.
 */
static unsigned long next_sample_evtime, next_hsync_evtime;

int test_run (unsigned long cycles, unsigned long sample_evtime, short *out, int max)
{
    int n = 0, i;

    if (!next_sample_evtime)
	next_sample_evtime = sample_evtime;
    if (!next_hsync_evtime)
	next_hsync_evtime = 227 * CYCLE_UNIT;
    for (;;) {
	unsigned long best = cycles + 1;
	for (i = 0; i < AUDIO_STREAMS; i++)
	    if ((audio_streams_active & (1u << i)) && audio_streams[i].evtime != MAX_EV && best > audio_streams[i].evtime)
		best = audio_streams[i].evtime;
	if (best > next_sample_evtime)
	    best = next_sample_evtime;
	if (best > next_hsync_evtime)
	    best = next_hsync_evtime;
	if (best > cycles)
	    break;
	for (i = 0; i < AUDIO_STREAMS; i++)
	    if ((audio_streams_active & (1u << i)) && audio_streams[i].evtime != MAX_EV)
		audio_streams[i].evtime -= best;
	cycles -= best;
	currcycle += best;
	next_sample_evtime -= best;
	next_hsync_evtime -= best;
	if (next_sample_evtime == 0) {
	    next_sample_evtime = sample_evtime;
	    if (n < max) {
		out[n * 2 + 0] = (short)(int)mix_streams (0, 0);
		out[n * 2 + 1] = (short)(int)mix_streams (0, 1);
	    }
	    n++;
	}
	for (i = 0; i < AUDIO_STREAMS; i++) {
	    struct audio_stream *as = &audio_streams[i];
	    if ((audio_streams_active & (1u << i)) && as->evtime == 0) {
		if (!as->cb || !as->cb (i + 1)) {
		    if (audio_streams_active & (1u << i)) {
			as->cur[0] = as->cur[1] = as->last[0] = as->last[1] = 0;
			as->evtime = MAX_EV;
		    }
		} else if (as->evtime == 0) {
		    as->evtime = MAX_EV;
		}
	    }
	}
	if (next_hsync_evtime == 0) {
	    next_hsync_evtime = 227 * CYCLE_UNIT;
	    uaesnd_hsync ();
	}
    }
    for (i = 0; i < AUDIO_STREAMS; i++)
	if ((audio_streams_active & (1u << i)) && audio_streams[i].evtime != MAX_EV)
	    audio_streams[i].evtime -= cycles;
    currcycle += cycles;
    next_sample_evtime -= cycles;
    next_hsync_evtime -= cycles;
    return n;
}
