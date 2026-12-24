/*
 * GPUWIN GWOS - Windows NT backend: GWDRM's control device.
 *
 * User-mode drivers (Mesa through GWDRMU) open \\.\GPUWIN<n> (one device
 * a GPUWIN adapter) and send GWDRM requests (src/COMMON/GWOS/GWDRMIO.H). Every
 * handle is a DRM file on the adapter's render node:
 *   IRP_MJ_CREATE          gwcore_drm_open
 *   IRP_MJ_DEVICE_CONTROL  ioctls and mappings; METHOD_NEITHER, so the
 *                          request and the pointers inside it are the
 *                          caller's (dispatch runs in the caller's thread:
 *                          GPUWIN.SYS is the top driver of its device)
 *   IRP_MJ_CLEANUP         the process's mappings go (its own context)
 *   IRP_MJ_CLOSE           gwcore_drm_close
 *
 * Not through the display driver: on NT 3.x GDI runs in CSRSS, where the
 * process's addresses do not exist.
 *
 * The video port owns the driver object's dispatch table; GPUWIN takes the
 * four entries over and hands every IRP that is not for one of its own
 * devices to the video port's routine.
 *
 * Mappings: the pages of a gwcore_drm_map go into the process through an
 * MDL (MmMapLockedPages on NT 3.1 to 4.0; MmMapLockedPagesSpecifyCache,
 * write-combined for video memory, on 2000 and later).
 *
 * Built twice, as GWNTSVC.C: GWNT_CLASSIC (NT 3.1 to 4.0) and GWNT_W2K.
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
#define NTDDI_WINVISTA NTDDI_VISTA
#endif
#include <ntddk.h>
#include "../GWOS.H"
#include "../GWDRMIO.H"
#include "../../CORE/GWCORE.H"
#include "../../SND/GWSND.H"
#include "GWOSNT.H"

#define GWDRMNT_MAX 8           /* adapters with a control device */
#define GWDRMNT_MAX_PAGES 65536 /* 256 MB a mapping */

/* NT 3.1 has IoCompleteRequest only; 2000 and later (and x64) the fastcall one */
#ifdef GWNT_CLASSIC
VOID NTAPI gwnt_io_complete(PIRP irp, CCHAR boost) __asm__("_IoCompleteRequest@8");
#define GWNT_COMPLETE(irp) gwnt_io_complete((irp), IO_NO_INCREMENT)
#else
#define GWNT_COMPLETE(irp) IofCompleteRequest((irp), IO_NO_INCREMENT)
#endif

struct gwdrmnt_umap {
	struct gwdrmnt_umap *next;
	PVOID va;
	PMDL mdl;
	struct gwdrm_map *map;
};

struct gwdrmnt_file {
	struct gwdrm_file *f;
	struct gwdrmnt_umap *maps;
	int adapter;
	int snd;                        /* it has the monitor's sound open */
};

static PDRIVER_OBJECT gwdrmnt_drv;
static PDEVICE_OBJECT gwdrmnt_dev[GWDRMNT_MAX];
static PDRIVER_DISPATCH gwdrmnt_vp[IRP_MJ_MAXIMUM_FUNCTION + 1];
static unsigned long long *gwdrmnt_phys;        /* gwcore_drm_map's page list (gwdrmnt_mapping held) */
static KEVENT gwdrmnt_mapping;                  /* one mapping at a time: it may wait for the GPU */

static int gwdrmnt_adapter(PDEVICE_OBJECT d)
{
	int i;

	for (i = 0; i < GWDRMNT_MAX; i++)
		if (d && gwdrmnt_dev[i] == d)
			return i;
	return -1;
}

static NTSTATUS gwdrmnt_done(PIRP irp, NTSTATUS st, ULONG_PTR info)
{
	irp->IoStatus.Status = st;
	irp->IoStatus.Information = info;
	GWNT_COMPLETE(irp);
	return st;
}

/* the pages into the calling process */
static PVOID gwdrmnt_map_user(const unsigned long long *phys, ULONG n, unsigned int flags, PMDL *out)
{
	PMDL mdl = IoAllocateMdl((PVOID)(ULONG_PTR)0x10000, n << PAGE_SHIFT, FALSE, FALSE, NULL);
	PPFN_NUMBER pfn;
	PVOID va;
	ULONG i;

	*out = NULL;
	if (!mdl)
		return NULL;
	pfn = MmGetMdlPfnArray(mdl);
	for (i = 0; i < n; i++)
		pfn[i] = (PFN_NUMBER)(phys[i] >> PAGE_SHIFT);
	mdl->MdlFlags |= MDL_PAGES_LOCKED | ((flags & GW_DRM_MAP_IO) ? MDL_IO_SPACE : 0);
#ifdef GWNT_CLASSIC
	va = MmMapLockedPages(mdl, UserMode);
#else
	va = MmMapLockedPagesSpecifyCache(mdl, UserMode, (flags & GW_DRM_MAP_IO) ? MmWriteCombined :
					  (flags & GW_DRM_MAP_MIXED) ? MmNonCached : MmCached, NULL, FALSE,
					  NormalPagePriority);
#endif
	if (!va) {
		IoFreeMdl(mdl);
		return NULL;
	}
	*out = mdl;
	return va;
}

/* GWOS: pages anywhere in RAM, in a row in system space (LKPI's vmap of a buffer
 * object's pages); an MDL that describes them, mapped for the kernel */
struct gwnt_pagemap {
	struct gwnt_pagemap *next;
	void *va;
	PMDL mdl;
};
static struct gwnt_pagemap *gwnt_pagemaps;

void *gwos_map_pages(const gw_u64 *phys, unsigned n, int cached)
{
	PMDL mdl;
	PPFN_NUMBER pfn;
	PVOID va;
	unsigned i;
	struct gwnt_pagemap *m;

	if (!n)
		return NULL;
	m = ExAllocatePool(NonPagedPool, sizeof(*m));
	if (!m)
		return NULL;
	mdl = IoAllocateMdl((PVOID)(ULONG_PTR)0x10000, n << PAGE_SHIFT, FALSE, FALSE, NULL);
	if (!mdl) {
		ExFreePool(m);
		return NULL;
	}
	pfn = MmGetMdlPfnArray(mdl);
	for (i = 0; i < n; i++)
		pfn[i] = (PFN_NUMBER)(phys[i] >> PAGE_SHIFT);
	mdl->MdlFlags |= MDL_PAGES_LOCKED;
#ifdef GWNT_CLASSIC
	(void)cached;
	va = MmMapLockedPages(mdl, KernelMode);
#else
	va = MmMapLockedPagesSpecifyCache(mdl, KernelMode, cached ? MmCached : MmWriteCombined, NULL, FALSE,
					  NormalPagePriority);
#endif
	if (!va) {
		IoFreeMdl(mdl);
		ExFreePool(m);
		return NULL;
	}
	m->va = va;
	m->mdl = mdl;
	m->next = gwnt_pagemaps;
	gwnt_pagemaps = m;
	return va;
}

void gwos_unmap_pages(void *virt, unsigned n)
{
	struct gwnt_pagemap **p;

	(void)n;
	for (p = &gwnt_pagemaps; *p; p = &(*p)->next)
		if ((*p)->va == virt) {
			struct gwnt_pagemap *m = *p;

			*p = m->next;
			MmUnmapLockedPages(virt, m->mdl);
			IoFreeMdl(m->mdl);
			ExFreePool(m);
			return;
		}
}

/* the miniport's system-memory frame buffer into CSRSS (NT 3.x display drivers) */
void *gwnt_map_user(void *kva, unsigned long len, void **mdl)
{
	ULONG n = (ULONG)((len + PAGE_SIZE - 1) >> PAGE_SHIFT), i;
	unsigned long long *phys = ExAllocatePool(NonPagedPool, n * sizeof(*phys));
	PVOID va;

	*mdl = NULL;
	if (!phys)
		return NULL;
	for (i = 0; i < n; i++)
		phys[i] = (unsigned long long)MmGetPhysicalAddress((PUCHAR)kva + (i << PAGE_SHIFT)).QuadPart;
	va = gwdrmnt_map_user(phys, n, 0, (PMDL *)mdl);
	ExFreePool(phys);
	return va;
}

void gwnt_unmap_user(void *va, void *mdl)
{
	if (!mdl)
		return;
	MmUnmapLockedPages(va, (PMDL)mdl);
	IoFreeMdl((PMDL)mdl);
}

static void gwdrmnt_unmap_one(struct gwdrmnt_file *fp, struct gwdrmnt_umap *u)
{
	struct gwdrmnt_umap **pp;

	for (pp = &fp->maps; *pp; pp = &(*pp)->next)
		if (*pp == u) {
			*pp = u->next;
			break;
		}
	MmUnmapLockedPages(u->va, u->mdl);
	IoFreeMdl(u->mdl);
	gwcore_drm_unmap(fp->f, u->map);
	ExFreePool(u);
}

static void gwdrmnt_snd_end(struct gwdrmnt_file *fp)
{
	GWSND_REQ r = { GWSND_MAGIC, GWSND_CLOSE };

	if (fp && fp->snd)
		gwsnd_request(fp->adapter, &r, sizeof(r));
	if (fp)
		fp->snd = 0;
}

static NTSTATUS gwdrmnt_control(struct gwdrmnt_file *fp, PIO_STACK_LOCATION s)
{
	ULONG code = s->Parameters.DeviceIoControl.IoControlCode;
	ULONG len = s->Parameters.DeviceIoControl.InputBufferLength;
	PVOID in = s->Parameters.DeviceIoControl.Type3InputBuffer;

	if (!in)
		return STATUS_INVALID_PARAMETER;
	if (code == IOCTL_GWDRM_IOCTL && len >= sizeof(struct gwdrm_req_ioctl)) {
		struct gwdrm_req_ioctl *r = in;

		r->result = gwcore_drm_ioctl(fp->f, r->cmd, (void *)(ULONG_PTR)r->arg);
		return STATUS_SUCCESS;
	}
	if (code == IOCTL_GWDRM_MAP && len >= sizeof(struct gwdrm_req_map)) {
		struct gwdrm_req_map *r = in;
		struct gwdrmnt_umap *u;
		unsigned long long n = (r->size + PAGE_SIZE - 1) >> PAGE_SHIFT;
		unsigned int flags = 0;

		r->addr = 0;
		if (!n || n > GWDRMNT_MAX_PAGES) {
			r->result = -22;        /* EINVAL */
			return STATUS_SUCCESS;
		}
		if (!gwdrmnt_phys)
			gwdrmnt_phys = ExAllocatePool(NonPagedPool, GWDRMNT_MAX_PAGES * sizeof(gwdrmnt_phys[0]));
		u = ExAllocatePool(NonPagedPool, sizeof(*u));
		if (!gwdrmnt_phys || !u) {
			if (u)
				ExFreePool(u);
			r->result = -12;        /* ENOMEM */
			return STATUS_SUCCESS;
		}
		r->result = gwcore_drm_map(fp->f, r->offset, (gw_size)r->size, &u->map, gwdrmnt_phys,
					   GWDRMNT_MAX_PAGES, &flags);
		if (r->result) {
			ExFreePool(u);
			return STATUS_SUCCESS;
		}
		u->va = gwdrmnt_map_user(gwdrmnt_phys, (ULONG)n, flags, &u->mdl);
		if (!u->va) {
			gwcore_drm_unmap(fp->f, u->map);
			ExFreePool(u);
			r->result = -12;
			return STATUS_SUCCESS;
		}
		u->next = fp->maps;
		fp->maps = u;
		r->addr = (ULONG_PTR)u->va;
		return STATUS_SUCCESS;
	}
	if (code == IOCTL_GWDRM_UNMAP && len >= sizeof(struct gwdrm_req_unmap)) {
		struct gwdrm_req_unmap *r = in;
		struct gwdrmnt_umap *u;

		for (u = fp->maps; u && (ULONG_PTR)u->va != r->addr; u = u->next)
			;
		r->result = u ? 0 : -22;
		if (u)
			gwdrmnt_unmap_one(fp, u);
		return STATUS_SUCCESS;
	}
	if (code == IOCTL_GWDRM_SND && len >= sizeof(GWSND_REQ)) {
		GWSND_REQ *r = in;
		int op = r->op;

		/* one program at a time; what it opened ends with it */
		if (op != GWSND_QUERY && op != GWSND_OPEN && !fp->snd) {
			r->result = GWSND_E_PARAM;
			return STATUS_SUCCESS;
		}
		gwsnd_request(fp->adapter, r, len);
		if (r->result == GWSND_OK && op == GWSND_OPEN)
			fp->snd = 1;
		if (op == GWSND_CLOSE)
			fp->snd = 0;
		return STATUS_SUCCESS;
	}
	if (code == IOCTL_GWDRM_INFO && len >= sizeof(struct gwdrm_req_info)) {
		struct gwdrm_req_info *r = in;
		static struct gwcore_info gi;   /* large (EDID): not on the stack; core lock held */
		unsigned int i;

		gi.size = sizeof(gi);
		r->result = gwcore_info(fp->adapter, &gi);
		r->adapter = (unsigned int)fp->adapter;
		r->vendor = gi.vendor;
		r->device = gi.device;
		r->subvendor = gi.subvendor;
		r->subdevice = gi.subdevice;
		r->revision = gi.revision;
		r->bus = gi.bus;
		r->dev = gi.slot;
		r->func = gi.func;
		for (i = 0; i < sizeof(r->driver) - 1 && gi.driver[i]; i++)
			r->driver[i] = gi.driver[i];
		r->driver[i] = 0;
		return STATUS_SUCCESS;
	}
	return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI gwdrmnt_dispatch(PDEVICE_OBJECT d, PIRP irp)
{
	PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(irp);
	int a = gwdrmnt_adapter(d);
	struct gwdrmnt_file *fp;
	NTSTATUS st = STATUS_SUCCESS;
	BOOLEAN mapping;

	if (a < 0) {
#ifdef GWNT_E9
		NTSTATUS r;

		gwnt_log_status("video IRP (major, ioctl)", s->MajorFunction,
				s->MajorFunction == IRP_MJ_DEVICE_CONTROL ? s->Parameters.DeviceIoControl.IoControlCode : 0);
		r = gwdrmnt_vp[s->MajorFunction](d, irp);
		gwnt_log_status("video IRP done (major, status)", s->MajorFunction, (ULONG)r);
		return r;
#else
		return gwdrmnt_vp[s->MajorFunction](d, irp);
#endif
	}
	fp = s->FileObject ? s->FileObject->FsContext : NULL;
	mapping = s->MajorFunction == IRP_MJ_DEVICE_CONTROL &&
		  s->Parameters.DeviceIoControl.IoControlCode == IOCTL_GWDRM_MAP;
	if (mapping)                    /* before the core's lock, which a wait gives away */
		KeWaitForSingleObject(&gwdrmnt_mapping, Executive, KernelMode, FALSE, NULL);
	gwnt_lock_ioctl();
	switch (s->MajorFunction) {
	case IRP_MJ_CREATE:
		fp = ExAllocatePool(NonPagedPool, sizeof(*fp));
		if (!fp) {
			st = STATUS_INSUFFICIENT_RESOURCES;
			break;
		}
		fp->maps = NULL;
		fp->adapter = a;
		fp->snd = 0;
		if (gwcore_drm_open(a, &fp->f)) {
			ExFreePool(fp);
			st = STATUS_NO_SUCH_DEVICE;
			break;
		}
		s->FileObject->FsContext = fp;
		break;
	case IRP_MJ_CLEANUP:
		gwdrmnt_snd_end(fp);
		while (fp && fp->maps)
			gwdrmnt_unmap_one(fp, fp->maps);
		break;
	case IRP_MJ_CLOSE:
		if (fp) {
			while (fp->maps)        /* not unmapped in the process: only the DRM side */
				gwdrmnt_unmap_one(fp, fp->maps);
			gwcore_drm_close(fp->f);
			ExFreePool(fp);
			s->FileObject->FsContext = NULL;
		}
		break;
	case IRP_MJ_DEVICE_CONTROL:
		st = fp ? gwdrmnt_control(fp, s) : STATUS_INVALID_HANDLE;
		break;
	default:
		st = STATUS_INVALID_DEVICE_REQUEST;
	}
	gwnt_unlock();
	if (mapping)
		KeSetEvent(&gwdrmnt_mapping, 0, FALSE);
	return gwdrmnt_done(irp, st, 0);
}

static void gwdrmnt_hook(void)
{
	static const UCHAR mj[] = { IRP_MJ_CREATE, IRP_MJ_CLEANUP, IRP_MJ_CLOSE, IRP_MJ_DEVICE_CONTROL };
	unsigned int i;

	for (i = 0; i < sizeof(mj); i++)
		if (gwdrmnt_drv->MajorFunction[mj[i]] != gwdrmnt_dispatch) {
			gwdrmnt_vp[mj[i]] = gwdrmnt_drv->MajorFunction[mj[i]];
			gwdrmnt_drv->MajorFunction[mj[i]] = gwdrmnt_dispatch;
		}
}

void gwnt_drm_init(void *driver_object)
{
	gwdrmnt_drv = driver_object;
	KeInitializeEvent(&gwdrmnt_mapping, SynchronizationEvent, TRUE);
}

/* after VideoPortInitialize (it fills the dispatch table) */
void gwnt_drm_hook(void)
{
	int i;

	for (i = 0; i < GWDRMNT_MAX; i++)
		if (gwdrmnt_dev[i]) {
			gwdrmnt_hook();
			break;
		}
}

static void gwdrmnt_name(WCHAR *w, const char *prefix, int a)
{
	while (*prefix)
		*w++ = (WCHAR)*prefix++;
	*w++ = (WCHAR)('0' + a);
	*w = 0;
}

static void gwdrmnt_ustr(UNICODE_STRING *u, WCHAR *w)
{
	USHORT n = 0;

	while (w[n])
		n++;
	u->Buffer = w;
	u->Length = (USHORT)(n * sizeof(WCHAR));
	u->MaximumLength = (USHORT)((n + 1) * sizeof(WCHAR));
}

/* once the adapter runs (HwFindAdapter): \Device\Gpuwin<n>, \DosDevices\GPUWIN<n> */
void gwnt_drm_add(int adapter)
{
	WCHAR dn[24], ln[24];
	UNICODE_STRING du, lu;
	PDEVICE_OBJECT d;
	NTSTATUS st = 0;
	int n;

	if (!gwdrmnt_drv || adapter < 0 || adapter >= GWDRMNT_MAX || gwdrmnt_dev[adapter])
		return;
	/* the first free number: the vendor drivers (GWAMD, GWINTEL, GWNV,
	 * GWVIRT) each number their adapters from 0, and GWDRMU tries them all */
	for (n = 0; n < 10; n++) {
		gwdrmnt_name(dn, "\\Device\\Gpuwin", n);
		gwdrmnt_name(ln, "\\DosDevices\\GPUWIN", n);
		gwdrmnt_ustr(&du, dn);
		gwdrmnt_ustr(&lu, ln);
		st = IoCreateDevice(gwdrmnt_drv, 0, &du, FILE_DEVICE_UNKNOWN, 0, FALSE, &d);
		if (st != (NTSTATUS)0xC0000035L)	/* STATUS_OBJECT_NAME_COLLISION */
			break;
	}
	if (!NT_SUCCESS(st)) {
		gwnt_log_status("GWDRM IoCreateDevice", (unsigned long)st, (unsigned long)adapter);
		return;
	}
	st = IoCreateSymbolicLink(&lu, &du);
	if (!NT_SUCCESS(st))
		gwnt_log_status("GWDRM IoCreateSymbolicLink", (unsigned long)st, (unsigned long)adapter);
	d->Flags &= ~DO_DEVICE_INITIALIZING;
	gwdrmnt_dev[adapter] = d;
	gwdrmnt_hook();
}

#if defined(GWNT_E9) && !defined(GWNT_CLASSIC)
/* test builds: a bug check is reported on QEMU's debug console (Windows
 * restarts before its blue screen can be seen when GPUWIN drives the
 * display); the code and parameters come from the kernel's KiBugCheckData
 * where it can be found (2000 and later) */
static KBUGCHECK_CALLBACK_RECORD gwnt_bcrec;
static inline void gwnt_outb(UCHAR v, USHORT p) { __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"(p)); }
static ULONG_PTR *gwnt_bcdata;

static void gwnt_e9_hex(ULONG_PTR v)
{
	int i;

	gwnt_outb(' ', 0xe9);
	for (i = sizeof(v) * 2 - 1; i >= 0; i--)
		gwnt_outb("0123456789abcdef"[(v >> (i * 4)) & 15], 0xe9);
}

static VOID NTAPI gwnt_bugcheck_cb(PVOID buf, ULONG len)
{
	const char *t = "\nGPUWIN: BUG CHECK";
	int i;

	(void)buf; (void)len;
	while (*t)
		gwnt_outb(*t++, 0xe9);
	if (gwnt_bcdata)
		for (i = 0; i < 5; i++)
			gwnt_e9_hex(gwnt_bcdata[i]);
	gwnt_outb('\n', 0xe9);
	/* the stack, for return addresses (8 values a line) */
	{
		ULONG_PTR *sp = (ULONG_PTR *)&t;

		for (i = 0; i < 768; i++) {
			if ((((ULONG_PTR)(sp + i)) & (PAGE_SIZE - 1)) == 0 && !MmIsAddressValid(sp + i))
				break;
			gwnt_e9_hex(sp[i]);
			if ((i & 7) == 7)
				gwnt_outb('\n', 0xe9);
		}
		gwnt_outb('\n', 0xe9);
	}
}

void gwnt_bugcheck_init(void)
{
	UNICODE_STRING u;

	RtlInitUnicodeString(&u, L"KiBugCheckData");
	gwnt_bcdata = MmGetSystemRoutineAddress(&u);
	gwnt_bcrec.State = BufferEmpty;
	KeRegisterBugCheckCallback(&gwnt_bcrec, gwnt_bugcheck_cb, NULL, 0, (PUCHAR)"GPUWIN");
}
#else
void gwnt_bugcheck_init(void) { }
#endif

