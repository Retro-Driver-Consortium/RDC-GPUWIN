/*
 * AMDGPUTST.EXE - libdrm_amdgpu on Windows through GWLIBDRM: the calls
 * radeonsi's winsys makes (device, GPU info, buffers, GPU addresses, a
 * context, a command submission on SDMA and its fence), on every amdgpu
 * adapter. Output to the console, the debugger and C:\AMDGPUTST.LOG; as
 * AMDGPOFF.EXE it powers the machine off when done (unattended runs).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "gwposix.h"
#include "xf86drm.h"
#include "amdgpu.h"
#include "amdgpu_drm.h"

static FILE *logf;
static int passed, failed;

static void print(const char *f, ...)
{
	char b[512];
	va_list ap;

	va_start(ap, f);
	vsnprintf(b, sizeof(b), f, ap);
	va_end(ap);
	fputs(b, stdout);
	if (logf) {
		fputs(b, logf);
		fflush(logf);
	}
	OutputDebugStringA(b);
}

static void check(int ok, const char *what)
{
	ok ? passed++ : failed++;
	print("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static void test(int fd)
{
	uint32_t maj, min, *d, *ib;
	amdgpu_device_handle dev;
	struct amdgpu_gpu_info gi;
	struct amdgpu_bo_alloc_request req;
	amdgpu_bo_handle bo[2];
	amdgpu_va_handle vah[2];
	uint64_t va[2];
	amdgpu_context_handle ctx;
	amdgpu_bo_list_handle list;
	struct amdgpu_cs_ib_info ibi;
	struct amdgpu_cs_request cs;
	struct amdgpu_cs_fence fence;
	uint32_t expired = 0;
	const char *name;
	int r, i;

	r = amdgpu_device_initialize(fd, &maj, &min, &dev);
	print("amdgpu_device_initialize: %d (DRM %u.%u)\n", r, maj, min);
	check(r == 0, "libdrm_amdgpu device");
	if (r)
		return;
	name = amdgpu_get_marketing_name(dev);
	r = amdgpu_query_gpu_info(dev, &gi);
	print("GPU: %s, family %u, chip %x rev %x, %u CUs\n", name ? name : "(no name)",
	      gi.family_id, gi.asic_id, gi.chip_rev, gi.cu_active_number);
	check(r == 0 && gi.asic_id, "amdgpu_query_gpu_info");
	for (i = 0; i < 2; i++) {
		memset(&req, 0, sizeof(req));
		req.alloc_size = 65536;
		req.phys_alignment = 4096;
		req.preferred_heap = AMDGPU_GEM_DOMAIN_GTT;
		req.flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
		r = amdgpu_bo_alloc(dev, &req, &bo[i]);
		r = r ? r : amdgpu_va_range_alloc(dev, amdgpu_gpu_va_range_general, 65536, 4096, 0, &va[i], &vah[i], 0);
		r = r ? r : amdgpu_bo_va_op(bo[i], 0, 65536, va[i], 0, AMDGPU_VA_OP_MAP);
		check(r == 0, i ? "IB buffer and GPU address" : "data buffer and GPU address");
		if (r)
			return;
	}
	r = amdgpu_bo_cpu_map(bo[0], (void **)&d);
	r = r ? r : amdgpu_bo_cpu_map(bo[1], (void **)&ib);
	check(r == 0, "amdgpu_bo_cpu_map");
	if (r)
		return;
	for (i = 0; i < 128; i++)
		d[i] = 0x11111111u * (i & 7);
	ib[0] = 2;                              /* SDMA_OP_WRITE, linear */
	ib[1] = (uint32_t)(va[0] + 0x100);
	ib[2] = (uint32_t)((va[0] + 0x100) >> 32);
	ib[3] = 1;
	ib[4] = 0x600dcafe;
	ib[5] = ib[6] = ib[7] = 0;
	r = amdgpu_cs_ctx_create(dev, &ctx);
	check(r == 0, "amdgpu_cs_ctx_create");
	r = amdgpu_bo_list_create(dev, 2, bo, NULL, &list);
	check(r == 0, "amdgpu_bo_list_create");
	memset(&ibi, 0, sizeof(ibi));
	ibi.ib_mc_address = va[1];
	ibi.size = 8;
	memset(&cs, 0, sizeof(cs));
	cs.ip_type = AMDGPU_HW_IP_DMA;
	cs.resources = list;
	cs.number_of_ibs = 1;
	cs.ibs = &ibi;
	r = amdgpu_cs_submit(ctx, 0, &cs, 1);
	print("amdgpu_cs_submit: %d, sequence %u\n", r, (unsigned)cs.seq_no);
	check(r == 0, "amdgpu_cs_submit (SDMA)");
	memset(&fence, 0, sizeof(fence));
	fence.context = ctx;
	fence.ip_type = AMDGPU_HW_IP_DMA;
	fence.fence = cs.seq_no;
	r = amdgpu_cs_query_fence_status(&fence, AMDGPU_TIMEOUT_INFINITE, 0, &expired);
	print("fence: %d, signalled %u, data %08x %08x\n", r, expired, d[0x40], d[0x41]);
	check(r == 0 && expired, "amdgpu_cs_query_fence_status");
	check(d[0x40] == 0x600dcafe && d[0x41] == 0x11111111u, "the GPU wrote the buffer");
	amdgpu_bo_list_destroy(list);
	amdgpu_cs_ctx_free(ctx);
	for (i = 0; i < 2; i++) {
		amdgpu_bo_cpu_unmap(bo[i]);
		amdgpu_bo_va_op(bo[i], 0, 65536, va[i], 0, AMDGPU_VA_OP_UNMAP);
		amdgpu_va_range_free(vah[i]);
		amdgpu_bo_free(bo[i]);
	}
	check(amdgpu_device_deinitialize(dev) == 0, "amdgpu_device_deinitialize");
}

static void poweroff(void)
{
	HANDLE tok;
	TOKEN_PRIVILEGES tp;

	if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
		LookupPrivilegeValueA(NULL, "SeShutdownPrivilege", &tp.Privileges[0].Luid);
		tp.PrivilegeCount = 1;
		tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
		AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
		CloseHandle(tok);
	}
	ExitWindowsEx(EWX_POWEROFF | EWX_FORCE, 0);
}

int main(void)
{
	drmDevicePtr devs[8];
	char me[MAX_PATH];
	int n, i, k = 0;

	logf = fopen("C:\\AMDGPUTST.LOG", "w");
	n = drmGetDevices2(0, devs, 8);
	print("AMDGPUTST: %d DRM device(s)\n", n);
	for (i = 0; i < n; i++) {
		drmVersionPtr v;
		int fd = open(devs[i]->nodes[DRM_NODE_RENDER], O_RDWR | O_CLOEXEC);

		print("== %s: PCI %02x:%02x.%x %04x:%04x\n", devs[i]->nodes[DRM_NODE_RENDER],
		      devs[i]->businfo.pci->bus, devs[i]->businfo.pci->dev, devs[i]->businfo.pci->func,
		      devs[i]->deviceinfo.pci->vendor_id, devs[i]->deviceinfo.pci->device_id);
		if (fd < 0)
			continue;
		v = drmGetVersion(fd);
		if (v && !strcmp(v->name, "amdgpu")) {
			k++;
			test(fd);
		} else {
			print("%s: not amdgpu\n", v ? v->name : "?");
		}
		drmFreeVersion(v);
		close(fd);
		drmFreeDevice(&devs[i]);
	}
	print("RESULT pass=%d fail=%d amdgpu=%d\n", passed, failed, k);
	if (logf)
		fclose(logf);
	GetModuleFileNameA(NULL, me, sizeof(me));
	if (k && strstr(me, "AMDGPOFF"))
		poweroff();
	return failed || !k;
}
