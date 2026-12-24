/*
 * GPUWIN glue for vboxvideo (VirtualBox's graphics adapter, a DRM driver).
 * Built in place of drivers/gpu/drm/vboxvideo/vbox_drv.c, which it includes
 * unchanged. The glue adds:
 *   - the firmware state, saved right before the driver's probe: the VGA
 *     registers, fonts and palette through Linux vgastate.c;
 *   - back to VGA text: the outputs off through GWKMS, the host's direct
 *     screen updates (VBVA) and the VBE extensions off, the saved VGA state;
 *   - every colour depth: the adapter shows 32 bpp only in vboxvideo, GWKMS
 *     converts from system memory;
 *   - the host's pointer with Windows' own AND/XOR shapes (inverted pixels
 *     included) where the host can draw one at the place the guest says
 *     (VBOX_VBVA_CURSOR_CAPABILITY_HARDWARE). Without that the host only draws
 *     it at its own mouse's place, so Windows draws its pointer itself.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "vbox_drv.c"
#include <video/vga.h>
#include <linux/fb.h>
#include "vboxvideo.h"
#include "hgsmi_channels.h"
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_VBOX_MAX 4

static struct gw_vbox_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_vbox_fw[GW_VBOX_MAX];

static struct vbox_private *gw_vbox_priv(struct fb_info *info)
{
	return pci_get_drvdata(to_pci_dev(info->device));
}

static void gw_vbox_save(struct pci_dev *pdev)
{
	struct gw_vbox_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_VBOX_MAX && !fw; i++)
		if (!gw_vbox_fw[i].pdev || gw_vbox_fw[i].pdev == pdev)
			fw = &gw_vbox_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static int gw_vbox_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct vbox_private *vbox = gw_vbox_priv(info);
	struct gw_vbox_fw *fw = NULL;
	unsigned int i;

	for (i = 0; i < GW_VBOX_MAX; i++)
		if (gw_vbox_fw[i].pdev == pdev)
			fw = &gw_vbox_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	hgsmi_update_pointer_shape(vbox->guest_pool, 0, 0, 0, 0, 0, NULL, 0);
	for (i = 0; i < vbox->num_crtcs; ++i)
		vbva_disable(&vbox->vbva_info[i], vbox->guest_pool, i);
	vbox_write_ioport(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
	restore_vga(&fw->vga);
	return 0;
}

/* the update buffers of vbox_main.c's vbox_accel_init again */
static void gw_vbox_leave_text(struct fb_info *info)
{
	struct vbox_private *vbox = gw_vbox_priv(info);
	unsigned int i;

	for (i = 0; i < vbox->num_crtcs; ++i)
		vbva_enable(&vbox->vbva_info[i], vbox->guest_pool,
			    (void __force *)(vbox->vbva_buffers + i * VBVA_MIN_BUFFER_SIZE), i);
}

/* ---- the host's pointer ----------------------------------------------------------- */

static struct fb_ops gw_vbox_ops;
static bool gw_vbox_shape;              /* the host has a shape */

static int gw_vbox_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct vbox_private *vbox = gw_vbox_priv(info);
	u8 *d = vbox->cursor_data;
	u32 bpr = (w + 7) / 8, and_len = (bpr * h + 3) & ~3u, *x = (u32 *)(d + and_len);
	int i, j, r;

	if (w > VBOX_MAX_CURSOR_WIDTH || h > VBOX_MAX_CURSOR_HEIGHT)
		return -EINVAL;
	mutex_lock(&vbox->hw_mutex);
	memset(d, 0, and_len);
	memcpy(d, and_mask, bpr * h);
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++)
			x[j * w + i] = (xor_mask[j * bpr + i / 8] & (0x80 >> (i & 7))) ? 0x00ffffff : 0;
	/* no hot spot: Windows moves the shape's corner */
	r = hgsmi_update_pointer_shape(vbox->guest_pool, VBOX_MOUSE_POINTER_VISIBLE | VBOX_MOUSE_POINTER_SHAPE,
				       0, 0, w, h, d, and_len + w * h * 4);
	mutex_unlock(&vbox->hw_mutex);
	gw_vbox_shape = r == 0;
	return r;
}

static int gw_vbox_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct vbox_private *vbox = gw_vbox_priv(info);
	struct vbva_cursor_position *p;

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->mask && c->image.width <= VBOX_MAX_CURSOR_WIDTH &&
	    c->image.height <= VBOX_MAX_CURSOR_HEIGHT && c->image.width >= 8 && c->image.height > 1) {
		/* fbdev's own cursor: image and mask, set bits the foreground */
		u8 a[64 * 8], x[64 * 8];
		int i, n = (c->image.width + 7) / 8 * c->image.height;

		if (n <= (int)sizeof(a)) {
			for (i = 0; i < n; i++) {
				u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

				a[i] = ~msk;
				x[i] = msk & (c->image.fg_color ? img : ~img);
			}
			gw_vbox_cursor_shape(info, c->image.width, c->image.height, a, x);
		}
	}
	mutex_lock(&vbox->hw_mutex);
	if (c->set & FB_CUR_SETPOS) {
		p = hgsmi_buffer_alloc(vbox->guest_pool, sizeof(*p), HGSMI_CH_VBVA, VBVA_CURSOR_POSITION);
		if (p) {
			p->report_position = 1;
			p->x = (u32)((int)c->image.dx - (int)c->hot.x);
			p->y = (u32)((int)c->image.dy - (int)c->hot.y);
			hgsmi_buffer_submit(vbox->guest_pool, p);
			hgsmi_buffer_free(vbox->guest_pool, p);
		}
	}
	if (gw_vbox_shape)
		hgsmi_update_pointer_shape(vbox->guest_pool, c->enable ? VBOX_MOUSE_POINTER_VISIBLE : 0,
					   0, 0, 0, 0, NULL, 0);
	mutex_unlock(&vbox->hw_mutex);
	return 0;
}

static struct gw_glue gw_vbox_glue;

static void gw_vbox_attach(struct fb_info *info)
{
	struct vbox_private *vbox = gw_vbox_priv(info);
	struct drm_crtc *crtc;
	u32 caps = 0;

	/* the driver's cursor plane never tells the host a position */
	drm_for_each_crtc(crtc, &vbox->ddev)
		crtc->cursor = NULL;
	if (hgsmi_query_conf(vbox->guest_pool, VBOX_VBVA_CONF32_CURSOR_CAPABILITIES, &caps) || caps == U32_MAX ||
	    !(caps & VBOX_VBVA_CURSOR_CAPABILITY_HARDWARE))
		return;
	gw_vbox_ops = *info->fbops;
	gw_vbox_ops.fb_cursor = gw_vbox_cursor;
	info->fbops = &gw_vbox_ops;
	gw_vbox_glue.cursor_shape = gw_vbox_cursor_shape;
	gw_vbox_glue.cursor_w = gw_vbox_glue.cursor_h = 64;
}

static struct gw_glue gw_vbox_glue = {
	.driver = DRIVER_NAME,
	.restore = gw_vbox_restore,
	.leave_text = gw_vbox_leave_text,
	.save = gw_vbox_save,
	.attach = gw_vbox_attach,
	.kms_shadow = true,
};

static int gw_vbox_glue_init(void)
{
	gwcore_glue_register(&gw_vbox_glue);
	return 0;
}
gw_glue_initcall(gw_vbox_glue_init);
