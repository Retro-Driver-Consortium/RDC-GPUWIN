/*
 * GPUWIN GWOS - Windows NT backend: MSI and MSI-X through msi4nt.
 *
 * Windows before Vista has no message-signaled interrupts. GPUWIN takes them from
 * rdc-lib-msi4nt (https://github.com/Retro-Driver-Consortium/rdc-lib-msi4nt, MPL-2.0),
 * built into this file from src/COMMON/EXT/MSI4NT/MSI4NT.H, its GCC port (tools/MSI4NTGCC.PY).
 *
 * Two builds of this file:
 *   GWNT_CLASSIC  msi4nt's classic image, NT 3.1, 3.5, 3.51 and 4.0 (bin\NT\NT3X, NT4);
 *                 no helper, PIC or APIC mode chosen at run time
 *   otherwise     msi4nt's WDM image, 2000, XP and XP x64 (bin\2KXP); the routine
 *                 lookup is GPUWIN's own MmGetSystemRoutineAddress (no MSI4HLPR.SYS)
 *
 * msi4nt connects an interrupt service routine to a vector it borrows or claims and
 * programs the device's MSI (or MSI-X entry 0) to it. GPUWIN's routine only kicks the
 * service (GWOSNT.C); the Linux handler runs there, in task context.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later (this file; MSI4NT.H stays MPL-2.0)
 */

#include <sdkddkver.h>
#ifdef GWNT_CLASSIC
/* the classic image imports only names NT 3.1 to 4.0 all export; mingw-w64's headers
 * are a later kit, so the classic image is asked for (msi4nt: "MSI4NT_CLASSIC_NT stays as
 * an override for a classic driver built with a later kit") */
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x05010000
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#define MSI4NT_CLASSIC_NT
#endif
#ifndef NTDDI_WINVISTA
#define NTDDI_WINVISTA NTDDI_VISTA      /* mingw-w64's wdm.h tests this name */
#endif
#include <ntddk.h>
#ifdef GWNT_CLASSIC
/* NT 3.1 to 4.0 export KeNumberProcessors as the processor count's address (the NT 4.0
 * DDK's PCCHAR): the import slot holds that address */
extern PCCHAR _imp__KeNumberProcessors;
#define KeNumberProcessors _imp__KeNumberProcessors
#endif
#define MSI4NT_NO_PUBLISH               /* GPUWIN reports the route itself */
#define MSI4NT_POOL_TAG 0x4d57475a      /* 'ZGWM' */
#define MSI4NT_IMPLEMENTATION
#include "../../EXT/MSI4NT/MSI4NT.H"

#include "../GWOS.H"
#include "GWOSNT.H"

/*
 * Windows 2000 and later draw the start picture with its moving bar through
 * BOOTVID.DLL until the video port sets a mode. A GPUWIN driver works on the
 * hardware earlier, when it finds its adapter: Windows 2000 then went on
 * drawing on a VGA that was gone, one endless timer routine, and the screen
 * stayed black. The kernel is told before the first access.
 */
void gwnt_boot_picture_off(void)
{
#ifndef GWNT_CLASSIC
	typedef void (__stdcall *lost_fn)(PVOID reset);
	static int told;
	UNICODE_STRING u;
	lost_fn lost;

	if (told)
		return;
	told = 1;
	RtlInitUnicodeString(&u, L"InbvNotifyDisplayOwnershipLost");
	lost = (lost_fn)MmGetSystemRoutineAddress(&u);
	if (lost)
		lost(NULL);             /* the video port gives its own reset routine later */
#endif
}

struct gwnt_msi {
	PMSGIRQ_MESSAGE_INFO info;
	gwos_kick kick;
	void *ctx;
};

static int gwnt_msi_ready;
static int gwnt_msi_started;
static void *gwnt_msi_driver;

#if !defined(GWNT_CLASSIC) && !defined(_AMD64_)
/* the WDM image's routine lookup on 2000 and XP */
static PVOID __stdcall gwnt_msi_resolve(PVOID host, PCWSTR name)
{
	UNICODE_STRING u;

	(void)host;
	RtlInitUnicodeString(&u, name);
	return MmGetSystemRoutineAddress(&u);
}

static MSGIRQ_HOST gwnt_msi_host;
#endif

/* DriverEntry: the driver object only; msi4nt starts at the first connect (in the system
 * process: the legacy video port calls HwFindAdapter from DriverEntry, the Plug and Play
 * one from a system worker thread), so drivers without an interrupt never start it */
void gwnt_msi_init(void *driver_object)
{
	gwnt_msi_driver = driver_object;
}

static void gwnt_msi_start(void)
{
	void *driver_object = gwnt_msi_driver;
	const MSGIRQ_HOST *host = NULL;
	ULONG st;

	gwnt_msi_started = 1;

#if !defined(GWNT_CLASSIC) && !defined(_AMD64_)
	gwnt_msi_host.Size = sizeof(gwnt_msi_host);
	gwnt_msi_host.Resolve = gwnt_msi_resolve;
	gwnt_msi_host.Platform = MSGIRQ_PLATFORM_NT;
	host = &gwnt_msi_host;
#endif
	st = MsgIrqInitializeForDriver(host, (PDRIVER_OBJECT)driver_object);
	gwnt_msi_ready = st == MSGIRQ_STATUS_OK && MsgIrqGetMode() != MSGIRQ_MODE_NONE;
	gwnt_log_status("msi4nt " MSI4NT_VERSION_STRING " initialize", st, (unsigned)MsgIrqGetMode());
}

static BOOLEAN __stdcall gwnt_msi_isr(PKINTERRUPT intr, PVOID context, ULONG message)
{
	struct gwnt_msi *m = context;

	(void)intr;
	(void)message;
	m->kick(m->ctx);        /* a message is never another device's */
	return TRUE;
}

int gwnt_msi_connect(unsigned bus, unsigned dev, unsigned fn, int msix, gwos_kick kick, void *ctx,
		     void **handle)
{
	MSGIRQ_CONNECT_PARAMS p;
	MSGIRQ_CAPABILITIES caps;
	struct gwnt_msi *m;
	ULONG st;

	if (!gwnt_msi_started)
		gwnt_msi_start();
	if (!gwnt_msi_ready)
		return -1;
	RtlZeroMemory(&p, sizeof(p));
	p.Version = MSGIRQ_CONNECT_MESSAGE_BASED;
	p.MessageBased.Bus = bus;
	p.MessageBased.Dev = dev;
	p.MessageBased.Func = fn;
	p.MessageBased.MessageType = msix ? MSGIRQ_MESSAGE_MSIX : MSGIRQ_MESSAGE_MSI;
	p.MessageBased.MessagesWanted = 1;
	st = MsgIrqQuery(&p, &caps);
	if (st != MSGIRQ_STATUS_OK || !(caps.Flags & (msix ? MSGIRQ_CAP_MSIX : MSGIRQ_CAP_MSI)))
		return -1;
	m = gwos_alloc(sizeof(*m));
	if (!m)
		return -1;
	m->kick = kick;
	m->ctx = ctx;
	p.MessageBased.MessageServiceRoutine = gwnt_msi_isr;
	p.MessageBased.ServiceContext = m;
	st = MsgIrqConnect(&p, &m->info);
	gwnt_log_status(msix ? "msi4nt connect MSI-X" : "msi4nt connect MSI", st, (bus << 8) | (dev << 3) | fn);
	if (st != MSGIRQ_STATUS_OK) {
		gwos_free(m);
		return -1;
	}
	*handle = m;
	return 0;
}

void gwnt_msi_disconnect(void *handle)
{
	struct gwnt_msi *m = handle;
	ULONG st;

	if (!m)
		return;
	st = MsgIrqDisconnect(m->info, 0);
	if (st != MSGIRQ_STATUS_OK)
		/* the function's MSI could not be proven off: msi4nt keeps the vector and stops
		 * calling the routine; the context stays allocated with it */
		st = MsgIrqDisconnect(m->info, MSGIRQ_DISCONNECT_QUARANTINE);
	else
		gwos_free(m);
	gwnt_log_status("msi4nt disconnect", st, 0);
}

void gwnt_msi_exit(void)
{
	if (gwnt_msi_started)
		(void)MsgIrqUninitialize();
}
