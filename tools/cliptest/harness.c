/*
 * Test harness for the clipboard sharing (src/clipboard.c and its 68k
 * code), used by test_clipboard.py: the real clipboard.c (AmigaOS 4 host
 * path), around it the rtarea and trap functions of E-UAE, the memory
 * banks and an in-memory "host clipboard" in place of the clipboard.device
 * of AmigaOS 4 (mock/). See README.
 */
#include "sysconfig.h"
#include "sysdeps.h"
#include <stdarg.h>
#include "options.h"
#include "memory.h"
#include "custom.h"
#include "newcpu.h"
#include "autoconf.h"
#include "traps.h"
#include "clipboard.h"
#include <devices/clipboard.h>

struct uae_prefs currprefs, changed_prefs;
addrbank *mem_banks[MEMORY_BANKS];
uae_u8 *baseaddr[MEMORY_BANKS];
uae_u8 *rtarea;
uae_u8 test_rtarea[65536];
volatile int uae_int_requested;

void write_log (const char *fmt, ...)
{
    va_list ap;
    va_start (ap, fmt);
    vprintf (fmt, ap);
    va_end (ap);
}

#define RAMSIZE (16 << 20)
uae_u8 test_ram[RAMSIZE];

static uae_u32 REGPARAM2 ram_lget (uaecptr a) { a &= RAMSIZE - 1; return ((uae_u32)test_ram[a] << 24) | (test_ram[a + 1] << 16) | (test_ram[a + 2] << 8) | test_ram[a + 3]; }
static uae_u32 REGPARAM2 ram_wget (uaecptr a) { a &= RAMSIZE - 1; return (test_ram[a] << 8) | test_ram[a + 1]; }
static uae_u32 REGPARAM2 ram_bget (uaecptr a) { return test_ram[a & (RAMSIZE - 1)]; }
static void REGPARAM2 ram_lput (uaecptr a, uae_u32 v) { a &= RAMSIZE - 1; test_ram[a] = v >> 24; test_ram[a + 1] = v >> 16; test_ram[a + 2] = v >> 8; test_ram[a + 3] = v; }
static void REGPARAM2 ram_wput (uaecptr a, uae_u32 v) { a &= RAMSIZE - 1; test_ram[a] = v >> 8; test_ram[a + 1] = v; }
static void REGPARAM2 ram_bput (uaecptr a, uae_u32 v) { test_ram[a & (RAMSIZE - 1)] = v; }
static uae_u8 *REGPARAM2 ram_xlate (uaecptr a) { return test_ram + (a & (RAMSIZE - 1)); }
static int REGPARAM2 ram_check (uaecptr a, uae_u32 size) { return a < 0xE00000 && a + size <= 0xE00000; }
static uae_u32 REGPARAM2 none_get (uaecptr a) { return 0; }
static void REGPARAM2 none_put (uaecptr a, uae_u32 v) { }
static int REGPARAM2 none_check (uaecptr a, uae_u32 size) { return 0; }
static uae_u8 *REGPARAM2 none_xlate (uaecptr a) { return test_ram; }
static addrbank ram_bank = { ram_lget, ram_wget, ram_bget, ram_lput, ram_wput, ram_bput, ram_xlate, ram_check, NULL };
static addrbank none_bank = { none_get, none_get, none_get, none_put, none_put, none_put, none_xlate, none_check, NULL };

/* rtarea helpers (autoconf.c) */
static int rt_addr, rt_straddr;
uae_u32 addr (int ptr) { return (uae_u32)ptr + RTAREA_BASE; }
void db (uae_u8 data) { rtarea[rt_addr++] = data; }
void dw (uae_u16 data) { rtarea[rt_addr++] = data >> 8; rtarea[rt_addr++] = (uae_u8)data; }
void dl (uae_u32 data) { dw (data >> 16); dw (data); }
uae_u32 ds (const char *str) { int len = strlen (str) + 1; rt_straddr -= len; strcpy ((char *)rtarea + rt_straddr, str); return addr (rt_straddr); }
void calltrap (uae_u32 n) { dw (0xA000 + n); }
void org (uae_u32 a) { rt_addr = a - RTAREA_BASE; }
uae_u32 here (void) { return addr (rt_addr); }
void align (int b) { rt_addr = (rt_addr + b - 1) & ~(b - 1); }

/* traps */
static TrapHandler handlers[64];
static int ntraps;
unsigned int define_trap (TrapHandler handler_func, int flags, const char *name)
{
    handlers[ntraps] = handler_func;
    return ntraps++;
}

uae_u32 test_trap (int n, uae_u32 *r)
{
    TrapContext ctx;
    uae_u32 v;
    memset (&ctx, 0, sizeof ctx);
    memcpy (ctx.regs.regs, r, 16 * sizeof (uae_u32));
    v = handlers[n] (&ctx);
    return v;
}

/* signals from the host (native2amiga) */
uae_u32 sig_task[64], sig_mask[64];
int nsig;
int uae_Signal_ifroom (uaecptr task, uae_u32 mask)
{
    if (nsig >= 64)
	return 0;
    sig_task[nsig] = task;
    sig_mask[nsig] = mask;
    nsig++;
    return 1;
}
int test_take_signal (uae_u32 *task, uae_u32 *mask)
{
    int i;
    if (!nsig)
	return 0;
    *task = sig_task[0];
    *mask = sig_mask[0];
    for (i = 1; i < nsig; i++) {
	sig_task[i - 1] = sig_task[i];
	sig_mask[i - 1] = sig_mask[i];
    }
    nsig--;
    return 1;
}

/* ------------------------------------------------------------------ */
/* host clipboard (stands in for clipboard.device unit 0 of AmigaOS 4) */

static uae_u8 hostclip[1 << 20], hostwrite[1 << 20];
static ULONG hostclip_size, hostwrite_size;
static LONG hostclip_id = 1, hostwrite_id;
int host_reads, host_writes;

APTR AllocSysObjectTags (ULONG type, ...) { return calloc (1, 256); }
void FreeSysObject (ULONG type, APTR obj) { free (obj); }
BYTE OpenDevice (CONST_STRPTR name, ULONG unit, struct IORequest *io, ULONG flags) { return strcmp (name, "clipboard.device") ? -1 : 0; }
void CloseDevice (struct IORequest *io) { }

BYTE DoIO (struct IORequest *io)
{
    struct IOClipReq *c = (struct IOClipReq *)io;
    ULONG n;

    c->io_Error = 0;
    switch (c->io_Command) {
    case CBD_CURRENTREADID:
	c->io_ClipID = hostclip_id;
	break;
    case CMD_READ:
	if (c->io_ClipID == 0) {
	    c->io_ClipID = hostclip_id;
	    host_reads++;
	}
	n = 0;
	if (c->io_Offset < hostclip_size) {
	    n = hostclip_size - c->io_Offset;
	    if (n > c->io_Length)
		n = c->io_Length;
	    memcpy (c->io_Data, hostclip + c->io_Offset, n);
	}
	c->io_Actual = n;
	c->io_Offset += n;
	break;
    case CMD_WRITE:
	if (c->io_ClipID == 0) {
	    hostwrite_id = hostclip_id + 1;
	    hostwrite_size = 0;
	    c->io_ClipID = hostwrite_id;
	}
	memcpy (hostwrite + c->io_Offset, c->io_Data, c->io_Length);
	if (c->io_Offset + c->io_Length > hostwrite_size)
	    hostwrite_size = c->io_Offset + c->io_Length;
	c->io_Actual = c->io_Length;
	c->io_Offset += c->io_Length;
	break;
    case CMD_UPDATE:
	memcpy (hostclip, hostwrite, hostwrite_size);
	hostclip_size = hostwrite_size;
	hostclip_id = hostwrite_id;
	host_writes++;
	break;
    }
    return 0;
}

/* a host program copies something */
void test_host_set (const uae_u8 *data, int size)
{
    memcpy (hostclip, data, size);
    hostclip_size = size;
    hostclip_id++;
}
int test_host_get (uae_u8 *data)
{
    memcpy (data, hostclip, hostclip_size);
    return hostclip_size;
}
int test_host_id (void) { return hostclip_id; }

/* ------------------------------------------------------------------ */

void test_init (void)
{
    int i;
    for (i = 0; i < MEMORY_BANKS; i++)
	mem_banks[i] = i < (0xE00000 >> 16) ? &ram_bank : &none_bank;
    rtarea = test_rtarea;
    rt_addr = 0;
    rt_straddr = 0xFF00 - 2;
    memset (&currprefs, 0, sizeof currprefs);
    currprefs.clipboard_sharing = 1;
}
