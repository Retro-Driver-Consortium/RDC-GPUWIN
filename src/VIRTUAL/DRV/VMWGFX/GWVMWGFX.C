/*
 * GPUWIN glue for vmwgfx (VMware SVGA II: VMware Workstation, Player, ESXi and
 * QEMU's vmware-svga, a DRM driver). Built in place of
 * drivers/gpu/drm/vmwgfx/vmwgfx_drv.c, which it includes unchanged. The glue adds:
 *   - the firmware state, saved right before the driver's probe: the VGA
 *     registers, fonts and palette through Linux vgastate.c;
 *   - back to VGA text: the outputs off through GWKMS, the SVGA mode off (the
 *     adapter is a VGA then), the saved VGA state back; and SVGA mode on again
 *     before the next mode is set;
 *   - adapters without a pitch lock (QEMU): their lines are as long as the
 *     mode is wide, which is the length GWKMS then uses;
 *   - the adapter's pointer with Windows' AND/XOR shapes (inverted pixels
 *     included), for vmwgfx has only an ARGB one, and for its own buffers that
 *     one only where the adapter has memory objects. SVGA, SVGA II and SVGA III
 *     all take SVGA_CMD_DEFINE_CURSOR.
 * Drawing is the processor's, into memory of the computer, as in vmwgfx itself.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "vmwgfx_drv.h"
/* asked for in vmw_driver_load only, which refuses the adapter without */
static bool gw_vmw_pitch_ok(struct vmw_private *vmw)
{
	(void)vmw;
	return true;
}
#define vmw_fifo_have_pitchlock gw_vmw_pitch_ok
#include "vmwgfx_drv.c"
#undef vmw_fifo_have_pitchlock
#include <video/vga.h>
#include <linux/fb.h>
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"

#define GW_VMW_MAX 4

static struct gw_vmw_fw {
	struct pci_dev *pdev;
	struct vgastate vga;
	int vga_saved;
} gw_vmw_fw[GW_VMW_MAX];

static void gw_vmw_save(struct pci_dev *pdev)
{
	struct gw_vmw_fw *fw = NULL;
	int i;

	if (pdev->device == VMWGFX_PCI_ID_SVGA3)
		return;                         /* SVGA III has no VGA */
	for (i = 0; i < GW_VMW_MAX && !fw; i++)
		if (!gw_vmw_fw[i].pdev || gw_vmw_fw[i].pdev == pdev)
			fw = &gw_vmw_fw[i];
	if (!fw || fw->vga_saved)
		return;
	fw->pdev = pdev;
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->vga_saved = save_vga(&fw->vga) == 0;
}

static struct vmw_private *gw_vmw_priv(struct fb_info *info)
{
	return vmw_priv(pci_get_drvdata(to_pci_dev(info->device)));
}

static int gw_vmw_restore(struct fb_info *info)
{
	struct pci_dev *pdev = to_pci_dev(info->device);
	struct vmw_private *vmw = gw_vmw_priv(info);
	struct gw_vmw_fw *fw = NULL;
	int i;

	for (i = 0; i < GW_VMW_MAX; i++)
		if (gw_vmw_fw[i].pdev == pdev)
			fw = &gw_vmw_fw[i];
	if (!fw || !fw->vga_saved)
		return -ENODEV;
	gwkms_off(info);
	vmw_write(vmw, SVGA_REG_SYNC, SVGA_SYNC_GENERIC);
	while (vmw_read(vmw, SVGA_REG_BUSY) != 0)
		;
	vmw_write(vmw, SVGA_REG_ENABLE, SVGA_REG_ENABLE_DISABLE);
	restore_vga(&fw->vga);
	return 0;
}

static void gw_vmw_leave_text(struct fb_info *info)
{
	struct vmw_private *vmw = gw_vmw_priv(info);

	vmw_write(vmw, SVGA_REG_ENABLE, SVGA_REG_ENABLE_ENABLE);
	vmw_write(vmw, SVGA_REG_CONFIG_DONE, 1);
}

/* ---- the pointer ------------------------------------------------------------------ */

/* its place: the registers the adapter has for it, as in vmwgfx_cursor_plane.c */
static void gw_vmw_cursor_place(struct vmw_private *vmw, bool show, int x, int y)
{
	const u32 on = show ? SVGA_CURSOR_ON_SHOW : SVGA_CURSOR_ON_HIDE;

	spin_lock(&vmw->cursor_lock);
	if (vmw->capabilities2 & SVGA_CAP2_EXTRA_REGS) {
		vmw_write(vmw, SVGA_REG_CURSOR4_X, x);
		vmw_write(vmw, SVGA_REG_CURSOR4_Y, y);
		vmw_write(vmw, SVGA_REG_CURSOR4_SCREEN_ID, SVGA3D_INVALID_ID);
		vmw_write(vmw, SVGA_REG_CURSOR4_ON, on);
		vmw_write(vmw, SVGA_REG_CURSOR4_SUBMIT, 1);
	} else if (!vmw_is_svga_v3(vmw) && vmw_is_cursor_bypass3_enabled(vmw)) {
		vmw_fifo_mem_write(vmw, SVGA_FIFO_CURSOR_ON, on);
		vmw_fifo_mem_write(vmw, SVGA_FIFO_CURSOR_X, x);
		vmw_fifo_mem_write(vmw, SVGA_FIFO_CURSOR_Y, y);
		vmw_fifo_mem_write(vmw, SVGA_FIFO_CURSOR_COUNT, vmw_fifo_mem_read(vmw, SVGA_FIFO_CURSOR_COUNT) + 1);
	} else {
		vmw_write(vmw, SVGA_REG_CURSOR_X, x);
		vmw_write(vmw, SVGA_REG_CURSOR_Y, y);
		vmw_write(vmw, SVGA_REG_CURSOR_ON, on);
	}
	spin_unlock(&vmw->cursor_lock);
}

static int gw_vmw_cmd(struct vmw_private *vmw, const u32 *c, u32 n)
{
	u32 *cmd = VMW_CMD_RESERVE(vmw, n * 4);

	if (!cmd)
		return -ENOMEM;
	memcpy(cmd, c, n * 4);
	vmw_cmd_commit_flush(vmw, n * 4);
	return 0;
}

static void gw_vmw_sync(struct fb_info *info)
{
	struct vmw_private *vmw = gw_vmw_priv(info);

	vmw_write(vmw, SVGA_REG_SYNC, SVGA_SYNC_GENERIC);
	while (vmw_read(vmw, SVGA_REG_BUSY) != 0)
		;
}

static int gw_vmw_cursor_shape(struct fb_info *info, int w, int h, const u8 *and_mask, const u8 *xor_mask)
{
	struct vmw_private *vmw = gw_vmw_priv(info);
	u32 c[8 + 32 + 32], *m = c + 8;
	int y, bpr = (w + 7) / 8;

	if (w > 32 || h > 32)
		return -EINVAL;
	c[0] = SVGA_CMD_DEFINE_CURSOR;
	c[1] = 0;                       /* id */
	c[2] = c[3] = 0;                /* hot spot: Windows moves the corner */
	c[4] = c[5] = 32;
	c[6] = c[7] = 1;                /* bits a pixel of both planes */
	memset(m, 0xff, 32 * 4);
	memset(m + 32, 0, 32 * 4);
	for (y = 0; y < h; y++) {
		memcpy(m + y, and_mask + y * bpr, bpr);
		memcpy(m + 32 + y, xor_mask + y * bpr, bpr);
	}
	y = gw_vmw_cmd(vmw, c, ARRAY_SIZE(c));
	gw_vmw_sync(info);
	return y;
}

static struct fb_ops gw_vmw_ops;
static int gw_vmw_x, gw_vmw_y;

static int gw_vmw_cursor(struct fb_info *info, struct fb_cursor *c)
{
	struct vmw_private *vmw = gw_vmw_priv(info);

	if (c->image.data && (c->set & FB_CUR_SETSHAPE) && c->image.width <= 32 && c->image.height <= 32 && c->mask &&
	    c->image.width >= 8 && c->image.height > 1) {
		/* fbdev's own cursor: image and mask, set bits the foreground */
		u8 a[32 * 4], x[32 * 4];
		int i, n = (c->image.width + 7) / 8 * c->image.height;

		for (i = 0; i < n; i++) {
			u8 img = ((const u8 *)c->image.data)[i], msk = ((const u8 *)c->mask)[i];

			a[i] = ~msk;
			x[i] = msk & (c->image.fg_color ? img : ~img);
		}
		gw_vmw_cursor_shape(info, c->image.width, c->image.height, a, x);
	}
	if (c->set & FB_CUR_SETPOS) {
		gw_vmw_x = (int)c->image.dx - (int)c->hot.x;
		gw_vmw_y = (int)c->image.dy - (int)c->hot.y;
	}
	gw_vmw_cursor_place(vmw, c->enable, gw_vmw_x, gw_vmw_y);
	return 0;
}

static struct gw_glue gw_vmw_glue;

static void gw_vmw_attach(struct fb_info *info)
{
	if (!(gw_vmw_priv(info)->capabilities & SVGA_CAP_CURSOR))
		return;
	gw_vmw_ops = *info->fbops;
	gw_vmw_ops.fb_cursor = gw_vmw_cursor;
	info->fbops = &gw_vmw_ops;
	gw_vmw_glue.cursor_shape = gw_vmw_cursor_shape;
	gw_vmw_glue.cursor_w = gw_vmw_glue.cursor_h = 32;
	/* QEMU's ARGB pointer has no inverted pixels; VMware draws them */
	gw_vmw_glue.cursor_noinv = !vmw_is_svga_v3(gw_vmw_priv(info)) &&
				   !(gw_vmw_priv(info)->capabilities & SVGA_CAP_EXTENDED_FIFO);
}

static struct gw_glue gw_vmw_glue = {
	.driver = VMWGFX_DRIVER_NAME,
	.restore = gw_vmw_restore,
	.leave_text = gw_vmw_leave_text,
	.save = gw_vmw_save,
	.attach = gw_vmw_attach,
	.kms_pitch_align = 4,
	.kms_shadow = true,
};

static int gw_vmw_glue_init(void)
{
	gwcore_glue_register(&gw_vmw_glue);
	return 0;
}
gw_glue_initcall(gw_vmw_glue_init);
