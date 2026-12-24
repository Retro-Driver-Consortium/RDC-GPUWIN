/*
 * GPUWIN NT video port test bench: GWDRM's control device (GWDRMNT.C).
 *
 * The kernel functions the control device uses (devices, symbolic links,
 * IRP completion, MDLs), and a process's use of \\.\GPUWIN0: IRPs sent to
 * the driver object's dispatch table as the I/O manager sends them, with
 * test/common/DRMTEST.H's requests (what Mesa's winsys does).
 *
 * The bench has flat memory: a mapping's address is its first page.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <stdarg.h>
#include "../../src/COMMON/GWOS/GWDRMIO.H"
#include <drm/drm.h>
#include <drm/amdgpu_drm.h>
#include "../common/DRMTEST.H"

#define K_STDCALL __attribute__((stdcall))
#define K_FASTCALL __attribute__((fastcall))

void ntvp_out(const char *f, ...);
void ntvp_check(int ok, const char *what);
void *ntvp_alloc(ULONG n);

static DRIVER_OBJECT k_drv;
static PDEVICE_OBJECT k_devs[8];
static int k_ndev, k_links, k_completed;

void *ntdrm_driver_object(void)
{
	RtlZeroMemory(&k_drv, sizeof(k_drv));
	k_ndev = 0;
	k_links = 0;
	return &k_drv;
}

static K_STDCALL NTSTATUS k_IoCreateDevice(PDRIVER_OBJECT drv, ULONG ext, PUNICODE_STRING name, ULONG type,
					 ULONG chars, BOOLEAN excl, PDEVICE_OBJECT *out)
{
	PDEVICE_OBJECT d = ntvp_alloc(sizeof(*d) + ext);

	(void)name;
	(void)chars;
	(void)excl;
	if (!d || k_ndev >= 8)
		return STATUS_INSUFFICIENT_RESOURCES;
	RtlZeroMemory(d, sizeof(*d) + ext);
	d->DriverObject = drv;
	d->DeviceType = type;
	d->Flags = DO_DEVICE_INITIALIZING;
	k_devs[k_ndev++] = d;
	*out = d;
	return STATUS_SUCCESS;
}

static K_STDCALL NTSTATUS k_IoCreateSymbolicLink(PUNICODE_STRING l, PUNICODE_STRING d)
{
	(void)l;
	(void)d;
	k_links++;
	return STATUS_SUCCESS;
}

static K_STDCALL VOID k_IoCompleteRequest(PIRP irp, CCHAR boost)
{
	(void)irp;
	(void)boost;
	k_completed++;
}

static K_FASTCALL VOID k_IofCompleteRequest(PIRP irp, CCHAR boost)
{
	(void)irp;
	(void)boost;
	k_completed++;
}

static K_STDCALL PMDL k_IoAllocateMdl(PVOID va, ULONG len, BOOLEAN sec, BOOLEAN quota, PIRP irp)
{
	ULONG pages = ((((ULONG_PTR)va & 0xfff) + len + 0xfff) >> 12);
	PMDL m = ntvp_alloc(sizeof(MDL) + pages * sizeof(PFN_NUMBER));

	(void)sec;
	(void)quota;
	(void)irp;
	if (!m)
		return NULL;
	RtlZeroMemory(m, sizeof(MDL));
	m->Size = (CSHORT)(sizeof(MDL) + pages * sizeof(PFN_NUMBER));
	m->StartVa = (PVOID)((ULONG_PTR)va & ~0xfffUL);
	m->ByteOffset = (ULONG)(ULONG_PTR)va & 0xfff;
	m->ByteCount = len;
	return m;
}

static K_STDCALL VOID k_IoFreeMdl(PMDL m) { (void)m; }

static PVOID k_map(PMDL m)
{
	if (!(m->MdlFlags & MDL_PAGES_LOCKED))
		return NULL;
	return (PVOID)(ULONG_PTR)(MmGetMdlPfnArray(m)[0] << 12);
}

static K_STDCALL PVOID k_MmMapLockedPages(PMDL m, KPROCESSOR_MODE mode)
{
	(void)mode;
	return k_map(m);
}

static K_STDCALL PVOID k_MmMapLockedPagesSpecifyCache(PMDL m, KPROCESSOR_MODE mode, MEMORY_CACHING_TYPE c, PVOID base,
						    ULONG bugcheck, ULONG prio)
{
	(void)mode;
	(void)c;
	(void)base;
	(void)bugcheck;
	(void)prio;
	return k_map(m);
}

static K_STDCALL VOID k_MmUnmapLockedPages(PVOID va, PMDL m)
{
	(void)va;
	(void)m;
}

void *ntdrm_import(const char *name)
{
	static const struct { const char *n; void *f; } t[] = {
		{ "IoCreateDevice", k_IoCreateDevice },
		{ "IoCreateSymbolicLink", k_IoCreateSymbolicLink },
		{ "IoCompleteRequest", k_IoCompleteRequest },
		{ "IofCompleteRequest", k_IofCompleteRequest },
		{ "IoAllocateMdl", k_IoAllocateMdl },
		{ "IoFreeMdl", k_IoFreeMdl },
		{ "MmMapLockedPages", k_MmMapLockedPages },
		{ "MmMapLockedPagesSpecifyCache", k_MmMapLockedPagesSpecifyCache },
		{ "MmUnmapLockedPages", k_MmUnmapLockedPages },
	};
	unsigned int i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (drmtest_streq(t[i].n, name))
			return t[i].f;
	return NULL;
}

/* ---- a process using \\.\GPUWIN0 ---- */

struct ntdrm_proc {
	PDEVICE_OBJECT dev;
	FILE_OBJECT file;
	IRP irp;
	IO_STACK_LOCATION stack[2];
};

static NTSTATUS ntdrm_send(struct ntdrm_proc *p, UCHAR mj, ULONG code, PVOID in, ULONG len)
{
	PIO_STACK_LOCATION s = &p->stack[0];
	int before = k_completed;
	NTSTATUS st;

	RtlZeroMemory(&p->irp, sizeof(p->irp));
	RtlZeroMemory(p->stack, sizeof(p->stack));
	p->irp.Type = IO_TYPE_IRP;
	p->irp.StackCount = 1;
	p->irp.CurrentLocation = 1;
	p->irp.Tail.Overlay.CurrentStackLocation = s;
	p->irp.RequestorMode = UserMode;
	s->MajorFunction = mj;
	s->FileObject = &p->file;
	s->DeviceObject = p->dev;
	s->Parameters.DeviceIoControl.IoControlCode = code;
	s->Parameters.DeviceIoControl.InputBufferLength = len;
	s->Parameters.DeviceIoControl.Type3InputBuffer = in;
	st = k_drv.MajorFunction[mj](p->dev, &p->irp);
	if (k_completed != before + 1)
		ntvp_out("GWDRM: IRP %u not completed once\n", (ULONG)mj);
	return st;
}

static int ntdrm_ioctl(void *ctx, unsigned int cmd, void *arg)
{
	struct gwdrm_req_ioctl r;

	RtlZeroMemory(&r, sizeof(r));
	r.cmd = cmd;
	r.arg = (ULONG_PTR)arg;
	if (!NT_SUCCESS(ntdrm_send(ctx, IRP_MJ_DEVICE_CONTROL, IOCTL_GWDRM_IOCTL, &r, sizeof(r))))
		return -5;      /* EIO */
	return r.result;
}

static void *ntdrm_map(void *ctx, unsigned long long offset, unsigned long long size)
{
	struct gwdrm_req_map r;

	RtlZeroMemory(&r, sizeof(r));
	r.offset = offset;
	r.size = size;
	if (!NT_SUCCESS(ntdrm_send(ctx, IRP_MJ_DEVICE_CONTROL, IOCTL_GWDRM_MAP, &r, sizeof(r))) || r.result)
		return NULL;
	return (void *)(ULONG_PTR)r.addr;
}

void ntvp_vout(const char *f, va_list ap);

static void ntdrm_print(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	ntvp_vout(fmt, ap);
	va_end(ap);
}

void ntdrm_test(void)
{
	static struct ntdrm_proc p;
	struct drmtest_ops o;
	NTSTATUS st;

	if (!k_ndev) {
		ntvp_out("GWDRM: no control device\n");
		ntvp_check(0, "GWDRM control device created");
		return;
	}
	ntvp_check(k_links == k_ndev && !(k_devs[0]->Flags & DO_DEVICE_INITIALIZING), "GWDRM \\\\.\\GPUWIN0 ready");
	ntvp_check(k_drv.MajorFunction[IRP_MJ_DEVICE_CONTROL] != NULL, "GWDRM dispatch in place");
	RtlZeroMemory(&p, sizeof(p));
	p.dev = k_devs[0];
	st = ntdrm_send(&p, IRP_MJ_CREATE, 0, NULL, 0);
	if (st == STATUS_NO_SUCH_DEVICE) {
		ntvp_out("GWDRM: not a DRM adapter\n");
		return;
	}
	ntvp_check(NT_SUCCESS(st) && p.file.FsContext, "GWDRM open \\\\.\\GPUWIN0");
	if (!NT_SUCCESS(st))
		return;
	o.ctx = &p;
	o.ioctl = ntdrm_ioctl;
	o.map = ntdrm_map;
	o.check = ntvp_check;
	o.print = ntdrm_print;
	drmtest_run(&o);
	st = ntdrm_send(&p, IRP_MJ_CLEANUP, 0, NULL, 0);
	st |= ntdrm_send(&p, IRP_MJ_CLOSE, 0, NULL, 0);
	ntvp_check(NT_SUCCESS(st) && !p.file.FsContext, "GWDRM close");
}
