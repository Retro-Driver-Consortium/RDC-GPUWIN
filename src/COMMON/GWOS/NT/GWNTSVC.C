/*
 * GPUWIN GWOS - Windows NT backend: the core lock and the service.
 *
 * The service is a system thread at real-time priority. It runs the core's service
 * routine (interrupt handlers, due timers, queued work) with the core locked:
 *   - when an interrupt route kicked it (MSI, MSI-X or INTx: ISR -> DPC -> event), and
 *   - every poll period while a device's interrupt is polled (no route reached it).
 *
 * Polling at 1 ms or less:
 *   2000 and later (GWNT_W2K)  ExSetTimerResolution, then the thread's own time-out
 *   NT 3.5 to 4.0              no timer resolution call in the kernel: the HAL's
 *                              HalSetTimeIncrement (looked up, NT 3.1 has none)
 *   otherwise                  the CMOS real time clock's periodic interrupt (IRQ 8) at
 *                              1024 Hz or more kicks the service where the HAL gives
 *                              IRQ 8 out; else (NT 3.1) the kernel's clock tick
 *
 * Built twice, as GWMSI.C: GWNT_CLASSIC for NT 3.1 to 4.0, GWNT_W2K for 2000 and later.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <sdkddkver.h>
#ifdef GWNT_CLASSIC
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x05010000
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#ifndef NTDDI_WINVISTA
#define NTDDI_WINVISTA NTDDI_VISTA      /* mingw-w64's wdm.h tests this name */
#endif
#include <ntddk.h>
#include "../GWOS.H"
#include "GWOSNT.H"


/* a synchronization event as a lock: a KMUTEX checks mutex levels against the ones the
 * thread holds (the I/O manager's, while the video port calls HwFindAdapter) and stops
 * the system with MUTEX_LEVEL_NUMBER_VIOLATION on NT 3.1 */
extern int (*lkpi_breathe)(void);       /* LKPISCH.C */

static KEVENT gwnt_core;
static KEVENT gwnt_front;               /* one front-end call at a time, also while it breathes */
static KSEMAPHORE gwnt_wake;            /* released when the service ran: fences may have come */
static KEVENT gwnt_svc_ev;
static KDPC gwnt_svc_dpc;
static void (*gwnt_svc_fn)(void);
static volatile LONG gwnt_svc_stop;
static HANDLE gwnt_svc_thread_h;
static volatile LONG gwnt_svc_gone;
static volatile ULONG gwnt_poll_us;     /* wanted; 0 = none */
static ULONG gwnt_poll_reached_us;
static ULONG gwnt_poll_cfg = 1000;      /* Gpuwin.PollUs */
static int gwnt_svc_ready;

static PVOID volatile gwnt_core_owner;
static PVOID gwnt_core_where;           /* where the holder took it */
static ULONG gwnt_core_depth;
static PVOID volatile gwnt_front_owner;
static volatile LONG gwnt_waiting;      /* ioctls that wait with the core let go */

static void gwnt_core_take(PVOID me)
{
	for (;;) {
		LARGE_INTEGER to;

		to.QuadPart = -20000000LL;      /* 2 s */
		if (KeWaitForSingleObject(&gwnt_core, Executive, KernelMode, FALSE, &to) == STATUS_SUCCESS)
			break;
		gwnt_log_status("core lock busy, held by thread", (ULONG)(ULONG_PTR)gwnt_core_owner,
				(ULONG)(ULONG_PTR)me);
		gwnt_log_status("core lock: taken at, wanted at", (ULONG)(ULONG_PTR)gwnt_core_where,
				(ULONG)(ULONG_PTR)__builtin_return_address(0));
		gwnt_log_flush();               /* the service thread may be the one waiting */
	}
	gwnt_core_owner = me;
	gwnt_core_where = __builtin_return_address(0);
	gwnt_core_depth = 1;
}

/* recursive for the thread that holds it; a long wait is logged with the holder.
 * Two locks: the front-end's calls (the video port, the service thread) come one
 * at a time; an ioctl of a program (gwnt_lock_ioctl) needs the core alone */
void gwnt_lock(void)
{
	PVOID me;

	if (!gwnt_svc_ready)
		return;
	me = KeGetCurrentThread();
	if (gwnt_core_owner == me) {
		gwnt_core_depth++;
		return;
	}
	KeWaitForSingleObject(&gwnt_front, Executive, KernelMode, FALSE, NULL);
	gwnt_front_owner = me;
	gwnt_core_take(me);
}

void gwnt_lock_ioctl(void)
{
	PVOID me;

	if (!gwnt_svc_ready)
		return;
	me = KeGetCurrentThread();
	if (gwnt_core_owner == me) {
		gwnt_core_depth++;
		return;
	}
	gwnt_core_take(me);
}

/*
 * LKPI's lkpi_breathe: a thread that waits for a fence, a lock or a task lets
 * the others into the core for a moment and sleeps, until the service thread
 * has seen to an interrupt or a millisecond is over. A front-end call does so
 * only while an ioctl waits: it may be the one that holds what is wanted.
 */
static int gwnt_breathe(void)
{
	PVOID me = KeGetCurrentThread(), where = gwnt_core_where;
	ULONG depth = gwnt_core_depth;
	BOOLEAN front = gwnt_front_owner == me;
	LARGE_INTEGER to;

	if (!gwnt_svc_ready || gwnt_core_owner != me || KeGetCurrentIrql() != PASSIVE_LEVEL || (front && !gwnt_waiting))
		return 0;
	if (!front)
		InterlockedIncrement(&gwnt_waiting);
	gwnt_core_owner = NULL;
	KeSetEvent(&gwnt_core, 0, FALSE);
	to.QuadPart = -10000LL;                 /* 1 ms */
	KeWaitForSingleObject(&gwnt_wake, Executive, KernelMode, FALSE, &to);
	gwnt_core_take(me);
	gwnt_core_depth = depth;
	gwnt_core_where = where;
	if (!front)
		InterlockedDecrement(&gwnt_waiting);
	return 1;
}

void gwnt_unlock(void)
{
	if (!gwnt_svc_ready)
		return;
	if (--gwnt_core_depth)
		return;
	gwnt_core_owner = NULL;
	KeSetEvent(&gwnt_core, 0, FALSE);
	if (gwnt_front_owner == KeGetCurrentThread()) {
		gwnt_front_owner = NULL;
		KeSetEvent(&gwnt_front, 0, FALSE);
	}
}

static VOID NTAPI gwnt_svc_dpc_fn(PKDPC dpc, PVOID ctx, PVOID a1, PVOID a2)
{
	(void)dpc;
	(void)ctx;
	(void)a1;
	(void)a2;
	KeSetEvent(&gwnt_svc_ev, 0, FALSE);
}

/* any IRQL: from an interrupt service routine, a DPC or the core */
void gwos_service_kick(void)
{
	if (gwnt_svc_ready)
		KeInsertQueueDpc(&gwnt_svc_dpc, NULL, NULL);
}

/* ---- the clock's rate (NT 3.5 to 4.0) and the real time clock (NT 3.1) --------------- */

#ifdef GWNT_CLASSIC
/* a routine a module exports but an image for NT 3.1 cannot import: the module's
 * headers are found from an address inside it, its export table is read */
static PVOID gwnt_module_proc(PVOID inside, const char *name)
{
	ULONG_PTR p = (ULONG_PTR)inside & ~(ULONG_PTR)0xfff;
	int pages;

	for (pages = 0; pages < 4096; pages++, p -= 0x1000) {
		PUCHAR b = (PUCHAR)p;
		ULONG pe, dir, n, i;
		PULONG names, funcs;
		PUSHORT ords;

		if (!MmIsAddressValid(b))
			return NULL;
		if (b[0] != 'M' || b[1] != 'Z')
			continue;
		pe = *(PULONG)(b + 0x3c);
		if (pe > 0x1000 - 0x80 || *(PULONG)(b + pe) != 0x4550)
			continue;
		dir = *(PULONG)(b + pe + 24 + 96);       /* PE32 export directory */
		if (!dir || !MmIsAddressValid(b + dir))
			return NULL;
		n = *(PULONG)(b + dir + 24);
		names = (PULONG)(b + *(PULONG)(b + dir + 32));
		funcs = (PULONG)(b + *(PULONG)(b + dir + 28));
		ords = (PUSHORT)(b + *(PULONG)(b + dir + 36));
		for (i = 0; i < n; i++) {
			const char *e = (const char *)(b + names[i]);
			const char *q = name;

			while (*q && *e == *q) {
				e++;
				q++;
			}
			if (!*q && !*e)
				return b + funcs[ords[i]];
		}
		return NULL;
	}
	return NULL;
}

/* the build of Windows NT 3.5 and later (807, 1057, 1381); 0: NT 3.1, which does not export it */
int gwnt_build(void)
{
	PUSHORT n = gwnt_module_proc((PVOID)KeInitializeEvent, "NtBuildNumber");

	return n ? *n & 0x3fff : 0;
}

typedef ULONG (NTAPI *GWNT_SET_TIME_INCREMENT)(ULONG increment);
static GWNT_SET_TIME_INCREMENT gwnt_hal_set_inc;
static int gwnt_hal_inc_looked;

/* NT 3.5 to 4.0: the HAL's clock rate, as 2000's ExSetTimerResolution sets it (the HAL
 * hands the kernel each tick's real increment); 0 where the HAL has no such call */
static ULONG gwnt_clock_rate(ULONG us)
{
	if (!gwnt_hal_inc_looked) {
		gwnt_hal_inc_looked = 1;
		gwnt_hal_set_inc = (GWNT_SET_TIME_INCREMENT)gwnt_module_proc((PVOID)HalGetInterruptVector,
									    "HalSetTimeIncrement");
	}
	if (!gwnt_hal_set_inc)
		return 0;
	return gwnt_hal_set_inc(us ? us * 10 : KeQueryTimeIncrement()) / 10;
}

static PKINTERRUPT gwnt_rtc_int;
static int gwnt_rtc_rate;               /* register A rate select, 0 = off */

static UCHAR gwnt_cmos_read(UCHAR reg)
{
	UCHAR v;

	__asm__ __volatile__("outb %b0, $0x70" : : "a"(reg));
	__asm__ __volatile__("inb $0x71, %0" : "=a"(v));
	return v;
}

static void gwnt_cmos_write(UCHAR reg, UCHAR v)
{
	__asm__ __volatile__("outb %b0, $0x70" : : "a"(reg));
	__asm__ __volatile__("outb %b0, $0x71" : : "a"(v));
}

static BOOLEAN __stdcall gwnt_rtc_isr(PKINTERRUPT intr, PVOID ctx)
{
	(void)intr;
	(void)ctx;
	/* reading register C acknowledges the clock; PF: the periodic flag */
	if (!(gwnt_cmos_read(0x0c) & 0x40))
		return FALSE;
	KeInsertQueueDpc(&gwnt_svc_dpc, NULL, NULL);
	return TRUE;
}

static BOOLEAN __stdcall gwnt_rtc_program(PVOID ctx)
{
	int rate = (int)(ULONG_PTR)ctx;
	UCHAR b = gwnt_cmos_read(0x0b);

	if (rate) {
		gwnt_cmos_write(0x0a, (UCHAR)((gwnt_cmos_read(0x0a) & 0xf0) | rate));
		gwnt_cmos_write(0x0b, (UCHAR)(b | 0x40));       /* PIE */
	} else {
		gwnt_cmos_write(0x0b, (UCHAR)(b & ~0x40));
	}
	(void)gwnt_cmos_read(0x0c);
	return TRUE;
}

/* 32768 Hz >> (rate - 1): rate 6 = 1024 Hz (977 us), 5 = 488 us, 4 = 244 us, 3 = 122 us */
static ULONG gwnt_rtc_start(ULONG us)
{
	int rate = us >= 977 ? 6 : us >= 488 ? 5 : us >= 244 ? 4 : 3;
	KIRQL irql;
	KAFFINITY aff;
	ULONG vec;
	NTSTATUS st;

	if (!gwnt_rtc_int) {
		vec = HalGetInterruptVector(Isa, 0, 8, 8, &irql, &aff);
		/* NT 3.1's HAL keeps IRQ 8 for its profile clock (no vector, and its own
		 * gate in the IDT): the service then runs at the kernel's clock tick */
		if (!vec)
			return 0;
		st = IoConnectInterrupt(&gwnt_rtc_int, gwnt_rtc_isr, NULL, NULL, vec, irql, irql, Latched, FALSE,
					aff, FALSE);
		gwnt_log_status("RTC periodic interrupt connect", (ULONG)st, vec);
		if (!NT_SUCCESS(st)) {
			gwnt_rtc_int = NULL;
			return 0;
		}
	}
	gwnt_rtc_rate = rate;
	KeSynchronizeExecution(gwnt_rtc_int, gwnt_rtc_program, (PVOID)(ULONG_PTR)rate);
	return 1000000u / (32768u >> (rate - 1));
}

static void gwnt_rtc_stop(void)
{
	if (gwnt_rtc_int && gwnt_rtc_rate) {
		KeSynchronizeExecution(gwnt_rtc_int, gwnt_rtc_program, (PVOID)0);
		gwnt_rtc_rate = 0;
	}
}
#else
int gwnt_build(void)
{
	return 0;
}
#endif

/* the kernel's clock tick, in microseconds */
static ULONG gwnt_tick_us(void)
{
	return KeQueryTimeIncrement() / 10;
}

void gwnt_set_poll_us(gw_u32 us)
{
	gwnt_poll_cfg = us;
}

gw_u32 gwos_service_poll(gw_u32 period_us)
{
	ULONG reached = 0;

	if (!gwnt_svc_ready)
		return 0;
	if (period_us)
		period_us = gwnt_poll_cfg;      /* the user's period (Gpuwin.PollUs) */
	if (period_us) {
#ifdef GWNT_CLASSIC
		reached = gwnt_clock_rate(period_us);
		if (!reached)
			reached = gwnt_rtc_start(period_us);
#else
		/* 100 ns units; the kernel rounds to what the HAL can do */
		reached = ExSetTimerResolution(period_us * 10, TRUE) / 10;
		if (reached < period_us)
			reached = period_us;
#endif
		if (!reached)
			reached = gwnt_tick_us();
	} else {
#ifdef GWNT_CLASSIC
		if (gwnt_hal_set_inc && gwnt_poll_us)
			(void)gwnt_clock_rate(0);
		gwnt_rtc_stop();
#else
		if (gwnt_poll_us)
			(void)ExSetTimerResolution(0, FALSE);
#endif
	}
	gwnt_poll_us = period_us;
	gwnt_poll_reached_us = reached;
	gwnt_log_status("poll period (us)", period_us, reached);
	KeSetEvent(&gwnt_svc_ev, 0, FALSE);    /* the thread takes the new period */
	return reached;
}

gw_u32 gwnt_poll_period(void)
{
	return gwnt_poll_reached_us;
}

static VOID NTAPI gwnt_svc_thread(PVOID ctx)
{
	(void)ctx;
	KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
	gwnt_log_status("service thread is (thread, gwnt_lock)", (ULONG)(ULONG_PTR)KeGetCurrentThread(), (ULONG)(ULONG_PTR)&gwnt_lock);
	while (!gwnt_svc_stop) {
		LARGE_INTEGER to;
		ULONG us = gwnt_poll_us;
		LONG waiting;

		/* polling: the period (or the clock interrupt, which kicks); otherwise 10 ms
		 * for the timers of the Linux code */
		to.QuadPart = -10LL * (LONGLONG)(us ? us : 10000);
		KeWaitForSingleObject(&gwnt_svc_ev, Executive, KernelMode, FALSE, &to);
		if (gwnt_svc_stop)
			break;
		gwnt_lock();
		gwnt_svc_fn();
		gwnt_unlock();
		waiting = gwnt_waiting;
		if (waiting && !gwnt_wake.Header.SignalState)
			KeReleaseSemaphore(&gwnt_wake, 1, waiting, FALSE);  /* all that wait now */
		gwnt_log_flush();
	}
	gwnt_svc_gone = 1;
	PsTerminateSystemThread(STATUS_SUCCESS);
}

/* from DriverEntry: the lock and the service's objects */
void gwnt_svc_init(void)
{
	KeInitializeEvent(&gwnt_core, SynchronizationEvent, TRUE);
	KeInitializeEvent(&gwnt_front, SynchronizationEvent, TRUE);
	KeInitializeSemaphore(&gwnt_wake, 0, 0x7FFFFFFF);
	lkpi_breathe = gwnt_breathe;
	KeInitializeEvent(&gwnt_svc_ev, SynchronizationEvent, FALSE);
	KeInitializeDpc(&gwnt_svc_dpc, gwnt_svc_dpc_fn, NULL);
	gwnt_svc_ready = 1;
}

/* once the core runs: the service thread, which calls fn with the core locked */
int gwnt_svc_start(void (*fn)(void))
{
	OBJECT_ATTRIBUTES oa;
	NTSTATUS st;

	if (!gwnt_svc_ready || gwnt_svc_fn)
		return 0;
#ifdef GWNT_NO_SERVICE
	return 0;               /* test builds: no service thread */
#endif
	gwnt_svc_fn = fn;
#ifdef GWNT_CLASSIC
	InitializeObjectAttributes(&oa, NULL, 0, NULL, NULL);  /* no OBJ_KERNEL_HANDLE before 2000 */
#else
	InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
#endif
	st = PsCreateSystemThread(&gwnt_svc_thread_h, THREAD_ALL_ACCESS, &oa, NULL, NULL, gwnt_svc_thread, NULL);
	gwnt_log_status("service thread", (ULONG)st, 0);
	if (!NT_SUCCESS(st)) {
		gwnt_svc_fn = NULL;
		return -1;
	}
	return 0;
}

/* DriverEntry fails: Windows takes the driver out of memory, so nothing of it may run
 * any more (the clock's interrupt, the deferred call, the thread) */
void gwnt_svc_exit(void)
{
	LARGE_INTEGER t;
	KEVENT never;                           /* (NT 3.1 has no KeDelayExecutionThread) */
	int i;

	if (!gwnt_svc_ready)
		return;
	KeInitializeEvent(&never, SynchronizationEvent, FALSE);
	(void)gwos_service_poll(0);
#ifdef GWNT_CLASSIC
	if (gwnt_rtc_int) {
		IoDisconnectInterrupt(gwnt_rtc_int);
		gwnt_rtc_int = NULL;
	}
#endif
	gwnt_svc_stop = 1;
	KeSetEvent(&gwnt_svc_ev, 0, FALSE);
	t.QuadPart = -100000LL;                 /* 10 ms */
	for (i = 0; gwnt_svc_fn && !gwnt_svc_gone && i < 500; i++)
		KeWaitForSingleObject(&never, Executive, KernelMode, FALSE, &t);
	gwnt_svc_ready = 0;
	t.QuadPart = -1000000LL;                /* the thread's last instructions, a queued call */
	KeWaitForSingleObject(&never, Executive, KernelMode, FALSE, &t);
}
