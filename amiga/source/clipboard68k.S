/*
 * E-UAE ReAction - clipboard sharing, Amiga side (v21)
 *
 * 68k code that the emulator copies into the boot ROM area (rtarea) when
 * clipboard sharing is on (src/clipboard.c, clipboard_install()). It is
 * position independent: every address is PC relative, the data lives in
 * memory allocated at run time.
 *
 *   clip_resinit  init routine of a RTF_COLDSTART Resident that the DiagEntry
 *                 of the filesys board builds (filesys_diagentry()): allocates
 *                 the data area and starts the task "UAE clipboard"
 *   clip_task     waits until dos.library is up (the host signals it once a
 *                 second) and creates the process; then ends
 *   clip_proc     the process: waits for DEVS:clipboard.device, opens
 *                 clipboard.device unit 0, installs a change hook and then
 *                 copies clips in both directions:
 *                   host -> Amiga: the host sets CLIP_WRITE_SIZE and sends
 *                     CTRL-D; the process allocates the memory, the host
 *                     copies the IFF data into it (trap WANTDATA), the
 *                     process writes it with CMD_WRITE/CMD_UPDATE
 *                   Amiga -> host: the change hook sends CTRL-D, the process
 *                     reads the clip and hands it over (trap GOTDATA)
 *   clip_hook     change hook of clipboard.device (CBD_CHANGEHOOK)
 *
 * Host calls are emulator traps: CALLTRAP n leaves a placeholder word that
 * clipboard_install() replaces by the real trap opcode (table section
 * .traptab, see tools/mk68kblob.py). A trap returns its result in D0 and
 * changes no other register.
 *
 * Needs exec V37 (CreateMsgPort/CreateIORequest) and clipboard.device V37,
 * as WinUAE's clipboard sharing.
 *
 * Build (on Linux, Ubuntu package gcc-m68k-linux-gnu):
 *   python3 tools/mk68kblob.py amiga/source/clipboard68k.S src/clipboard_68k.h clip68k
 * The generated src/clipboard_68k.h is committed, the AmigaOS build does
 * not need a 68k assembler.
 */

	.text

/* traps (index into clip_traps[] in src/clipboard.c) */
	.set	T_INIT,		0	/* -> D0 = 1 if sharing is on */
	.set	T_TASKSTART,	1	/* A0 = data, D0 = task */
	.set	T_DIE,		2	/* the task or process gave up */
	.set	T_PROCSTART,	3	/* -> D0 = data */
	.set	T_READY,	4	/* clipboard.device open, hook installed */
	.set	T_WANTDATA,	5	/* host copies its clip into CLIP_WRITE_ALLOC, -> D0 = 1 ok */
	.set	T_GOTDATA,	6	/* A0 = IFF data, D0 = length */

.macro CALLTRAP idx
1000:	.word	0x4AFC			/* ILLEGAL until patched */
	.pushsection .traptab,"a"
	.long	1000b - clip68k_start
	.long	\idx
	.popsection
.endm

/* data area (MEMF_PUBLIC|MEMF_CLEAR); the host reads/writes the first
 * three longs, keep in sync with src/clipboard.c */
	.set	CLIPOFF_WRITE_SIZE,	0	/* host: size of the clip for the Amiga */
	.set	CLIPOFF_WRITE_ALLOC,	4	/* memory for it */
	.set	CLIPOFF_TASK,		8	/* the process */
	.set	CLIPOFF_ID,		12	/* last clip ID seen by the hook */
	.set	CLIPOFF_SENTID,		16	/* last clip ID read or written by us */
	.set	CLIPOFF_EXEC,		20
	.set	CLIPOFF_DOS,		24
	.set	CLIPOFF_PORT,		28
	.set	CLIPOFF_IO,		32
	.set	CLIPOFF_HOOK,		36	/* struct Hook, 20 bytes */
	.set	CLIPOFF_BUF,		56	/* 8 bytes */
	.set	CLIPOFF_END,		64
	.set	TASK_SIZE,		92	/* struct Task */
	.set	TASK_STACK,		8192
	.set	DATA_SIZE,		CLIPOFF_END + TASK_SIZE + TASK_STACK

	.set	CLIP_MAXSIZE,		10000000	/* largest clip sent to the host */

/* exec.library */
	.set	_LVOForbid,		-132
	.set	_LVOPermit,		-138
	.set	_LVOAllocMem,		-198
	.set	_LVOFreeMem,		-210
	.set	_LVOFindName,		-276
	.set	_LVOAddTask,		-282
	.set	_LVOFindTask,		-294
	.set	_LVOWait,		-318
	.set	_LVOSignal,		-324
	.set	_LVOCloseLibrary,	-414
	.set	_LVOOpenDevice,		-444
	.set	_LVOCloseDevice,	-450
	.set	_LVODoIO,		-456
	.set	_LVOOpenLibrary,	-552
	.set	_LVOCreateIORequest,	-654
	.set	_LVODeleteIORequest,	-660
	.set	_LVOCreateMsgPort,	-666
	.set	_LVODeleteMsgPort,	-672
/* dos.library */
	.set	_LVOCreateProc,		-138
	.set	_LVODelay,		-198
	.set	_LVOLock,		-84
	.set	_LVOUnLock,		-90

	.set	LIB_VERSION,		20
	.set	SYS_LIBLIST,		378	/* ExecBase->LibList */
	.set	NT_TASK,		1
	.set	LN_TYPE,		8
	.set	LN_NAME,		10
	.set	TC_SPREG,		54
	.set	TC_SPLOWER,		58
	.set	TC_SPUPPER,		62
	.set	TC_MEMENTRY,		74
	.set	TC_USERDATA,		88
	.set	PR_WINDOWPTR,		184
	.set	H_ENTRY,		8
	.set	H_DATA,			16
	.set	IO_DEVICE,		20
	.set	IO_COMMAND,		28
	.set	IO_ERROR,		31
	.set	IO_ACTUAL,		32
	.set	IO_LENGTH,		36
	.set	IO_DATA,		40
	.set	IO_OFFSET,		44
	.set	IO_CLIPID,		48
	.set	IOCLIPREQ_SIZE,		52
	.set	CHM_CLIPID,		8
	.set	CMD_READ,		2
	.set	CMD_WRITE,		3
	.set	CMD_UPDATE,		4
	.set	CBD_CHANGEHOOK,		12
	.set	SIGF_CTRL_D,		0x2000
	.set	MEMF_PUBLIC,		1
	.set	MEMF_PUBCLEAR,		0x10001
	.set	ACCESS_READ,		-2
	.set	ID_FORM,		0x464F524D

clip68k_start:

/* ------------------------------------------------------------------ */
/* Resident init routine (InitResident: A6 = SysBase)                  */
/* ------------------------------------------------------------------ */
clip_resinit:
	movem.l	d2/a2-a3/a5-a6,-(sp)
	move.l	4.w,a6
	CALLTRAP T_INIT
	tst.l	d0
	beq.s	.Lri_out
	move.l	#DATA_SIZE,d0
	move.l	#MEMF_PUBCLEAR,d1
	jsr	_LVOAllocMem(a6)
	tst.l	d0
	beq.s	.Lri_out
	move.l	d0,a5
	move.l	a6,CLIPOFF_EXEC(a5)
	lea	CLIPOFF_END(a5),a1		/* struct Task */
	move.b	#NT_TASK,LN_TYPE(a1)
	lea	taskname(pc),a0
	move.l	a0,LN_NAME(a1)
	lea	TASK_SIZE(a1),a0
	move.l	a0,TC_SPLOWER(a1)
	lea	TASK_STACK(a0),a0
	move.l	a0,TC_SPUPPER(a1)
	move.l	a0,TC_SPREG(a1)
	lea	TC_MEMENTRY(a1),a0		/* NewList(&tc_MemEntry) */
	move.l	a0,8(a0)
	lea	4(a0),a2
	move.l	a2,(a0)
	move.l	a5,TC_USERDATA(a1)
	lea	clip_task(pc),a2		/* initialPC */
	sub.l	a3,a3				/* finalPC: default */
	jsr	_LVOAddTask(a6)
.Lri_out:
	moveq	#0,d0
	movem.l	(sp)+,d2/a2-a3/a5-a6
	rts

/* ------------------------------------------------------------------ */
/* Task: waits for dos.library, creates the process                    */
/* ------------------------------------------------------------------ */
clip_task:
	move.l	4.w,a6
	sub.l	a1,a1
	jsr	_LVOFindTask(a6)
	move.l	d0,a0
	move.l	TC_USERDATA(a0),a5
	move.l	a5,a0
	CALLTRAP T_TASKSTART			/* the host signals CTRL-D once a second */
	cmp.w	#37,LIB_VERSION(a6)
	bcs.s	.Lt_die
	moveq	#0,d7
.Lt_wait:
	move.l	#SIGF_CTRL_D,d0
	jsr	_LVOWait(a6)
	jsr	_LVOForbid(a6)
	lea	SYS_LIBLIST(a6),a0
	lea	dosname(pc),a1
	jsr	_LVOFindName(a6)
	move.l	d0,d2
	jsr	_LVOPermit(a6)
	tst.l	d2
	beq.s	.Lt_wait
	addq.l	#1,d7				/* two more seconds for dos to settle */
	cmp.l	#3,d7
	bcs.s	.Lt_wait
	lea	dosname(pc),a1
	moveq	#0,d0
	jsr	_LVOOpenLibrary(a6)
	tst.l	d0
	beq.s	.Lt_wait
	move.l	a6,a4
	move.l	d0,a6
	lea	procname(pc),a0
	move.l	a0,d1
	moveq	#-10,d2				/* priority, as WinUAE */
	lea	clip_proc_seg(pc),a0
	move.l	a0,d3
	lsr.l	#2,d3				/* BPTR to the segment */
	move.l	#8192,d4			/* stack */
	jsr	_LVOCreateProc(a6)
	move.l	d0,d5
	move.l	a6,a1
	move.l	a4,a6
	jsr	_LVOCloseLibrary(a6)
	tst.l	d5
	bne.s	.Lt_end
.Lt_die:
	CALLTRAP T_DIE
.Lt_end:
	rts					/* RemTask() through the default finalPC */

/* ------------------------------------------------------------------ */
/* Process (CreateProc() segment: long aligned, next segment = 0)      */
/* ------------------------------------------------------------------ */
	.balign	4
	.long	16				/* segment size (not used) */
clip_proc_seg:
	.long	0				/* next segment */
clip_proc:
	move.l	4.w,a6
	CALLTRAP T_PROCSTART
	tst.l	d0
	beq.w	.Lp_exit
	move.l	d0,a5
	sub.l	a1,a1
	jsr	_LVOFindTask(a6)
	move.l	d0,a0
	moveq	#-1,d1
	move.l	d1,PR_WINDOWPTR(a0)		/* no "insert volume DEVS:" requester */
	move.l	d0,CLIPOFF_TASK(a5)
	lea	dosname(pc),a1
	moveq	#0,d0
	jsr	_LVOOpenLibrary(a6)
	move.l	d0,CLIPOFF_DOS(a5)
	beq.w	.Lp_die
	move.l	d0,a6
.Lp_devs:					/* DEVS: assigned? (checked once a second) */
	moveq	#50,d1
	jsr	_LVODelay(a6)
	lea	devsname(pc),a0
	move.l	a0,d1
	moveq	#ACCESS_READ,d2
	jsr	_LVOLock(a6)
	tst.l	d0
	beq.s	.Lp_devs
	move.l	d0,d1
	jsr	_LVOUnLock(a6)
	moveq	#50,d1
	jsr	_LVODelay(a6)
	lea	clipdevpath(pc),a0
	move.l	a0,d1
	moveq	#ACCESS_READ,d2
	jsr	_LVOLock(a6)
	tst.l	d0
	beq.w	.Lp_die
	move.l	d0,d1
	jsr	_LVOUnLock(a6)

	move.l	CLIPOFF_EXEC(a5),a6
	jsr	_LVOCreateMsgPort(a6)
	move.l	d0,CLIPOFF_PORT(a5)
	beq.w	.Lp_die
	move.l	d0,a0
	moveq	#IOCLIPREQ_SIZE,d0
	jsr	_LVOCreateIORequest(a6)
	move.l	d0,CLIPOFF_IO(a5)
	beq.w	.Lp_die
	move.l	d0,a4
	lea	clipdevname(pc),a0
	moveq	#0,d0				/* unit 0 */
	move.l	a4,a1
	moveq	#0,d1
	jsr	_LVOOpenDevice(a6)
	tst.b	d0
	bne.w	.Lp_die
	move.l	IO_DEVICE(a4),a0
	cmp.w	#37,LIB_VERSION(a0)
	bcs.w	.Lp_closedie

	lea	CLIPOFF_HOOK(a5),a0		/* change hook */
	lea	clip_hook(pc),a1
	move.l	a1,H_ENTRY(a0)
	move.l	a5,H_DATA(a0)
	move.w	#CBD_CHANGEHOOK,IO_COMMAND(a4)
	move.l	a0,IO_DATA(a4)
	moveq	#1,d0				/* add */
	move.l	d0,IO_LENGTH(a4)
	move.l	a4,a1
	jsr	_LVODoIO(a6)
	CALLTRAP T_READY

.Lp_loop:
	tst.l	CLIPOFF_WRITE_SIZE(a5)
	bne.s	.Lp_write
	move.l	#SIGF_CTRL_D,d0
	jsr	_LVOWait(a6)
	tst.l	CLIPOFF_WRITE_SIZE(a5)
	bne.s	.Lp_write
	bsr.w	clip_read
	bra.s	.Lp_loop

	/* host -> Amiga */
.Lp_write:
	move.l	CLIPOFF_WRITE_SIZE(a5),d0
	moveq	#MEMF_PUBLIC,d1
	jsr	_LVOAllocMem(a6)
	move.l	d0,CLIPOFF_WRITE_ALLOC(a5)
	CALLTRAP T_WANTDATA			/* copies the data when the memory is there */
	tst.l	d0
	beq.s	.Lp_wdone
	tst.l	CLIPOFF_WRITE_ALLOC(a5)
	beq.s	.Lp_wdone
	move.w	#CMD_WRITE,IO_COMMAND(a4)
	clr.b	IO_ERROR(a4)
	clr.l	IO_ACTUAL(a4)
	move.l	CLIPOFF_WRITE_SIZE(a5),IO_LENGTH(a4)
	move.l	CLIPOFF_WRITE_ALLOC(a5),IO_DATA(a4)
	clr.l	IO_OFFSET(a4)
	clr.l	IO_CLIPID(a4)
	move.l	a4,a1
	jsr	_LVODoIO(a6)
	move.l	IO_CLIPID(a4),d0		/* our own clip: the hook ignores it */
	move.l	d0,CLIPOFF_ID(a5)
	move.l	d0,CLIPOFF_SENTID(a5)
	move.w	#CMD_UPDATE,IO_COMMAND(a4)
	move.l	a4,a1
	jsr	_LVODoIO(a6)
.Lp_wdone:
	move.l	CLIPOFF_WRITE_ALLOC(a5),d1
	beq.s	.Lp_nofree
	move.l	d1,a1
	move.l	CLIPOFF_WRITE_SIZE(a5),d0
	jsr	_LVOFreeMem(a6)
.Lp_nofree:
	clr.l	CLIPOFF_WRITE_ALLOC(a5)
	clr.l	CLIPOFF_WRITE_SIZE(a5)
	bra.w	.Lp_loop

.Lp_closedie:
	move.l	a4,a1
	jsr	_LVOCloseDevice(a6)
.Lp_die:
	CALLTRAP T_DIE				/* memory and ports stay, as in WinUAE */
.Lp_exit:
	moveq	#0,d0
	rts

/* Amiga -> host: read the current clip (A4 = IOClipReq, A5 = data, A6 = exec) */
clip_read:
	movem.l	d2/a2,-(sp)
	move.l	CLIPOFF_ID(a5),d0
	cmp.l	CLIPOFF_SENTID(a5),d0
	beq.w	.Lr_out				/* nothing new */
	move.w	#CMD_READ,IO_COMMAND(a4)
	lea	CLIPOFF_BUF(a5),a0
	clr.l	(a0)
	clr.l	4(a0)
	clr.b	IO_ERROR(a4)
	clr.l	IO_ACTUAL(a4)
	move.l	a0,IO_DATA(a4)
	moveq	#8,d0
	move.l	d0,IO_LENGTH(a4)
	clr.l	IO_OFFSET(a4)
	clr.l	IO_CLIPID(a4)
	move.l	a4,a1
	jsr	_LVODoIO(a6)
	move.l	IO_CLIPID(a4),CLIPOFF_SENTID(a5)
	cmp.l	#ID_FORM,CLIPOFF_BUF(a5)
	bne.s	.Lr_finish
	move.l	CLIPOFF_BUF+4(a5),d0
	ble.s	.Lr_finish
	addq.l	#8,d0
	move.l	d0,d2				/* whole FORM */
	cmp.l	#CLIP_MAXSIZE+8,d2
	bhi.s	.Lr_skip
	moveq	#MEMF_PUBLIC,d1
	jsr	_LVOAllocMem(a6)
	tst.l	d0
	beq.s	.Lr_skip
	move.l	d0,a2
	move.l	CLIPOFF_BUF(a5),(a2)
	move.l	CLIPOFF_BUF+4(a5),4(a2)
	lea	8(a2),a0			/* the rest of the FORM */
	move.l	a0,IO_DATA(a4)
	move.l	d2,d0
	subq.l	#8,d0
	move.l	d0,IO_LENGTH(a4)
	clr.l	IO_ACTUAL(a4)
	move.l	a4,a1
	jsr	_LVODoIO(a6)
	move.l	IO_ACTUAL(a4),d0
	addq.l	#8,d0
	move.l	a2,a0
	CALLTRAP T_GOTDATA
	move.l	a2,a1
	move.l	d2,d0
	jsr	_LVOFreeMem(a6)
	bra.s	.Lr_finish
.Lr_skip:					/* not taken: continue at its end */
	move.l	d2,IO_OFFSET(a4)
.Lr_finish:					/* read to the end: io_Actual == 0 */
	tst.l	IO_ACTUAL(a4)
	beq.s	.Lr_out
	lea	CLIPOFF_BUF(a5),a0
	move.l	a0,IO_DATA(a4)
	moveq	#8,d0
	move.l	d0,IO_LENGTH(a4)
	clr.l	IO_ACTUAL(a4)
	move.l	a4,a1
	jsr	_LVODoIO(a6)
	bra.s	.Lr_finish
.Lr_out:
	movem.l	(sp)+,d2/a2
	rts

/* ------------------------------------------------------------------ */
/* Change hook: A0 = hook, A1 = ClipHookMsg (other task's context)     */
/* ------------------------------------------------------------------ */
clip_hook:
	move.l	H_DATA(a0),a0
	move.l	CHM_CLIPID(a1),d0
	cmp.l	CLIPOFF_ID(a0),d0
	beq.s	.Lh_same			/* our own write */
	move.l	d0,CLIPOFF_ID(a0)
	move.l	a6,-(sp)
	move.l	CLIPOFF_EXEC(a0),a6
	move.l	CLIPOFF_TASK(a0),a1
	move.l	#SIGF_CTRL_D,d0
	jsr	_LVOSignal(a6)
	move.l	(sp)+,a6
.Lh_same:
	moveq	#0,d0
	rts

taskname:	.asciz	"UAE clipboard task"
procname:	.asciz	"UAE clipboard sharing"
dosname:	.asciz	"dos.library"
devsname:	.asciz	"DEVS:"
clipdevpath:	.asciz	"DEVS:clipboard.device"
clipdevname:	.asciz	"clipboard.device"
	.balign	4
clip68k_end:
