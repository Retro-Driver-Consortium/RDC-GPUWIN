/*
 * GPUWIN NT video port test bench: loads the real GPUWIN.SYS (i386 PE)
 * in the bare-metal test kernel, gives it a video port and kernel that
 * behave like Windows NT 3.1, 3.5, 4.0 or 2000/XP, and sends it the
 * requests a display driver sends. It checks the miniport's own logic on
 * the QEMU GPU models without a Windows installation; it does not replace
 * tests on real Windows.
 *
 * Built with mingw (the NT structures as the miniport sees them) and linked
 * into the ELF test kernel with -fno-leading-underscore.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntdef.h>
#include <ddk/miniport.h>
#include <ddk/dderror.h>
#include <ddk/video.h>
#include <devioctl.h>
#include <ntddvdeo.h>
#include <stdarg.h>
#include "../../src/COMMON/GWOS/GWOS.H"
#include "../../src/COMMON/NT/GWNTIO.H"
#include "../../src/COMMON/CORE/GWCORE.H"

static ULONG gcaps;             /* GW_CAP_* of the adapter */
static int cpu_draw_refused_bad;        /* GPU drawing accepted without the capability */

void gwos_bm_init(void *mbi);
void gwos_bm_exit(int code) __attribute__((noreturn));

extern unsigned char _binary_gpuwin_sys_start[], _binary_gpuwin_sys_end[];

static int passed, failed;
static int nt_level;                    /* 31, 35, 40, 50 */

/* ---- output ---------------------------------------------------------------------------- */

static char *num(char *o, char *end, unsigned long v, int base, int width)
{
	char t[16];
	int n = 0;

	do {
		t[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v && n < 16);
	while (n < width && n < 16)
		t[n++] = '0';
	while (n && o < end)
		*o++ = t[--n];
	return o;
}

static void vout(const char *f, va_list ap)
{
	char b[256], *o = b, *end = b + sizeof(b) - 1;

	for (; *f && o < end; f++) {
		int w = 0;

		if (*f != '%') {
			*o++ = *f;
			continue;
		}
		f++;
		while (*f >= '0' && *f <= '9')
			w = w * 10 + *f++ - '0';
		if (*f == 'l')
			f++;
		switch (*f) {
		case 'u':
			o = num(o, end, va_arg(ap, unsigned long), 10, w);
			break;
		case 'd': {
			long v = va_arg(ap, long);

			if (v < 0 && o < end) {
				*o++ = '-';
				v = -v;
			}
			o = num(o, end, (unsigned long)v, 10, w);
			break;
		}
		case 'x':
			o = num(o, end, va_arg(ap, unsigned long), 16, w);
			break;
		case 's': {
			const char *s = va_arg(ap, const char *);

			while (s && *s && o < end)
				*o++ = *s++;
			break;
		}
		case 'S': {
			const WCHAR *s = va_arg(ap, const WCHAR *);

			while (s && *s && o < end)
				*o++ = (char)*s++;
			break;
		}
		default:
			*o++ = *f;
		}
	}
	*o = 0;
	gwos_log(b);
}

void *ntvp_alloc(ULONG n)
{
	return gwos_alloc(n);
}

void ntvp_vout(const char *f, va_list ap)
{
	vout(f, ap);
}

void ntvp_out(const char *f, ...)
{
	va_list ap;

	va_start(ap, f);
	vout(f, ap);
	va_end(ap);
}
#define out ntvp_out

void ntvp_check(int ok, const char *what)
{
	if (ok)
		passed++;
	else
		failed++;
	out("%s %s\n", ok ? "ok  " : "FAIL", what);
}

#define check ntvp_check

int ntvp_str_eq(const char *a, const char *b);
#define str_eq ntvp_str_eq

int ntvp_str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static int wstr_eq(const WCHAR *a, const char *b)
{
	while (*a && *a == (WCHAR)*b) {
		a++;
		b++;
	}
	return !*a && !*b;
}

static void zero(void *p, ULONG n)
{
	UCHAR *d = p;

	while (n--)
		*d++ = 0;
}

/* ---- the kernel and video port the miniport imports --------------------------------- */

#define STDCALL __attribute__((stdcall))

static STDCALL PVOID k_ExAllocatePool(ULONG type, SIZE_T n)
{
	(void)type;
	return gwos_alloc(n);
}

static STDCALL VOID k_ExFreePool(PVOID p)
{
	gwos_free(p);
}

/* files: GPUWIN.FW only, the bare-metal firmware package (a multiboot
 * module); a single handle */
void gwos_bm_fw(void **pkg, gw_size *size);
struct k_iosb { union { LONG Status; PVOID Pointer; } u; ULONG_PTR Information; };

static STDCALL LONG k_ZwCreateFile(HANDLE *h, ULONG access, void *oa, struct k_iosb *iosb, LARGE_INTEGER *alloc,
				  ULONG attributes, ULONG share, ULONG disposition, ULONG options, PVOID ea, ULONG ea_length)
{
	void *pkg;
	gw_size n;

	(void)access; (void)oa; (void)alloc; (void)attributes; (void)share; (void)disposition;
	(void)options; (void)ea; (void)ea_length;
	gwos_bm_fw(&pkg, &n);
	if (!pkg)
		return (LONG)0xc0000034;        /* STATUS_OBJECT_NAME_NOT_FOUND */
	*h = (HANDLE)1;
	iosb->u.Status = 0;
	iosb->Information = 1;              /* FILE_OPENED */
	return 0;
}

static STDCALL LONG k_ZwReadFile(HANDLE h, HANDLE ev, PVOID apc, PVOID ctx, struct k_iosb *iosb, PVOID buf,
				ULONG len, LARGE_INTEGER *off, PULONG key)
{
	void *pkg;
	gw_size n, pos = off ? (gw_size)off->QuadPart : 0, k;

	(void)h; (void)ev; (void)apc; (void)ctx; (void)key;
	gwos_bm_fw(&pkg, &n);
	if (!pkg || pos >= n)
		return (LONG)0xc0000011;        /* STATUS_END_OF_FILE */
	if (len > n - pos)
		len = (ULONG)(n - pos);
	for (k = 0; k < len; k++)
		((unsigned char *)buf)[k] = ((const unsigned char *)pkg)[pos + k];
	iosb->u.Status = 0;
	iosb->Information = len;
	return 0;
}

static STDCALL LONG k_ZwClose(HANDLE h)
{
	(void)h;
	return 0;
}

static STDCALL PVOID k_MmMapIoSpace(PHYSICAL_ADDRESS pa, SIZE_T n, ULONG type)
{
	(void)n;
	(void)type;
	return gwos_map_phys(pa.QuadPart, n, 0);
}

static STDCALL VOID k_MmUnmapIoSpace(PVOID va, SIZE_T n)
{
	gwos_unmap_phys(va, n);
}

static STDCALL PHYSICAL_ADDRESS k_MmGetPhysicalAddress(PVOID va)
{
	PHYSICAL_ADDRESS pa;

	pa.QuadPart = gwos_virt_to_phys(va);
	return pa;
}

static STDCALL PVOID k_MmAllocateContiguousMemory(SIZE_T n, PHYSICAL_ADDRESS hi)
{
	gw_u64 phys;

	(void)hi;
	return gwos_alloc_contig(n, &phys);
}

static STDCALL VOID k_MmFreeContiguousMemory(PVOID p)
{
	gwos_free_contig(p, 0);
}

/* the rest of what the 2000/XP image imports: one processor, no threads, no
 * interrupts (IoConnectInterrupt fails, so GPUWIN polls), DPCs run at once */
#define FASTCALL __attribute__((fastcall))
#define K_UNSUCCESSFUL ((LONG)0xc0000001)

static STDCALL PVOID k_ExAllocatePoolWithTag(ULONG type, SIZE_T n, ULONG tag)
{
	(void)type; (void)tag;
	return gwos_alloc(n);
}

static STDCALL ULONG k_ExSetTimerResolution(ULONG t, BOOLEAN set)
{
	(void)t; (void)set;
	return 100000;
}

static STDCALL PVOID k_IoAllocateIrp(CCHAR stack, BOOLEAN quota)
{
	(void)stack; (void)quota;
	return NULL;
}

static STDCALL PVOID k_IoBuildDeviceIoControlRequest(ULONG code, PVOID dev, PVOID in, ULONG inl, PVOID out,
						     ULONG outl, BOOLEAN internal, PVOID ev, PVOID iosb)
{
	(void)code; (void)dev; (void)in; (void)inl; (void)out; (void)outl; (void)internal; (void)ev; (void)iosb;
	return NULL;
}

static STDCALL LONG k_IoConnectInterrupt(PVOID *o, PVOID isr, PVOID ctx, PVOID lock, ULONG vec, UCHAR irql,
					 UCHAR sirql, ULONG mode, BOOLEAN shared, ULONG aff, BOOLEAN fpu)
{
	(void)isr; (void)ctx; (void)lock; (void)vec; (void)irql; (void)sirql; (void)mode; (void)shared;
	(void)aff; (void)fpu;
	*o = NULL;
	return K_UNSUCCESSFUL;
}

static STDCALL VOID k_IoDisconnectInterrupt(PVOID o) { (void)o; }
static STDCALL VOID k_IoFreeIrp(PVOID irp) { (void)irp; }
static STDCALL PVOID k_IoGetAttachedDeviceReference(PVOID d) { return d; }

static STDCALL LONG k_IoGetDeviceObjectPointer(PVOID name, ULONG access, PVOID *file, PVOID *dev)
{
	(void)name; (void)access;
	*file = NULL;
	*dev = NULL;
	return (LONG)0xc0000034;
}

static STDCALL BOOLEAN k_IoIsWdmVersionAvailable(UCHAR major, UCHAR minor)
{
	return major < 1 || (major == 1 && minor <= 0x20);     /* XP's WDM 1.20 */
}

static FASTCALL LONG k_IofCallDriver(PVOID dev, PVOID irp)
{
	(void)dev; (void)irp;
	return K_UNSUCCESSFUL;
}

static ULONG k_thread[64];
static STDCALL PVOID k_KeGetCurrentThread(void) { return k_thread; }

/* KDPC (i386): Type, Number, Importance, DpcListEntry, DeferredRoutine (12),
 * DeferredContext (16) */
typedef STDCALL VOID (*K_DPC_FN)(PVOID, PVOID, PVOID, PVOID);
static STDCALL VOID k_KeInitializeDpc(PVOID dpc, PVOID fn, PVOID ctx)
{
	((PVOID *)dpc)[3] = fn;
	((PVOID *)dpc)[4] = ctx;
}

static STDCALL BOOLEAN k_KeInsertQueueDpc(PVOID dpc, PVOID a1, PVOID a2)
{
	((K_DPC_FN)((PVOID *)dpc)[3])(dpc, ((PVOID *)dpc)[4], a1, a2);
	return TRUE;
}

/* events: DISPATCHER_HEADER Type (0 notification, 1 synchronization) and
 * SignalState (offset 4) */
static STDCALL VOID k_KeInitializeEvent(PVOID ev, ULONG type, BOOLEAN state)
{
	((UCHAR *)ev)[0] = (UCHAR)type;
	((LONG *)ev)[1] = state != 0;
}

static STDCALL LONG k_KeSetEvent(PVOID ev, LONG inc, BOOLEAN wait)
{
	LONG old = ((LONG *)ev)[1];

	(void)inc; (void)wait;
	((LONG *)ev)[1] = 1;
	return old;
}

static STDCALL ULONGLONG k_KeQueryInterruptTime(void) { return gwos_time_ns() / 100; }
static STDCALL ULONG k_KeQueryTimeIncrement(void) { return 100000; }

static STDCALL LONG k_KeSetPriorityThread(PVOID t, LONG pri)
{
	(void)t; (void)pri;
	return 8;
}

typedef STDCALL BOOLEAN (*K_SYNC_FN)(PVOID);
static STDCALL BOOLEAN k_KeSynchronizeExecution(PVOID intr, PVOID fn, PVOID ctx)
{
	(void)intr;
	return ((K_SYNC_FN)fn)(ctx);
}

/* nothing else runs: a signalled event is taken (a synchronization event
 * resets), an unsignalled one with a timeout (relative, 100 ns units) is
 * waited for in vain; without a timeout the wait would never end, so it
 * returns at once */
static STDCALL LONG k_KeWaitForSingleObject(PVOID o, ULONG reason, ULONG mode, BOOLEAN alert, LARGE_INTEGER *t)
{
	(void)reason; (void)mode; (void)alert;
	if (((LONG *)o)[1]) {
		if (((UCHAR *)o)[0] == 1)
			((LONG *)o)[1] = 0;
		return 0;
	}
	if (t && t->QuadPart < 0) {
		gwos_udelay((gw_u32)(-t->QuadPart / 10));
		return 0x102;                   /* STATUS_TIMEOUT */
	}
	return 0;
}

static STDCALL PVOID k_MmGetSystemRoutineAddress(PVOID name) { (void)name; return NULL; }
static FASTCALL LONG k_ObfReferenceObject(PVOID o) { (void)o; return 1; }
static FASTCALL LONG k_ObfDereferenceObject(PVOID o) { (void)o; return 0; }

static STDCALL LONG k_PsCreateSystemThread(PVOID h, ULONG access, PVOID oa, PVOID proc, PVOID cid, PVOID fn,
					   PVOID ctx)
{
	(void)h; (void)access; (void)oa; (void)proc; (void)cid; (void)fn; (void)ctx;
	return K_UNSUCCESSFUL;
}

static STDCALL LONG k_PsTerminateSystemThread(LONG st) { (void)st; return 0; }

static STDCALL VOID k_RtlInitUnicodeString(UNICODE_STRING *u, PCWSTR w)
{
	USHORT n = 0;

	while (w && w[n])
		n++;
	u->Buffer = (PWSTR)w;
	u->Length = (USHORT)(n * 2);
	u->MaximumLength = (USHORT)(w ? n * 2 + 2 : 0);
}

static STDCALL LONG k_ZwOpenKey(HANDLE *h, ULONG access, PVOID oa)
{
	(void)access; (void)oa;
	*h = NULL;
	return (LONG)0xc0000034;
}

static UCHAR k_irql;
static STDCALL UCHAR h_KeGetCurrentIrql(void) { return k_irql; }

static FASTCALL UCHAR h_KfRaiseIrql(UCHAR irql)
{
	UCHAR old = k_irql;

	k_irql = irql;
	return old;
}

static FASTCALL VOID h_KfLowerIrql(UCHAR irql) { k_irql = irql; }

/* GpuwinDebug=1 copies the miniport's messages to port E9 itself */
static ULONG k_DbgPrint(PCSTR f, ...)
{
	(void)f;
	return 0;
}

/* registry values of the device key */
static ULONG reg_debug = 1, reg_irq;
ULONG ntvp_reg_rotate;

static STDCALL VP_STATUS vp_SetRegistryParameters(PVOID dx, PWSTR name, PVOID v, ULONG n)
{
	(void)dx; (void)name; (void)v; (void)n;
	return NO_ERROR;
}

static STDCALL VP_STATUS vp_GetRegistryParameters(PVOID dx, PWSTR name, UCHAR isfile,
						  PMINIPORT_GET_REGISTRY_ROUTINE cb, PVOID ctx)
{
	ULONG v;

	(void)isfile;
	if (!name)
		return ERROR_INVALID_PARAMETER;
	if (wstr_eq(name, "Gpuwin.Debug"))
		v = reg_debug;
	else if (wstr_eq(name, "Gpuwin.Irq"))
		v = reg_irq;
	else if (wstr_eq(name, "Gpuwin.Rotate"))
		v = ntvp_reg_rotate;
	else if (wstr_eq(name, "Gpuwin.IrqRoute"))
		v = GW_IRQ_POLL;        /* the bench delivers no interrupts: polling */
	else
		return ERROR_INVALID_PARAMETER;   /* value not present */
	return cb(dx, ctx, name, &v, sizeof(v));
}

static STDCALL VP_STATUS vp_Int10(PVOID dx, PVIDEO_X86_BIOS_ARGUMENTS ba)
{
	(void)dx;
	out("VideoPortInt10 ax=%x\n", ba->Eax);
	return NO_ERROR;
}

static STDCALL VP_STATUS vp_MapMemory(PVOID dx, PHYSICAL_ADDRESS pa, PULONG len, PULONG inio, PVOID *va)
{
	(void)dx;
	out("VideoPortMapMemory %x len %x flags %x\n", (ULONG)pa.QuadPart, *len, *inio);
	*va = gwos_map_phys(pa.QuadPart, *len, 1);
	return NO_ERROR;
}

static STDCALL VP_STATUS vp_UnmapMemory(PVOID dx, PVOID va, HANDLE proc)
{
	(void)dx;
	(void)va;
	(void)proc;
	return NO_ERROR;
}

static STDCALL VOID vp_StallExecution(ULONG us)
{
	gwos_udelay(us);
}

static STDCALL VP_STATUS vp_VerifyAccessRanges(PVOID dx, ULONG n, PVIDEO_ACCESS_RANGE r)
{
	ULONG i;

	(void)dx;
	for (i = 0; i < n; i++)
		out("  range %x len %x %s\n", (ULONG)r[i].RangeStart.QuadPart, r[i].RangeLength,
		    r[i].RangeInIoSpace ? "io" : "mem");
	return NO_ERROR;
}

static STDCALL VOID vp_ZeroMemory(PVOID p, ULONG n)
{
	zero(p, n);
}

/* the display adapter on the PCI bus (the QEMU GPU model) */
static ULONG pci_bus, pci_dev, pci_fn;
static int pci_found;

static void find_gpu(void)
{
	ULONG d, f;

	for (d = 0; d < 32; d++)
		for (f = 0; f < 8; f++) {
			gw_u32 id, cls;

			gwos_pci_read(0, d, f, 0, 4, &id);
			if ((id & 0xffff) == 0xffff)
				continue;
			gwos_pci_read(0, d, f, 8, 4, &cls);
			/* the GPU under test, not QEMU's built-in VGA */
			if ((cls >> 24) == 3 && (id & 0xffff) != 0x1234) {
				pci_bus = 0;
				pci_dev = d;
				pci_fn = f;
				pci_found = 1;
				return;
			}
		}
}

static STDCALL VP_STATUS vp_GetAccessRanges(PVOID dx, ULONG nres, PIO_RESOURCE_DESCRIPTOR res, ULONG nranges,
					    PVIDEO_ACCESS_RANGE r, PVOID ven, PVOID dev, PULONG slot)
{
	(void)dx;
	(void)nres;
	(void)res;
	(void)nranges;
	(void)r;
	(void)ven;
	(void)dev;
	if (!pci_found)
		return ERROR_DEV_NOT_EXIST;
	*slot = pci_dev | (pci_fn << 5);
	return NO_ERROR;
}

static STDCALL PVOID vp_GetProcAddress(PVOID dx, PUCHAR name)
{
	(void)dx;
	if (str_eq((const char *)name, "VideoPortGetAccessRanges"))
		return (PVOID)vp_GetAccessRanges;
	return NULL;
}

struct adapter {
	PVOID dx;
	PVIDEO_HW_START_IO start_io;
};

static struct adapter ad[4];
static int nad;

static STDCALL ULONG vp_Initialize(PVOID ctx1, PVOID ctx2, PVIDEO_HW_INITIALIZATION_DATA d, PVOID hwctx)
{
	static VIDEO_PORT_CONFIG_INFO ci;
	ULONG want = nt_level >= 50 ? SIZE_OF_W2K_VIDEO_HW_INITIALIZATION_DATA :
		     nt_level >= 40 ? 0x2C : nt_level >= 35 ? 0x28 : 0x20;
	UCHAR again;

	(void)ctx1;
	(void)ctx2;
	out("VideoPortInitialize size %x bus %u ctx %x\n", d->HwInitDataSize, (ULONG)d->AdapterInterfaceType,
	    hwctx ? *(ULONG *)hwctx : 0);
	if (d->HwInitDataSize > want)
		return 0xC0000059L;   /* STATUS_REVISION_MISMATCH */
	if (nt_level >= 50 && hwctx)
		return 0xC000000DL;   /* a PnP miniport passes no context */
	do {
		PVOID dx = gwos_alloc(d->HwDeviceExtensionSize);
		VP_STATUS st;

		zero(&ci, sizeof(ci));
		ci.Length = nt_level >= 50 ? sizeof(ci) : FIELD_OFFSET(VIDEO_PORT_CONFIG_INFO, VideoPortGetProcAddress);
		ci.SystemIoBusNumber = pci_bus;
		ci.AdapterInterfaceType = d->AdapterInterfaceType;
		if (nt_level >= 50) {
			gw_u32 line;

			gwos_pci_read(pci_bus, pci_dev, pci_fn, 0x3c, 1, &line);
			ci.BusInterruptLevel = ci.BusInterruptVector = line;
			ci.InterruptMode = LevelSensitive;
			ci.VideoPortGetProcAddress = vp_GetProcAddress;
		}
		again = 0;
		st = d->HwFindAdapter(dx, hwctx, NULL, &ci, &again);
		out("HwFindAdapter: %x again %u\n", st, (ULONG)again);
		if (st != NO_ERROR)
			return 0xC0000001L;
		if (d->HwInitialize && !d->HwInitialize(dx))
			return 0xC0000001L;
		if (nad < 4) {
			ad[nad].dx = dx;
			ad[nad].start_io = d->HwStartIO;
			nad++;
		}
	} while (again);
	return 0;
}

struct import { const char *name; void *fn; };

static const struct import imports[] = {
	{ "ExAllocatePool", k_ExAllocatePool },
	{ "ExFreePool", k_ExFreePool },
	{ "ZwCreateFile", k_ZwCreateFile },
	{ "ZwReadFile", k_ZwReadFile },
	{ "ZwClose", k_ZwClose },
	{ "MmMapIoSpace", k_MmMapIoSpace },
	{ "MmUnmapIoSpace", k_MmUnmapIoSpace },
	{ "MmGetPhysicalAddress", k_MmGetPhysicalAddress },
	{ "MmAllocateContiguousMemory", k_MmAllocateContiguousMemory },
	{ "MmFreeContiguousMemory", k_MmFreeContiguousMemory },
	{ "DbgPrint", k_DbgPrint },
	{ "ExAllocatePoolWithTag", k_ExAllocatePoolWithTag },
	{ "ExSetTimerResolution", k_ExSetTimerResolution },
	{ "IoAllocateIrp", k_IoAllocateIrp },
	{ "IoBuildDeviceIoControlRequest", k_IoBuildDeviceIoControlRequest },
	{ "IoConnectInterrupt", k_IoConnectInterrupt },
	{ "IoDisconnectInterrupt", k_IoDisconnectInterrupt },
	{ "IoFreeIrp", k_IoFreeIrp },
	{ "IoGetAttachedDeviceReference", k_IoGetAttachedDeviceReference },
	{ "IoGetDeviceObjectPointer", k_IoGetDeviceObjectPointer },
	{ "IoIsWdmVersionAvailable", k_IoIsWdmVersionAvailable },
	{ "IofCallDriver", k_IofCallDriver },
	{ "KeGetCurrentThread", k_KeGetCurrentThread },
	{ "KeInitializeDpc", k_KeInitializeDpc },
	{ "KeInitializeEvent", k_KeInitializeEvent },
	{ "KeInsertQueueDpc", k_KeInsertQueueDpc },
	{ "KeQueryInterruptTime", k_KeQueryInterruptTime },
	{ "KeQueryTimeIncrement", k_KeQueryTimeIncrement },
	{ "KeSetEvent", k_KeSetEvent },
	{ "KeSetPriorityThread", k_KeSetPriorityThread },
	{ "KeSynchronizeExecution", k_KeSynchronizeExecution },
	{ "KeWaitForSingleObject", k_KeWaitForSingleObject },
	{ "MmGetSystemRoutineAddress", k_MmGetSystemRoutineAddress },
	{ "ObfDereferenceObject", k_ObfDereferenceObject },
	{ "ObfReferenceObject", k_ObfReferenceObject },
	{ "PsCreateSystemThread", k_PsCreateSystemThread },
	{ "PsTerminateSystemThread", k_PsTerminateSystemThread },
	{ "RtlInitUnicodeString", k_RtlInitUnicodeString },
	{ "ZwOpenKey", k_ZwOpenKey },
	{ "KeGetCurrentIrql", h_KeGetCurrentIrql },
	{ "KfRaiseIrql", h_KfRaiseIrql },
	{ "KfLowerIrql", h_KfLowerIrql },
	{ "VideoPortGetRegistryParameters", vp_GetRegistryParameters },
	{ "VideoPortSetRegistryParameters", vp_SetRegistryParameters },
	{ "VideoPortInitialize", vp_Initialize },
	{ "VideoPortInt10", vp_Int10 },
	{ "VideoPortMapMemory", vp_MapMemory },
	{ "VideoPortUnmapMemory", vp_UnmapMemory },
	{ "VideoPortStallExecution", vp_StallExecution },
	{ "VideoPortVerifyAccessRanges", vp_VerifyAccessRanges },
	{ "VideoPortZeroMemory", vp_ZeroMemory },
};

/* ---- PE loader ------------------------------------------------------------------------- */

typedef ULONG (STDCALL *DRIVER_ENTRY)(PVOID, PVOID);
void *ntdrm_import(const char *name);
void *ntdrm_driver_object(void);
void ntdrm_test(void);
typedef void *(*NTVP_RESOLVE)(const char *dll, const char *name);

/* PE structures (winnt.h is not part of the DDK headers) */
struct pe_file { USHORT machine, nsec; ULONG time, symtab, nsym; USHORT optsize, chars; };
struct pe_dir { ULONG rva, size; };
struct pe_opt32 {
	USHORT magic;
	UCHAR lmaj, lmin;
	ULONG code, idata, udata, entry, cbase, dbase, image_base, salign, falign;
	USHORT osmaj, osmin, imaj, imin, smaj, smin;
	ULONG win32ver, image_size, headers_size, checksum;
	USHORT subsys, dllchars;
	ULONG stres, stcom, hpres, hpcom, ldflags, ndirs;
	struct pe_dir dir[16];
};
struct pe_sec { char name[8]; ULONG vsize, rva, rawsize, rawptr, relptr, lnptr; USHORT nrel, nln; ULONG chars; };
struct pe_imp { ULONG oft, time, chain, name, ft; };
struct pe_rel { ULONG rva, size; };

static void *resolve_kernel(const char *dll, const char *name)
{
	ULONG k;

	(void)dll;
	for (k = 0; k < sizeof(imports) / sizeof(imports[0]); k++)
		if (str_eq(imports[k].name, name))
			return imports[k].fn;
	return ntdrm_import(name);     /* GWDRM's control device (NTDRM.C) */
}

/* a PE image (i386) relocated into fresh memory, its imports from resolve;
 * returns its entry point */
void *ntvp_load_pe(const UCHAR *f, NTVP_RESOLVE resolve, const char *what)
{
	const UCHAR *nt = f + *(const ULONG *)(f + 0x3c);
	const struct pe_file *fh = (const struct pe_file *)(nt + 4);
	const struct pe_opt32 *oh = (const struct pe_opt32 *)(fh + 1);
	const struct pe_sec *sec = (const struct pe_sec *)((const UCHAR *)oh + fh->optsize);
	ULONG i, delta;
	UCHAR *img;

	if (*(const ULONG *)nt != 0x4550 || fh->machine != 0x14c) {
		out("%s: not an i386 image\n", what);
		return NULL;
	}
	img = gwos_alloc(oh->image_size + 0x1000);
	img = (UCHAR *)(((ULONG)img + 0xfff) & ~0xfffUL);
	for (i = 0; i < oh->headers_size; i++)
		img[i] = f[i];
	for (i = 0; i < fh->nsec; i++) {
		ULONG k, n = sec[i].rawsize < sec[i].vsize ? sec[i].rawsize : sec[i].vsize;

		for (k = 0; k < n; k++)
			img[sec[i].rva + k] = f[sec[i].rawptr + k];
	}
	/* relocations */
	delta = (ULONG)img - oh->image_base;
	if (oh->dir[5].size) {
		const UCHAR *r = img + oh->dir[5].rva, *end = r + oh->dir[5].size;

		while (r < end) {
			const struct pe_rel *b = (const struct pe_rel *)r;
			const USHORT *e = (const USHORT *)(b + 1);
			ULONG n, k;

			if (!b->size)
				break;
			n = (b->size - sizeof(*b)) / 2;
			for (k = 0; k < n; k++)
				if ((e[k] >> 12) == 3)   /* HIGHLOW */
					*(ULONG *)(img + b->rva + (e[k] & 0xfff)) += delta;
			r += b->size;
		}
	}
	/* imports */
	{
		const struct pe_imp *id = (const struct pe_imp *)(img + oh->dir[1].rva);

		for (; id->name; id++) {
			ULONG *th = (ULONG *)(img + id->ft);
			const ULONG *oth = (const ULONG *)(img + (id->oft ? id->oft : id->ft));

			for (; *oth; oth++, th++) {
				const char *name = (const char *)(img + *oth + 2);
				void *fn = resolve((const char *)(img + id->name), name);

				if (!fn) {
					out("missing import %s!%s\n", (const char *)(img + id->name), name);
					return NULL;
				}
				*th = (ULONG)fn;
			}
		}
	}
	out("%s loaded at %x (%u bytes)\n", what, (ULONG)img, oh->image_size);
	return img + oh->entry;
}

static DRIVER_ENTRY load_sys(void)
{
	return (DRIVER_ENTRY)ntvp_load_pe(_binary_gpuwin_sys_start, resolve_kernel, "GPUWIN.SYS");
}

/* ---- requests as the display driver sends them -------------------------------------- */

static VP_STATUS ioctl(int a, ULONG code, PVOID in, ULONG inl, PVOID outb, ULONG outl, ULONG *info);

/* requests of the display driver (NTENG.C: EngDeviceIoControl) */
VP_STATUS ntvp_ioctl(ULONG code, PVOID in, ULONG inl, PVOID outb, ULONG outl, ULONG *info)
{
	return ioctl(0, code, in, inl, outb, outl, info);
}

static VP_STATUS ioctl(int a, ULONG code, PVOID in, ULONG inl, PVOID outb, ULONG outl, ULONG *info)
{
	STATUS_BLOCK sb;
	VIDEO_REQUEST_PACKET rp;

	zero(&sb, sizeof(sb));
	rp.IoControlCode = code;
	rp.StatusBlock = &sb;
	rp.InputBuffer = in;
	rp.InputBufferLength = inl;
	rp.OutputBuffer = outb;
	rp.OutputBufferLength = outl;
	ad[a].start_io(ad[a].dx, &rp);
	if (info)
		*info = sb.Information;
	return sb.Status;
}

static VIDEO_MODE_INFORMATION *modes;
static ULONG nmodes;

static LONG find_mode(ULONG w, ULONG h, ULONG bpp, ULONG hz)
{
	ULONG i;

	for (i = 0; i < nmodes; i++)
		if (modes[i].VisScreenWidth == w && modes[i].VisScreenHeight == h &&
		    (bpp == 15 ? modes[i].BitsPerPlane == 16 && modes[i].GreenMask == 0x3e0 :
		     modes[i].BitsPerPlane == bpp && !(bpp == 16 && modes[i].GreenMask == 0x3e0)) &&
		    modes[i].Frequency == hz)
			return (LONG)i;
	return -1;
}

static UCHAR *fb;
static VIDEO_MODE_INFORMATION cur;

static int set_mode(ULONG w, ULONG h, ULONG bpp, ULONG hz)
{
	LONG i = find_mode(w, h, bpp, hz);
	VIDEO_MODE vm;
	VIDEO_MEMORY mem;
	VIDEO_MEMORY_INFORMATION mi;
	GWNT_INFO gi;
	ULONG info;

	if (i < 0) {
		out("no mode %ux%u-%u@%u\n", w, h, bpp, hz);
		return 0;
	}
	out("MODE %ux%u-%u@%u (index %u)\n", w, h, bpp, hz, (ULONG)i);
	vm.RequestedMode = (ULONG)i;
	if (ioctl(0, IOCTL_VIDEO_SET_CURRENT_MODE, &vm, sizeof(vm), NULL, 0, NULL) != NO_ERROR)
		return 0;
	if (ioctl(0, IOCTL_VIDEO_QUERY_CURRENT_MODE, NULL, 0, &cur, sizeof(cur), &info) != NO_ERROR)
		return 0;
	mem.RequestedVirtualAddress = NULL;
	if (ioctl(0, IOCTL_VIDEO_MAP_VIDEO_MEMORY, &mem, sizeof(mem), &mi, sizeof(mi), &info) != NO_ERROR)
		return 0;
	fb = mi.FrameBufferBase;
	ioctl(0, IOCTL_GW_GET_INFO, NULL, 0, &gi, sizeof(gi), &info);
	gcaps = gi.caps;
	out("  stride %u, frame buffer %x (%x bytes, %x mapped), %u.%02u Hz, %u kHz pixel clock\n", cur.ScreenStride,
	    (ULONG)fb, mi.FrameBufferLength, mi.VideoRamLength, gi.cur_hz_x100 / 100, gi.cur_hz_x100 % 100,
	    gi.cur_pixclock_khz);
	return 1;
}

static ULONG pixel(int x, int y)
{
	UCHAR *p = fb + y * cur.ScreenStride;

	switch (cur.BitsPerPlane) {
	case 8:
		return p[x];
	case 16:
		return *(USHORT *)(p + x * 2);
	case 24:
		return p[x * 3] | p[x * 3 + 1] << 8 | p[x * 3 + 2] << 16;
	default:
		return *(ULONG *)(p + x * 4);
	}
}

static void put(int x, int y, ULONG v)
{
	UCHAR *p = fb + y * cur.ScreenStride;

	switch (cur.BitsPerPlane) {
	case 8:
		p[x] = (UCHAR)v;
		break;
	case 16:
		*(USHORT *)(p + x * 2) = (USHORT)v;
		break;
	case 24:
		p[x * 3] = (UCHAR)v;
		p[x * 3 + 1] = (UCHAR)(v >> 8);
		p[x * 3 + 2] = (UCHAR)(v >> 16);
		break;
	default:
		*(ULONG *)(p + x * 4) = v;
	}
}

/* on the GPU when the adapter draws, else with the CPU as the display
 * driver does then; the miniport must refuse what the GPU cannot do */
static void fill(int x, int y, int w, int h, ULONG c)
{
	GWNT_FILL f;
	int i, j;
	ULONG r;

	f.x = x;
	f.y = y;
	f.w = w;
	f.h = h;
	f.color = c;
	r = ioctl(0, IOCTL_GW_FILL, &f, sizeof(f), NULL, 0, NULL);
	if (gcaps & GW_CAP_FILL)
		return;
	if (r == NO_ERROR)
		cpu_draw_refused_bad++;
	for (j = y; j < y + h; j++)
		for (i = x; i < x + w; i++)
			put(i, j, c);
}

static void copy(int dx, int dy, int sx, int sy, int w, int h)
{
	GWNT_COPY c;
	int i, j;

	c.dx = dx;
	c.dy = dy;
	c.sx = sx;
	c.sy = sy;
	c.w = w;
	c.h = h;
	if (ioctl(0, IOCTL_GW_COPY, &c, sizeof(c), NULL, 0, NULL) == NO_ERROR) {
		if (!(gcaps & GW_CAP_COPY))
			cpu_draw_refused_bad++;
		return;
	}
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			put(dx + i, dy + j, pixel(sx + i, sy + j));
}

static void sync(void)
{
	ioctl(0, IOCTL_GW_SYNC, NULL, 0, NULL, 0, NULL);
}

void ntvp_shot(const char *name);
#define shot ntvp_shot

void ntvp_shot(const char *name)
{
	out("SHOT %s\n", name);
	gwos_msleep(1500);
}

/* ---- tests -------------------------------------------------------------------------------- */

static int get_modes(void)
{
	VIDEO_NUM_MODES nm;
	ULONG info;

	if (ioctl(0, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL, 0, &nm, sizeof(nm), &info) != NO_ERROR ||
	    nm.ModeInformationLength != sizeof(VIDEO_MODE_INFORMATION))
		return 0;
	nmodes = nm.NumModes;
	modes = gwos_alloc(nmodes * sizeof(*modes));
	return ioctl(0, IOCTL_VIDEO_QUERY_AVAIL_MODES, NULL, 0, modes, nmodes * sizeof(*modes), &info) == NO_ERROR &&
	       info == nmodes * sizeof(*modes);
}

static void test_modes(void)
{
	ULONG i, maxhz = 0, n85 = 0, n24 = 0, n15 = 0;

	check(get_modes(), "QUERY_NUM_AVAIL_MODES, QUERY_AVAIL_MODES");
	for (i = 0; i < nmodes; i++) {
		if (modes[i].VisScreenWidth == 640 && modes[i].VisScreenHeight == 480 && modes[i].BitsPerPlane == 8 &&
		    modes[i].Frequency > maxhz)
			maxhz = modes[i].Frequency;
		if (modes[i].Frequency == 85)
			n85++;
		if (modes[i].BitsPerPlane == 24)
			n24++;
		if (modes[i].BitsPerPlane == 16 && modes[i].GreenMask == 0x3e0)   /* 555 */
			n15++;
		if (modes[i].ModeIndex != i)
			break;
	}
	out("%u modes, %u at 85 Hz, 640x480 up to %u Hz\n", nmodes, n85, maxhz);
	check(i == nmodes, "mode indices");
	check(nmodes > 100 && maxhz >= 120, "refresh rates offered");
	/* 24 bpp only where the driver has it (radeonfb does not), 15 bpp
	 * likewise (intelfb has 565 only) */
	check(find_mode(1024, 768, 32, 85) >= 0 && find_mode(800, 600, n15 ? 15 : 16, 75) >= 0 &&
	      (!n24 || find_mode(640, 480, 24, 60) >= 0), "expected modes listed");
}

static void test_draw32(void)
{
	check(set_mode(1024, 768, 32, 85), "set 1024x768-32@85");
	check(cur.VisScreenWidth == 1024 && cur.BitsPerPlane == 32 && cur.RedMask == 0xff0000 && cur.Frequency == 85,
	      "QUERY_CURRENT_MODE");
	fill(0, 0, 1024, 768, 0x000000);
	fill(100, 100, 300, 200, 0x2080c0);
	copy(500, 100, 100, 100, 300, 200);
	sync();
	check(!cpu_draw_refused_bad, "GPU drawing only with the capability");
	/* the display driver draws in the frame buffer itself, too */
	{
		int x, y;

		for (y = 400; y < 500; y++)
			for (x = 100; x < 300; x++)
				put(x, y, (x & 16) ? 0xffff00 : 0x00ff00);
	}
	check(pixel(150, 150) == 0x2080c0 && pixel(550, 150) == 0x2080c0 && pixel(20, 20) == 0, "fill and copy");
	out("EXPECT 150 150 32 128 192\n");
	out("EXPECT 550 250 32 128 192\n");
	out("EXPECT 112 450 255 255 0\n");
	out("EXPECT 100 450 0 255 0\n");
	shot("nt-1024x768-32_85");
}

static void test_pointer(void)
{
	VIDEO_POINTER_CAPABILITIES pc;
	struct {
		VIDEO_POINTER_ATTRIBUTES a;
		UCHAR more[64 * 64 / 4];
	} pa;
	VIDEO_POINTER_POSITION pp;
	ULONG info, y;
	UCHAR *pix;

	if (!(gcaps & GW_CAP_CURSOR)) {
		/* no hardware pointer: NT draws it, the miniport offers none */
		check(ioctl(0, IOCTL_VIDEO_QUERY_POINTER_CAPABILITIES, NULL, 0, &pc, sizeof(pc), &info) == NO_ERROR &&
		      !(pc.Flags & VIDEO_MODE_MONO_POINTER), "no pointer capabilities");
		return;
	}
	check(ioctl(0, IOCTL_VIDEO_QUERY_POINTER_CAPABILITIES, NULL, 0, &pc, sizeof(pc), &info) == NO_ERROR &&
	      (pc.Flags & VIDEO_MODE_MONO_POINTER) && pc.MaxWidth >= 32, "pointer capabilities");
	zero(&pa, sizeof(pa));
	pa.a.Flags = VIDEO_MODE_MONO_POINTER;
	pa.a.Width = 32;
	pa.a.Height = 32;
	pa.a.WidthInBytes = 4;
	pa.a.Enable = 1;
	pa.a.Column = 140;
	pa.a.Row = 120;
	pix = pa.a.Pixels;
	/* AND: transparent outside a 16x16 block; XOR: white in it */
	for (y = 0; y < 32; y++) {
		pix[y * 4] = pix[y * 4 + 1] = pix[y * 4 + 2] = pix[y * 4 + 3] = 0xff;
		if (y < 16)
			pix[y * 4] = pix[y * 4 + 1] = 0x00;
		pix[128 + y * 4] = y < 16 ? 0xff : 0;
		pix[128 + y * 4 + 1] = y < 16 ? 0xff : 0;
	}
	check(ioctl(0, IOCTL_VIDEO_SET_POINTER_ATTR, &pa, sizeof(pa), NULL, 0, NULL) == NO_ERROR, "SET_POINTER_ATTR");
	pp.Column = 160;
	pp.Row = 130;
	check(ioctl(0, IOCTL_VIDEO_SET_POINTER_POSITION, &pp, sizeof(pp), NULL, 0, NULL) == NO_ERROR,
	      "SET_POINTER_POSITION");
	out("EXPECT 168 138 255 255 255\n");    /* pointer */
	out("EXPECT 190 138 32 128 192\n");     /* transparent part */
	shot("nt-pointer");
	check(ioctl(0, IOCTL_VIDEO_DISABLE_POINTER, NULL, 0, NULL, 0, NULL) == NO_ERROR, "DISABLE_POINTER");
}

static void test_palette(void)
{
	struct {
		VIDEO_CLUT c;
		VIDEO_CLUTDATA more[3];
	} cl;
	int x, y;

	check(set_mode(800, 600, 8, 72), "set 800x600-8@72");
	cl.c.NumEntries = 4;
	cl.c.FirstEntry = 0;
	cl.c.LookupTable[0].RgbArray.Red = 0;
	cl.c.LookupTable[0].RgbArray.Green = 0;
	cl.c.LookupTable[0].RgbArray.Blue = 0;
	cl.c.LookupTable[0].RgbArray.Unused = 0;
	cl.more[0].Red = 255;
	cl.more[0].Green = 0;
	cl.more[0].Blue = 0;
	cl.more[1].Red = 0;
	cl.more[1].Green = 255;
	cl.more[1].Blue = 0;
	cl.more[2].Red = 40;
	cl.more[2].Green = 80;
	cl.more[2].Blue = 120;
	check(ioctl(0, IOCTL_VIDEO_SET_COLOR_REGISTERS, &cl, sizeof(cl), NULL, 0, NULL) == NO_ERROR,
	      "SET_COLOR_REGISTERS");
	fill(0, 0, 800, 600, 3);
	fill(50, 50, 100, 100, 1);
	sync();
	for (y = 200; y < 300; y++)
		for (x = 200; x < 300; x++)
			put(x, y, 2);
	out("EXPECT 10 10 40 80 120\n");
	out("EXPECT 60 60 255 0 0\n");
	out("EXPECT 250 250 0 255 0\n");
	shot("nt-800x600-8_72");
}

static void test_16(void)
{
	/* 5-6-5, or 5-5-5 where the chip has only that (Riva 128) */
	int rgb555 = find_mode(1280, 1024, 16, 75) < 0;

	check(set_mode(1280, 1024, rgb555 ? 15 : 16, 75), "set 1280x1024-16@75");
	fill(0, 0, 1280, 1024, 0x001f);
	fill(600, 500, 100, 100, rgb555 ? 0x7c00 : 0xf800);
	sync();
	out("EXPECT 10 10 0 0 255\n");
	out("EXPECT 650 550 255 0 0\n");
	shot("nt-1280x1024-16_75");
}

static void test_reset(void)
{
	check(ioctl(0, IOCTL_VIDEO_RESET_DEVICE, NULL, 0, NULL, 0, NULL) == NO_ERROR, "RESET_DEVICE");
	out("EXPECTSIZE 720 400\n");
	shot("nt-reset-text");
}

static int start(int level)
{
	DRIVER_ENTRY entry = load_sys();
	ULONG st;

	nt_level = level;
	nad = 0;
	if (!entry)
		return 0;
	out("== Windows NT level %u\n", (ULONG)level);
	st = entry(ntdrm_driver_object(), (PVOID)0x2222);
	out("DriverEntry: %x, %u adapter(s)\n", st, (ULONG)nad);
	return st == 0 && nad > 0;
}

void nteng_run(ULONG engine);

void bm_main(ULONG magic, void *mbi)
{
	(void)magic;
	gwos_bm_init(mbi);
	/* no interrupt handlers here, but the driver may enable interrupts (at
	 * PASSIVE_LEVEL, as on NT): every line of the two 8259s masked */
	__asm__ __volatile__("outb %%al, $0x21; outb %%al, $0xa1" : : "a"(0xff));
	find_gpu();
	out("GPU at %x:%x.%x\n", pci_bus, pci_dev, pci_fn);

	/* NT 4.0: legacy miniport, GPUWIN finds the adapter itself */
	check(start(40), "NT 4.0 start");
	if (nad) {
		test_modes();
		test_draw32();
		test_pointer();
		test_palette();
		test_16();
		test_reset();
	}
	/* NT 3.1: the smallest structure */
	check(start(31), "NT 3.1 start");
	if (nad) {
		check(get_modes(), "NT 3.1 mode list");
		check(set_mode(1024, 768, 8, 60), "NT 3.1 set 1024x768-8@60");
		/* as at shutdown: the next driver start finds VGA text, as after a boot */
		check(ioctl(0, IOCTL_VIDEO_RESET_DEVICE, NULL, 0, NULL, 0, NULL) == NO_ERROR, "NT 3.1 RESET_DEVICE");
	}
	/* Windows 2000/XP: Plug and Play */
	check(start(50), "Windows 2000/XP start");
	if (nad) {
		test_modes();
		test_draw32();
		/* GPUWIN.DLL on this miniport, as Windows XP's GDI calls it */
		nteng_run(0x30000);
		/* a process on \\.\GPUWIN0: what Mesa's winsys does */
		ntdrm_test();
	}
	out("RESULT pass=%u fail=%u\n", (ULONG)passed, (ULONG)failed);
	gwos_bm_exit(failed ? 1 : 0x10);
}

/* the compiler may call these for structure copies */
void *memset(void *d, int c, unsigned int n)
{
	UCHAR *p = d;

	while (n--)
		*p++ = (UCHAR)c;
	return d;
}

void *memcpy(void *d, const void *s, unsigned int n)
{
	UCHAR *p = d;
	const UCHAR *q = s;

	while (n--)
		*p++ = *q++;
	return d;
}
