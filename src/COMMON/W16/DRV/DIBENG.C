/*
 * GPUWIN - DIB engine mode (Windows 95/98/ME).
 *
 * With a linear frame buffer GPUWIN runs as a DIB engine mini driver, like
 * the display drivers of Windows 9x itself: the drawing entry points jump
 * to DIBENG.DLL (entry.asm, dibe_tab), which draws straight into the frame
 * buffer, and the screen PDEVICE is a DIBENGINE structure describing it.
 * GPUWIN keeps the mode setting, the palette, the screen switches and its
 * escapes.  This is what DirectDraw requires (a 4.0 driver with
 * C1_DIBENGINE and a DIBENGINE PDEVICE of type 'RP'), and DIB sections,
 * WinG and Video for Windows draw at DIB engine speed.
 *
 * Without a linear frame buffer (banked or VGA modes), below 8 bits per
 * pixel, on Windows 3.x or with DibEngine=0 in [GPUWIN], GPUWIN draws with
 * its own code as before.
 */
#include "DRV.H"

int vbe_lfb_possible(void);

#ifndef OLDWIN

extern WORD  __far __pascal GetModuleHandle(LPSTR);
extern DWORD __far __pascal GetProcAddress(WORD, LPSTR);
typedef WORD (__far __pascal *PLOADLIBRARY)(LPSTR);

BYTE dibeng_on;                     /* the DIB engine draws */
#pragma aux dibeng_on "*"
WORD dib_palettized;                /* extra argument of DIB_DibBltExt */
#pragma aux dib_palettized "*"
DWORD dibe_tab[DT_COUNT];            /* DIBENG.DLL entry points (entry.asm) */
#pragma aux dibe_tab "*"

static const WORD dib_ord[DT_COUNT] = {
    1, 2, 6, 402, 8, 9, 400, 11, 12, 13, 14, 15, 16, 17, 18, 401, 20, 21,
    406, 407, 408, 404, 27, 28, 29, 30, 101, 102, 103, 104,
    5, 3, 405, 105, 106
};

typedef WORD  (__far __pascal *PF_ENABLE)(LPVOID, WORD, LPSTR, LPSTR, LPVOID);
typedef SHORT (__far __pascal *PF_CONTROL)(LPVOID, WORD, LPVOID, LPVOID);
typedef WORD  (__far __pascal *PF_SETPAL)(WORD, WORD, LPVOID, LPVOID);
typedef WORD  (__far __pascal *PF_SETPALXLAT)(LPWORD, LPVOID);
typedef void  (__far __pascal *PF_BEGIN)(LPVOID, WORD, WORD, WORD, WORD, WORD);
typedef void  (__far __pascal *PF_END)(LPVOID, WORD);

#define CURSOREXCLUDE 0x0008

static WORD dib_pdevsize;           /* DIBENGINE part of the PDEVICE */
static WORD de_sel;                 /* 16:32 selector over the frame buffer */
static DWORD de_base, de_limit;
static BYTE de_tried;
static BYTE de_access;              /* dibeng_begin nesting */

/* shadow redirection: the DIB engine draws into the cached shadow through one
   flat selector, and each drawn rectangle (reported by the DIB engine's
   BeginAccess/EndAccess around every screen access) is flushed to the frame
   buffer on the outermost EndAccess.
   The DIB engine draws with FB_ACCESS | CURSOREXCLUDE (9), GDI with other
   flags; DirectDraw's DDRAW16 takes the pointer off a surface lock with
   CURSOREXCLUDE (8) alone and then writes the frame buffer itself - those
   rectangles are not flushed (that would put the old picture over
   DirectDraw's).
   The pointer: the DIB engine draws it into the shadow without reporting
   it, so GPUWIN flushes its rectangle after every pointer change. */
static WORD  sh_flatsel;            /* flat selector over the whole shadow */
static DWORD sh_flatbase;           /* its current base (g.shlin) */
static BYTE  sh_on;                 /* the DIB engine draws into the shadow */
static SHORT fl_l, fl_t, fl_r, fl_b;    /* accumulated dirty rectangle */
static int   fl_depth;              /* BeginAccess nesting (FB_ACCESS) */
static WORD  fl_count;              /* reports so far */
static volatile int sh_busy;        /* DIB engine drawing into the shadow, not flushed yet */
static SHORT ex_l, ex_t, ex_r, ex_b;    /* rectangle of a cursor exclusion (exclusive) */
static int   ex_depth;
static SHORT cp_x, cp_y;            /* pointer position (hot spot) */
static SHORT cs_hx, cs_hy, cs_w, cs_h;  /* shape the DIB engine draws */
static SHORT cr_l, cr_t, cr_r, cr_b;    /* pointer rectangle last flushed */
BYTE dd_used;

/* the pointer's rectangle on the screen now (exclusive, may be off screen) */
static void cur_rect(SHORT *l, SHORT *t, SHORT *r, SHORT *b)
{
    *l = cp_x - cs_hx; *t = cp_y - cs_hy;
    *r = *l + cs_w; *b = *t + cs_h;
}

static void flush_clip(SHORT l, SHORT t, SHORT r, SHORT b)
{
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > l && b > t) shadow_flush(l, t, r, b);
}

/* the rectangle where the pointer was drawn last, to the frame buffer
   (the DIB engine took it off the shadow there) */
static void cur_flush_old(void)
{
    if (sh_on && !g.in_background && cr_r > cr_l) flush_clip(cr_l, cr_t, cr_r, cr_b);
}

/* the pointer as the DIB engine has drawn it into the shadow: its old and
   new rectangles to the frame buffer.  While the DIB engine is busy (a
   drawing, a DirectDraw lock) it puts the pointer off and draws it at the
   end, from where it was drawn last: that rectangle stays until then. */
static void cur_flush(void)
{
    SHORT l, t, r, b;
    if (!sh_on || g.in_background) return;
    if (sh_busy || ex_depth || !scr_pdev || (((LPDIBENGINE)scr_pdev)->deFlags & DE_BUSY)) return;
    cur_rect(&l, &t, &r, &b);
    if (cr_r > cr_l && (cr_l != l || cr_t != t || cr_r != r || cr_b != b))
        flush_clip(cr_l, cr_t, cr_r, cr_b);
    flush_clip(l, t, r, b);
    cr_l = l; cr_t = t; cr_r = r; cr_b = b;
}

/* before the DIB engine saves the screen under the pointer: what
   DirectDraw wrote into the frame buffer there into the shadow (only
   between drawings of the DIB engine, never over pixels not flushed yet) */
static void cur_load(SHORT l, SHORT t, SHORT r, SHORT b)
{
    if (!sh_on || !dd_used || sh_busy || g.in_background) return;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > l && b > t) shadow_load(l, t, r, b);
}

/* called by DIBENG.DLL (its own DS), so __loadds to reach GPUWIN's data */
static void __far __pascal __loadds dib_begin(LPVOID pdev, WORD l, WORD t, WORD r, WORD b, WORD flags)
{
    /* r,b are inclusive (the last pixel), as the DIB engine passes them */
    if (flags == CURSOREXCLUDE) {
        /* a cursor exclusion (DirectDraw's lock of the screen): the DIB engine
           takes the pointer off the shadow, and so off the screen */
        if (ex_depth++ == 0) { ex_l = l; ex_t = t; ex_r = r + 1; ex_b = b + 1; }
        ((PF_BEGIN)dibe_tab[DT_BEGINACCESS])(pdev, l, t, r, b, flags);
        cur_flush_old();
        return;
    }
    sh_busy++;
    fl_count++;
    if (fl_depth++ == 0) { fl_l = l; fl_t = t; fl_r = r; fl_b = b; }
    else {
        if ((SHORT)l < fl_l) fl_l = l;
        if ((SHORT)t < fl_t) fl_t = t;
        if ((SHORT)r > fl_r) fl_r = r;
        if ((SHORT)b > fl_b) fl_b = b;
    }
    ((PF_BEGIN)dibe_tab[DT_BEGINACCESS])(pdev, l, t, r, b, flags);
}

static void __far __pascal __loadds dib_end(LPVOID pdev, WORD flags)
{
    if (flags == CURSOREXCLUDE) {
        /* DirectDraw is done: the frame buffer under the pointer into the
           shadow before the DIB engine draws the pointer again */
        if (ex_depth > 0 && --ex_depth == 0) {
            SHORT l, t, r, b;
            cur_rect(&l, &t, &r, &b);
            if (l < ex_l) l = ex_l;
            if (t < ex_t) t = ex_t;
            if (r > ex_r) r = ex_r;
            if (b > ex_b) b = ex_b;
            cur_load(l, t, r, b);
        }
        ((PF_END)dibe_tab[DT_ENDACCESS])(pdev, flags);
        cur_flush();
        return;
    }
    ((PF_END)dibe_tab[DT_ENDACCESS])(pdev, flags);
    if (--fl_depth <= 0) {
        fl_depth = 0;
        if (fl_l < 0) fl_l = 0;
        if (fl_t < 0) fl_t = 0;
        if (g.shadow && !g.in_background && fl_r >= fl_l && fl_b >= fl_t)
            shadow_flush(fl_l, fl_t, fl_r + 1, fl_b + 1);   /* inclusive -> exclusive */
    }
    if (sh_busy > 0) sh_busy--;
    if (!fl_depth) cur_flush();         /* drawn again at EndAccess */
}

/* Text: the DIB engine of the first Windows 95 draws it without telling
   (BeginAccess is not called), so that it stayed in the shadow until something
   else was drawn there. The two text entry points go through here: when no
   report came, the rectangle the text can have touched is flushed; on 95 the
   report is made here, before the text and after it: the pointer is taken off
   that way, or it would put back what was below it before. */
typedef DWORD (__far __pascal *PF_EXTTEXT)(LPVOID, SHORT, SHORT, LPGRECT, LPSTR, SHORT, LPFONTINFO, LPVOID, LPVOID,
                                           LPVOID, LPGRECT, WORD);
typedef DWORD (__far __pascal *PF_STRBLT)(LPVOID, SHORT, SHORT, LPGRECT, LPSTR, SHORT, LPFONTINFO, LPVOID, LPVOID);
/* Windows' version from the VMM: 0004h 95, 0A04h 98, 5A04h ME */
WORD vmm_version(void);
#pragma aux vmm_version = "mov ax, 1600h" "int 2Fh" value [ax] modify [bx cx dx si di];
static BYTE is95 = 2;
static PF_EXTTEXT dib_exttext;
static PF_STRBLT dib_strblt;

static int text_rect(SHORT x, SHORT y, LPGRECT clip, SHORT count, LPFONTINFO font, SHORT FAR *dx, LPGRECT opaq, SHORT *o)
{
    LONG l = x, r = x, t = y, b = y;
    SHORT i, mw = font ? font->dfMaxWidth : 0;

    if (count > 0) {
        if (dx) for (i = 0; i < count; i++) r += dx[i] > 0 ? dx[i] : 0;
        else r += (LONG)count * mw;
        l -= mw; r += mw;                   /* overhang */
        b += font ? font->dfPixHeight : g.yres;
    }
    if (opaq) {
        if (count <= 0) { l = opaq->left; r = opaq->right; t = opaq->top; b = opaq->bottom; }
        if (opaq->left < l) l = opaq->left;
        if (opaq->right > r) r = opaq->right;
        if (opaq->top < t) t = opaq->top;
        if (opaq->bottom > b) b = opaq->bottom;
    }
    if (clip) {
        if (l < clip->left) l = clip->left;
        if (r > clip->right) r = clip->right;
        if (t < clip->top) t = clip->top;
        if (b > clip->bottom) b = clip->bottom;
    }
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > g.lw) r = g.lw;
    if (b > g.lh) b = g.lh;
    o[0] = (SHORT)l; o[1] = (SHORT)t; o[2] = (SHORT)r; o[3] = (SHORT)b;
    return r > l && b > t;
}

static int text_seen(LPVOID dev)
{
    if (is95 == 2) is95 = (vmm_version() >> 8) < 10;
    return sh_on && !g.in_background && g.enabled && dev == (LPVOID)scr_pdev;
}
#define TEXT_ACCESS 9                   /* FB_ACCESS | CURSOREXCLUDE */

static DWORD __far __pascal __loadds dib_text(LPVOID dev, SHORT x, SHORT y, LPGRECT clip, LPSTR str, SHORT count,
                                              LPFONTINFO font, LPVOID mode, LPVOID xform, LPVOID dx, LPGRECT opaq,
                                              WORD opt)
{
    WORD n;
    SHORT o[4];
    DWORD r;
    int on = count >= 0 && text_seen(dev) && text_rect(x, y, clip, count, font, (SHORT FAR *)dx, (opt & 2) ? opaq : NULL, o);

    if (on && is95) dib_begin(dev, o[0], o[1], o[2] - 1, o[3] - 1, TEXT_ACCESS);
    n = fl_count;
    r = dib_exttext(dev, x, y, clip, str, count, font, mode, xform, dx, opaq, opt);
    if (on && is95) dib_end(dev, TEXT_ACCESS);
    else if (on && fl_count == n) shadow_flush(o[0], o[1], o[2], o[3]);
    return r;
}

static DWORD __far __pascal __loadds dib_str(LPVOID dev, SHORT x, SHORT y, LPGRECT clip, LPSTR str, SHORT count,
                                             LPFONTINFO font, LPVOID mode, LPVOID xform)
{
    WORD n;
    SHORT o[4];
    DWORD r;
    int on = count >= 0 && text_seen(dev) && text_rect(x, y, clip, count, font, NULL, NULL, o);

    if (on && is95) dib_begin(dev, o[0], o[1], o[2] - 1, o[3] - 1, TEXT_ACCESS);
    n = fl_count;
    r = dib_strblt(dev, x, y, clip, str, count, font, mode, xform);
    if (on && is95) dib_end(dev, TEXT_ACCESS);
    else if (on && fl_count == n) shadow_flush(o[0], o[1], o[2], o[3]);
    return r;
}

/* does the current mode work with the DIB engine */
int dibeng_mode_ok(void)
{
    return g.access == ACC_LFB && g.lfbsel && g.lfblin && g.bpp >= 8;
}

/* load DIBENG.DLL and decide (first Enable): the mode chosen at load time
   must have a linear frame buffer */
int dibeng_check(void)
{
    WORD hk, hd, i;
    if (de_tried) return dibeng_on;
    de_tried = 1;
    /* colour correction in high or true colour is applied to the driver's own
       screen writes: then without the DIB engine */
    if ((lut_on && g.mi.bpp > 8) || g.xf) {
        DBG("DIB engine: not used (colour/xf %u)\n", g.xf);
        return 0;
    }
    if (!g.win9x || !g.ini_dibeng || !g.cpu386 || !g.pmode || !vbe_lfb_possible()) {
        DBG("DIB engine: not used (win9x=%u ini=%u mode %x bpp=%u lfb=%u)\n", g.win9x, g.ini_dibeng, g.mi.mode,
            g.mi.bpp, g.lfb_state);
        return 0;
    }
    hd = GetModuleHandle((LPSTR)"DIBENG");
    if (!hd) {
        PLOADLIBRARY ll;
        hk = GetModuleHandle((LPSTR)"KERNEL");
        ll = (PLOADLIBRARY)GetProcAddress(hk, (LPSTR)MK_FP(0, 95));
        if (ll) {
            hd = ll((LPSTR)"DIBENG.DLL");
            if (hd < 32) hd = 0;
        }
    }
    if (!hd) { DBG("DIB engine: DIBENG.DLL not found\n"); return 0; }
    for (i = 0; i < DT_COUNT; i++) {
        dibe_tab[i] = GetProcAddress(hd, (LPSTR)MK_FP(0, dib_ord[i]));
        if (!dibe_tab[i]) { DBG("DIB engine: no ordinal %u\n", dib_ord[i]); return 0; }
    }
    dib_exttext = (PF_EXTTEXT)dibe_tab[10];
    dib_strblt = (PF_STRBLT)dibe_tab[7];
    dibe_tab[10] = (DWORD)(LPVOID)dib_text;
    dibe_tab[7] = (DWORD)(LPVOID)dib_str;
    /* VMware SVGA II: the host follows the frame buffer by itself (no
       command FIFO), as the DIB engine reports no drawn rectangles - and no
       shadow is wanted, the host reads video memory directly */
    if (g.svga) { g.ini_vmfifo = 0; g.ini_shadow = 0; }
    /* otherwise keep ShadowBuffer: the DIB engine draws into the cached shadow
       and the drawn rectangles are flushed to the frame buffer (pdev_sync), so
       moving a window with content - which reads the screen back - stays fast
       instead of reading the uncached frame buffer (ShadowBuffer=0 turns this
       off); the DirectDraw HAL works with both */
    dibeng_on = 1;
    DBG("DIB engine: on\n");
    return 1;
}

/* GDIINFO: the DIB engine's capabilities (curves, lines, text, raster...)
   over GPUWIN's own fields; a 4.0 driver with C1_DIBENGINE */
void dibeng_gdiinfo(LPGDIINFO gi)
{
    GDIINFO di;
    far_memset(&di, 0, sizeof(di));
    ((PF_ENABLE)dibe_tab[DT_ENABLE])((LPVOID)&di, 1, NULL, NULL, NULL);
    gi->dpVersion = 0x400;
    gi->dpCurves = di.dpCurves;
    gi->dpLines = di.dpLines;
    gi->dpPolygonals = di.dpPolygonals;
    gi->dpText = di.dpText | 0x2004;            /* TC_CP_STROKE | TC_RA_ABLE */
    gi->dpClip = di.dpClip;
    gi->dpRaster = di.dpRaster | 0x0200;        /* RC_DIBTODEV */
    gi->dpStyleLen = di.dpStyleLen;
    gi->dpDCManage = 4;                         /* DC_IGNOREDFNP */
    /* C1_DIBENGINE, C1_GAMMA_RAMP, C1_REINIT_ABLE, C1_GLYPH_INDEX, C1_BYTE_PACKED,
       C1_COLORCURSOR */
    gi->dpCaps1 = di.dpCaps1 | 0x0010 | 0x0020 | 0x0080 | 0x0100 | 0x0400 | 0x0800;
    dib_pdevsize = di.dpDEVICEsize;
    if (g.mi.Bpp == 1) {                        /* (g.palettized is set with the mode) */
        gi->dpRaster |= 0x0100 | 0x0040;        /* RC_PALETTE, RC_SAVEBITMAP */
        gi->dpNumPens = 16;
        gi->dpNumColors = 20;
        gi->dpPalColors = 256;
        gi->dpPalReserved = 20;
        gi->dpPalResolution = 18;
    } else {
        gi->dpNumPens = -1;
        gi->dpNumColors = -1;
        gi->dpPalColors = 0;
        gi->dpPalReserved = 0;
        gi->dpPalResolution = 0;
    }
    /* + BITMAPINFOHEADER and a 256 entry color table (any depth, so that a
       later ReEnable fits) */
    gi->dpDEVICEsize = dib_pdevsize + 40 + 256 * 4;
}

static LPBYTE dib_bmi(void)
{
    return (LPBYTE)scr_pdev + dib_pdevsize;
}

/* fill the DIBENGINE from the current mode (Enable, ReEnable, mode sets,
   screen switches); BUSY while a DOS box owns the screen */
void pdev_sync(void)
{
    LPDIBENGINE de = (LPDIBENGINE)scr_pdev;
    LPBYTE bmi;
    int use_shadow;
    WORD fl = DE_MINIDRIVER | DE_VRAM;
    if (!dibeng_on || !de) return;
    if (g.lfblin && (g.lfblin != de_base || ((DWORD)g.lfbtiles << 16) - 1 != de_limit)) {
        if (!de_sel) de_sel = sel_alloc(1);
        if (de_sel && sel_setbase(de_sel, g.lfblin) && sel_setlimit(de_sel, ((DWORD)g.lfbtiles << 16) - 1)) {
            de_base = g.lfblin; de_limit = ((DWORD)g.lfbtiles << 16) - 1;
        }
    }
    /* a flat selector over the whole shadow, when one is in use (dibeng is only
       on without rotation/scaling, so g.spitch == g.pitch and the shadow is a
       plain copy of the screen) */
    use_shadow = g.shadow && !g.xf && g.shsel && g.shlin;
    if (use_shadow) {
        if (!sh_flatsel) sh_flatsel = sel_alloc(1);
        if (sh_flatsel && sh_flatbase != g.shlin) {
            if (sel_setbase(sh_flatsel, g.shlin) && sel_setlimit(sh_flatsel, g.shsize - 1))
                sh_flatbase = g.shlin;
        }
        if (!sh_flatsel || sh_flatbase != g.shlin) use_shadow = 0;
    }
    de->deType = 0x5250;                        /* 'RP' */
    de->deWidth = g.xres;
    de->deHeight = g.yres;
    de->deWidthBytes = use_shadow ? g.spitch : g.pitch;
    de->dePlanes = 1;
    de->deBitsPixel = g.bpp == 15 ? 16 : (BYTE)g.bpp;
    de->deReserved1 = 0;
    de->deDeltaScan = use_shadow ? g.spitch : g.pitch;
    de->delpPDevice = 0;
    de->deBitsOffset = use_shadow ? 0 : g.fbofs;
    de->deBitsSelector = use_shadow ? sh_flatsel : de_sel;
    de->deVersion = 0x400;
    /* CTCHANGE (0x0400): the color table is new - the DIB engine rebuilds
       its color matching from it */
    if (g.palettized) fl |= DE_PALETTIZED | 0x0400;
    if (g.bpp == 16) fl |= DE_FIVE6FIVE;
    if (use_shadow) fl &= ~DE_VRAM;             /* system RAM, not slow VRAM */
    if (!g.enabled || g.in_background || !dibeng_mode_ok()) fl |= DE_BUSY;
    /* never let the DIB engine draw through a selector that is not set over the
       current surface (allocation or set-base/limit failed above, or the buffer
       moved): drawing there would be a wild write into memory.  Mark the
       surface busy so the DIB engine leaves it alone until the selector is
       valid. */
    if (use_shadow) { if (!sh_flatsel || sh_flatbase != g.shlin) fl |= DE_BUSY; }
    else if (!de_sel || de_base != g.lfblin || !g.lfblin) fl |= DE_BUSY;
    de->deFlags = fl;
    sh_on = (BYTE)use_shadow;
    cr_l = cr_t = cr_r = cr_b = 0;
    fl_depth = ex_depth = 0;
    sh_busy = 0;
    bmi = dib_bmi();
    {
        LPDWORD h = (LPDWORD)bmi;
        h[0] = 40;                              /* biSize */
        h[1] = g.xres;                          /* biWidth */
        h[2] = g.yres;                          /* biHeight */
        ((LPWORD)bmi)[6] = 1;                   /* biPlanes */
        ((LPWORD)bmi)[7] = de->deBitsPixel;     /* biBitCount */
        h[4] = 0;                               /* biCompression */
        h[5] = (DWORD)g.pitch * g.yres;         /* biSizeImage */
        h[6] = h[7] = 0;
        h[8] = g.palettized ? 256 : 0;          /* biClrUsed */
        h[9] = 0;
    }
    de->deBitmapInfo = (LPVOID)bmi;
    /* with the shadow, intercept the DIB engine's screen accesses to flush each
       drawn rectangle to the frame buffer; otherwise it draws to the frame
       buffer directly and the DIB engine's own stubs are used */
    if (use_shadow) {
        de->deBeginAccess = (LPVOID)dib_begin;
        de->deEndAccess = (LPVOID)dib_end;
    } else {
        de->deBeginAccess = (LPVOID)dibe_tab[DT_BEGINACCESS];
        de->deEndAccess = (LPVOID)dibe_tab[DT_ENDACCESS];
    }
    dib_palettized = g.palettized;
}

/* the color table of the BITMAPINFO from GPUWIN's palette (r,g,b,x) */
static void bmi_colors_from_pal(WORD start, WORD count)
{
    LPBYTE c = dib_bmi() + 40;
    WORD i;
    for (i = start; i < start + count && i < 256; i++) {
        BYTE r = g.pal[i * 4 + 0], gg = g.pal[i * 4 + 1], b = g.pal[i * 4 + 2];
        BYTE fl = 0;
        c[i * 4 + 0] = b;
        c[i * 4 + 1] = gg;
        c[i * 4 + 2] = r;
        /* DIB engine color entry flags: NONSTATIC (0x80) for all but the 16
           VGA colors (the 4 extra static colors can change), MAPTOWHITE
           (0x01) for the light ones (white in monochrome conversions) */
        if ((i >= 8 && i < 248)) fl |= 0x80;
        if ((WORD)r * 30 + (WORD)gg * 59 + (WORD)b * 11 >= 128 * 100) fl |= 0x01;
        c[i * 4 + 3] = fl;
    }
}

/* Enable for the screen, after the mode is set */
WORD dibeng_enable(LPVOID lpDevice, LPSTR devtype, LPSTR outfile, LPVOID data)
{
    scr_pdev = (LPPDEVICE)lpDevice;
    if (!dibeng_mode_ok()) {
        /* the frame buffer failed its check at the mode set: nothing to give
           the DIB engine (Windows falls back to its VGA driver) */
        DBG("DIB engine: no linear frame buffer after the mode set\n");
        return 0;
    }
    ((PF_ENABLE)dibe_tab[DT_ENABLE])(lpDevice, 0, devtype, outfile, data);
    pdev_sync();
    if (g.palettized) {
        bmi_colors_from_pal(0, 256);
        ((PF_SETPALXLAT)dibe_tab[DT_SETPALXLAT])(NULL, lpDevice);
    }
    dd_mode_changed();
    DBG("DIB engine PDEVICE: sel %x ofs %lx pitch %u bpp %u flags %x size %u\n", de_sel, g.fbofs, g.pitch,
        ((LPDIBENGINE)lpDevice)->deBitsPixel, ((LPDIBENGINE)lpDevice)->deFlags, dib_pdevsize);
    return 1;
}

/* ReEnable: new resolution or color depth (the mode is set) */
void dibeng_reenable(LPVOID lpDevice)
{
    ((PF_ENABLE)dibe_tab[DT_ENABLE])(lpDevice, 0, NULL, NULL, NULL);
    pdev_sync();
    if (g.palettized) {
        bmi_colors_from_pal(0, 256);
        ((PF_SETPALXLAT)dibe_tab[DT_SETPALXLAT])(NULL, lpDevice);
    }
    dd_mode_changed();
    DBG("DIB engine ReEnable: %ux%ux%u flags %x\n", g.xres, g.yres, g.bpp, ((LPDIBENGINE)lpDevice)->deFlags);
}

WORD dibeng_setpalette(WORD start, WORD count, LPBYTE pal)
{
    LPBYTE c;
    WORD i;
    ((PF_SETPAL)dibe_tab[DT_SETPALETTE])(start, count, (LPVOID)pal, (LPVOID)scr_pdev);
    c = dib_bmi() + 40;
    for (i = start; i < start + count && i < 256; i++) {
        g.pal[i * 4 + 0] = c[i * 4 + 2];
        g.pal[i * 4 + 1] = c[i * 4 + 1];
        g.pal[i * 4 + 2] = c[i * 4 + 0];
        g.pal[i * 4 + 3] = 1;
    }
    if (g.enabled && !g.in_background && g.palettized) vbe_set_dac(start, count, g.pal + start * 4);
    return 0;
}

SHORT dibeng_control(LPVOID lpDev, WORD func, LPVOID lpIn, LPVOID lpOut)
{
    return ((PF_CONTROL)dibe_tab[DT_CONTROL])(lpDev, func, lpIn, lpOut);
}

/* frame buffer access of GPUWIN's own (screen clear, DCI clients): the DIB
   engine takes its software cursor off the rectangle */
void dibeng_begin(SHORT l, SHORT t, SHORT r, SHORT b)
{
    if (!scr_pdev) return;
    if (de_access++) return;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (SHORT)g.xres) r = g.xres;
    if (b > (SHORT)g.yres) b = g.yres;
    sh_busy++;                  /* (DCI clients write the shadow) */
    ((PF_BEGIN)dibe_tab[DT_BEGINACCESS])((LPVOID)scr_pdev, l, t, r > l ? r - 1 : l, b > t ? b - 1 : t, CURSOREXCLUDE);
    cur_flush_old();            /* the pointer off the screen too */
}

void dibeng_end(void)
{
    if (!scr_pdev || !de_access) return;
    if (--de_access) return;
    ((PF_END)dibe_tab[DT_ENDACCESS])((LPVOID)scr_pdev, CURSOREXCLUDE);
    if (sh_busy > 0) sh_busy--;
    cur_flush();
}

/* ---- the pointer: the DIB engine draws it; GPUWIN Mouse's color and
   double size are made here, as a new shape (USER's shape is kept to
   apply new options) ---- */
extern BYTE cur_scale, cur_color;
extern const DWORD cur_rgb[8];
extern DWORD __far __pascal GlobalDosAlloc(DWORD);
typedef WORD (__far __pascal *PF_SETCURSOR)(LPVOID, LPVOID);
static LPBYTE cs_user;              /* copy of USER's shape (1 KB) */
static LPBYTE cs_made;              /* the shape for the DIB engine (17 KB) */
static BYTE cs_have;

static WORD cs_size(LPCURSORSHAPE cs)
{
    return sizeof(CURSORSHAPE) + 2 * cs->csWidthBytes * cs->csHeight;
}

static void cursor_to_dib(LPCURSORSHAPE cs)
{
    typedef WORD (__far __pascal *PF_SETCURSOR_)(LPVOID, LPVOID);
    if (cs) { cs_hx = cs->csHotX; cs_hy = cs->csHotY; cs_w = cs->csWidth; cs_h = cs->csHeight; }
    else cs_w = cs_h = 0;
    if (cs_w > 64) cs_w = 64;
    if (cs_h > 64) cs_h = 64;
    {
        SHORT l, t, r, b;
        cur_rect(&l, &t, &r, &b);
        cur_load(l, t, r, b);
    }
    ((PF_SETCURSOR_)dibe_tab[27])((LPVOID)cs, (LPVOID)scr_pdev);
    cur_flush();
}

/* the pointer moves (MoveCursor, also at interrupt time) */
void dibeng_movecursor(SHORT x, SHORT y)
{
    typedef void (__far __pascal *PF_MOVE)(SHORT, SHORT, LPVOID);
    if (sh_on) {
        SHORT l, t, r, b;
        cp_x = x; cp_y = y;
        cur_rect(&l, &t, &r, &b);
        cur_load(l, t, r, b);
    }
    cp_x = x; cp_y = y;
    ((PF_MOVE)dibe_tab[28])(x, y, (LPVOID)scr_pdev);
    cur_flush();
}

/* USER's timer: the DIB engine draws a pointer it had to put off */
void dibeng_checkcursor(void)
{
    typedef void (__far __pascal *PF_CHECK)(LPVOID);
    ((PF_CHECK)dibe_tab[29])((LPVOID)scr_pdev);
    cur_flush();
}

static void dibeng_cursor_send(LPCURSORSHAPE cs)
{
    LPCURSORSHAPE o;
    /* double size: 3/2 here - the DIB engine draws pointers up to 32x32 */
    WORD num = cur_scale == 2 ? 3 : 1, den = cur_scale == 2 ? 2 : 1, w, h, wbm, Bpp, r, c, color;
    LPBYTE andm, xorm, oand, oxor;
    DWORD body = 0, white;
    if (!cs || (!cur_color && num == 1) || cs->csColor != 0x0101 || cs->csWidth > 32 || cs->csHeight > 32) {
        cursor_to_dib(cs);
        return;
    }
    if (!cs_made) {
        DWORD db = GlobalDosAlloc(sizeof(CURSORSHAPE) + 32UL * 4 + 32UL * 32 * 4);
        if (!db) { cursor_to_dib(cs); return; }
        cs_made = (LPBYTE)MK_FP((WORD)db, 0);
    }
    color = cur_color >= 2;                 /* a color shape at the screen depth */
    Bpp = (g.bpp + 7) / 8;
    w = cs->csWidth * num / den; h = cs->csHeight * num / den;
    if (w > 32) w = 32;
    if (h > 32) h = 32;
    wbm = (w + 15) / 16 * 2;
    o = (LPCURSORSHAPE)cs_made;
    o->csHotX = cs->csHotX * num / den; o->csHotY = cs->csHotY * num / den;
    o->csWidth = w; o->csHeight = h; o->csWidthBytes = wbm;
    o->csColor = color ? (WORD)(0x0001 | ((g.bpp == 15 ? 16 : g.bpp) << 8)) : 0x0101;
    andm = (LPBYTE)(cs + 1); xorm = andm + cs->csWidthBytes * cs->csHeight;
    oand = (LPBYTE)(o + 1); oxor = oand + wbm * h;
    white = pix_of(phys_white());
    if (color) body = pix_of(rgb_to_phys(cur_rgb[cur_color]));
    far_memset(oand, 0xFF, wbm * h);
    far_memset(oxor, 0, color ? w * Bpp * h : wbm * h);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            WORD sr = r * den / num, scn = c * den / num;
            BYTE bit = (BYTE)(0x80 >> (scn & 7)), obit = (BYTE)(0x80 >> (c & 7));
            BYTE am = andm[sr * cs->csWidthBytes + (scn >> 3)] & bit;
            BYTE xm = xorm[sr * cs->csWidthBytes + (scn >> 3)] & bit;
            if (!am) oand[r * wbm + (c >> 3)] &= (BYTE)~obit;
            if (color) {
                DWORD v = 0;
                LPBYTE p = oxor + ((DWORD)r * w + c) * Bpp;
                if (!am) v = xm ? body : 0;         /* the white parts in the color */
                else if (xm) v = white;
                if (Bpp == 1) p[0] = (BYTE)v;
                else if (Bpp == 2) *(LPWORD)p = (WORD)v;
                else { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); if (Bpp == 4) p[3] = 0; }
            } else {
                BYTE ox = xm ? 1 : 0;
                if (cur_color == 1 && !am) ox ^= 1;   /* black pointer, white outline */
                if (ox) oxor[r * wbm + (c >> 3)] |= obit;
            }
        }
    cursor_to_dib(o);
}

void dibeng_setcursor(LPCURSORSHAPE cs)
{
    if (cs && cs->csColor == 0x0101 && cs->csWidth <= 32 && cs->csHeight <= 32) {
        if (!cs_user) {
            DWORD db = GlobalDosAlloc(sizeof(CURSORSHAPE) + 2 * 4 * 32);
            if (db) cs_user = (LPBYTE)MK_FP((WORD)db, 0);
        }
        if (cs_user && cs_size(cs) <= sizeof(CURSORSHAPE) + 2 * 4 * 32) {
            far_memcpy(cs_user, cs, cs_size(cs));
            cs_have = 1;
        }
    } else
        cs_have = 0;
    dibeng_cursor_send(cs);
}

void dibeng_cursor_again(void)
{
    if (cs_have) dibeng_cursor_send((LPCURSORSHAPE)cs_user);
}

/* GDI only calls these for device bitmaps (RC_DEVBITS), which only the DIB
   engine offers: never reached in GPUWIN's own drawing mode */
WORD EXPORT SelectBitmap(LPVOID lpDevice, LPVOID lpPrev, LPVOID lpBitmap, DWORD flags)
{
    (void)lpDevice; (void)lpPrev; (void)lpBitmap; (void)flags;
    return 0;
}

DWORD EXPORT BitmapBits(LPVOID lpDevice, DWORD flags, DWORD count, LPVOID bits)
{
    (void)lpDevice; (void)flags; (void)count; (void)bits;
    return 0;
}

#endif
