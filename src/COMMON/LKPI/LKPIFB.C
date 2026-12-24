/*
 * GPUWIN LKPI - framebuffer core: allocation, registration, mode setting,
 * panning and blanking for fbdev drivers. The logic follows
 * drivers/video/fbdev/core/fbmem.c and fb_info.c of Linux 7.3, without the
 * console, sysfs and user-space parts.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/fb.h>
#include "../GWOS/GWOS.H"

#define LKPI_FB_MAX 8
#define LKPI_PIXMAPSIZE (1024 * 8)

static struct fb_info *lkpi_fbs[LKPI_FB_MAX];
static int lkpi_nfb;

struct lkpi_fbopt { const char *driver; const char *option; };
static struct lkpi_fbopt lkpi_fbopts[8];

struct fb_info *framebuffer_alloc(size_t size, struct device *dev)
{
	size_t fsz = ALIGN(sizeof(struct fb_info), sizeof(long));
	char *p = kzalloc(fsz + size, GFP_KERNEL);
	struct fb_info *info = (struct fb_info *)p;

	if (!p)
		return NULL;
	if (size)
		info->par = p + fsz;
	info->device = dev;
	info->fbcon_rotate_hint = -1;
	info->blank = FB_BLANK_UNBLANK;
	return info;
}

void framebuffer_release(struct fb_info *info)
{
	kfree(info);
}

/*
 * The monitor's EDID. Every fbdev driver that reads it hands it to
 * fb_edid_to_monspecs before it registers; the bytes are kept with the
 * fb_info for the front-ends. (fbmon.c is built with that function renamed,
 * tools/GWSRC.PY.) GWKMS reports a DRM connector's the same way.
 */
struct lkpi_edid {
	int len;
	u8 d[256];
};
static struct lkpi_edid lkpi_edid_last, lkpi_fb_edids[LKPI_FB_MAX];

void lkpi_fbmon_edid(unsigned char *edid, struct fb_monspecs *specs);

void lkpi_edid_note(const u8 *edid, int len)
{
	static const u8 head[8] = { 0, 255, 255, 255, 255, 255, 255, 0 };

	if (len > (int)sizeof(lkpi_edid_last.d))
		len = sizeof(lkpi_edid_last.d);
	if (len < 128 || memcmp(edid, head, 8))
		return;
	memcpy(lkpi_edid_last.d, edid, len);
	lkpi_edid_last.len = len;
}

void fb_edid_to_monspecs(unsigned char *edid, struct fb_monspecs *specs)
{
	if (!edid)
		return;
	lkpi_edid_note(edid, 128);
	lkpi_fbmon_edid(edid, specs);
}

const u8 *lkpi_fb_edid(const struct fb_info *info, int *len)
{
	int i;

	for (i = 0; i < LKPI_FB_MAX; i++)
		if (lkpi_fbs[i] == info && info) {
			*len = lkpi_fb_edids[i].len;
			return lkpi_fb_edids[i].d;
		}
	*len = 0;
	return NULL;
}

int register_framebuffer(struct fb_info *info)
{
	struct fb_videomode mode;
	int i, err;

	for (i = 0; i < LKPI_FB_MAX && lkpi_fbs[i]; i++)
		;
	if (i == LKPI_FB_MAX)
		return -ENXIO;
	if (!info->modelist.prev || !info->modelist.next)
		INIT_LIST_HEAD(&info->modelist);
	fb_var_to_videomode(&mode, &info->var);
	err = fb_add_videomode(&mode, &info->modelist);
	if (err < 0)
		return err;
	info->node = i;
	lkpi_fb_edids[i] = lkpi_edid_last;
	lkpi_edid_last.len = 0;
	refcount_set(&info->count, 1);
	mutex_init(&info->lock);
	mutex_init(&info->mm_lock);
	if (info->fbops->fb_blank)
		info->blank = FB_BLANK_POWERDOWN;
	if (!info->pixmap.addr) {
		info->pixmap.addr = kmalloc(LKPI_PIXMAPSIZE, GFP_KERNEL);
		if (info->pixmap.addr) {
			info->pixmap.size = LKPI_PIXMAPSIZE;
			info->pixmap.buf_align = 1;
			info->pixmap.scan_align = 1;
			info->pixmap.access_align = 32;
			info->pixmap.flags = FB_PIXMAP_DEFAULT;
		}
	}
	info->pixmap.offset = 0;
	for (i = 0; i < (int)ARRAY_SIZE(info->pixmap.blit_x); i++)
		if (info->pixmap.blit_x[i])
			break;
	if (i == (int)ARRAY_SIZE(info->pixmap.blit_x))
		memset(info->pixmap.blit_x, 0xff, sizeof(info->pixmap.blit_x));
	for (i = 0; i < (int)ARRAY_SIZE(info->pixmap.blit_y); i++)
		if (info->pixmap.blit_y[i])
			break;
	if (i == (int)ARRAY_SIZE(info->pixmap.blit_y))
		memset(info->pixmap.blit_y, 0xff, sizeof(info->pixmap.blit_y));
	lkpi_fbs[info->node] = info;
	lkpi_nfb++;
	printk(KERN_INFO "GPUWIN: fb%d: %s frame buffer, %ux%u, %u bpp, %u KB\n", info->node, info->fix.id,
	       info->var.xres, info->var.yres, info->var.bits_per_pixel, info->fix.smem_len >> 10);
	return 0;
}

void unregister_framebuffer(struct fb_info *info)
{
	if (info->node >= 0 && info->node < LKPI_FB_MAX && lkpi_fbs[info->node] == info) {
		lkpi_fbs[info->node] = NULL;
		lkpi_nfb--;
	}
	if (info->pixmap.addr && (info->pixmap.flags & FB_PIXMAP_DEFAULT)) {
		kfree(info->pixmap.addr);
		info->pixmap.addr = NULL;
	}
	fb_destroy_modelist(&info->modelist);
	if (info->fbops->fb_destroy)
		info->fbops->fb_destroy(info);
}

struct fb_info *lkpi_fb_get(int index)
{
	return index >= 0 && index < LKPI_FB_MAX ? lkpi_fbs[index] : NULL;
}

int lkpi_fb_count(void)
{
	return lkpi_nfb;
}

int fb_pan_display(struct fb_info *info, struct fb_var_screeninfo *var)
{
	struct fb_fix_screeninfo *fix = &info->fix;
	unsigned int yres = info->var.yres;
	int err = 0;

	if (var->yoffset > 0) {
		if (var->vmode & FB_VMODE_YWRAP) {
			if (!fix->ywrapstep || (var->yoffset % fix->ywrapstep))
				err = -EINVAL;
			else
				yres = 0;
		} else if (!fix->ypanstep || (var->yoffset % fix->ypanstep)) {
			err = -EINVAL;
		}
	}
	if (var->xoffset > 0 && (!fix->xpanstep || (var->xoffset % fix->xpanstep)))
		err = -EINVAL;
	if (err || !info->fbops->fb_pan_display ||
	    var->yoffset > info->var.yres_virtual - yres ||
	    var->xoffset > info->var.xres_virtual - info->var.xres)
		return -EINVAL;
	err = info->fbops->fb_pan_display(var, info);
	if (err)
		return err;
	info->var.xoffset = var->xoffset;
	info->var.yoffset = var->yoffset;
	if (var->vmode & FB_VMODE_YWRAP)
		info->var.vmode |= FB_VMODE_YWRAP;
	else
		info->var.vmode &= ~FB_VMODE_YWRAP;
	return 0;
}

int fb_set_var(struct fb_info *info, struct fb_var_screeninfo *var)
{
	struct fb_var_screeninfo old_var;
	struct fb_videomode mode;
	int ret = 0;

	if (var->activate & FB_ACTIVATE_INV_MODE) {
		struct fb_videomode m1, m2;

		fb_var_to_videomode(&m1, var);
		fb_var_to_videomode(&m2, &info->var);
		if (fb_mode_is_equal(&m1, &m2))
			return -EINVAL;
		if (info->mode && fb_mode_is_equal(info->mode, &m1))
			info->mode = NULL;
		fb_delete_videomode(&m1, &info->modelist);
		return 0;
	}
	if (!(var->activate & FB_ACTIVATE_FORCE) && !memcmp(&info->var, var, sizeof(*var)))
		return 0;
	if (!info->fbops->fb_check_var) {
		*var = info->var;
		return 0;
	}
	if (var->xres < 8 || var->yres < 8)
		return -EINVAL;
	ret = info->fbops->fb_check_var(var, info);
	if (ret)
		return ret;
	if (var->xres_virtual < var->xres || var->yres_virtual < var->yres)
		return -EINVAL;
	if ((var->activate & FB_ACTIVATE_MASK) != FB_ACTIVATE_NOW)
		return 0;
	old_var = info->var;
	info->var = *var;
	if (info->fbops->fb_set_par) {
		ret = info->fbops->fb_set_par(info);
		if (ret) {
			info->var = old_var;
			printk(KERN_WARNING "GPUWIN: fb_set_par error %d\n", ret);
			return ret;
		}
	}
	fb_pan_display(info, &info->var);
	fb_set_cmap(&info->cmap, info);
	fb_var_to_videomode(&mode, &info->var);
	if (info->modelist.prev && info->modelist.next && !list_empty(&info->modelist))
		ret = fb_add_videomode(&mode, &info->modelist);
	if (ret) {
		info->var = old_var;
		return ret;
	}
	return 0;
}

int fb_blank(struct fb_info *info, int blank)
{
	int old = info->blank, ret;

	if (!info->fbops->fb_blank)
		return -EINVAL;
	if (blank > FB_BLANK_POWERDOWN)
		blank = FB_BLANK_POWERDOWN;
	info->blank = blank;
	ret = info->fbops->fb_blank(blank, info);
	if (ret)
		info->blank = old;
	return ret;
}

void fb_set_suspend(struct fb_info *info, int state)
{
	info->state = state ? FBINFO_STATE_SUSPENDED : FBINFO_STATE_RUNNING;
}

bool fb_modesetting_disabled(const char *drvname)
{
	(void)drvname;
	return false;
}

/* driver options, as "video=<driver>:<options>" would give them on Linux */
void lkpi_fb_set_option(const char *driver, const char *option)
{
	int i;

	for (i = 0; i < (int)ARRAY_SIZE(lkpi_fbopts); i++) {
		if (!lkpi_fbopts[i].driver || !strcmp(lkpi_fbopts[i].driver, driver)) {
			lkpi_fbopts[i].driver = driver;
			lkpi_fbopts[i].option = option;
			return;
		}
	}
}

int fb_get_options(const char *name, char **option)
{
	int i;

	if (option)
		*option = NULL;
	for (i = 0; i < (int)ARRAY_SIZE(lkpi_fbopts); i++) {
		if (lkpi_fbopts[i].driver && !strcmp(lkpi_fbopts[i].driver, name)) {
			if (option && lkpi_fbopts[i].option)
				*option = kstrdup(lkpi_fbopts[i].option, GFP_KERNEL);
			break;
		}
	}
	return 0;
}

ssize_t fb_io_read(struct fb_info *info, char __user *buf, size_t count, loff_t *ppos)
{
	(void)info; (void)buf; (void)count; (void)ppos;
	return -ENOSYS;
}

ssize_t fb_io_write(struct fb_info *info, const char __user *buf, size_t count, loff_t *ppos)
{
	(void)info; (void)buf; (void)count; (void)ppos;
	return -ENOSYS;
}

int fb_io_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	(void)info; (void)vma;
	return -ENOSYS;
}

/* fbmem.c */
struct screen_info screen_info = { .orig_video_mode = 3, .orig_video_cols = 80, .orig_video_lines = 25,
				   .orig_video_isVGA = VIDEO_TYPE_VGAC, .orig_video_points = 16 };

/* fbmem.c: bits of colour a mode carries */
int fb_get_color_depth(struct fb_var_screeninfo *var, struct fb_fix_screeninfo *fix)
{
	if (fix->visual == FB_VISUAL_MONO01 || fix->visual == FB_VISUAL_MONO10)
		return 1;
	if (var->green.length == var->blue.length && var->green.length == var->red.length &&
	    var->green.offset == var->blue.offset && var->green.offset == var->red.offset)
		return var->green.length;
	return var->green.length + var->red.length + var->blue.length;
}

void fb_pad_aligned_buffer(u8 *dst, u32 d_pitch, const u8 *src, u32 s_pitch, u32 height)
{
	__fb_pad_aligned_buffer(dst, d_pitch, src, s_pitch, height);
}

/* ---- deferred I/O: GPUWIN has no user mapping of the frame buffer ---------- */

int fb_deferred_io_init(struct fb_info *info)
{
	(void)info;
	return 0;
}

void fb_deferred_io_open(struct fb_info *info, struct inode *inode, struct file *file)
{
	(void)info;
	(void)inode;
	(void)file;
}

void fb_deferred_io_release(struct fb_info *info)
{
	(void)info;
}

void fb_deferred_io_cleanup(struct fb_info *info)
{
	(void)info;
}

int fb_deferred_io_fsync(struct file *file, loff_t start, loff_t end, int datasync)
{
	(void)file;
	(void)start;
	(void)end;
	(void)datasync;
	return 0;
}

int fb_deferred_io_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	(void)info;
	(void)vma;
	return -ENOSYS;
}
