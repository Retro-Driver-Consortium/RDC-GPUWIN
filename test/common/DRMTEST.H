/*
 * GPUWIN test benches: what Mesa's winsys does through libdrm, over any
 * path to a DRM file (GWCORE in the bare-metal bench, GPUWIN.SYS's control
 * device in the NT bench, the user-mode library on Windows). Include after
 * <drm/drm.h> and, for amdgpu, <drm/amdgpu_drm.h>.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_DRMTEST_H
#define GPUWIN_DRMTEST_H

struct drmtest_ops {
	void *ctx;
	/* 0 or -errno */
	int (*ioctl)(void *ctx, unsigned int cmd, void *arg);
	/* the mapping's address (the bare-metal benches: its first page only) */
	void *(*map)(void *ctx, unsigned long long offset, unsigned long long size);
	void (*check)(int ok, const char *what);
	void (*print)(const char *fmt, ...);
};

static int drmtest_streq(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

static void drmtest_zero(void *p, unsigned long n)
{
	unsigned char *c = p;

	while (n--)
		*c++ = 0;
}

#ifdef AMDGPU_GEM_DOMAIN_GTT
/* a buffer in a domain and its mapping */
static void *drmtest_amdgpu_bo(const struct drmtest_ops *o, unsigned long long size, unsigned int domain,
			       unsigned int *handle)
{
	union drm_amdgpu_gem_create c;
	union drm_amdgpu_gem_mmap mm;
	void *p;
	int r;

	drmtest_zero(&c, sizeof(c));
	c.in.bo_size = size;
	c.in.alignment = 4096;
	c.in.domains = domain;
	c.in.domain_flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
	r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_GEM_CREATE, &c);
	if (r) {
		o->print("GWDRM: GEM_CREATE %d\n", r);
		return 0;
	}
	*handle = c.out.handle;
	drmtest_zero(&mm, sizeof(mm));
	mm.in.handle = *handle;
	r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_GEM_MMAP, &mm);
	if (r) {
		o->print("GWDRM: GEM_MMAP %d\n", r);
		return 0;
	}
	p = o->map(o->ctx, mm.out.addr_ptr, size);
	if (!p)
		o->print("GWDRM: map of %x failed\n", (unsigned int)mm.out.addr_ptr);
	return p;
}

static int drmtest_amdgpu_va(const struct drmtest_ops *o, unsigned int handle, unsigned long long va,
			     unsigned long long size)
{
	struct drm_amdgpu_gem_va v;

	drmtest_zero(&v, sizeof(v));
	v.handle = handle;
	v.operation = AMDGPU_VA_OP_MAP;
	v.flags = AMDGPU_VM_PAGE_READABLE | AMDGPU_VM_PAGE_WRITEABLE | AMDGPU_VM_PAGE_EXECUTABLE;
	v.va_address = va;
	v.map_size = size;
	return o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_GEM_VA, &v);
}

#define DRMTEST_DATA_VA 0x800000ULL
#define DRMTEST_IB_VA 0x900000ULL
#define DRMTEST_VRAM_VA 0xa00000ULL

/* device info, buffers in system and video memory with their mappings,
 * GPU addresses in the process's VM, a context, an SDMA write submitted
 * through the CS ioctl, its fence, and the GPU's write read back */
static void drmtest_amdgpu(const struct drmtest_ops *o)
{
	struct drm_amdgpu_info_device dev;
	struct drm_amdgpu_info info;
	union drm_amdgpu_ctx ctx;
	union drm_amdgpu_cs cs;
	union drm_amdgpu_wait_cs w;
	struct drm_amdgpu_cs_chunk chunks[2];
	struct drm_amdgpu_cs_chunk_ib ib;
	struct drm_amdgpu_bo_list_in bl;
	struct drm_amdgpu_bo_list_entry ents[2];
	unsigned long long chunk_ptrs[2];
	unsigned int dh = 0, ih = 0, vh = 0, *d, *p;
	void *v;
	int r, i;

	drmtest_zero(&dev, sizeof(dev));
	drmtest_zero(&info, sizeof(info));
	info.return_pointer = (unsigned long long)(unsigned long)&dev;
	info.return_size = sizeof(dev);
	info.query = AMDGPU_INFO_DEV_INFO;
	r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_INFO, &info);
	o->print("GWDRM: amdgpu device %x family %u, %u CUs\n", dev.device_id, dev.family, dev.cu_active_number);
	o->check(r == 0 && dev.device_id != 0, "GWDRM amdgpu INFO");

	d = drmtest_amdgpu_bo(o, 65536, AMDGPU_GEM_DOMAIN_GTT, &dh);
	o->check(d != 0, "GWDRM GTT buffer and its mapping");
	if (!d)
		return;
	for (i = 0; i < 128; i++)
		d[i] = 0x11111111u * (i & 7);
	p = drmtest_amdgpu_bo(o, 4096, AMDGPU_GEM_DOMAIN_GTT, &ih);
	o->check(p != 0, "GWDRM IB buffer");
	if (!p)
		return;
	v = drmtest_amdgpu_bo(o, 65536, AMDGPU_GEM_DOMAIN_VRAM, &vh);
	o->check(v != 0, "GWDRM VRAM buffer and its mapping");
	o->check(drmtest_amdgpu_va(o, dh, DRMTEST_DATA_VA, 65536) == 0 &&
		 drmtest_amdgpu_va(o, ih, DRMTEST_IB_VA, 4096) == 0, "GWDRM GPU virtual addresses");

	drmtest_zero(&ctx, sizeof(ctx));
	ctx.in.op = AMDGPU_CTX_OP_ALLOC_CTX;
	r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_CTX, &ctx);
	o->check(r == 0, "GWDRM context");

	/* SDMA: one dword at data + 0x100, as amdgpu's own IB test */
	p[0] = 2;                               /* SDMA_OP_WRITE, linear */
	p[1] = (unsigned int)(DRMTEST_DATA_VA + 0x100);
	p[2] = (unsigned int)((DRMTEST_DATA_VA + 0x100) >> 32);
	p[3] = 1;                               /* one dword */
	p[4] = 0xcafebabe;
	p[5] = p[6] = p[7] = 0;                 /* NOP */

	drmtest_zero(&ib, sizeof(ib));
	ib.va_start = DRMTEST_IB_VA;
	ib.ib_bytes = 32;
	ib.ip_type = AMDGPU_HW_IP_DMA;
	drmtest_zero(ents, sizeof(ents));
	ents[0].bo_handle = dh;
	ents[1].bo_handle = ih;
	drmtest_zero(&bl, sizeof(bl));
	bl.operation = ~0u;
	bl.bo_number = 2;
	bl.bo_info_size = sizeof(ents[0]);
	bl.bo_info_ptr = (unsigned long long)(unsigned long)ents;
	chunks[0].chunk_id = AMDGPU_CHUNK_ID_IB;
	chunks[0].length_dw = sizeof(ib) / 4;
	chunks[0].chunk_data = (unsigned long long)(unsigned long)&ib;
	chunks[1].chunk_id = AMDGPU_CHUNK_ID_BO_HANDLES;
	chunks[1].length_dw = sizeof(bl) / 4;
	chunks[1].chunk_data = (unsigned long long)(unsigned long)&bl;
	chunk_ptrs[0] = (unsigned long long)(unsigned long)&chunks[0];
	chunk_ptrs[1] = (unsigned long long)(unsigned long)&chunks[1];
	drmtest_zero(&cs, sizeof(cs));
	cs.in.ctx_id = ctx.out.alloc.ctx_id;
	cs.in.num_chunks = 2;
	cs.in.chunks = (unsigned long long)(unsigned long)chunk_ptrs;
	r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_CS, &cs);
	o->print("GWDRM: CS %d, sequence %u\n", r, (unsigned int)cs.out.handle);
	o->check(r == 0, "GWDRM command submission (SDMA)");
	drmtest_zero(&w, sizeof(w));
	w.in.handle = cs.out.handle;
	w.in.timeout = ~0ULL;
	w.in.ip_type = AMDGPU_HW_IP_DMA;
	w.in.ctx_id = ctx.out.alloc.ctx_id;
	r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_WAIT_CS, &w);
	o->print("GWDRM: wait %d status %u, data %x %x\n", r, (unsigned int)w.out.status, d[0x40], d[0x41]);
	o->check(r == 0 && w.out.status == 0, "GWDRM fence wait");
	o->check(d[0x40] == 0xcafebabe && d[0x41] == 0x11111111u, "GWDRM: the GPU wrote the buffer");

	/* the CPU's writes through the VRAM mapping, as the GPU sees them: an
	 * SDMA copy of 64 bytes from VRAM to data + 0x200 */
	if (!v || drmtest_amdgpu_va(o, vh, DRMTEST_VRAM_VA, 65536))
		return;
	for (i = 0; i < 16; i++)
		((volatile unsigned int *)v)[i] = 0x5a000000u + (unsigned int)i;
	o->print("GWDRM: VRAM through the CPU: %x\n", ((volatile unsigned int *)v)[0]);
	p[0] = 1;                               /* SDMA_OP_COPY, linear */
	p[1] = 64;                              /* bytes */
	p[2] = 0;
	p[3] = (unsigned int)DRMTEST_VRAM_VA;
	p[4] = (unsigned int)(DRMTEST_VRAM_VA >> 32);
	p[5] = (unsigned int)(DRMTEST_DATA_VA + 0x200);
	p[6] = (unsigned int)((DRMTEST_DATA_VA + 0x200) >> 32);
	p[7] = 0;                               /* NOP */
	ib.ib_bytes = 32;
	ents[1].bo_handle = ih;
	ents[0].bo_handle = dh;
	{
		struct drm_amdgpu_bo_list_entry e3[3];

		e3[0] = ents[0];
		e3[1] = ents[1];
		e3[2] = ents[1];
		e3[2].bo_handle = vh;
		bl.bo_number = 3;
		bl.bo_info_ptr = (unsigned long long)(unsigned long)e3;
		drmtest_zero(&cs, sizeof(cs));
		cs.in.ctx_id = ctx.out.alloc.ctx_id;
		cs.in.num_chunks = 2;
		cs.in.chunks = (unsigned long long)(unsigned long)chunk_ptrs;
		r = o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_CS, &cs);
	}
	o->print("GWDRM: VRAM copy submission %d\n", r);
	drmtest_zero(&w, sizeof(w));            /* in and out share the union */
	w.in.handle = cs.out.handle;
	w.in.timeout = ~0ULL;
	w.in.ip_type = AMDGPU_HW_IP_DMA;
	w.in.ctx_id = ctx.out.alloc.ctx_id;
	r |= o->ioctl(o->ctx, DRM_IOCTL_AMDGPU_WAIT_CS, &w);
	o->print("GWDRM: VRAM copy %d, data %x %x\n", r, d[0x80], d[0x8f]);
	o->check(r == 0 && d[0x80] == 0x5a000000u && d[0x8f] == 0x5a00000fu,
		 "GWDRM: CPU writes to VRAM reach the GPU");
}
#endif

/* the device's name and version, then the driver's own tests */
static void drmtest_run(const struct drmtest_ops *o)
{
	struct drm_version v;
	char name[32];
	int r;

	drmtest_zero(&v, sizeof(v));
	drmtest_zero(name, sizeof(name));
	v.name = name;
	v.name_len = sizeof(name) - 1;
	r = o->ioctl(o->ctx, DRM_IOCTL_VERSION, &v);
	o->print("GWDRM: %s %d.%d.%d\n", name, v.version_major, v.version_minor, v.version_patchlevel);
	o->check(r == 0 && name[0], "GWDRM VERSION");
#ifdef AMDGPU_GEM_DOMAIN_GTT
	if (drmtest_streq(name, "amdgpu"))
		drmtest_amdgpu(o);
#endif
}

#endif /* GPUWIN_DRMTEST_H */
