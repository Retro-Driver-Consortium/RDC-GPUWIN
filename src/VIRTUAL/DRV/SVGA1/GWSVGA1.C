/*
 * GWSVGA1.C - a DRM driver for the first VMware SVGA adapter (PCI 15AD:0710),
 * which Linux vmwgfx does not know. Written from VMware's published register
 * header (svga_reg.h, as in vmwgfx) and "VMware SVGA Device Interface and
 * Programming Model"; the DRM side follows Linux's small shmem drivers
 * (drivers/gpu/drm/tiny).
 *
 * The adapter: an index and a value register, dwords at the fixed ports 4560h
 * and 4564h; a frame buffer and a command FIFO whose addresses are read from
 * registers; one depth, the host's own, and 8 bits a pixel beside it where
 * SVGA_CAP_8BIT_EMULATION is set. The user sees a changed rectangle after an
 * update command. Adapters that only speak version 0 have no FIFO and need no
 * update.
 *
 * Here: every mode up to the adapter's largest, every depth (drawn in system
 * memory, converted into the host's depth while it is copied; 8 bits with the
 * palette registers where the adapter has them), the adapter's own pointer
 * with Windows' AND/XOR shapes, back to VGA text and forth.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/iosys-map.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/fb.h>
#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_atomic_state_helper.h>
#include <drm/drm_color_mgmt.h>
#include <drm/drm_connector.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_edid.h>
#include <drm/drm_fbdev_shmem.h>
#include <drm/drm_file.h>
#include <drm/drm_format_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_gem_shmem_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_modeset_helper_vtables.h>
#include <drm/drm_module.h>
#include <drm/drm_print.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_vblank.h>
#include <drm/drm_vblank_helper.h>
#include <video/vga.h>
#include "vm_basic_types.h"
#include "svga_reg.h"
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define DRIVER_NAME "vmsvga1"

/* not in vmwgfx's copy of svga_reg.h */
#define SVGA1_BASE_PORT 0x4560
#define SVGA1_INDEX (SVGA1_BASE_PORT + 4 * SVGA_INDEX_PORT)
#define SVGA1_VALUE (SVGA1_BASE_PORT + 4 * SVGA_VALUE_PORT)
#define SVGA1_REG_CURSOR_ID 24
#define SVGA1_POINTER 1                 /* the shape's number */

struct svga1 {
	struct drm_device dev;
	struct drm_plane plane;
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;
	void __iomem *fb;
	u32 __iomem *fifo;
	u32 fb_size, fifo_size;
	u32 id, caps, max_w, max_h, host_bpp;
	u32 ofs, pitch, bpp, depth, red;        /* the mode set */
	bool c8, pseudo, fifo_on;
	spinlock_t lock;                        /* the index register and the FIFO */
};
#define to_svga1(d) container_of(d, struct svga1, dev)

/* ---- registers and commands ------------------------------------------------------- */

static u32 svga1_read(struct svga1 *s, u32 r)
{
	unsigned long fl;
	u32 v;

	spin_lock_irqsave(&s->lock, fl);
	outl(r, SVGA1_INDEX);
	v = inl(SVGA1_VALUE);
	spin_unlock_irqrestore(&s->lock, fl);
	return v;
}

static void svga1_write(struct svga1 *s, u32 r, u32 v)
{
	unsigned long fl;

	spin_lock_irqsave(&s->lock, fl);
	outl(r, SVGA1_INDEX);
	outl(v, SVGA1_VALUE);
	spin_unlock_irqrestore(&s->lock, fl);
}

/* every command done (the host works while the processor asks) */
static void svga1_sync(struct svga1 *s)
{
	int i;

	if (!s->fifo_on)
		return;
	svga1_write(s, SVGA_REG_SYNC, 1);
	for (i = 0; i < 1000000 && svga1_read(s, SVGA_REG_BUSY); i++)
		cpu_relax();
}

static void svga1_cmd(struct svga1 *s, const u32 *c, u32 n)
{
	u32 mn, mx, next;

	if (!s->fifo_on)
		return;
	mn = ioread32(s->fifo + SVGA_FIFO_MIN);
	mx = ioread32(s->fifo + SVGA_FIFO_MAX);
	next = ioread32(s->fifo + SVGA_FIFO_NEXT_CMD);
	while (n--) {
		u32 after = next + 4 == mx ? mn : next + 4;

		if (after == ioread32(s->fifo + SVGA_FIFO_STOP))
			svga1_sync(s);          /* full */
		iowrite32(*c++, s->fifo + next / 4);
		wmb();
		next = after;
		iowrite32(next, s->fifo + SVGA_FIFO_NEXT_CMD);
	}
}

static void svga1_update(struct svga1 *s, const struct drm_rect *r)
{
	u32 c[5] = { SVGA_CMD_UPDATE, r->x1, r->y1, drm_rect_width(r), drm_rect_height(r) };

	svga1_cmd(s, c, 5);
}

static void svga1_fifo_start(struct svga1 *s)
{
	if (!s->fifo || s->fifo_on)
		return;
	iowrite32(16, s->fifo + SVGA_FIFO_MIN);
	iowrite32(s->fifo_size & ~3u, s->fifo + SVGA_FIFO_MAX);
	iowrite32(16, s->fifo + SVGA_FIFO_NEXT_CMD);
	iowrite32(16, s->fifo + SVGA_FIFO_STOP);
	wmb();
	svga1_write(s, SVGA_REG_CONFIG_DONE, 1);
	s->fifo_on = true;
}

static void svga1_off(struct svga1 *s)
{
	if (s->fifo_on) {
		svga1_sync(s);
		svga1_write(s, SVGA_REG_CONFIG_DONE, 0);
		s->fifo_on = false;
	}
	svga1_write(s, SVGA_REG_ENABLE, 0);     /* a VGA again */
}

static void svga1_mode(struct svga1 *s, const struct drm_display_mode *m, bool c8)
{
	if (s->fifo_on)
		svga1_sync(s);
	svga1_write(s, SVGA_REG_ENABLE, 0);
	svga1_write(s, SVGA_REG_WIDTH, m->hdisplay);
	svga1_write(s, SVGA_REG_HEIGHT, m->vdisplay);
	if (s->caps & SVGA_CAP_8BIT_EMULATION)
		svga1_write(s, SVGA_REG_BITS_PER_PIXEL, c8 ? 8 : s->host_bpp);
	s->ofs = svga1_read(s, SVGA_REG_FB_OFFSET);
	s->pitch = svga1_read(s, SVGA_REG_BYTES_PER_LINE);
	s->bpp = svga1_read(s, SVGA_REG_BITS_PER_PIXEL);
	s->depth = svga1_read(s, SVGA_REG_DEPTH);
	s->pseudo = svga1_read(s, SVGA_REG_PSEUDOCOLOR) != 0;
	s->red = svga1_read(s, SVGA_REG_RED_MASK);
	svga1_write(s, SVGA_REG_ENABLE, 1);
	svga1_fifo_start(s);
	if (s->bpp != 8 && s->bpp != 16 && s->bpp != 24 && s->bpp != 32)
		drm_err(&s->dev, "%u bits a pixel, depth %u: not shown\n", s->bpp, s->depth);
}

/* ---- the picture ------------------------------------------------------------------ */

static void svga1_palette(struct svga1 *s, const struct drm_property_blob *lut, bool c8)
{
	int i;

	for (i = 0; i < 256; i++) {
		u32 r, g, b;

		if (c8 && lut) {
			const struct drm_color_lut *l = (const struct drm_color_lut *)lut->data + i;

			r = l->red >> 8;
			g = l->green >> 8;
			b = l->blue >> 8;
		} else if (c8) {
			r = g = b = i;
		} else {        /* 32 bits shown in 8: three, three and two bits */
			r = (i >> 5) * 255 / 7;
			g = (i >> 2 & 7) * 255 / 7;
			b = (i & 3) * 255 / 3;
		}
		svga1_write(s, SVGA_PALETTE_BASE + i * 3, r);
		svga1_write(s, SVGA_PALETTE_BASE + i * 3 + 1, g);
		svga1_write(s, SVGA_PALETTE_BASE + i * 3 + 2, b);
	}
}

static int svga1_plane_check(struct drm_plane *plane, struct drm_atomic_commit *state)
{
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(state, plane);
	struct drm_crtc_state *cs = ps->crtc ? drm_atomic_get_new_crtc_state(state, ps->crtc) : NULL;
	struct drm_plane_state *old = drm_atomic_get_old_plane_state(state, plane);
	int r = drm_atomic_helper_check_plane_state(ps, cs, DRM_PLANE_NO_SCALING, DRM_PLANE_NO_SCALING, false, false);

	if (r || !ps->visible)
		return r;
	/* 8 bits a pixel is another mode of the adapter */
	if (cs && (!old->fb || (old->fb->format->format == DRM_FORMAT_C8) != (ps->fb->format->format == DRM_FORMAT_C8)))
		cs->mode_changed = true;
	return 0;
}

static void svga1_plane_update(struct drm_plane *plane, struct drm_atomic_commit *state)
{
	struct svga1 *s = to_svga1(plane->dev);
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(state, plane);
	struct drm_plane_state *old = drm_atomic_get_old_plane_state(state, plane);
	struct drm_shadow_plane_state *sh = to_drm_shadow_plane_state(ps);
	struct drm_framebuffer *fb = ps->fb;
	struct drm_atomic_helper_damage_iter iter;
	struct drm_rect damage, clip;
	int idx;

	if (!fb || !drm_dev_enter(&s->dev, &idx))
		return;
	drm_atomic_helper_damage_iter_init(&iter, old, ps);
	drm_atomic_for_each_plane_damage(&iter, &damage) {
		struct iosys_map dst = IOSYS_MAP_INIT_VADDR_IOMEM(s->fb + s->ofs);
		u32 cpp = DIV_ROUND_UP(s->bpp, 8);

		clip = damage;
		drm_rect_translate(&clip, ps->dst.x1 - (ps->src.x1 >> 16), ps->dst.y1 - (ps->src.y1 >> 16));
		if (!drm_rect_intersect(&clip, &ps->dst))
			continue;
		if ((u64)s->ofs + (u64)clip.y2 * s->pitch > s->fb_size)
			break;
		iosys_map_incr(&dst, clip.y1 * s->pitch + clip.x1 * cpp);
		if (fb->format->format == DRM_FORMAT_C8 || (s->bpp == 32 && s->red == 0xff0000))
			drm_fb_memcpy(&dst, &s->pitch, sh->data, fb, &damage);
		else if (s->bpp == 32)
			drm_fb_xrgb8888_to_xbgr8888(&dst, &s->pitch, sh->data, fb, &damage, &sh->fmtcnv_state);
		else if (s->bpp == 24)
			drm_fb_xrgb8888_to_rgb888(&dst, &s->pitch, sh->data, fb, &damage, &sh->fmtcnv_state);
		else if (s->bpp == 16 && s->depth == 15)
			drm_fb_xrgb8888_to_xrgb1555(&dst, &s->pitch, sh->data, fb, &damage, &sh->fmtcnv_state);
		else if (s->bpp == 16)
			drm_fb_xrgb8888_to_rgb565(&dst, &s->pitch, sh->data, fb, &damage, &sh->fmtcnv_state);
		else if (s->bpp == 8)
			drm_fb_xrgb8888_to_rgb332(&dst, &s->pitch, sh->data, fb, &damage, &sh->fmtcnv_state);
		svga1_update(s, &clip);
	}
	drm_dev_exit(idx);
}

static const struct drm_plane_helper_funcs svga1_plane_helper_funcs = {
	DRM_GEM_SHADOW_PLANE_HELPER_FUNCS,
	.atomic_check = svga1_plane_check,
	.atomic_update = svga1_plane_update,
};

static const struct drm_plane_funcs svga1_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	DRM_GEM_SHADOW_PLANE_FUNCS,
};

static int svga1_crtc_check(struct drm_crtc *crtc, struct drm_atomic_commit *state)
{
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(state, crtc);

	return cs->enable ? drm_atomic_helper_check_crtc_primary_plane(cs) : 0;
}

static void svga1_crtc_enable(struct drm_crtc *crtc, struct drm_atomic_commit *state)
{
	struct svga1 *s = to_svga1(crtc->dev);
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(state, crtc);
	struct drm_framebuffer *fb = crtc->primary->state->fb;

	s->c8 = fb && fb->format->format == DRM_FORMAT_C8;
	svga1_mode(s, &cs->mode, s->c8);
	if (s->pseudo)
		svga1_palette(s, cs->gamma_lut, s->c8);
	drm_crtc_vblank_on(crtc);
}

static void svga1_crtc_flush(struct drm_crtc *crtc, struct drm_atomic_commit *state)
{
	struct svga1 *s = to_svga1(crtc->dev);
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(state, crtc);
	struct drm_rect all = { 0, 0, cs->mode.hdisplay, cs->mode.vdisplay };

	if (cs->enable && cs->color_mgmt_changed && s->pseudo && s->c8) {
		svga1_palette(s, cs->gamma_lut, true);
		svga1_update(s, &all);
	}
	drm_crtc_vblank_atomic_flush(crtc, state);
}

static const struct drm_crtc_helper_funcs svga1_crtc_helper_funcs = {
	.atomic_check = svga1_crtc_check,
	.atomic_flush = svga1_crtc_flush,
	.atomic_enable = svga1_crtc_enable,
	.atomic_disable = drm_crtc_vblank_atomic_disable,
};

static const struct drm_crtc_funcs svga1_crtc_funcs = {
	.reset = drm_atomic_helper_crtc_reset,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
	DRM_CRTC_VBLANK_TIMER_FUNCS,
};

static const struct drm_encoder_funcs svga1_encoder_funcs = { .destroy = drm_encoder_cleanup };

static int svga1_get_modes(struct drm_connector *connector)
{
	struct svga1 *s = to_svga1(connector->dev);
	int n = drm_add_modes_noedid(connector, s->max_w, s->max_h);

	drm_set_preferred_mode(connector, 1024, 768);
	return n;
}

static const struct drm_connector_helper_funcs svga1_connector_helper_funcs = { .get_modes = svga1_get_modes };

static const struct drm_connector_funcs svga1_connector_funcs = {
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.reset = drm_atomic_helper_connector_reset,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static enum drm_mode_status svga1_mode_valid(struct drm_device *dev, const struct drm_display_mode *m)
{
	struct svga1 *s = to_svga1(dev);

	if (m->hdisplay > s->max_w || m->vdisplay > s->max_h)
		return MODE_BAD;
	/* (the adapter may make its lines longer than they need: 64 bytes allowed) */
	return (u64)(m->hdisplay * DIV_ROUND_UP(s->host_bpp, 8) + 64) * m->vdisplay > s->fb_size ? MODE_MEM : MODE_OK;
}

static const struct drm_mode_config_funcs svga1_mode_config_funcs = {
	.fb_create = drm_gem_fb_create_with_dirty,
	.mode_valid = svga1_mode_valid,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

static int svga1_pipe(struct svga1 *s)
{
	static const u32 formats[] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_C8 };
	static const u64 mods[] = { DRM_FORMAT_MOD_LINEAR, DRM_FORMAT_MOD_INVALID };
	struct drm_device *dev = &s->dev;
	bool c8 = (s->caps & SVGA_CAP_8BIT_EMULATION) || s->host_bpp == 8;
	int r;

	r = drmm_mode_config_init(dev);
	if (r)
		return r;
	dev->mode_config.max_width = s->max_w;
	dev->mode_config.max_height = s->max_h;
	dev->mode_config.preferred_depth = 24;
	dev->mode_config.funcs = &svga1_mode_config_funcs;
	r = drm_universal_plane_init(dev, &s->plane, 0, &svga1_plane_funcs, formats, c8 ? 2 : 1, mods,
				     DRM_PLANE_TYPE_PRIMARY, NULL);
	if (r)
		return r;
	drm_plane_helper_add(&s->plane, &svga1_plane_helper_funcs);
	drm_plane_enable_fb_damage_clips(&s->plane);
	r = drm_crtc_init_with_planes(dev, &s->crtc, &s->plane, NULL, &svga1_crtc_funcs, NULL);
	if (r)
		return r;
	drm_crtc_helper_add(&s->crtc, &svga1_crtc_helper_funcs);
	if (c8) {
		drm_mode_crtc_set_gamma_size(&s->crtc, 256);
		drm_crtc_enable_color_mgmt(&s->crtc, 0, false, 256);
	}
	r = drm_encoder_init(dev, &s->encoder, &svga1_encoder_funcs, DRM_MODE_ENCODER_VIRTUAL, NULL);
	if (r)
		return r;
	s->encoder.possible_crtcs = drm_crtc_mask(&s->crtc);
	r = drm_connector_init(dev, &s->connector, &svga1_connector_funcs, DRM_MODE_CONNECTOR_VIRTUAL);
	if (r)
		return r;
	drm_connector_helper_add(&s->connector, &svga1_connector_helper_funcs);
	r = drm_connector_attach_encoder(&s->connector, &s->encoder);
	return r ? r : drm_vblank_init(dev, 1);
}

/* ---- the device ------------------------------------------------------------------- */

DEFINE_DRM_GEM_FOPS(svga1_fops);

static const struct drm_driver svga1_driver = {
	.driver_features = DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	.name = DRIVER_NAME,
	.desc = "VMware SVGA",
	.major = 1,
	.minor = 0,
	.fops = &svga1_fops,
	DRM_GEM_SHMEM_DRIVER_OPS,
	DRM_FBDEV_SHMEM_DRIVER_OPS,
};

static int svga1_probe(struct pci_dev *pdev, const struct pci_device_id *ent)
{
	struct svga1 *s;
	u32 ver, start;
	int r = pcim_enable_device(pdev);

	if (r)
		return r;
	s = devm_drm_dev_alloc(&pdev->dev, &svga1_driver, struct svga1, dev);
	if (IS_ERR(s))
		return PTR_ERR(s);
	spin_lock_init(&s->lock);

	/* the newest version both sides know */
	for (ver = 2;; ver--) {
		svga1_write(s, SVGA_REG_ID, SVGA_MAKE_ID(ver));
		s->id = svga1_read(s, SVGA_REG_ID);
		if (s->id == SVGA_MAKE_ID(ver))
			break;
		if (!ver) {
			drm_err(&s->dev, "no SVGA registers at port %x (%08x)\n", SVGA1_BASE_PORT, s->id);
			return -ENODEV;
		}
	}
	start = svga1_read(s, SVGA_REG_FB_START);
	s->fb_size = svga1_read(s, SVGA_REG_VRAM_SIZE);
	s->max_w = svga1_read(s, SVGA_REG_MAX_WIDTH);
	s->max_h = svga1_read(s, SVGA_REG_MAX_HEIGHT);
	if (!start || !s->fb_size || !s->max_w || !s->max_h)
		return -ENODEV;
	s->fb = devm_ioremap(&pdev->dev, start, s->fb_size);
	if (!s->fb)
		return -ENOMEM;
	if (ver) {
		s->caps = svga1_read(s, SVGA_REG_CAPABILITIES);
		start = svga1_read(s, SVGA_REG_MEM_START);
		s->fifo_size = svga1_read(s, SVGA_REG_MEM_SIZE);
		if (start && s->fifo_size >= 16 + 10 * 1024)
			s->fifo = devm_ioremap(&pdev->dev, start, s->fifo_size);
		if (!s->fifo)
			return -ENOMEM;
	}
	/* without 8 bit emulation the register for the host's depth may be missing */
	s->host_bpp = svga1_read(s, s->caps & SVGA_CAP_8BIT_EMULATION ? SVGA_REG_HOST_BITS_PER_PIXEL :
				 SVGA_REG_BITS_PER_PIXEL);
	drm_info(&s->dev, "version %u, %u KB, FIFO %u KB, host %u bits, capabilities %x, up to %ux%u\n", ver,
		 s->fb_size >> 10, s->fifo_size >> 10, s->host_bpp, s->caps, s->max_w, s->max_h);
	r = svga1_pipe(s);
	if (r)
		return r;
	drm_mode_config_reset(&s->dev);
	pci_set_drvdata(pdev, &s->dev);
	r = drm_dev_register(&s->dev, 0);
	if (r)
		return r;
	drm_client_setup(&s->dev, NULL);
	return 0;
}

static void svga1_remove(struct pci_dev *pdev)
{
	struct drm_device *dev = pci_get_drvdata(pdev);

	drm_dev_unplug(dev);
	drm_atomic_helper_shutdown(dev);
	svga1_off(to_svga1(dev));
}

static void svga1_shutdown(struct pci_dev *pdev)
{
	drm_atomic_helper_shutdown(pci_get_drvdata(pdev));
}

static const struct pci_device_id svga1_ids[] = {
	{ PCI_DEVICE(0x15ad, 0x0710) },
	{ }
};
MODULE_DEVICE_TABLE(pci, svga1_ids);

static struct pci_driver svga1_pci_driver = {
	.name = DRIVER_NAME,
	.id_table = svga1_ids,
	.probe = svga1_probe,
	.remove = svga1_remove,
	.shutdown = svga1_shutdown,
};
drm_module_pci_driver(svga1_pci_driver);

/* ---- GPUWIN: text, the pointer ----------------------------------------------------- */

static struct vgastate gw_svga1_vga;
static struct pci_dev *gw_svga1_pdev;
static bool gw_svga1_saved, gw_svga1_shape_set;

static struct svga1 *gw_svga1_of(struct fb_info *info)
{
	return to_svga1((struct drm_device *)pci_get_drvdata(to_pci_dev(info->device)));
}

static void gw_svga1_save(struct pci_dev *pdev)
{
	if (gw_svga1_saved)
		return;
	gw_svga1_pdev = pdev;
	gw_svga1_vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	gw_svga1_saved = save_vga(&gw_svga1_vga) == 0;
}

static int gw_svga1_restore(struct fb_info *info)
{
	if (!gw_svga1_saved || gw_svga1_pdev != to_pci_dev(info->device))
		return -ENODEV;
	gwkms_off(info);
	svga1_off(gw_svga1_of(info));
	restore_vga(&gw_svga1_vga);
	return 0;
}

static int gw_svga1_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	u32 c[8 + 32 + 32];
	int y, bpr = (w + 7) / 8;

	if (w > 32 || h > 32)
		return -EINVAL;
	c[0] = SVGA_CMD_DEFINE_CURSOR;
	c[1] = SVGA1_POINTER;
	c[2] = c[3] = 0;                /* hot spot: Windows moves the shape's corner */
	c[4] = c[5] = 32;
	c[6] = c[7] = 1;                /* bits a pixel of the two masks */
	memset(c + 8, 0xff, 32 * 4);
	memset(c + 40, 0, 32 * 4);
	for (y = 0; y < h; y++) {
		memcpy(c + 8 + y, and_mask + y * bpr, bpr);
		memcpy(c + 40 + y, xor_mask + y * bpr, bpr);
	}
	svga1_cmd(gw_svga1_of(info), c, ARRAY_SIZE(c));
	svga1_sync(gw_svga1_of(info));
	gw_svga1_shape_set = true;
	return 0;
}

static int gw_svga1_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct svga1 *s = gw_svga1_of(info);

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= 32 && c->image.height <= 32 &&
	    c->image.width >= 8 && c->image.height > 1) {
		/* fbdev's own cursor: image and mask, set bits the foreground */
		u8 a[32 * 4], x[32 * 4];
		int i, n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_svga1_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	svga1_write(s, SVGA1_REG_CURSOR_ID, SVGA1_POINTER);
	if (c->set & FB_CUR_SETPOS) {
		svga1_write(s, SVGA_REG_CURSOR_X, (u32)((int)c->image.dx - (int)c->hot.x));
		svga1_write(s, SVGA_REG_CURSOR_Y, (u32)((int)c->image.dy - (int)c->hot.y));
	}
	svga1_write(s, SVGA_REG_CURSOR_ON, c->enable ? SVGA_CURSOR_ON_SHOW : SVGA_CURSOR_ON_HIDE);
	return 0;
}

static struct fb_ops gw_svga1_ops;
static struct gw_glue gw_svga1_glue;

/* without the second bypass the pointer is drawn into the frame buffer: then
 * Windows draws its own */
static void gw_svga1_attach(struct fb_info *info)
{
	u32 need = SVGA_CAP_CURSOR | SVGA_CAP_CURSOR_BYPASS | SVGA_CAP_CURSOR_BYPASS_2;

	if ((gw_svga1_of(info)->caps & need) != need)
		return;
	gw_svga1_ops = *info->fbops;
	gw_svga1_ops.fb_cursor = gw_svga1_cursor;
	info->fbops = &gw_svga1_ops;
	gw_svga1_glue.cursor_shape = gw_svga1_cursor_shape;
	gw_svga1_glue.cursor_w = gw_svga1_glue.cursor_h = 32;
}

static struct gw_glue gw_svga1_glue = {
	.driver = DRIVER_NAME,
	.restore = gw_svga1_restore,
	.save = gw_svga1_save,
	.attach = gw_svga1_attach,
};

static int gw_svga1_glue_init(void)
{
	gwcore_glue_register(&gw_svga1_glue);
	return 0;
}
gw_glue_initcall(gw_svga1_glue_init);
