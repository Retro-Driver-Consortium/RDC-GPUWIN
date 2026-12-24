/*
 * GPUWIN bare-metal test kernel.
 *
 * Starts the ported Linux framebuffer drivers through LKPI, sets a list of
 * modes, draws with the driver's accelerated operations, checks the result
 * in video memory and asks the host (test/bm/RUN.PY) for a screenshot after
 * each mode. Lines starting with "EXPECT" tell the host which colour must
 * appear where on the screenshot.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/fb.h>
#include "../../src/COMMON/GWOS/GWOS.H"
#include "../../src/COMMON/CORE/GWMODE.H"
#include "../../src/COMMON/CORE/GWCORE.H"
#include "../../src/COMMON/SND/GWSND.H"
#include "../../src/COMMON/CORE/GWKMS.H"
/* only in kernels with the DRM core */
extern int gwkms_is_kms(struct fb_info *info) __attribute__((weak));

void gwos_bm_init(void *mbi);
void gwos_bm_exit(int code) __noreturn;

extern const struct lkpi_initcall __start_lkpi_init[], __stop_lkpi_init[];

static int passed, failed;

static void check(int ok, const char *what)
{
	if (ok) {
		passed++;
	} else {
		failed++;
		printk("FAIL %s\n", what);
	}
}

static u32 pixel_value(struct fb_info *info, int color)
{
	u32 v = color;

	if (info->fix.visual == FB_VISUAL_TRUECOLOR || info->fix.visual == FB_VISUAL_DIRECTCOLOR)
		v = ((u32 *)info->pseudo_palette)[color];
	/* (matroxfb keeps two pixels of 16 bits in one) */
	return info->var.bits_per_pixel == 15 || info->var.bits_per_pixel == 16 ? v & 0xffff : v;
}

static u32 read_pixel(struct fb_info *info, int x, int y)
{
	u8 *p = (u8 *)info->screen_base + y * info->fix.line_length + x * (info->var.bits_per_pixel / 8);

	switch (info->var.bits_per_pixel) {
	case 8:
		return p[0];
	case 15:
	case 16:
		return p[0] | p[1] << 8;
	case 24:
		return p[0] | p[1] << 8 | p[2] << 16;
	default:
		return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24;
	}
}

static int check_rect(struct fb_info *info, int x, int y, int w, int h, u32 v)
{
	int i, j;
	u32 mask = info->var.bits_per_pixel >= 32 ? 0x00ffffff :
		   info->var.bits_per_pixel == 24 ? 0xffffff : (1u << info->var.bits_per_pixel) - 1;

	for (j = y; j < y + h; j += (h > 8 ? h / 8 : 1))
		for (i = x; i < x + w; i += (w > 8 ? w / 8 : 1))
			if ((read_pixel(info, i, j) & mask) != (v & mask)) {
				printk("  pixel %d,%d = %08x, want %08x\n", i, j, read_pixel(info, i, j), v);
				return 0;
			}
	return 1;
}

static void expect(struct fb_info *info, int x, int y, int color)
{
	printk("EXPECT %d %d %u %u %u\n", x, y, info->cmap.red[color] >> 8, info->cmap.green[color] >> 8,
	       info->cmap.blue[color] >> 8);
}

static void fill(struct fb_info *info, int x, int y, int w, int h, int color)
{
	struct fb_fillrect r = { x, y, w, h, color, ROP_COPY };

	info->fbops->fb_fillrect(info, &r);
}

static unsigned int refresh_hz_x100(const struct fb_var_screeninfo *v)
{
	u64 htot = v->xres + v->left_margin + v->right_margin + v->hsync_len;
	u64 vtot = v->yres + v->upper_margin + v->lower_margin + v->vsync_len;

	if (!v->pixclock || !htot || !vtot)
		return 0;
	return (unsigned int)(100000000000000ULL / ((u64)v->pixclock * htot * vtot));
}

static void wait_ms(unsigned int ms)
{
	gwos_msleep(ms);
}

struct bm_mode { unsigned short w, h; unsigned char bpp; unsigned short hz; };

/* 24 bits of red, green and blue as a pixel of the core's mode */
static u32 core_px(const struct gwcore_cur *c, u32 rgb)
{
	if (c->mode.bpp > 16)
		return rgb;
	return c->green_mask == 0x03e0 ? (rgb >> 9 & 0x7c00) | (rgb >> 6 & 0x03e0) | (rgb >> 3 & 0x1f) :
		(rgb >> 8 & 0xf800) | (rgb >> 5 & 0x07e0) | (rgb >> 3 & 0x1f);
}

static void core_put(u8 *line, unsigned int x, const struct gwcore_cur *c, u32 rgb)
{
	u32 v = core_px(c, rgb);

	if (c->mode.bpp == 32) {
		((volatile u32 *)line)[x] = v;
	} else if (c->mode.bpp == 24) {
		((volatile u8 *)line)[x * 3] = v;
		((volatile u8 *)line)[x * 3 + 1] = v >> 8;
		((volatile u8 *)line)[x * 3 + 2] = v >> 16;
	} else {
		((volatile u16 *)line)[x] = v;
	}
}

/* the interface the Windows front-ends use: arbitrary colours, GDI ROPs,
 * Windows AND/XOR cursor with transparent and inverted pixels */
static void test_gwcore(void)
{
	static struct gwcore_mode modes[GWCORE_MAX_MODES];
	static u8 and_mask[32 * 4], xor_mask[32 * 4];
	static const u8 glyph[2 * 8] = { 0xf0, 0x0f, 0xf0, 0x0f, 0xf0, 0x0f, 0xf0, 0x0f,
					 0x0f, 0xf0, 0x0f, 0xf0, 0x0f, 0xf0, 0x0f, 0xf0 };
	static const struct bm_mode big[] = {
		{ 1024, 768, 32, 75 }, { 800, 600, 32, 60 }, { 1024, 768, 24, 75 }, { 800, 600, 24, 60 },
		{ 1024, 768, 16, 75 }, { 800, 600, 16, 60 }, { 800, 600, 15, 60 },
	};
	struct gwcore_info gi;
	struct gwcore_cur cur;
	struct fb_info *info = lkpi_fb_get(0);
	int n, i, r;

	printk("MODE gwcore 1024x768-32@75\n");
	gi.size = sizeof(gi);
	check(gwcore_info(0, &gi) == 0, "gwcore_info");
	printk("  %s, %04x:%04x, driver %s, caps %x, %u KB\n", gi.name, gi.vendor, gi.device, gi.driver,
	       gi.caps, gi.fb_size >> 10);
	n = gwcore_modes(0, 0, modes, GWCORE_MAX_MODES);
	printk("  %d modes\n", n);
	check(n > 0, "gwcore_modes");
	/* less for adapters with less memory, a short pitch or fewer depths */
	for (i = 0, r = -1; i < ARRAY_SIZE(big) && r; i++)
		r = gwcore_set_mode(0, big[i].w, big[i].h, big[i].bpp, big[i].hz, &cur);
	check(r == 0, "gwcore_set_mode");
	printk("  set %ux%u-%u, pitch %u, %u.%02u Hz, masks %06x %06x %06x\n", cur.mode.w, cur.mode.h,
	       cur.mode.bpp, cur.pitch, cur.mode.hz_x100 / 100, cur.mode.hz_x100 % 100, cur.red_mask,
	       cur.green_mask, cur.blue_mask);
	gwcore_fill(0, 0, 0, cur.mode.w, cur.mode.h, 0x000000, 13);
	gwcore_fill(0, 100, 100, 200, 100, core_px(&cur, 0x3366cc), 13);    /* R2_COPYPEN */
	check(gwcore_fill(0, 150, 150, 50, 20, 0xffffff, 7) != 0, "gwcore refuses XOR fills");
	gwcore_fill(0, 150, 150, 50, 20, core_px(&cur, 0xcc9933), 13);
	gwcore_copy(0, 400, 100, 100, 100, 200, 100);
	gwcore_mono(0, 100, 300, 16, 8, glyph, 2, core_px(&cur, 0xff8000), core_px(&cur, 0x004000));
	gwcore_sync(0);
	check(read_pixel(info, 120, 120) == core_px(&cur, 0x3366cc), "gwcore fill colour");
	check(read_pixel(info, 160, 160) == core_px(&cur, 0xcc9933), "gwcore second fill");
	check(read_pixel(info, 420, 120) == core_px(&cur, 0x3366cc) && read_pixel(info, 460, 160) == core_px(&cur, 0xcc9933),
	      "gwcore copy");
	check(read_pixel(info, 100, 300) == core_px(&cur, 0xff8000) && read_pixel(info, 104, 300) == core_px(&cur, 0x004000) &&
	      read_pixel(info, 112, 300) == core_px(&cur, 0xff8000) && read_pixel(info, 100, 304) == core_px(&cur, 0x004000), "gwcore mono");
	/* transparent colour expansion (glue mono_trans): over the first fill,
	 * the glyph's clear bits keep the fill's colour */
	if (gi.caps & GW_CAP_MONO_TRANS) {
		check(gwcore_mono(0, 110, 110, 16, 8, glyph, 2, core_px(&cur, 0x00ff00), GW_MONO_TRANSPARENT) == 0,
		      "gwcore transparent mono");
		gwcore_sync(0);
		check(read_pixel(info, 110, 110) == core_px(&cur, 0x00ff00) && read_pixel(info, 114, 110) == core_px(&cur, 0x3366cc) &&
		      read_pixel(info, 122, 110) == core_px(&cur, 0x00ff00) && read_pixel(info, 110, 114) == core_px(&cur, 0x3366cc),
		      "gwcore transparent mono pixels");
	} else {
		check(gwcore_mono(0, 110, 110, 16, 8, glyph, 2, core_px(&cur, 0x00ff00), GW_MONO_TRANSPARENT) != 0,
		      "no transparent mono: refused");
	}
	/* drawing straight into the frame buffer, as GDI's own drawing does: at
	 * the kernel address, flushed where the driver wants that */
	{
		u8 *fb = gi.fb_virt;
		unsigned int x, y;

		check(fb != NULL, "gwcore frame buffer address");
		if (fb) {
			for (y = 500; y < 540; y++)
				for (x = 600; x < 680; x++)
					core_put(fb + cur.offset + y * cur.pitch, x, &cur, 0xa0ff40);
			if (gi.caps & GW_CAP_FLUSH)
				check(gwcore_flush(0, 600, 500, 80, 40) == 0, "gwcore_flush");
			printk("EXPECT 640 520 160 255 64\n");
		}
	}
	/* 32x32 cursor: left half black, right half white, top 8 rows inverted,
	 * bottom 8 rows transparent */
	for (i = 0; i < 32; i++) {
		u8 a = i < 8 ? 0xff : i >= 24 ? 0xff : 0x00;
		u8 x0 = i < 8 ? 0xff : 0x00, x1 = i < 8 ? 0xff : i >= 24 ? 0x00 : 0xff;

		and_mask[i * 4] = and_mask[i * 4 + 1] = and_mask[i * 4 + 2] = and_mask[i * 4 + 3] = a;
		xor_mask[i * 4] = xor_mask[i * 4 + 1] = x0;
		xor_mask[i * 4 + 2] = xor_mask[i * 4 + 3] = x1;
	}
	printk("EXPECT 250 120 51 102 204\n");   /* fill colour beside the cursor */
	printk("EXPECT 460 160 204 153 51\n");   /* copied second fill */
	if ((gi.caps & GW_CAP_CURSOR) && (gi.caps & GW_CAP_CURSOR_NOINV)) {
		/* a cursor that cannot invert refuses the shape; without the
		 * inverted rows (transparent there) it takes it */
		check(gwcore_cursor_shape(0, 32, 32, 0, 0, and_mask, xor_mask) != 0, "inverting shape refused");
		for (i = 0; i < 8; i++)
			xor_mask[i * 4] = xor_mask[i * 4 + 1] = xor_mask[i * 4 + 2] = xor_mask[i * 4 + 3] = 0;
		check(gwcore_cursor_shape(0, 32, 32, 0, 0, and_mask, xor_mask) == 0, "gwcore cursor shape");
		gwcore_cursor_move(0, 120, 110);
		gwcore_cursor_show(0, 1);
		printk("EXPECT 130 112 51 102 204\n");   /* transparent top rows */
		printk("EXPECT 125 125 0 0 0\n");        /* black half */
		printk("EXPECT 145 125 255 255 255\n");  /* white half */
		printk("EXPECT 130 139 51 102 204\n");   /* transparent bottom rows */
	} else if (gi.caps & GW_CAP_CURSOR) {
		check(gwcore_cursor_shape(0, 32, 32, 0, 0, and_mask, xor_mask) == 0, "gwcore cursor shape");
		gwcore_cursor_move(0, 120, 110);
		gwcore_cursor_show(0, 1);
		printk("EXPECT 130 112 204 153 51\n");   /* inverted fill under the top rows */
		printk("EXPECT 125 125 0 0 0\n");        /* black half */
		printk("EXPECT 145 125 255 255 255\n");  /* white half */
		printk("EXPECT 130 139 51 102 204\n");   /* transparent bottom rows */
	} else {
		check(gwcore_cursor_shape(0, 32, 32, 0, 0, and_mask, xor_mask) != 0, "no cursor: refused");
		printk("  no hardware cursor\n");
	}
	printk("SHOT gwcore\n");
	gwos_msleep(1500);

	/* back to the state the BIOS left: 80x25 text, as before atyfb */
	check(gwcore_restore(0) == 0, "gwcore_restore");
	printk("EXPECTSIZE 720 400\n");
	printk("SHOT restore-text\n");
	gwos_msleep(1500);
	/* and a mode again after that */
	/* 16 bpp, or 15 where the chip has no 5-6-5 (Riva 128), or 32 where
	 * it has neither (bochs) */
	check(gwcore_set_mode(0, 800, 600, 16, 60, &cur) == 0 || gwcore_set_mode(0, 800, 600, 15, 60, &cur) == 0 ||
	      gwcore_set_mode(0, 800, 600, 32, 60, &cur) == 0, "gwcore_set_mode after restore");
	/* 16 bpp is 5-6-5, or 5-5-5 where the chip has only that (Riva 128) */
	{
		int rgb555 = cur.mode.format == GW_FMT_RGB555, bpp32 = cur.mode.bpp == 32;

		gwcore_fill(0, 0, 0, 800, 600, bpp32 ? 0xff0000 : rgb555 ? 0x7c00 : 0xf800, 13);
		/* a colour a 6-bit DAC would get wrong: the 8-bit DAC is back */
		gwcore_fill(0, 0, 0, 200, 600, bpp32 ? 0x848284 : rgb555 ? 0x4210 : 0x8410, 13);
		gwcore_sync(0);
		printk("EXPECTSIZE 800 600\n");
		printk("EXPECT 400 300 255 0 0\n");
		printk(rgb555 ? "EXPECT 100 300 132 132 132\n" : "EXPECT 100 300 132 130 132\n");
	}
	printk("SHOT after-restore-800x600-16\n");
	gwos_msleep(1500);
}

/* two monitors: one desktop side by side and below each other, one of them
 * alone, the same picture on both; the hardware pointer goes over */
static void test_monitors(void)
{
	static struct gwcore_mode modes[GWCORE_MAX_MODES];
	static struct gwcore_display d[8];
	static u8 a[32 * 4], x[32 * 4];
	struct gwcore_info gi;
	struct gwcore_cur c;
	int n = gwcore_displays(0, d, 8), i, k, found;

	printk("MODE monitors\n");
	check(n >= 1, "gwcore_displays");
	for (i = 0; i < n; i++)
		printk("  monitor %d: %s, EDID %u bytes, %s %ux%u at %d,%d\n", i, d[i].connector, d[i].edid_len,
		       d[i].on ? "on" : "off", d[i].w, d[i].h, d[i].x, d[i].y);
	if (n < 2)
		return;
	gi.size = sizeof(gi);
	gwcore_info(0, &gi);
	memset(x, 0, sizeof(x));                /* a black square */
	memset(a, 0, sizeof(a));
	for (k = GW_LAYOUT_RIGHT; k <= GW_LAYOUT_BELOW; k++) {
		unsigned w = k == GW_LAYOUT_RIGHT ? 2048 : 1024, h = k == GW_LAYOUT_RIGHT ? 768 : 1536;

		check(gwcore_set_layout(0, k, 0) == 0, "one desktop over both");
		n = gwcore_modes(0, 0, modes, GWCORE_MAX_MODES);
		for (i = found = 0; i < n; i++)
			found |= modes[i].w == w && modes[i].h == h && modes[i].bpp == 32 && modes[i].hz == 60;
		check(found, "its size is in the mode list");
		for (i = 0; i < n && k == GW_LAYOUT_RIGHT; i++)
			if (modes[i].layout == k && modes[i].bpp == 32 && modes[i].hz == 60)
				printk("  %ux%u@%u\n", modes[i].w, modes[i].h, modes[i].hz);
		check(gwcore_set_mode(0, w, h, 32, 60, &c) == 0 && c.mode.w == w && c.mode.h == h, "its mode");
		gwcore_displays(0, d, 8);
		check(d[0].on && d[1].on && !d[0].x && !d[0].y && d[1].x == (int)w - 1024 && d[1].y == (int)h - 768 &&
		      d[1].w == 1024 && d[1].h == 768, "where each monitor is");
		gwcore_fill(0, 0, 0, w, h, 0x800000, 13);
		gwcore_fill(0, w - 1024, h - 768, 1024, 768, 0x0000ff, 13);
		gwcore_fill(0, w - 1024 + 500, h - 768 + 300, 100, 100, 0x00ff00, 13);
		if (gi.caps & GW_CAP_CURSOR) {
			gwcore_cursor_shape(0, 32, 32, 0, 0, a, x);
			gwcore_cursor_move(0, w - 1024 + 200, h - 768 + 200);
			gwcore_cursor_show(0, 1);
		}
		gwcore_sync(0);
		gwcore_flush(0, 0, 0, w, h);
		printk("EXPECTSIZE 1024 768\nEXPECT 210 210 128 0 0\nEXPECT 550 350 128 0 0\n");
		printk("SHOT0 monitors-%d-first\n", k);
		gwos_msleep(1200);
		printk("EXPECTSIZE 1024 768\nEXPECT 100 100 0 0 255\nEXPECT 550 350 0 255 0\n");
		if (gi.caps & GW_CAP_CURSOR)
			printk("EXPECT 210 210 0 0 0\n");
		printk("SHOT1 monitors-%d-second\n", k);
		gwos_msleep(1200);
	}
	check(gwcore_set_layout(0, GW_LAYOUT_ONLY, 7) != 0, "a monitor that is not there: refused");
	check(gwcore_set_layout(0, GW_LAYOUT_ONLY, 1) == 0 && gwcore_set_mode(0, 800, 600, 32, 60, &c) == 0, "only the second");
	gwcore_displays(0, d, 8);
	check(!d[0].on && d[1].on && !d[1].x && d[1].w == 800, "the first is dark");
	gwcore_fill(0, 0, 0, 800, 600, 0xffff00, 13);
	gwcore_sync(0);
	gwcore_flush(0, 0, 0, 800, 600);
	printk("EXPECTSIZE 800 600\nEXPECT 400 300 255 255 0\nSHOT1 monitors-only-second\n");
	gwos_msleep(1200);
	check(gwcore_set_layout(0, GW_LAYOUT_SAME, 0) == 0 && gwcore_set_mode(0, 1024, 768, 32, 60, &c) == 0, "the same on both");
	gwcore_fill(0, 0, 0, 1024, 768, 0x00ffff, 13);
	if (gi.caps & GW_CAP_CURSOR)
		gwcore_cursor_move(0, 200, 200);
	gwcore_sync(0);
	gwcore_flush(0, 0, 0, 1024, 768);
	for (i = 0; i < 2; i++) {
		printk("EXPECTSIZE 1024 768\nEXPECT 500 500 0 255 255\n");
		if (gi.caps & GW_CAP_CURSOR)
			printk("EXPECT 210 210 0 0 0\n");
		printk("SHOT%d monitors-same-%d\n", i, i);
		gwos_msleep(1200);
	}
	if (gi.caps & GW_CAP_CURSOR)
		gwcore_cursor_show(0, 0);
}

/*
 * The monitor's sound (SND/GWSND.C), on a card with an HD Audio function (test/qemu/gw_hda.c):
 * a saw tooth of 48 kHz, 16 bits, whose left samples count up by one; the codec's file must
 * have them without a gap (test/bm/SNDCHECK.PY).
 */
static void test_sound(void)
{
	static struct { GWSND_REQ r; union { GWSND_OUT o[GWSND_OUTS]; short s[4096]; } u; } x;
	unsigned given = 0, k, was = 0, back = 0;
	gw_u64 t;

	x.r.magic = GWSND_MAGIC;
	x.r.op = GWSND_QUERY;
	gwsnd_request(0, &x.r, sizeof(x));
	if (x.r.result == GWSND_E_NONE) {
		printk("sound: none on this card\n");
		return;
	}
	check(x.r.result == GWSND_OK && x.r.n >= 1, "sound: the outputs");
	for (k = 0; k < x.r.n; k++)
		printk("sound: %s, monitor %d, %d channels, rates %x\n", x.u.o[k].name, x.u.o[k].present, x.u.o[k].channels,
		       x.u.o[k].rates);
	x.r.op = GWSND_OPEN;
	x.r.out = 0;
	x.r.rate = 48000;
	x.r.bits = 16;
	x.r.channels = 2;
	gwsnd_request(0, &x.r, sizeof(x));
	check(x.r.result == GWSND_OK, "sound: open");
	gwsnd_request(0, &x.r, sizeof(x));
	check(x.r.result == GWSND_E_BUSY, "sound: only once");
	t = gwos_time_ns();
	while (given < 96000 && gwos_time_ns() - t < 6000000000ULL) {
		unsigned n = 96000 - given < 2048 ? 96000 - given : 2048;

		for (k = 0; k < n; k++) {
			x.u.s[2 * k] = (short)(given + k + 1);
			x.u.s[2 * k + 1] = (short)-(given + k + 1);
		}
		x.r.op = GWSND_WRITE;
		x.r.n = n * 4;
		x.r.channels = 0;
		gwsnd_request(0, &x.r, sizeof(x));
		given += x.r.n / 4;
		if (x.r.pos < was)
			back = 1;
		was = x.r.pos;
		gwos_msleep(5);
	}
	check(given == 96000, "sound: two seconds taken");
	for (k = 0; k < 200 && was < 96000 * 4; k++) {
		x.r.op = GWSND_POS;
		gwsnd_request(0, &x.r, sizeof(x));
		if (x.r.pos < was)
			back = 1;
		was = x.r.pos;
		gwos_msleep(5);
	}
	printk("sound: %u ms, position %u of %u\n", (unsigned)((gwos_time_ns() - t) / 1000000), was, 96000 * 4);
	check(was == 96000 * 4 && !back, "sound: played to the end, the position only forwards");
	x.r.op = GWSND_RESET;
	gwsnd_request(0, &x.r, sizeof(x));
	check(x.r.result == GWSND_OK && !x.r.pos && !x.r.queued, "sound: reset");
	x.r.op = GWSND_CLOSE;
	gwsnd_request(0, &x.r, sizeof(x));
	check(x.r.result == GWSND_OK, "sound: close");
	gwsnd_stop();
}

static void test_mode(struct fb_info *info, const struct bm_mode *bm)
{
	char mode[32];
	static const u8 glyph[16] = { 0xff, 0x81, 0xbd, 0xa5, 0xa5, 0xbd, 0x81, 0xff,
				      0x18, 0x3c, 0x7e, 0xff, 0xff, 0x7e, 0x3c, 0x18 };
	struct fb_var_screeninfo var = info->var;
	struct fb_copyarea ca;
	struct fb_image img;
	struct fb_cursor cur;
	int cursor_ok;
	static u8 cimg[16 * 2], cmsk[16 * 2];
	static u8 gbuf[16 * 8] __aligned(4);
	int r, i, ok;
	unsigned int hz, want;

	snprintf(mode, sizeof(mode), "%ux%u-%u@%u", bm->w, bm->h, bm->bpp, bm->hz);
	printk("MODE %s\n", mode);
	(void)var;
	info->var.accel_flags = FB_ACCELF_TEXT;
	r = gw_mode_set(info, bm->w, bm->h, bm->bpp, bm->hz);
	if (r == -EINVAL && gwkms_is_kms && gwkms_is_kms(info)) {
		/* a DRM driver's own limits (its test commit refused the mode) */
		printk("SKIP %s: not offered by the adapter\n", mode);
		return;
	}
	want = bm->hz;
	if (r == -EINVAL && want != 60) {
		/* a driver for panels has one rate */
		r = gw_mode_set(info, bm->w, bm->h, bm->bpp, 60);
		if (!r) {
			want = 60;
			printk("  %u Hz is not offered, 60 Hz instead\n", bm->hz);
		}
	}
	check(r == 0, "gw_mode_set");
	if (r) {
		printk("  gw_mode_set returned %d\n", r);
		return;
	}
	hz = refresh_hz_x100(&info->var);
	check(hz + want >= want * 100u && hz <= want * 100u + want, "exact refresh rate");
	printk("  set %ux%u-%u, line %u, pixclock %u ps, refresh %u.%02u Hz, visual %u, accel %u\n",
	       info->var.xres, info->var.yres, info->var.bits_per_pixel, info->fix.line_length,
	       info->var.pixclock, hz / 100, hz % 100, info->fix.visual, info->var.accel_flags);

	/* clear, then four filled rectangles */
	fill(info, 0, 0, info->var.xres, info->var.yres, 0);
	fill(info, 16, 16, 120, 80, 1);
	fill(info, 152, 16, 120, 80, 2);
	fill(info, 288, 16, 120, 80, 4);
	fill(info, 424, 16, 120, 80, 15);
	if (info->fbops->fb_sync)
		info->fbops->fb_sync(info);
	ok = check_rect(info, 16, 16, 120, 80, pixel_value(info, 1)) &&
	     check_rect(info, 152, 16, 120, 80, pixel_value(info, 2)) &&
	     check_rect(info, 288, 16, 120, 80, pixel_value(info, 4)) &&
	     check_rect(info, 424, 16, 120, 80, pixel_value(info, 15)) &&
	     check_rect(info, 0, 0, 16, 16, pixel_value(info, 0));
	check(ok, "fillrect");

	/* screen to screen copy, then an overlapping copy downwards */
	ca = (struct fb_copyarea){ .dx = 16, .dy = 120, .width = 528, .height = 80, .sx = 16, .sy = 16 };
	info->fbops->fb_copyarea(info, &ca);
	ca = (struct fb_copyarea){ .dx = 16, .dy = 140, .width = 528, .height = 80, .sx = 16, .sy = 120 };
	info->fbops->fb_copyarea(info, &ca);
	if (info->fbops->fb_sync)
		info->fbops->fb_sync(info);
	ok = check_rect(info, 16, 140, 120, 80, pixel_value(info, 1)) &&
	     check_rect(info, 152, 140, 120, 80, pixel_value(info, 2)) &&
	     check_rect(info, 424, 140, 120, 80, pixel_value(info, 15));
	check(ok, "copyarea");

	/* monochrome expansion: 8x16 glyphs, foreground 14, background 1; rows
	 * as the driver wants them (pixmap.scan_align), as fbcon passes them */
	{
		int al = info->pixmap.scan_align > 1 ? info->pixmap.scan_align : 1;

		memset(gbuf, 0, sizeof(gbuf));
		for (i = 0; i < 16; i++)
			gbuf[i * al] = glyph[i];
	}
	img = (struct fb_image){ .dx = 16, .dy = 240, .width = 8, .height = 16, .fg_color = 14,
				 .bg_color = 1, .depth = 1, .data = (const char *)gbuf };
	for (i = 0; i < 32; i++) {
		img.dx = 16 + i * 8;
		info->fbops->fb_imageblit(info, &img);
	}
	if (info->fbops->fb_sync)
		info->fbops->fb_sync(info);
	ok = read_pixel(info, 16, 240) == pixel_value(info, 14) &&
	     read_pixel(info, 17, 241) == pixel_value(info, 1) &&
	     read_pixel(info, 18, 242) == pixel_value(info, 14) &&
	     read_pixel(info, 16 + 31 * 8 + 3, 240 + 11) == pixel_value(info, 14) &&
	     read_pixel(info, 16 + 31 * 8, 240 + 8) == pixel_value(info, 1);
	check(ok, "imageblit");

	/* hardware cursor: 16x16 block, white with a black frame, at 600,300 */
	for (i = 0; i < 16; i++) {
		cimg[i * 2] = (i == 0 || i == 15) ? 0xff : 0x80;
		cimg[i * 2 + 1] = (i == 0 || i == 15) ? 0xff : 0x01;
		cmsk[i * 2] = 0xff;
		cmsk[i * 2 + 1] = 0xff;
	}
	memset(&cur, 0, sizeof(cur));
	cur.set = FB_CUR_SETALL;
	cur.enable = 1;
	cur.rop = ROP_COPY;
	cur.mask = (const char *)cmsk;
	cur.image.dx = 600;
	cur.image.dy = 300;
	cur.image.width = 16;
	cur.image.height = 16;
	cur.image.fg_color = 0;
	cur.image.bg_color = 15;
	cur.image.depth = 1;
	cur.image.data = (const char *)cimg;
	cursor_ok = 0;
	if (info->fbops->fb_cursor) {
		r = info->fbops->fb_cursor(info, &cur);
		if (r == -ENODEV)
			printk("SKIP cursor: the adapter has none\n");
		else
			check(r == 0, "cursor");
		cursor_ok = r == 0;
	}

	expect(info, 70, 50, 1);
	expect(info, 200, 50, 2);
	expect(info, 340, 50, 4);
	expect(info, 480, 50, 15);
	expect(info, 70, 180, 1);
	expect(info, 480, 180, 15);
	expect(info, 5, 5, 0);
	expect(info, 200, 51, 2);       /* an odd line, */
	expect(info, 200, 110, 0);      /* the end of the bars: every line in its place */
	if (cursor_ok) {
		expect(info, 600, 300, 0);
		expect(info, 607, 307, 15);
	}
	printk("SHOT %s\n", mode);
	wait_ms(1500);
}

/* DRM debug categories, when the kernel has the DRM core (-DGW_DRM_DEBUG=mask) */
extern unsigned long __drm_debug __attribute__((weak));
/* BMDRM.C, in DRM builds: GWDRM, the path of user-mode drivers */
void bm_drm_test(void (*check)(int ok, const char *what)) __attribute__((weak));

/* the main stack (START.S): its use is measured, since Windows' kernel
 * stacks are small (12 KB on x86 NT) and probes run on them */
extern char bm_stack_top[];
#define BM_STACK_SIZE 262144

static void bm_stack_fill(void)
{
	char *p = bm_stack_top - BM_STACK_SIZE, *sp = (char *)__builtin_frame_address(0) - 1024;

	for (; p < sp; p++)
		*p = (char)0xcc;
}

static unsigned long bm_stack_used(void)
{
	char *p = bm_stack_top - BM_STACK_SIZE;

	while (p < bm_stack_top && *p == (char)0xcc)
		p++;
	return (unsigned long)(bm_stack_top - p);
}

/* the first 1 KB (the real-mode interrupt vectors) is mapped here, where
 * Windows faults: a write through a NULL pointer would go unseen, so the
 * bytes are compared at the end */
static u8 bm_low[1024];

static void bm_low_save(void)
{
	memcpy(bm_low, (const void *)0, sizeof(bm_low));
}

static int bm_low_check(void)
{
	const volatile u8 *low = (const volatile u8 *)0;
	unsigned int i;

	for (i = 0; i < sizeof(bm_low); i++)
		if (low[i] != bm_low[i]) {
			printk("written through a NULL pointer: byte %03x (%02x, was %02x)\n", i, low[i],
			       bm_low[i]);
			return 0;
		}
	return 1;
}

void bm_main(u32 magic, void *mbi)
{
	static const struct bm_mode modes[] = {
		{ 640, 480, 8, 60 }, { 800, 600, 16, 75 }, { 1024, 768, 32, 85 }, { 1280, 1024, 16, 60 },
		{ 1024, 768, 15, 70 }, { 800, 600, 24, 85 }, { 1152, 864, 16, 75 }, { 640, 480, 8, 120 },
		{ 800, 600, 16, 100 }, { 1024, 768, 8, 100 }, { 800, 600, 8, 60 }, { 800, 600, 15, 60 },
	};
	static struct gw_mode list[4096];
	int nlist;
	const struct lkpi_initcall *ic;
	struct fb_info *info;
	unsigned int i;

	gwos_bm_init(mbi);
	printk("GPUWIN bare-metal test (multiboot %08x)\n", magic);
	(void)ic;
#ifdef GW_DRM_DEBUG
	if (&__drm_debug)
		__drm_debug = GW_DRM_DEBUG;
#endif
	bm_stack_fill();
	bm_low_save();
	printk("gwcore_init: %d adapter(s)\n", gwcore_init());
	printk("main stack used by the probe: %lu bytes\n", bm_stack_used());
	info = lkpi_fb_get(0);
	if (!info) {
		printk("RESULT pass=0 fail=1 (no frame buffer)\n");
		gwos_bm_exit(1);
	}
	printk("fb0: %s, VRAM %u KB at %08lx, MMIO %08lx\n", info->fix.id, info->fix.smem_len >> 10,
	       info->fix.smem_start, info->fix.mmio_start);
	info->var.accel_flags = FB_ACCELF_TEXT;
	{
		struct gw_limits lim;

		gw_mode_limits(info, 0, &lim);
		nlist = gw_mode_list(info, &lim, list, ARRAY_SIZE(list));
	}
	printk("mode list: %d modes\n", nlist);
	for (i = 0; i < (unsigned int)nlist; i++)
		if (list[i].bpp == 16 && (list[i].w == 640 || list[i].w == 1024 || list[i].w == 1280))
			printk("  %ux%u-%u @ %u Hz (%u.%02u Hz, %u kHz, timing %u)\n", list[i].w, list[i].h,
			       list[i].bpp, list[i].hz, list[i].hz_x100 / 100, list[i].hz_x100 % 100,
			       list[i].pixclock_khz, list[i].timing);
	check(nlist > 0, "mode list");
	for (i = 0; i < ARRAY_SIZE(modes); i++) {
		int j, have = 0;

		/* a depth the driver does not have (radeonfb: no 24 bpp) is not
		 * in GWCORE's list, so Windows never asks for it */
		for (j = 0; j < nlist && !have; j++)
			have = list[j].bpp == modes[i].bpp;
		/* a driver of one size (chipsfb) is asked for that one */
		for (j = 1; j < nlist && list[j].w == list[0].w && list[j].h == list[0].h; j++)
			;
		if (have && j >= nlist && (list[0].w != modes[i].w || list[0].h != modes[i].h)) {
			printk("SKIP %ux%u-%u: the driver has one size\n", modes[i].w, modes[i].h, modes[i].bpp);
			continue;
		}
		if (!have) {
			printk("SKIP %ux%u-%u: no %u bpp modes\n", modes[i].w, modes[i].h, modes[i].bpp,
			       modes[i].bpp);
			continue;
		}
		test_mode(info, &modes[i]);
	}
	test_gwcore();
	test_monitors();
	test_sound();
	if (bm_drm_test)
		bm_drm_test(check);
	check(bm_low_check(), "nothing written through a NULL pointer");
	printk("RESULT pass=%d fail=%d\n", passed, failed);
	gwos_bm_exit(failed ? 1 : 0x10);
}
