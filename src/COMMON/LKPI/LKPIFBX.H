/*
 * GPUWIN LKPI - definitions the Linux fbdev headers and drivers expect from
 * other kernel headers (asm/fb.h, asm/video.h, linux/aperture.h, ...).
 * The fbdev structures themselves come from the unmodified Linux headers
 * linux/fb.h and uapi/linux/fb.h.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPIFBX_H
#define GPUWIN_LKPIFBX_H

struct vm_area_struct;
struct file;
struct inode;
struct page;
struct backlight_device;
struct lcd_device;
struct fbcon_par;
struct videomode;

/* linux/of.h: no device tree on a PC, every lookup comes back empty */
struct device_node {
	const char *name;
	struct device_node *parent, *child, *sibling;
};
static inline struct device_node *pci_device_to_OF_node(const struct pci_dev *pdev) { (void)pdev; return NULL; }
#define for_each_child_of_node(parent, child) for ((void)(parent), (child) = NULL; (child); )
static inline void of_node_put(struct device_node *np) { (void)np; }
static inline const void *of_get_property(const struct device_node *np, const char *name, int *lenp)
{ (void)np; (void)name; if (lenp) *lenp = 0; return NULL; }

/* asm/fb.h */
#define fb_readb readb
#define fb_readw readw
#define fb_readl readl
#define fb_readq readq
#define fb_writeb writeb
#define fb_writew writew
#define fb_writel writel
#define fb_writeq writeq
#define fb_memset_io memset_io
#define fb_memcpy_fromio memcpy_fromio
#define fb_memcpy_toio memcpy_toio
#define fb_memset fb_memset_io

/* asm/video.h */
static inline bool video_is_primary_device(struct device *dev) { (void)dev; return true; }
static inline void pgprot_writecombine_dummy(void) { }

/* linux/aperture.h, linux/sysfb.h */
static inline int aperture_remove_conflicting_pci_devices(struct pci_dev *pdev, const char *name)
{ (void)pdev; (void)name; return 0; }
static inline int aperture_remove_conflicting_devices(resource_size_t b, resource_size_t s, const char *n)
{ (void)b; (void)s; (void)n; return 0; }
static inline void sysfb_disable(struct device *dev) { (void)dev; }

/* linux/backlight.h */
#define BACKLIGHT_RAW 1
#define BACKLIGHT_PLATFORM 2
#define BACKLIGHT_FIRMWARE 3

/* uapi/linux/screen_info.h: the boot display GPUWIN starts from is VGA
 * text, never a firmware frame buffer */
struct screen_info {
	u8 orig_x, orig_y;
	u16 ext_mem_k, orig_video_page;
	u8 orig_video_mode, orig_video_cols;
	u8 flags, unused2;
	u16 orig_video_ega_bx, unused3;
	u8 orig_video_lines, orig_video_isVGA;
	u16 orig_video_points;
	u16 lfb_width, lfb_height, lfb_depth;
	u32 lfb_base, lfb_size;
	u16 cl_magic, cl_offset;
	u16 lfb_linelength;
	u8 red_size, red_pos, green_size, green_pos, blue_size, blue_pos, rsvd_size, rsvd_pos;
	u16 vesapm_seg, vesapm_off, pages, vesa_attributes;
	u32 capabilities;
	u32 ext_lfb_base;
};
#define VIDEO_TYPE_MDA		0x10
#define VIDEO_TYPE_CGA		0x11
#define VIDEO_TYPE_EGAM		0x20
#define VIDEO_TYPE_EGAC		0x21
#define VIDEO_TYPE_VGAC		0x22
#define VIDEO_TYPE_VLFB		0x23
#define VIDEO_TYPE_EFI		0x70
extern struct screen_info screen_info;

/* uapi/linux/radeonfb.h */
#define ATY_RADEON_LCD_ON	0x00000001
#define ATY_RADEON_CRT_ON	0x00000002
#define FBIO_RADEON_GET_MIRROR	_IOR('@', 3, size_t)
#define FBIO_RADEON_SET_MIRROR	_IOW('@', 4, size_t)

/* GPUWIN extensions used by the front-ends */
struct fb_info;
struct fb_info *lkpi_fb_get(int index);
/* the EDID of the monitor on a frame buffer (at most 256 bytes; len 0: none) */
const u8 *lkpi_fb_edid(const struct fb_info *info, int *len);
/* the EDID of the frame buffer registered next */
void lkpi_edid_note(const u8 *edid, int len);
int lkpi_fb_count(void);
void lkpi_fb_set_option(const char *driver, const char *option);

#endif /* GPUWIN_LKPIFBX_H */
