/*
 * GPUWIN.DLL - display driver for the GPUWIN miniport (Windows NT)
 *
 * Based on the WINVBE display driver (by ages2001). A linear frame buffer
 * driver: GDI draws into the frame buffer itself (engine managed bitmap),
 * the miniport sets the mode and maps the frame buffer. Solid fills and
 * screen-to-screen copies go to the GPU (IOCTL_GW_FILL, IOCTL_GW_COPY),
 * the pointer is the GPU's hardware cursor when the GPU has one. A shadow
 * frame buffer (a copy of the screen in system memory, a device managed
 * surface whose drawing functions are passed on to the engine with the
 * copy) carries turned or scaled desktops and colour tables. Built twice
 * for x86:
 *   - NT3X: Windows NT 3.1/3.5/3.51, runs in user mode inside CSRSS, the
 *     GDI engine is WINSRV.DLL, the miniport is called with DeviceIoControl;
 *   - otherwise Windows NT 4.0, 2000, XP, 2003 (kernel mode, WIN32K.SYS);
 * and once for x64.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdarg.h>
#include <windef.h>
#include <wingdi.h>
#include <winddi.h>
#include <winioctl.h>
#include <ntddvdeo.h>
#include "../GWNTIO.H"
#include "../../CORE/GWCORE.H"      /* GW_CAP_* */

#if defined(NT3X) && !defined(_WINBASE_)
__declspec(dllimport) BOOL WINAPI DeviceIoControl(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPVOID);
__declspec(dllimport) HLOCAL WINAPI LocalAlloc(UINT, SIZE_T);
__declspec(dllimport) HLOCAL WINAPI LocalFree(HLOCAL);
__declspec(dllimport) VOID WINAPI InitializeCriticalSection(RTL_CRITICAL_SECTION *);
__declspec(dllimport) VOID WINAPI EnterCriticalSection(RTL_CRITICAL_SECTION *);
__declspec(dllimport) VOID WINAPI LeaveCriticalSection(RTL_CRITICAL_SECTION *);
__declspec(dllimport) HMODULE WINAPI GetModuleHandleA(LPCSTR);
__declspec(dllimport) FARPROC WINAPI GetProcAddress(HMODULE, LPCSTR);
__declspec(dllimport) BOOL WINAPI ReadProcessMemory(HANDLE, LPCVOID, LPVOID, SIZE_T, SIZE_T *);
#endif
#ifdef NT3X
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = d;
    const unsigned char *q = s;
    while (n--) *p++ = *q++;
    return d;
}

static void *mem_alloc(ULONG n)
{
#ifdef NT3X
    return LocalAlloc(0x40 /* LMEM_ZEROINIT */, n);
#else
    return EngAllocMem(FL_ZERO_MEMORY, n, 0x50445747);   /* 'GWDP' */
#endif
}

static void mem_free(void *p)
{
    if (!p) return;
#ifdef NT3X
    LocalFree(p);
#else
    EngFreeMem(p);
#endif
}

static int ioctl(HANDLE h, ULONG code, void *in, ULONG inl, void *out, ULONG outl, ULONG *ret)
{
#ifdef NOGWIO
    if (((code >> 2) & 0xFFF) >= 0x800) return 1;       /* test: no GPUWIN requests */
#endif
#ifdef NT3X
    DWORD r = 0;
    BOOL ok = DeviceIoControl(h, code, in, inl, out, outl, &r, NULL);
    if (ret) *ret = r;
    return ok ? 0 : 1;
#else
    ULONG r = 0;
    DWORD e = EngDeviceIoControl(h, code, in, inl, out, outl, &r);
    if (ret) *ret = r;
    return e != 0;
#endif
}

typedef struct {
    HANDLE   hDriver;
    HDEV     hdev;
    HSURF    hsurf;
    HPALETTE hpal;
    ULONG    mode;              /* miniport mode index */
    ULONG    w, h, bpp, freq;   /* bpp: 8, 16, 24, 32 (15 is reported as 16) */
    LONG     stride;
    ULONG    rmask, gmask, bmask;
    ULONG    dacbits;
    PVOID    fb;
    ULONG    vram;              /* mapped video memory (bytes from fb) */
    ULONG    start;             /* display start (DirectDraw flip) */
    PALETTEENTRY *pal;          /* 256 entries in 8 bpp */
    HSURF    pat[HS_DDI_MAX];   /* standard hatch patterns */
    /* banked modes */
    ULONG    banked;
    ULONG    gran, winsz;       /* window granularity and size (bytes) */
    ULONG    Bpp;
    ULONG    pos;               /* current window position, -1 = unknown */
    BYTE    *win;               /* the mapped VGA window */
    BYTE    *shadow;            /* copy of the screen (system memory) */
    LONG     sstride;
    HSURF    hbm;               /* engine bitmap over shadow */
    SURFOBJ *pso;               /* ... locked */
    /* display features (WinVbe.* in the registry, shadow frame buffer) */
    ULONG    pw, ph;            /* the mode the card shows (w, h: the desktop) */
    ULONG    shadowed;          /* GDI draws into shadow, flush_rect shows it */
    ULONG    kflush;            /* the frame buffer is in system memory (GW_CAP_FLUSH):
                                   what is drawn is shown after IOCTL_GW_FLUSH */
    ULONG    direct;            /* ...and GDI draws into it (the shadow is the frame buffer) */
    ULONG    rot;               /* quarter turns clockwise */
    ULONG    scaled;            /* 1 keep aspect, 2 full: desktop scaled to pw x ph */
    LONG     dx0, dy0, dw, dh;  /* ... into this rectangle of the screen */
    ULONG    lut_on;            /* colour tables (gamma, brightness, contrast) */
    BYTE     lut[3][256];
    ULONG    hwgam;             /* 15 to 32 bpp: the display has a colour ramp (GW_CAP_GAMMA) */
    BYTE     ramp[3][256];      /* ... with these tables, not lut */
    USHORT  *lut16;             /* 16 bpp: every pixel value */
    int      rs, gs, bs;        /* lowest bit of each colour mask */
    RECTL    ddlock;            /* the part of the primary surface DirectDraw locked */
    ULONG    ddlocked;
    ULONG    palgen;            /* palette version */
    /* GPU acceleration (GPUWIN) */
    ULONG    accel;             /* GW_CAP_* used for GDI */
    BYTE     accel_ok;          /* ... may be: not switched off, no shadow */
    ULONG    hwptr;             /* hardware pointer: 1 possible */
    ULONG    ptr_w, ptr_h;      /* its largest size */
    ULONG    ptr_shown;         /* the hardware pointer is on */
    ULONG    ptr_hw;            /* the current shape is the hardware pointer's */
    LONG     xhot, yhot;
    VIDEO_POINTER_ATTRIBUTES *ptr_attr; /* ... as sent, again after a mode set */
    ULONG    ptr_size;
    BYTE    *tbuf;                  /* text: GWNT_MONO and the glyph mask (GW_TBUF bytes) */
} PDEV;
static ULONG g_palgen;

/* standard hatch patterns, 8x8 1 bpp (0 = line, 1 = gap), DWORD rows */
static const BYTE hatch[HS_DDI_MAX][8] = {
    { 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF },     /* HS_HORIZONTAL */
    { 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7 },     /* HS_VERTICAL */
    { 0x7F, 0xBF, 0xDF, 0xEF, 0xF7, 0xFB, 0xFD, 0xFE },     /* HS_FDIAGONAL */
    { 0xFE, 0xFD, 0xFB, 0xF7, 0xEF, 0xDF, 0xBF, 0x7F },     /* HS_BDIAGONAL */
    { 0xF7, 0xF7, 0xF7, 0x00, 0xF7, 0xF7, 0xF7, 0xF7 },     /* HS_CROSS */
    { 0x7E, 0xBD, 0xDB, 0xE7, 0xE7, 0xDB, 0xBD, 0x7E },     /* HS_DIAGCROSS */
};

static void make_patterns(PDEV *pd, ULONG cPat, HSURF *out)
{
    ULONG i, r;
    SIZEL sz;
    sz.cx = 8; sz.cy = 8;
    for (i = 0; i < HS_DDI_MAX && i < cPat; i++) {
        pd->pat[i] = (HSURF)EngCreateBitmap(sz, 4, BMF_1BPP, BMF_TOPDOWN, NULL);
        if (pd->pat[i]) {
            SURFOBJ *so = EngLockSurface(pd->pat[i]);
            if (so) {
                BYTE *p = so->pvScan0;
                for (r = 0; r < 8; r++) p[r * so->lDelta] = hatch[i][r];
                EngUnlockSurface(so);
            }
        }
        out[i] = pd->pat[i];
    }
}

static ULONG g_engine;          /* engine version */
static HANDLE g_hdrv;
#if !defined(NT3X) && !defined(NODDRAW)
#define GW_HOOK_NT5 (HOOK_ALPHABLEND | HOOK_TRANSPARENTBLT | HOOK_GRADIENTFILL | HOOK_LINETO)
#else
#define GW_HOOK_NT5 0
#endif

#if defined(DEVDEBUG) || defined(GWNT_E9)
static char *fmt_num(char *o, char *end, ULONG v, int base)
{
    char t[12];
    int n = 0;
    do { int d = (int)(v % base); t[n++] = (char)(d < 10 ? '0' + d : 'A' + d - 10); v /= base; } while (v);
    while (n && o < end) *o++ = t[--n];
    return o;
}
static void trace(const char *f, ...)
{
    char b[160], *o = b, *end = b + sizeof(b) - 1;
    va_list ap;
    ULONG r;
    va_start(ap, f);
    while (*f && o < end) {
        if (*f != '%') { *o++ = *f++; continue; }
        f++;
        if (*f == 'x') o = fmt_num(o, end, va_arg(ap, ULONG), 16);
        else if (*f == 'u') o = fmt_num(o, end, va_arg(ap, ULONG), 10);
        f++;
    }
    va_end(ap);
    /* QEMU's debug console (port E9h): seen even before the PDEV exists */
    { char *q; for (q = b; q < o; q++) __asm__ __volatile__("outb %0, $0xe9" : : "a"(*q)); }
    if (g_hdrv) ioctl(g_hdrv, IOCTL_GW_DEBUG, b, (ULONG)(o - b), NULL, 0, &r);
}
#define TRACE(x) trace x
#ifdef TRACE_ALL                        /* every call and its end */
#define ENTRY_TRACE(n) do { static ULONG c_; c_++; trace(n " #%u\n", c_); } while (0)
#define EXIT_TRACE(n) trace(n " done\n")
#else
#define ENTRY_TRACE(n) do { static ULONG c_; c_++; if (!(c_ & (c_ - 1))) trace(n " #%u\n", c_); } while (0)
#endif
#else
#define ENTRY_TRACE(n)
#define TRACE(x)
#endif

/* ------------------------------------------------------------------ */
/* modes                                                               */

/* turned desktops: with Gpuwin.Rotate at 90 or 270 every mode is also
   offered the other way round (w and h swapped, this flag set) - so that
   Windows (its DEVMODE and the size of the desktop must agree) can switch
   to a turned desktop at once */
static int is_turned(VIDEO_MODE_INFORMATION *v)
{
    return !(v->AttributeFlags & VIDEO_MODE_BANKED) && (v->DriverSpecificAttributeFlags & GW_TURNED_FLAG);
}

static int turning_on(HANDLE h)
{
    GWNT_OPTIONS o;
    ULONG r;
    if (ioctl(h, IOCTL_GW_GET_OPTIONS, NULL, 0, &o, sizeof(o), &r) || r < sizeof(o)) return 0;
    return o.rotate == 90 || o.rotate == 270;
}

static VIDEO_MODE_INFORMATION *get_modes(HANDLE h, ULONG *count)
{
    VIDEO_NUM_MODES nm;
    VIDEO_MODE_INFORMATION *m;
    ULONG ret, n, i, j, k;
    *count = 0;
    if (ioctl(h, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL, 0, &nm, sizeof(nm), &ret) || !nm.NumModes)
        return NULL;
    m = mem_alloc(2 * nm.NumModes * sizeof(VIDEO_MODE_INFORMATION));
    if (!m) return NULL;
    if (ioctl(h, IOCTL_VIDEO_QUERY_AVAIL_MODES, NULL, 0, m, nm.NumModes * sizeof(VIDEO_MODE_INFORMATION), &ret)) {
        mem_free(m);
        return NULL;
    }
    n = ret / sizeof(VIDEO_MODE_INFORMATION);
    k = n;
    if (turning_on(h))
    for (i = 0; i < n; i++) {
        VIDEO_MODE_INFORMATION *v = &m[i];
        if ((v->AttributeFlags & VIDEO_MODE_BANKED) || (v->DriverSpecificAttributeFlags & GW_SCALED_FLAG) ||
            v->VisScreenWidth == v->VisScreenHeight)
            continue;
        for (j = 0; j < n; j++)         /* the card has that size itself */
            if (m[j].VisScreenWidth == v->VisScreenHeight && m[j].VisScreenHeight == v->VisScreenWidth &&
                m[j].BitsPerPlane == v->BitsPerPlane && m[j].Frequency == v->Frequency) break;
        if (j < n) continue;
        m[k] = *v;
        m[k].VisScreenWidth = v->VisScreenHeight;
        m[k].VisScreenHeight = v->VisScreenWidth;
        m[k].DriverSpecificAttributeFlags |= GW_TURNED_FLAG;
        k++;
    }
    *count = k;
    return m;
}

static ULONG mode_bpp(VIDEO_MODE_INFORMATION *v)
{
    return v->BitsPerPlane == 15 ? 16 : v->BitsPerPlane;
}

/* pick the mode for a DEVMODE: exact match, else the same size and depth
   at any refresh rate, else the largest mode not bigger than asked in that
   depth, else 640x480 */
static VIDEO_MODE_INFORMATION *pick_mode(VIDEO_MODE_INFORMATION *m, ULONG n, DEVMODEW *pdm)
{
    ULONG w = 0, h = 0, bpp = 0, hz = 0, i;
    VIDEO_MODE_INFORMATION *best = NULL;
    if (pdm) {
        if (pdm->dmSize > FIELD_OFFSET(DEVMODEW, dmPelsHeight)) {
            w = pdm->dmPelsWidth; h = pdm->dmPelsHeight; bpp = pdm->dmBitsPerPel;
        }
        if (pdm->dmSize > FIELD_OFFSET(DEVMODEW, dmDisplayFrequency)) hz = pdm->dmDisplayFrequency;
    }
    if (bpp == 15) bpp = 16;
    if (hz <= 1) hz = 60;
    TRACE(("pick_mode %ux%ux%u@%u of %u\n", w, h, bpp, hz, n));
#ifdef TEST_BPP
    bpp = TEST_BPP;
#endif
    for (i = 0; i < n; i++)
        if (m[i].VisScreenWidth == w && m[i].VisScreenHeight == h && mode_bpp(&m[i]) == bpp) {
            if (m[i].Frequency == hz) return &m[i];
            if (!best || m[i].Frequency == 60) best = &m[i];
        }
    if (best) return best;
    for (i = 0; i < n; i++)
        if (m[i].Frequency == 60 && mode_bpp(&m[i]) == (bpp ? bpp : 8) &&
            (!w || (m[i].VisScreenWidth <= w && m[i].VisScreenHeight <= h)) &&
            (!best || m[i].VisScreenWidth * m[i].VisScreenHeight > best->VisScreenWidth * best->VisScreenHeight))
            best = &m[i];
    if (best) return best;
    for (i = 0; i < n; i++)
        if (m[i].VisScreenWidth == 640 && m[i].VisScreenHeight == 480 && m[i].Frequency == 60) return &m[i];
    return n ? &m[0] : NULL;
}

/* ------------------------------------------------------------------ */
/* palette                                                             */

static const UCHAR syscolors[20][3] = {
    {0,0,0}, {0x80,0,0}, {0,0x80,0}, {0x80,0x80,0}, {0,0,0x80}, {0x80,0,0x80}, {0,0x80,0x80},
    {0xC0,0xC0,0xC0}, {0xC0,0xDC,0xC0}, {0xA6,0xCA,0xF0},
    {0xFF,0xFB,0xF0}, {0xA0,0xA0,0xA4}, {0x80,0x80,0x80}, {0xFF,0,0}, {0,0xFF,0}, {0xFF,0xFF,0},
    {0,0,0xFF}, {0xFF,0,0xFF}, {0,0xFF,0xFF}, {0xFF,0xFF,0xFF}
};

static void default_palette(PALETTEENTRY *p)
{
    ULONG i, r, g, b, k = 10;
    for (i = 0; i < 10; i++) {
        p[i].peRed = syscolors[i][0]; p[i].peGreen = syscolors[i][1]; p[i].peBlue = syscolors[i][2];
        p[246 + i].peRed = syscolors[10 + i][0]; p[246 + i].peGreen = syscolors[10 + i][1];
        p[246 + i].peBlue = syscolors[10 + i][2];
    }
    /* 6x6x6 colour cube (216) + 20 greys */
    for (r = 0; r < 6; r++)
        for (g = 0; g < 6; g++)
            for (b = 0; b < 6; b++, k++) {
                p[k].peRed = (BYTE)(r * 51); p[k].peGreen = (BYTE)(g * 51); p[k].peBlue = (BYTE)(b * 51);
            }
    for (i = 0; k < 246; k++, i++)
        p[k].peRed = p[k].peGreen = p[k].peBlue = (BYTE)(8 + i * 12);
    for (i = 0; i < 256; i++) p[i].peFlags = 0;
}

static BOOL load_palette(PDEV *pd, ULONG start, ULONG n)
{
    VIDEO_CLUT *c;
    ULONG i, ret;
    BOOL ok;
    c = mem_alloc(sizeof(VIDEO_CLUT) + 256 * sizeof(VIDEO_CLUTDATA));
    if (!c) return FALSE;
    c->NumEntries = (USHORT)n;
    c->FirstEntry = (USHORT)start;
    for (i = 0; i < n; i++) {
        BYTE r = pd->pal[start + i].peRed, g = pd->pal[start + i].peGreen, b = pd->pal[start + i].peBlue;
        if (pd->lut_on) { r = pd->lut[0][r]; g = pd->lut[1][g]; b = pd->lut[2][b]; }
        c->LookupTable[i].RgbArray.Red = r;
        c->LookupTable[i].RgbArray.Green = g;
        c->LookupTable[i].RgbArray.Blue = b;
        c->LookupTable[i].RgbArray.Unused = 0;
    }
    ok = !ioctl(pd->hDriver, IOCTL_VIDEO_SET_COLOR_REGISTERS, c,
                sizeof(VIDEO_CLUT) + n * sizeof(VIDEO_CLUTDATA), NULL, 0, &ret);
    mem_free(c);
    return ok;
}

/* ------------------------------------------------------------------ */
/* DDI                                                                 */

static const LOGFONTW lf_default = {16,7,0,0,700,0,0,0,ANSI_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
    DEFAULT_QUALITY,VARIABLE_PITCH|FF_DONTCARE,L"System"};
static const LOGFONTW lf_ansivar = {12,9,0,0,400,0,0,0,ANSI_CHARSET,OUT_DEFAULT_PRECIS,CLIP_STROKE_PRECIS,
    PROOF_QUALITY,VARIABLE_PITCH|FF_DONTCARE,L"MS Sans Serif"};
static const LOGFONTW lf_ansifix = {12,9,0,0,400,0,0,0,ANSI_CHARSET,OUT_DEFAULT_PRECIS,CLIP_STROKE_PRECIS,
    PROOF_QUALITY,FIXED_PITCH|FF_DONTCARE,L"Courier"};

/* pixels of 1 - 4 bytes */
static void put_px(BYTE *p, ULONG Bpp, ULONG v)
{
    switch (Bpp) {
    case 4: *(ULONG *)p = v; break;
    case 2: *(USHORT *)p = (USHORT)v; break;
    case 3: p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); break;
    default: *p = (BYTE)v; break;
    }
}

static ULONG get_px(const BYTE *p, ULONG Bpp)
{
    switch (Bpp) {
    case 4: return *(const ULONG *)p;
    case 2: return *(const USHORT *)p;
    case 3: return p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16);
    default: return *p;
    }
}

/* ------------------------------------------------------------------ */
/* display features: rotation, colour tables, scaling, shadow          */

static int low_bit(ULONG m)
{
    int b = 0;
    if (!m) return 0;
    while (!(m & 1)) { m >>= 1; b++; }
    return b;
}

/* the 16 bpp table: every pixel value through the colour tables */
static void make_lut16(PDEV *pd)
{
    ULONG v;
    int rn, gn, bn;
    if (pd->Bpp != 2 || !pd->lut_on) return;
    if (!pd->lut16) pd->lut16 = mem_alloc(65536 * sizeof(USHORT));
    if (!pd->lut16) { pd->lut_on = 0; return; }
    rn = low_bit(~(pd->rmask >> pd->rs)); gn = low_bit(~(pd->gmask >> pd->gs)); bn = low_bit(~(pd->bmask >> pd->bs));
    for (v = 0; v < 65536; v++) {
        ULONG r = (v & pd->rmask) >> pd->rs, g = (v & pd->gmask) >> pd->gs, b = (v & pd->bmask) >> pd->bs;
        /* to 8 bits, through the table, back */
        r = pd->lut[0][(r << (8 - rn)) | (r >> (2 * rn - 8))] >> (8 - rn);
        g = pd->lut[1][(g << (8 - gn)) | (g >> (2 * gn - 8))] >> (8 - gn);
        b = pd->lut[2][(b << (8 - bn)) | (b >> (2 * bn - 8))] >> (8 - bn);
        pd->lut16[v] = (USHORT)((r << pd->rs) | (g << pd->gs) | (b << pd->bs));
    }
}

static void get_options(PDEV *pd)
{
    GWNT_OPTIONS o;
    GWNT_INFO gi;
    ULONG r;
    memset(&o, 0, sizeof(o));
    if (ioctl(pd->hDriver, IOCTL_GW_GET_OPTIONS, NULL, 0, &o, sizeof(o), &r) || r < sizeof(o)) {
        memset(&o, 0, sizeof(o));
        o.gamma = 100; o.contrast = 100;
    }
    /* what the GPU does for GDI */
    memset(&gi, 0, sizeof(gi));
    if (!ioctl(pd->hDriver, IOCTL_GW_GET_INFO, NULL, 0, &gi, sizeof(gi), &r) && r >= sizeof(gi) &&
        gi.version == GWNT_INFO_VERSION) {
        pd->accel = o.accel ? gi.caps & (GW_CAP_FILL | GW_CAP_COPY | GW_CAP_MONO | GW_CAP_MONO_TRANS) : 0;
        pd->hwptr = o.hw_cursor && (gi.caps & GW_CAP_CURSOR) && gi.cursor_w >= 32;
        pd->ptr_w = gi.cursor_w;
        pd->kflush = (gi.caps & GW_CAP_FLUSH) != 0;
        pd->ptr_h = gi.cursor_h;
        pd->hwgam = pd->bpp > 8 && (gi.caps & GW_CAP_GAMMA);
    }
    for (r = 0; r < 256; r++) pd->ramp[0][r] = pd->ramp[1][r] = pd->ramp[2][r] = (BYTE)r;
    pd->rs = low_bit(pd->rmask); pd->gs = low_bit(pd->gmask); pd->bs = low_bit(pd->bmask);
    if (pd->banked) return;                 /* the VGA window: none of these */
    /* the orientation of the mode decides 90/270 or 0/180, WinVbe.Rotate
       which of the two */
    if (pd->rot) pd->rot = o.rotate == 270 ? 3 : 1;
    else pd->rot = !pd->scaled && o.rotate == 180 ? 2 : 0;
    if (o.lut_on && pd->hwgam)
        memcpy(pd->ramp, o.lut, sizeof(pd->ramp));      /* the GPU corrects the colours: nothing to draw twice */
    else if (o.lut_on) {
        memcpy(pd->lut, o.lut, sizeof(pd->lut));
        pd->lut_on = 1;
        make_lut16(pd);
    }
    pd->shadowed = o.shadow || pd->rot || pd->scaled || (pd->lut_on && pd->bpp > 8);
    if (pd->shadowed) {
        /* the GPU draws into the screen, GDI into the copy: no acceleration,
           and the pointer is in desktop coordinates */
        pd->accel = 0;
        pd->hwptr = 0;
    }
    if (pd->kflush && !pd->shadowed) {
        /* every drawing call hooked so that what it drew is flushed; GDI draws
           straight into the frame buffer */
        pd->shadowed = pd->direct = 1;
        pd->accel = 0;
    }
    pd->accel_ok = o.accel && !pd->shadowed;
    if (pd->scaled) {
        /* the desktop pd->w x pd->h into pd->pw x pd->ph */
        if (pd->scaled == 1 && pd->w * pd->ph != pd->h * pd->pw) {
            if (pd->w * pd->ph > pd->h * pd->pw) { pd->dw = (LONG)pd->pw; pd->dh = (LONG)(pd->h * pd->pw / pd->w); }
            else { pd->dh = (LONG)pd->ph; pd->dw = (LONG)(pd->w * pd->ph / pd->h); }
        } else { pd->dw = (LONG)pd->pw; pd->dh = (LONG)pd->ph; }
        pd->dx0 = ((LONG)pd->pw - pd->dw) / 2;
        pd->dy0 = ((LONG)pd->ph - pd->dh) / 2;
    }
    TRACE(("options: rotate %u shadow %u lut %u scaled %u desktop %ux%u screen %ux%u\n", o.rotate, pd->shadowed,
           pd->lut_on, pd->scaled, pd->w, pd->h, pd->pw, pd->ph));
}

/* a pixel through the colour tables */
static ULONG lut_px(PDEV *pd, ULONG v)
{
    switch (pd->Bpp) {
    case 2: return pd->lut16[v & 0xFFFF];
    case 3: case 4:
        return ((ULONG)pd->lut[0][(v >> pd->rs) & 255] << pd->rs) | ((ULONG)pd->lut[1][(v >> pd->gs) & 255] << pd->gs) |
               ((ULONG)pd->lut[2][(v >> pd->bs) & 255] << pd->bs) | (v & ~(pd->rmask | pd->gmask | pd->bmask));
    }
    return v;
}

DHPDEV APIENTRY DrvEnablePDEV(DEVMODEW *pdm, LPWSTR logaddr, ULONG cPat, HSURF *phsurfPatterns,
                              ULONG cjCaps, ULONG *pdevcaps, ULONG cjDevInfo, DEVINFO *pdi,
                              HDEV hdev, LPWSTR devname, HANDLE hDriver)
{
    PDEV *pd;
    VIDEO_MODE_INFORMATION *modes, *v;
    ULONG n, dpi = 96;
    GDIINFO gi;
    DEVINFO di;

    g_hdrv = hDriver;
    TRACE(("EnablePDEV engine %x cj %u %u\n", g_engine, cjCaps, cjDevInfo));
    pd = mem_alloc(sizeof(PDEV));
    if (!pd) return NULL;
    pd->hDriver = hDriver;
    modes = get_modes(hDriver, &n);
    v = modes ? pick_mode(modes, n, pdm) : NULL;
    if (!v) { mem_free(modes); mem_free(pd); return NULL; }
    pd->mode = v->ModeIndex;
    pd->w = v->VisScreenWidth; pd->h = v->VisScreenHeight;
    pd->bpp = mode_bpp(v); pd->freq = v->Frequency;
    pd->stride = v->ScreenStride;
    pd->rmask = v->RedMask; pd->gmask = v->GreenMask; pd->bmask = v->BlueMask;
    pd->dacbits = v->NumberRedBits;
    pd->Bpp = (pd->bpp + 7) / 8;
    pd->pw = pd->w; pd->ph = pd->h;
    if (is_turned(v)) {
        /* a turned desktop (get_modes): the card's mode is h x w */
        pd->pw = pd->h; pd->ph = pd->w;
        pd->rot = 1;
    }
    if ((v->AttributeFlags & VIDEO_MODE_BANKED) && (v->DriverSpecificAttributeFlags & GW_BANKED_FLAG)) {
        pd->banked = 1;
        pd->gran = (v->DriverSpecificAttributeFlags & 0xFFFF) << 10;
        pd->winsz = ((v->DriverSpecificAttributeFlags >> 16) & 0x7FFF) << 10;
        if (!pd->gran || !pd->winsz) pd->gran = pd->winsz = 0x10000;
    } else if (v->DriverSpecificAttributeFlags & GW_SCALED_FLAG) {
        pd->pw = v->VideoMemoryBitmapWidth;
        pd->ph = v->VideoMemoryBitmapHeight;
        pd->scaled = (v->DriverSpecificAttributeFlags & 3) == 2 ? 2 : 1;
    }
    mem_free(modes);
    get_options(pd);
#ifdef FBCALLS
    { VIDEO_COLOR_CAPABILITIES cc; VIDEO_POINTER_CAPABILITIES pc; ULONG r;
      ioctl(hDriver, IOCTL_VIDEO_QUERY_COLOR_CAPABILITIES, NULL, 0, &cc, sizeof(cc), &r);
      ioctl(hDriver, IOCTL_VIDEO_QUERY_POINTER_CAPABILITIES, &r, 4, &pc, sizeof(pc), &r); }
#endif
    if (pdm && pdm->dmSize > FIELD_OFFSET(DEVMODEW, dmLogPixels) && pdm->dmLogPixels >= 72 &&
        pdm->dmLogPixels <= 240)
        dpi = pdm->dmLogPixels;

    memset(&gi, 0, sizeof(gi));
    gi.ulVersion = g_engine >= 0x30000 ? 0x5000 : g_engine >= 0x20000 ? 0x4000 : 0x3500;
#ifdef FORCE5000
    gi.ulVersion = 0x5000;
#endif
    gi.ulTechnology = DT_RASDISPLAY;
#ifdef FBLIKE
    gi.ulHorzSize = 320;
    gi.ulVertSize = 240;
    dpi = pdm ? pdm->dmLogPixels : 96;
#else
    gi.ulHorzSize = pd->w * 254 / (dpi * 10);
    gi.ulVertSize = pd->h * 254 / (dpi * 10);
#endif
    gi.ulHorzRes = pd->w;
    gi.ulVertRes = pd->h;
    gi.cBitsPixel = pd->bpp;
    gi.cPlanes = 1;
#ifdef NT3X
    /* NT 3.x programs take a NUMCOLORS of -1 (the usual value for direct
       colour) for a monochrome screen: Minesweeper (NUMCOLORS > 2 means
       colour) and other 3.1-era programs drew in black and white. Windows
       3.x display drivers report 20 there; a positive count of colours
       keeps them in colour */
    gi.ulNumColors = pd->bpp == 8 ? 20 : pd->bpp >= 24 ? 0x1000000 : pd->bpp == 16 ? 0x10000 : 0x8000;
#else
    gi.ulNumColors = pd->bpp == 8 ? 20 : (ULONG)-1;
#endif
    gi.flRaster = 0;
    gi.ulLogPixelsX = dpi;
    gi.ulLogPixelsY = dpi;
    gi.flTextCaps = TC_RA_ABLE;
    gi.ulDACRed = gi.ulDACGreen = gi.ulDACBlue = pd->bpp == 8 ? pd->dacbits : 8;
#ifdef FBLIKE
    if (pd->bpp == 16) { gi.ulDACRed = 5; gi.ulDACGreen = 6; gi.ulDACBlue = 5; }
#endif
    gi.ulAspectX = 0x24;
    gi.ulAspectY = 0x24;
    gi.ulAspectXY = 0x33;
    gi.xStyleStep = 1;
    gi.yStyleStep = 1;
    gi.denStyleStep = 3;
    gi.ciDevice.Red.x = 6700;   gi.ciDevice.Red.y = 3300;   gi.ciDevice.Red.Y = 0;
    gi.ciDevice.Green.x = 2100; gi.ciDevice.Green.y = 7100; gi.ciDevice.Green.Y = 0;
    gi.ciDevice.Blue.x = 1400;  gi.ciDevice.Blue.y = 800;   gi.ciDevice.Blue.Y = 0;
#ifdef VGADYES
    /* NT 4.0's VGA.DLL's values (test builds) */
    gi.ciDevice.Cyan.x = 1750;    gi.ciDevice.Cyan.y = 3950;    gi.ciDevice.Cyan.Y = 0;
    gi.ciDevice.Magenta.x = 4050; gi.ciDevice.Magenta.y = 2050; gi.ciDevice.Magenta.Y = 0;
    gi.ciDevice.Yellow.x = 4400;  gi.ciDevice.Yellow.y = 5200;  gi.ciDevice.Yellow.Y = 0;
#endif
    /* Cyan/Magenta/Yellow stay 0 as in the DDK framebuf driver: non-zero
       dyes send NT 4.0's halftone setup through a path that corrupts the
       USER metrics (dialogs end up with garbage sizes and never show) */
    gi.ciDevice.AlignmentWhite.x = 3127; gi.ciDevice.AlignmentWhite.y = 3290; gi.ciDevice.AlignmentWhite.Y = 0;
    gi.ciDevice.RedGamma = gi.ciDevice.GreenGamma = gi.ciDevice.BlueGamma = 20000;
    gi.ulDevicePelsDPI = 0;
    gi.ulPrimaryOrder = PRIMARY_ORDER_CBA;
    gi.ulHTPatternSize = HT_PATSIZE_4x4_M;
    gi.flHTFlags = HT_FLAG_ADDITIVE_PRIMS;
    gi.ulNumPalReg = pd->bpp == 8 ? 256 : 0;
    gi.ulHTOutputFormat = pd->bpp == 8 ? HT_FORMAT_8BPP : pd->bpp == 16 ? HT_FORMAT_16BPP :
                          pd->bpp == 24 ? HT_FORMAT_24BPP : HT_FORMAT_32BPP;
    gi.ulVRefresh = pd->freq;
    /* tail of GDIINFO: NT 3.x has ulVRefresh, ulDesktopHorzRes,
       ulDesktopVertRes, ulBltAlignment; NT 4.0 and later ulVRefresh,
       ulBltAlignment, ulDesktop/PanningHorzRes, ...VertRes (NT 4.0's
       VGA.DLL: ulBltAlignment 8 right after ulVRefresh) */
#ifdef TAILNT3
    if (g_engine < 0x30000) {
#else
    if (g_engine < 0x20000) {
#endif
        ULONG *p = &gi.ulVRefresh;
        p[1] = pd->w;
        p[2] = pd->h;
        p[3] = 1;
    } else {
        gi.ulBltAlignment = 1;
        gi.ulPanningHorzRes = pd->w;
        gi.ulPanningVertRes = pd->h;
    }
    memcpy(pdevcaps, &gi, cjCaps < sizeof(gi) ? cjCaps : sizeof(gi));
#if defined(DEVDEBUG) || defined(GWNT_E9)
    { ULONG k; for (k = 0; k < cjCaps / 4; k += 8)
        TRACE(("gi %x: %x %x %x %x %x %x %x %x\n", k * 4, pdevcaps[k], pdevcaps[k+1], pdevcaps[k+2], pdevcaps[k+3],
               pdevcaps[k+4], pdevcaps[k+5], pdevcaps[k+6], pdevcaps[k+7])); }
#endif

    memset(&di, 0, sizeof(di));
#ifdef NODITHER
    di.flGraphicsCaps = GCAPS_OPAQUERECT;
#else
    di.flGraphicsCaps = GCAPS_OPAQUERECT | GCAPS_MONO_DITHER;
#endif
    di.lfDefaultFont = lf_default;
    di.lfAnsiVarFont = lf_ansivar;
    di.lfAnsiFixFont = lf_ansifix;
    di.cFonts = 0;
    di.cxDither = di.cyDither = 8;
    if (pd->bpp == 8) {
        pd->pal = mem_alloc(256 * sizeof(PALETTEENTRY));
        if (!pd->pal) { mem_free(pd); return NULL; }
        default_palette(pd->pal);
        pd->palgen = ++g_palgen;
        pd->hpal = EngCreatePalette(PAL_INDEXED, 256, (ULONG *)pd->pal, 0, 0, 0);
        di.flGraphicsCaps |= GCAPS_PALMANAGED | GCAPS_COLOR_DITHER;
        di.iDitherFormat = BMF_8BPP;
    } else {
        pd->hpal = EngCreatePalette(PAL_BITFIELDS, 0, NULL, pd->rmask, pd->gmask, pd->bmask);
        di.iDitherFormat = pd->bpp == 16 ? BMF_16BPP : pd->bpp == 24 ? BMF_24BPP : BMF_32BPP;
    }
    if (!pd->hpal) { mem_free(pd->pal); mem_free(pd); return NULL; }
    TRACE(("EnablePDEV mode %x %ux%ux%u stride %u\n", pd->mode, pd->w, pd->h, pd->bpp, pd->stride));
    di.hpalDefault = pd->hpal;
#ifndef NT3X
    if (g_engine >= DDI_DRIVER_VERSION_NT5 && !pd->banked && (pd->bpp == 8 || pd->shadowed || pd->hwgam))
        di.flGraphicsCaps2 |= GCAPS2_CHANGEGAMMARAMP;
#endif
    memcpy(pdi, &di, cjDevInfo < sizeof(di) ? cjDevInfo : sizeof(di));
#if defined(DEVDEBUG) || defined(GWNT_E9)
    { ULONG *q = (ULONG *)pdi; TRACE(("di caps %x tail %x %x %x %x\n", q[0], q[70], q[71], q[72], q[73])); }
#endif
#ifndef NOPAT
    if (phsurfPatterns && cPat) make_patterns(pd, cPat, phsurfPatterns);
#endif
    return (DHPDEV)pd;
}

/* the PDEVs that are there. NT 3.1 leaves dhpdev of the bitmap that SetDIBitsToDevice draws from
 * as it was on the stack: a pointer to be compared before it is followed */
#define GW_MAXPDEV 16
static PDEV *g_pdevs[GW_MAXPDEV];

static PDEV *known(DHPDEV h)
{
    int i;
    if (h)
        for (i = 0; i < GW_MAXPDEV; i++)
            if (g_pdevs[i] == (PDEV *)h) return (PDEV *)h;
    return NULL;
}

VOID APIENTRY DrvCompletePDEV(DHPDEV dhpdev, HDEV hdev)
{
    int i;
    TRACE(("CompletePDEV\n"));
    if (!known(dhpdev))
        for (i = 0; i < GW_MAXPDEV; i++)
            if (!g_pdevs[i]) { g_pdevs[i] = (PDEV *)dhpdev; break; }
    ((PDEV *)dhpdev)->hdev = hdev;
}

VOID APIENTRY DrvDisablePDEV(DHPDEV dhpdev)
{
    ENTRY_TRACE("DrvDisablePDEV");
    PDEV *pd = (PDEV *)dhpdev;
    ULONG i;
    for (i = 0; i < GW_MAXPDEV; i++)
        if (g_pdevs[i] == pd) g_pdevs[i] = NULL;
    for (i = 0; i < HS_DDI_MAX; i++)
        if (pd->pat[i]) EngDeleteSurface(pd->pat[i]);
    if (pd->hpal) EngDeletePalette(pd->hpal);
    mem_free(pd->pal);
    mem_free(pd->ptr_attr);
    mem_free(pd->tbuf);
    mem_free(pd);
}

static BOOL set_mode(PDEV *pd)
{
    VIDEO_MODE vm;
    VIDEO_MODE_INFORMATION cur;
    ULONG ret;
    vm.RequestedMode = pd->mode;
    if (ioctl(pd->hDriver, IOCTL_VIDEO_SET_CURRENT_MODE, &vm, sizeof(vm), NULL, 0, &ret)) return FALSE;
    pd->start = 0;
#ifndef NOQCM
    if (!ioctl(pd->hDriver, IOCTL_VIDEO_QUERY_CURRENT_MODE, NULL, 0, &cur, sizeof(cur), &ret)) {
        pd->stride = cur.ScreenStride;
        pd->dacbits = cur.NumberRedBits;
    }
#endif
    if (pd->accel_ok) {
        /* known with the mode (GWMINI.C, gw_set_mode) */
        GWNT_INFO gi;

        if (!ioctl(pd->hDriver, IOCTL_GW_GET_INFO, NULL, 0, &gi, sizeof(gi), &ret) && ret >= sizeof(gi))
            pd->accel = gi.caps & (GW_CAP_FILL | GW_CAP_COPY | GW_CAP_MONO | GW_CAP_MONO_TRANS);
    }
    if (pd->hwgam) ioctl(pd->hDriver, IOCTL_GW_SET_GAMMA, pd->ramp, sizeof(pd->ramp), NULL, 0, &ret);
    return TRUE;
}

static HSURF banked_surface(PDEV *pd, PVOID win);
static void clear_screen(PDEV *pd);
static void banked_free(PDEV *pd);
static void flush_rect(PDEV *pd, LONG l, LONG t, LONG r, LONG b);

HSURF APIENTRY DrvEnableSurface(DHPDEV dhpdev)
{
    PDEV *pd = (PDEV *)dhpdev;
    VIDEO_MEMORY vm;
    VIDEO_MEMORY_INFORMATION mi;
    ULONG ret, fmt;
    SIZEL sz;
    HSURF hs;

    if (!set_mode(pd)) return NULL;
    vm.RequestedVirtualAddress = NULL;
    if (ioctl(pd->hDriver, IOCTL_VIDEO_MAP_VIDEO_MEMORY, &vm, sizeof(vm), &mi, sizeof(mi), &ret))
        return NULL;
    if (pd->banked) return banked_surface(pd, mi.FrameBufferBase);
    pd->fb = mi.FrameBufferBase;
    pd->vram = mi.VideoRamLength;
    pd->start = 0;
    if (pd->shadowed) {
        hs = banked_surface(pd, NULL);
        if (hs) return hs;
        goto fail;
    }
    sz.cx = pd->w;
    sz.cy = pd->h;
    fmt = pd->bpp == 8 ? BMF_8BPP : pd->bpp == 16 ? BMF_16BPP : pd->bpp == 24 ? BMF_24BPP : BMF_32BPP;
    hs = (HSURF)EngCreateBitmap(sz, pd->stride, fmt, BMF_TOPDOWN, pd->fb);
    if (!hs) goto fail;
    /* fills and copies on the GPU: the engine passes them to DrvBitBlt and
       DrvCopyBits, which draw the rest with the engine */
#ifdef NOBLTFN
    if (!EngAssociateSurface(hs, pd->hdev, 0)) {
#else
    if (!EngAssociateSurface(hs, pd->hdev, !pd->accel ? 0 :
                             HOOK_BITBLT | HOOK_COPYBITS | ((pd->accel & GW_CAP_MONO) ? HOOK_TEXTOUT : 0))) {
#endif
        EngDeleteSurface(hs);
        goto fail;
    }
    pd->hsurf = hs;
    if (pd->bpp == 8) load_palette(pd, 0, 256);
#ifdef TEST_FILL
    memset(pd->fb, 0x55, pd->stride * 100);
#endif
    TRACE(("EnableSurface fb %x stride %u hs %x\n", (ULONG)(ULONG_PTR)pd->fb, pd->stride, (ULONG)(ULONG_PTR)hs));
    return hs;
fail:
    vm.RequestedVirtualAddress = pd->fb;
    ioctl(pd->hDriver, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY, &vm, sizeof(vm), NULL, 0, &ret);
    pd->fb = NULL;
    return NULL;
}

VOID APIENTRY DrvDisableSurface(DHPDEV dhpdev)
{
    ENTRY_TRACE("DrvDisableSurface");
    PDEV *pd = (PDEV *)dhpdev;
    VIDEO_MEMORY vm;
    ULONG ret;
    TRACE(("DisableSurface\n"));
    if (pd->hsurf) EngDeleteSurface(pd->hsurf);
    pd->hsurf = NULL;
    if (pd->banked || pd->shadowed) banked_free(pd);
    if (pd->fb) {
        vm.RequestedVirtualAddress = pd->fb;
        ioctl(pd->hDriver, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY, &vm, sizeof(vm), NULL, 0, &ret);
        pd->fb = NULL;
    }
}

BOOL APIENTRY DrvAssertMode(DHPDEV dhpdev, BOOL enable)
{
    ENTRY_TRACE("DrvAssertMode");
    PDEV *pd = (PDEV *)dhpdev;
    ULONG ret;
    TRACE(("AssertMode %u\n", enable));
    if (enable) {
        if (!set_mode(pd)) return FALSE;
        if (pd->bpp == 8) load_palette(pd, 0, 256);
        if (pd->pso) {
            pd->pos = (ULONG)-1;
            if (pd->scaled) clear_screen(pd);
            flush_rect(pd, 0, 0, (LONG)pd->w, (LONG)pd->h);
        }
        /* the mode set turned the hardware pointer off */
        if (pd->ptr_hw && pd->ptr_attr) {
            pd->ptr_attr->Enable = pd->ptr_shown;
            ioctl(pd->hDriver, IOCTL_VIDEO_SET_POINTER_ATTR, pd->ptr_attr, pd->ptr_size, NULL, 0, &ret);
        }
        return TRUE;
    }
    pd->ptr_shown = 0;
    return !ioctl(pd->hDriver, IOCTL_VIDEO_RESET_DEVICE, NULL, 0, NULL, 0, &ret);
}

BOOL APIENTRY DrvSetPalette(DHPDEV dhpdev, PALOBJ *ppalo, FLONG fl, ULONG start, ULONG n)
{
    ENTRY_TRACE("DrvSetPalette");
    PDEV *pd = (PDEV *)dhpdev;
    TRACE(("SetPalette %u %u\n", start, n));
    if (!pd->pal || start >= 256) return FALSE;
    if (start + n > 256) n = 256 - start;
    if (PALOBJ_cGetColors(ppalo, start, n, (ULONG *)&pd->pal[start]) != n) return FALSE;
    pd->palgen = ++g_palgen;
    return load_palette(pd, start, n);
}

/*
 * NT 4.0 takes 64 KB of modes, about 300; drivers here list thousands (every size, depth and
 * refresh rate). It gets a choice: the mode a program asked for with GWESC_WANT_MODE, then
 * the usual sizes and the desktops over several monitors at 60 Hz, their highest rate, the
 * other usual rates, and more as long as there is room.
 */
#define NT4_MODES 300
static GWNT_MODE g_want;

static int nt4_level(const VIDEO_MODE_INFORMATION *m, ULONG n, ULONG i)
{
    static const USHORT size[][2] = {
        { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 }, { 1280, 1024 },
        { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 },
        { 2048, 1536 }, { 2560, 1440 }, { 2560, 1600 }, { 3840, 2160 } };
    static const USHORT rate[] = { 60, 75, 85, 100, 120, 144, 165, 240 };
    ULONG w = m[i].VisScreenWidth, h = m[i].VisScreenHeight, hz = m[i].Frequency, bpp = mode_bpp(&m[i]), k;
    int l = bpp == 8 || bpp == 16 || bpp == 32 ? 0 : 3, s = 2;

    if (g_want.w == w && g_want.h == h && g_want.bpp == bpp && (!g_want.hz || g_want.hz == hz)) return 0;
    for (k = 0; k < sizeof(size) / sizeof(size[0]); k++)
        if (size[k][0] == w && size[k][1] == h) s = 0;
    if (s && w >= 640 && h >= 480 && (w * 10 > h * 23 || w * 10 < h * 9)) s = 0;    /* several monitors */
    if (hz == 60) return 1 + l + s;
    for (k = i + 1; k < n; k++)             /* (listed with the rates going up) */
        if (m[k].VisScreenWidth == w && m[k].VisScreenHeight == h && mode_bpp(&m[k]) == bpp && m[k].Frequency > hz) break;
    if (k == n) return 2 + l + s;
    for (k = 1; k < sizeof(rate) / sizeof(rate[0]); k++)
        if (rate[k] == hz) return 3 + l + s;
    return 6 + l + s;
}

/* the chosen ones to the front, in their order; how many */
static ULONG nt4_choose(VIDEO_MODE_INFORMATION *m, ULONG n)
{
    BYTE *lv = mem_alloc(n);
    ULONG i, k, out = 0, left = NT4_MODES;

    if (!lv) return n < NT4_MODES ? n : NT4_MODES;
    for (i = 0; i < n; i++) lv[i] = (BYTE)nt4_level(m, n, i);
    for (k = 0; k < 16 && left; k++)
        for (i = 0; i < n && left; i++)
            if (lv[i] == k) { lv[i] = 0xFF; left--; }
    for (i = 0; i < n; i++)
        if (lv[i] == 0xFF) m[out++] = m[i];
    mem_free(lv);
    return out;
}

ULONG APIENTRY DrvGetModes(HANDLE hDriver, ULONG cjSize, DEVMODEW *pdm)
{
    VIDEO_MODE_INFORMATION *m;
    ULONG n, i, out = 0, dmsz;
    if (!g_hdrv) g_hdrv = hDriver;
    TRACE(("GetModes %u %x\n", cjSize, (ULONG)(ULONG_PTR)pdm));
#ifdef GM0
    return 0;
#endif
    /* DEVMODEW as the engine knows it: NT 3.x ends at dmDisplayFrequency
       (0xBC), NT 4.0 adds the ICM fields (0xD4), 2000 the panning size */
    dmsz = g_engine < 0x20000 ? 0xBC : g_engine < 0x30000 ? 0xD4 : sizeof(DEVMODEW);
    m = get_modes(hDriver, &n);
    TRACE(("GetModes n=%u\n", n));
    if (!m) return 0;
    if (g_engine >= 0x20000 && g_engine < 0x30000 && n > NT4_MODES) n = nt4_choose(m, n);
    if (!pdm) { mem_free(m); return n * dmsz; }
    for (i = 0; i < n && (out + 1) * dmsz <= cjSize; i++, out++) {
        DEVMODEW *d = (DEVMODEW *)((char *)pdm + out * dmsz);
        static const WCHAR name[] = L"gpuwin";
        memset(d, 0, dmsz);
        memcpy(d->dmDeviceName, name, sizeof(name));
        d->dmSpecVersion = g_engine < 0x20000 ? 0x320 : g_engine < 0x30000 ? 0x400 : DM_SPECVERSION;
        d->dmDriverVersion = d->dmSpecVersion;
        d->dmSize = (WORD)dmsz;
        d->dmBitsPerPel = mode_bpp(&m[i]);
        d->dmPelsWidth = m[i].VisScreenWidth;
        d->dmPelsHeight = m[i].VisScreenHeight;
        d->dmDisplayFrequency = m[i].Frequency;
        d->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_DISPLAYFLAGS;
    }
    mem_free(m);
    return out * dmsz;
}


/* ------------------------------------------------------------------ */
/* banked modes: a copy of the screen in system memory                 */

static void set_pos(PDEV *pd, ULONG pos)
{
    ULONG r;
    if (pos == pd->pos) return;
    pd->pos = ioctl(pd->hDriver, IOCTL_GW_SET_BANK, &pos, sizeof(pos), NULL, 0, &r) ? (ULONG)-1 : pos;
}

static void copy_out(BYTE *d, const BYTE *s, ULONG n)
{
    while (n && ((ULONG_PTR)d & 3)) { *d++ = *s++; n--; }
    while (n >= 4) { *(volatile ULONG *)d = *(const ULONG *)s; d += 4; s += 4; n -= 4; }
    while (n--) *d++ = *s++;
}

/* the shadow of a linear frame buffer mode: copied, turned, scaled and
   put through the colour tables on the way */
static void lfb_flush(PDEV *pd, LONG l, LONG t, LONG r, LONG b)
{
    ULONG Bpp = pd->Bpp;
    LONG x, y;
    BYTE *fb = pd->fb;
    if (pd->start) return;              /* a DirectDraw back buffer is shown */
    if (pd->scaled) {
        /* the screen pixels that show desktop pixels l..r, t..b */
        LONG X0 = pd->dx0 + l * pd->dw / (LONG)pd->w, X1 = pd->dx0 + (r * pd->dw + (LONG)pd->w - 1) / (LONG)pd->w;
        LONG Y0 = pd->dy0 + t * pd->dh / (LONG)pd->h, Y1 = pd->dy0 + (b * pd->dh + (LONG)pd->h - 1) / (LONG)pd->h;
        ULONG step = ((ULONG)pd->w << 16) / (ULONG)pd->dw;
        for (y = Y0; y < Y1; y++) {
            ULONG sy = (ULONG)(y - pd->dy0) * pd->h / (ULONG)pd->dh;
            const BYTE *srow = pd->shadow + sy * (ULONG)pd->sstride;
            BYTE *d = fb + (ULONG)y * (ULONG)pd->stride + (ULONG)X0 * Bpp;
            ULONG sx16 = (ULONG)(X0 - pd->dx0) * step;
            for (x = X0; x < X1; x++, d += Bpp, sx16 += step) {
                ULONG v = get_px(srow + (sx16 >> 16) * Bpp, Bpp);
                put_px(d, Bpp, pd->lut_on ? lut_px(pd, v) : v);
            }
        }
        return;
    }
    if (!pd->rot) {
        for (y = t; y < b; y++) {
            const BYTE *s = pd->shadow + (ULONG)y * (ULONG)pd->sstride + (ULONG)l * Bpp;
            BYTE *d = fb + (ULONG)y * (ULONG)pd->stride + (ULONG)l * Bpp;
            if (pd->lut_on && pd->bpp > 8) {
                for (x = l; x < r; x++, s += Bpp, d += Bpp) put_px(d, Bpp, lut_px(pd, get_px(s, Bpp)));
            } else
                copy_out(d, s, (ULONG)(r - l) * Bpp);
        }
        return;
    }
    /* turned: desktop (x, y) is shown at
         90: (pw-1-y, x)   180: (pw-1-x, ph-1-y)   270: (y, ph-1-x) */
    for (y = t; y < b; y++) {
        const BYTE *s = pd->shadow + (ULONG)y * (ULONG)pd->sstride + (ULONG)l * Bpp;
        for (x = l; x < r; x++, s += Bpp) {
            ULONG v = get_px(s, Bpp), X, Y;
            if (pd->lut_on && pd->bpp > 8) v = lut_px(pd, v);
            switch (pd->rot) {
            case 1: X = pd->pw - 1 - (ULONG)y; Y = (ULONG)x; break;
            case 2: X = pd->pw - 1 - (ULONG)x; Y = pd->ph - 1 - (ULONG)y; break;
            default: X = (ULONG)y; Y = pd->ph - 1 - (ULONG)x; break;
            }
            put_px(fb + Y * (ULONG)pd->stride + X * Bpp, Bpp, v);
        }
    }
}

/* the borders of a scaled desktop */
static void clear_screen(PDEV *pd)
{
    ULONG y;
    if (!pd->fb) return;
    for (y = 0; y < pd->ph; y++) memset((BYTE *)pd->fb + y * (ULONG)pd->stride, 0, pd->pw * pd->Bpp);
}

#ifndef EXIT_TRACE
#define EXIT_TRACE(n)
#endif

/* a frame buffer in system memory: the driver shows the rectangle at the next refresh */
static void kflush_rect(PDEV *pd, LONG l, LONG t, LONG r, LONG b)
{
    GWNT_RECT rc;
    ULONG ret;
    if (pd->start) return;              /* a DirectDraw back buffer is shown */
    rc.l = l; rc.t = t; rc.r = r; rc.b = b;
    ioctl(pd->hDriver, IOCTL_GW_FLUSH, &rc, sizeof(rc), NULL, 0, &ret);
}

/* copies a rectangle of the shadow to video memory */
static void flush_rect(PDEV *pd, LONG l, LONG t, LONG r, LONG b)
{
    LONG y;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (r > (LONG)pd->w) r = (LONG)pd->w;
    if (b > (LONG)pd->h) b = (LONG)pd->h;
    if (l >= r || t >= b || !pd->shadow) return;
    if (pd->direct) { kflush_rect(pd, l, t, r, b); return; }
    if (!pd->banked) {
        lfb_flush(pd, l, t, r, b);
        if (pd->kflush) {
            if (pd->rot || pd->scaled) kflush_rect(pd, 0, 0, (LONG)pd->pw, (LONG)pd->ph);
            else kflush_rect(pd, l, t, r, b);
        }
        return;
    }
    if (!pd->win) return;
    for (y = t; y < b; y++) {
        ULONG off = (ULONG)y * (ULONG)pd->stride + (ULONG)l * pd->Bpp;
        ULONG n = (ULONG)(r - l) * pd->Bpp;
        const BYTE *src = pd->shadow + (ULONG)y * (ULONG)pd->sstride + (ULONG)l * pd->Bpp;
        while (n) {
            ULONG base = pd->pos * pd->gran, chunk;
            if (pd->pos == (ULONG)-1 || off < base || off >= base + pd->winsz) {
                set_pos(pd, off / pd->gran);
                if (pd->pos == (ULONG)-1) return;
                base = pd->pos * pd->gran;
            }
            chunk = base + pd->winsz - off;
            if (chunk > n) chunk = n;
            copy_out(pd->win + (off - base), src, chunk);
            off += chunk; src += chunk; n -= chunk;
        }
    }
}

/* the part of rc inside the clipping */
static void flush(PDEV *pd, const RECTL *rc, CLIPOBJ *co)
{
    RECTL x = *rc;
    if (x.left > x.right) { LONG t = x.left; x.left = x.right; x.right = t; }
    if (x.top > x.bottom) { LONG t = x.top; x.top = x.bottom; x.bottom = t; }
    if (co && co->iDComplexity != DC_TRIVIAL) {
        if (x.left < co->rclBounds.left) x.left = co->rclBounds.left;
        if (x.top < co->rclBounds.top) x.top = co->rclBounds.top;
        if (x.right > co->rclBounds.right) x.right = co->rclBounds.right;
        if (x.bottom > co->rclBounds.bottom) x.bottom = co->rclBounds.bottom;
    }
    flush_rect(pd, x.left, x.top, x.right, x.bottom);
}

static void flush_path(PDEV *pd, PATHOBJ *po, CLIPOBJ *co, LONG extra)
{
    RECTFX b;
    RECTL r;
    PATHOBJ_vGetBounds(po, &b);
    r.left = (b.xLeft >> 4) - 1 - extra;
    r.top = (b.yTop >> 4) - 1 - extra;
    r.right = ((b.xRight + 15) >> 4) + 2 + extra;
    r.bottom = ((b.yBottom + 15) >> 4) + 2 + extra;
    flush(pd, &r, co);
}

/* our screen surface when what is drawn must be flushed: the device surface
   over the shadow bitmap, or the engine bitmap over a system-memory frame
   buffer (pd->direct); NULL for other surfaces */
static PDEV *devpd(SURFOBJ *so)
{
    PDEV *pd;
    if (!so) return NULL;
    if (so->iType == STYPE_DEVICE && so->dhsurf) return (PDEV *)so->dhsurf;
    pd = known(so->dhpdev);
    return pd && so->iType == STYPE_BITMAP && pd->direct && pd->hsurf && so->hsurf == pd->hsurf ? pd : NULL;
}

/* ... the surface the engine draws on */
static SURFOBJ *punt(SURFOBJ *so)
{
    PDEV *pd = devpd(so);
    return pd && !pd->direct ? pd->pso : so;
}

static void banked_free(PDEV *pd)
{
    VIDEO_MEMORY vm;
    ULONG ret;
    if (pd->pso) EngUnlockSurface(pd->pso);
    pd->pso = NULL;
    if (pd->hbm) EngDeleteSurface(pd->hbm);
    pd->hbm = NULL;
    if (!pd->direct) mem_free(pd->shadow);
    pd->shadow = NULL;
    if (pd->win) {
        vm.RequestedVirtualAddress = pd->win;
        ioctl(pd->hDriver, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY, &vm, sizeof(vm), NULL, 0, &ret);
        pd->win = NULL;
    }
}

static HSURF banked_surface(PDEV *pd, PVOID win)
{
    SIZEL sz;
    ULONG fmt = pd->bpp == 8 ? BMF_8BPP : pd->bpp == 16 ? BMF_16BPP : pd->bpp == 24 ? BMF_24BPP : BMF_32BPP;
    HSURF hs;
    pd->win = win;
    pd->pos = (ULONG)-1;
    if (pd->banked) pd->vram = 0;
    sz.cx = pd->w;
    sz.cy = pd->h;
    if (pd->direct) {
        /* the engine draws in the frame buffer itself; every call hooked, to
           flush what it drew */
        pd->sstride = (LONG)pd->stride;
        pd->shadow = pd->fb;
        hs = (HSURF)EngCreateBitmap(sz, pd->stride, fmt, BMF_TOPDOWN, pd->fb);
        if (!hs) goto fail;
        if (!EngAssociateSurface(hs, pd->hdev, HOOK_BITBLT | HOOK_COPYBITS | HOOK_STRETCHBLT | HOOK_TEXTOUT |
                                 HOOK_STROKEPATH | HOOK_FILLPATH | HOOK_STROKEANDFILLPATH | HOOK_PAINT |
                                 (g_engine >= DDI_DRIVER_VERSION_NT5 ? GW_HOOK_NT5 : 0))) {
            EngDeleteSurface(hs);
            goto fail;
        }
        pd->hsurf = hs;
        if (pd->bpp == 8) load_palette(pd, 0, 256);
        flush_rect(pd, 0, 0, (LONG)pd->w, (LONG)pd->h);
        TRACE(("EnableSurface direct: fb %x stride %u\n", (ULONG)(ULONG_PTR)pd->fb, pd->stride));
        return hs;
    }
    pd->sstride = (LONG)((pd->w * pd->Bpp + 3) & ~3UL);
    pd->shadow = mem_alloc((ULONG)pd->sstride * pd->h);
    if (!pd->shadow) goto fail;
    pd->hbm = (HSURF)EngCreateBitmap(sz, pd->sstride, fmt, BMF_TOPDOWN, pd->shadow);
    if (!pd->hbm || !EngAssociateSurface(pd->hbm, pd->hdev, 0)) goto fail;
    pd->pso = EngLockSurface(pd->hbm);
    if (!pd->pso) goto fail;
    hs = EngCreateDeviceSurface((DHSURF)pd, sz, fmt);
    if (!hs) goto fail;
    if (!EngAssociateSurface(hs, pd->hdev, HOOK_BITBLT | HOOK_COPYBITS | HOOK_STRETCHBLT | HOOK_TEXTOUT |
                             HOOK_STROKEPATH | HOOK_FILLPATH | HOOK_STROKEANDFILLPATH | HOOK_PAINT |
                                 (g_engine >= DDI_DRIVER_VERSION_NT5 ? GW_HOOK_NT5 : 0))) {
        EngDeleteSurface(hs);
        goto fail;
    }
    pd->hsurf = hs;
    if (pd->bpp == 8) load_palette(pd, 0, 256);
    if (pd->scaled) clear_screen(pd);
    flush_rect(pd, 0, 0, (LONG)pd->w, (LONG)pd->h);
    TRACE(("EnableSurface shadow: window %x gran %x size %x shadow %x\n", (ULONG)(ULONG_PTR)win, pd->gran,
           pd->winsz, (ULONG)(ULONG_PTR)pd->shadow));
    return hs;
fail:
    banked_free(pd);
    return NULL;
}

/* ---- GPU acceleration ----------------------------------------------------- */

/* the screen surface when the GPU draws into it (not the shadow copy) */
static PDEV *screen_pd(SURFOBJ *so)
{
    PDEV *pd;
    if (!so) return NULL;
    pd = known(so->dhpdev);
    return pd && so->hsurf == pd->hsurf && pd->accel && !pd->shadowed && !pd->banked ? pd : NULL;
}

#define GW_BATCH 32

/* the parts of rd the clip object lets through, in the order dir */
typedef struct { ULONG c; RECTL arcl[GW_BATCH]; } GWENUM;

static int clip_rect(RECTL *r, const RECTL *a, const RECTL *b)
{
    r->left = a->left > b->left ? a->left : b->left;
    r->top = a->top > b->top ? a->top : b->top;
    r->right = a->right < b->right ? a->right : b->right;
    r->bottom = a->bottom < b->bottom ? a->bottom : b->bottom;
    return r->left < r->right && r->top < r->bottom;
}

typedef void (*GWRECTFN)(PDEV *pd, const RECTL *r, ULONG n, void *ctx);

static void for_clip(PDEV *pd, CLIPOBJ *co, const RECTL *rd, ULONG dir, GWRECTFN fn, void *ctx)
{
    RECTL r[GW_BATCH];
    ULONG n = 0, i;
    if (!co || co->iDComplexity == DC_TRIVIAL) {
        r[0] = *rd;
        fn(pd, r, 1, ctx);
        return;
    }
    if (co->iDComplexity == DC_RECT) {
        if (clip_rect(&r[0], rd, &co->rclBounds)) fn(pd, r, 1, ctx);
        return;
    }
    {
        GWENUM e;
        BOOL more;
        CLIPOBJ_cEnumStart(co, FALSE, CT_RECTANGLES, dir, 0);
        do {
            more = CLIPOBJ_bEnum(co, sizeof(e), (ULONG *)&e);
            for (i = 0; i < e.c && i < GW_BATCH; i++) {
                if (!clip_rect(&r[n], rd, &e.arcl[i])) continue;
                if (++n == GW_BATCH) { fn(pd, r, n, ctx); n = 0; }
            }
        } while (more);
        if (n) fn(pd, r, n, ctx);
    }
}

static void fill_fn(PDEV *pd, const RECTL *r, ULONG n, void *ctx)
{
    GWNT_FILL f[GW_BATCH];
    ULONG i, ret, color = *(ULONG *)ctx;
    for (i = 0; i < n; i++) {
        f[i].x = r[i].left;
        f[i].y = r[i].top;
        f[i].w = r[i].right - r[i].left;
        f[i].h = r[i].bottom - r[i].top;
        f[i].color = color;
    }
    ioctl(pd->hDriver, IOCTL_GW_FILL, f, n * sizeof(GWNT_FILL), NULL, 0, &ret);
}

typedef struct { const RECTL *rd; const POINTL *ps; } COPYCTX;

static void copy_fn(PDEV *pd, const RECTL *r, ULONG n, void *ctx)
{
    const COPYCTX *c = ctx;
    GWNT_COPY cp[GW_BATCH];
    ULONG i, ret;
    for (i = 0; i < n; i++) {
        cp[i].dx = r[i].left;
        cp[i].dy = r[i].top;
        cp[i].sx = c->ps->x + (r[i].left - c->rd->left);
        cp[i].sy = c->ps->y + (r[i].top - c->rd->top);
        cp[i].w = r[i].right - r[i].left;
        cp[i].h = r[i].bottom - r[i].top;
    }
    ioctl(pd->hDriver, IOCTL_GW_COPY, cp, n * sizeof(GWNT_COPY), NULL, 0, &ret);
}

/* solid fills (PATCOPY with a solid brush) and screen-to-screen copies
   (SRCCOPY without colour translation) on the GPU; FALSE: the engine
   draws it. The miniport waits for the GPU before it returns, so the
   engine's own drawing never overtakes the GPU's */
static BOOL accel_blt(PDEV *pd, SURFOBJ *src, SURFOBJ *msk, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd,
                      POINTL *ps, BRUSHOBJ *bo, ROP4 rop)
{
    if (msk || rd->left >= rd->right || rd->top >= rd->bottom) return FALSE;
    if (rop == 0xF0F0 && bo && bo->iSolidColor != 0xFFFFFFFF && (pd->accel & GW_CAP_FILL)) {
        ULONG color = bo->iSolidColor;
        for_clip(pd, co, rd, CD_ANY, fill_fn, &color);
        return TRUE;
    }
    if (rop == 0xCCCC && src && ps && screen_pd(src) == pd && (!xo || (xo->flXlate & XO_TRIVIAL)) &&
        (pd->accel & GW_CAP_COPY)) {
        COPYCTX c;
        /* rectangles in the order that does not overwrite a source that is
           still to be copied */
        ULONG dir = ps->y >= rd->top ? (ps->x >= rd->left ? CD_RIGHTDOWN : CD_LEFTDOWN) :
                                       (ps->x >= rd->left ? CD_RIGHTUP : CD_LEFTUP);
        c.rd = rd;
        c.ps = ps;
        for_clip(pd, co, rd, dir, copy_fn, &c);
        return TRUE;
    }
    return FALSE;
}

BOOL APIENTRY DrvBitBlt(SURFOBJ *dst, SURFOBJ *src, SURFOBJ *msk, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd,
                        POINTL *ps, POINTL *pm, BRUSHOBJ *bo, POINTL *pb, ROP4 rop)
{
    ENTRY_TRACE("DrvBitBlt");
    PDEV *pd = devpd(dst), *sp = screen_pd(dst);
    BOOL ok;
    if (sp && accel_blt(sp, src, msk, co, xo, rd, ps, bo, rop)) return TRUE;
    ok = EngBitBlt(punt(dst), punt(src), msk, co, xo, rd, ps, pm, bo, pb, rop);
    EXIT_TRACE("Eng of DrvBitBlt");
    if (pd) flush(pd, rd, co);
    EXIT_TRACE("DrvBitBlt");
    return ok;
}

BOOL APIENTRY DrvCopyBits(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd, POINTL *ps)
{
    ENTRY_TRACE("DrvCopyBits");
#ifdef TRACE_ALL
    if (src) TRACE(("src type %u fmt %u %ux%u delta %x bits %x scan0 %x hsurf %x dhpdev %x\n", (ULONG)src->iType, src->iBitmapFormat, src->sizlBitmap.cx,
           src->sizlBitmap.cy, src->lDelta, (ULONG)(ULONG_PTR)src->pvBits, (ULONG)(ULONG_PTR)src->pvScan0, (ULONG)(ULONG_PTR)src->hsurf, (ULONG)(ULONG_PTR)src->dhpdev));
    TRACE(("dst %u,%u-%u,%u src %u,%u clip %x mode %x xlate %x flags %x\n", rd->left, rd->top, rd->right, rd->bottom, ps->x, ps->y,
           (ULONG)(ULONG_PTR)co, co ? (ULONG)co->iDComplexity : 99, (ULONG)(ULONG_PTR)xo, xo ? (ULONG)xo->flXlate : 0));
#endif
    PDEV *pd = devpd(dst), *sp = screen_pd(dst);
    BOOL ok;
    if (sp && accel_blt(sp, src, NULL, co, xo, rd, ps, NULL, 0xCCCC)) return TRUE;
    ok = EngCopyBits(punt(dst), punt(src), co, xo, rd, ps);
    EXIT_TRACE("Eng of DrvCopyBits");
    if (pd) flush(pd, rd, co);
    EXIT_TRACE("DrvCopyBits");
    return ok;
}

BOOL APIENTRY DrvStretchBlt(SURFOBJ *dst, SURFOBJ *src, SURFOBJ *msk, CLIPOBJ *co, XLATEOBJ *xo,
                            COLORADJUSTMENT *ca, POINTL *pht, RECTL *rd, RECTL *rs, POINTL *pm, ULONG mode)
{
    ENTRY_TRACE("DrvStretchBlt");
    PDEV *pd = devpd(dst);
    BOOL ok = EngStretchBlt(punt(dst), punt(src), msk, co, xo, ca, pht, rd, rs, pm, mode);
    if (pd) flush(pd, rd, co);
    return ok;
}

/* text on the screen: the opaque rectangle filled on the GPU, the glyphs
   (with their background) by one colour expansion; transparent text by a
   colour expansion that leaves the background, where the GPU has one.
   Other mixes, complex clipping, underlines and glyphs GDI does not give
   as bits stay with the engine */
#define GW_TBUF 0x8000

static BOOL accel_text(PDEV *pd, STROBJ *str, CLIPOBJ *co, RECTL *rx, RECTL *ro, BRUSHOBJ *bf, BRUSHOBJ *bo,
                       MIX mix)
{
    RECTL c, a, bk = str->rclBkGround;
    GWNT_MONO *m;
    BYTE *bits;
    ULONG w, h, stride, ret, ng, i;
    GLYPHPOS *gp;
    BOOL more;

    if (!(pd->accel & GW_CAP_MONO) || rx || (mix & 0xFF) != R2_COPYPEN || !bf || bf->iSolidColor == 0xFFFFFFFF)
        return FALSE;
    if (ro) {
        if (!(pd->accel & GW_CAP_FILL) || !bo || bo->iSolidColor == 0xFFFFFFFF)
            return FALSE;
        if (ro->left > bk.left || ro->top > bk.top || ro->right < bk.right || ro->bottom < bk.bottom)
            return FALSE;
    } else if (!(pd->accel & GW_CAP_MONO_TRANS)) {
        return FALSE;
    }
    c.left = 0; c.top = 0; c.right = pd->w; c.bottom = pd->h;
    if (co && co->iDComplexity != DC_TRIVIAL) {
        if (co->iDComplexity != DC_RECT) return FALSE;
        if (!clip_rect(&c, &c, &co->rclBounds)) return TRUE;
    }
    if (!pd->tbuf) {
        pd->tbuf = mem_alloc(GW_TBUF);
        if (!pd->tbuf) return FALSE;
    }
    m = (GWNT_MONO *)pd->tbuf;
    bits = (BYTE *)(m + 1);
    if (clip_rect(&a, &bk, &c)) {
        w = a.right - a.left;
        h = a.bottom - a.top;
        stride = (w + 7) >> 3;
        if (sizeof(*m) + stride * h > GW_TBUF) return FALSE;
        memset(bits, 0, stride * h);
        STROBJ_vEnumStart(str);
        do {
            more = STROBJ_bEnum(str, &ng, &gp);
            for (i = 0; i < ng; i++) {
                GLYPHBITS *gb = gp[i].pgdf ? gp[i].pgdf->pgb : NULL;
                LONG gx, gy, cx, cy, rb, r, k;
                if (!gb) return FALSE;
                gx = gp[i].ptl.x + gb->ptlOrigin.x - a.left;
                gy = gp[i].ptl.y + gb->ptlOrigin.y - a.top;
                cx = gb->sizlBitmap.cx;
                cy = gb->sizlBitmap.cy;
                rb = (cx + 7) >> 3;
                for (r = 0; r < cy; r++) {
                    const BYTE *src = gb->aj + r * rb;
                    BYTE *dst;
                    LONG y = gy + r;
                    if (y < 0 || y >= (LONG)h) continue;
                    dst = bits + y * stride;
                    for (k = 0; k < cx; k++) {
                        LONG x = gx + k;
                        if (x < 0 || x >= (LONG)w || !(src[k >> 3] & (0x80 >> (k & 7)))) continue;
                        dst[x >> 3] |= (BYTE)(0x80 >> (x & 7));
                    }
                }
            }
        } while (more);
    } else {
        w = 0;
    }
    /* the opaque rectangle, then the text */
    if (ro) {
        RECTL f;
        ULONG color = bo->iSolidColor;
        if (clip_rect(&f, ro, &c)) fill_fn(pd, &f, 1, &color);
    }
    if (w) {
        m->x = a.left;
        m->y = a.top;
        m->w = w;
        m->h = h;
        m->fg = bf->iSolidColor;
        m->bg = ro ? bo->iSolidColor : GW_MONO_TRANSPARENT;
        if (!ro) ENTRY_TRACE("accel_text transparent");
        m->stride = stride;
        if (ioctl(pd->hDriver, IOCTL_GW_MONO, m, sizeof(*m) + stride * h, NULL, 0, &ret)) {
            /* the GPU refused it: the engine draws the glyphs */
            return FALSE;
        }
    }
    return TRUE;
}

BOOL APIENTRY DrvTextOut(SURFOBJ *so, STROBJ *str, FONTOBJ *fo, CLIPOBJ *co, RECTL *rx, RECTL *ro,
                         BRUSHOBJ *bf, BRUSHOBJ *bo, POINTL *po, MIX mix)
{
    ENTRY_TRACE("DrvTextOut");
    PDEV *pd = devpd(so), *sp = screen_pd(so);
    BOOL ok;
    if (sp && accel_text(sp, str, co, rx, ro, bf, bo, mix)) {
        ENTRY_TRACE("accel_text");
        return TRUE;
    }
    ok = EngTextOut(punt(so), str, fo, co, rx, ro, bf, bo, po, mix);
    if (pd) {
        RECTL r = str->rclBkGround;
        if (ro) {
            if (ro->left < r.left) r.left = ro->left;
            if (ro->top < r.top) r.top = ro->top;
            if (ro->right > r.right) r.right = ro->right;
            if (ro->bottom > r.bottom) r.bottom = ro->bottom;
        }
        if (rx)             /* underline / strike out: up to a null rectangle */
            for (; rx->left || rx->top || rx->right || rx->bottom; rx++) {
                if (rx->left < r.left) r.left = rx->left;
                if (rx->top < r.top) r.top = rx->top;
                if (rx->right > r.right) r.right = rx->right;
                if (rx->bottom > r.bottom) r.bottom = rx->bottom;
            }
        flush(pd, &r, co);
    }
    return ok;
}

/* geometric (wide) lines: their width is not known here without floating
   point - the clip bounds, or the whole screen */
static LONG line_extra(LINEATTRS *la)
{
    return la && (la->fl & LA_GEOMETRIC) ? 0x4000 : 1;
}

BOOL APIENTRY DrvStrokePath(SURFOBJ *so, PATHOBJ *po, CLIPOBJ *co, XFORMOBJ *xo, BRUSHOBJ *bo, POINTL *pb,
                            LINEATTRS *la, MIX mix)
{
    ENTRY_TRACE("DrvStrokePath");
    PDEV *pd = devpd(so);
    BOOL ok = EngStrokePath(punt(so), po, co, xo, bo, pb, la, mix);
    if (pd) flush_path(pd, po, co, line_extra(la));
    return ok;
}

BOOL APIENTRY DrvFillPath(SURFOBJ *so, PATHOBJ *po, CLIPOBJ *co, BRUSHOBJ *bo, POINTL *pb, MIX mix, FLONG fl)
{
    ENTRY_TRACE("DrvFillPath");
    PDEV *pd = devpd(so);
    BOOL ok = EngFillPath(punt(so), po, co, bo, pb, mix, fl);
    if (pd) flush_path(pd, po, co, 1);
    return ok;
}

BOOL APIENTRY DrvStrokeAndFillPath(SURFOBJ *so, PATHOBJ *po, CLIPOBJ *co, XFORMOBJ *xo, BRUSHOBJ *bs,
                                   LINEATTRS *la, BRUSHOBJ *bf, POINTL *pb, MIX mix, FLONG fl)
{
    ENTRY_TRACE("DrvStrokeAndFillPath");
    PDEV *pd = devpd(so);
    BOOL ok = EngStrokeAndFillPath(punt(so), po, co, xo, bs, la, bf, pb, mix, fl);
    if (pd) flush_path(pd, po, co, line_extra(la));
    return ok;
}

BOOL APIENTRY DrvPaint(SURFOBJ *so, CLIPOBJ *co, BRUSHOBJ *bo, POINTL *pb, MIX mix)
{
    ENTRY_TRACE("DrvPaint");
    PDEV *pd = devpd(so);
    BOOL ok = EngPaint(punt(so), co, bo, pb, mix);
    if (pd) {
        if (co && co->iDComplexity != DC_TRIVIAL)
            flush_rect(pd, co->rclBounds.left, co->rclBounds.top, co->rclBounds.right, co->rclBounds.bottom);
        else
            flush_rect(pd, 0, 0, (LONG)pd->w, (LONG)pd->h);
    }
    return ok;
}

/* ---- pointer ----------------------------------------------------------------- */

/* monochrome pointers up to the GPU's cursor size are the hardware cursor;
   colour pointers (and screens without one) are drawn by GDI */
static void ptr_hide(PDEV *pd)
{
    ULONG r;
    if (pd->ptr_shown) ioctl(pd->hDriver, IOCTL_VIDEO_DISABLE_POINTER, NULL, 0, NULL, 0, &r);
    pd->ptr_shown = 0;
}

ULONG APIENTRY DrvSetPointerShape(SURFOBJ *pso, SURFOBJ *psoMask, SURFOBJ *psoColor, XLATEOBJ *pxlo,
                                  LONG xHot, LONG yHot, LONG x, LONG y, RECTL *prcl, FLONG fl)
{
    PDEV *pd = (PDEV *)pso->dhpdev;
    VIDEO_POINTER_ATTRIBUTES *pa;
    ULONG cx, cy, bpr, size, row, r;
    BYTE *dst;
    const BYTE *src;

    (void)pxlo;
    (void)prcl;
    (void)fl;
    TRACE(("SetPointerShape %x %x\n", (ULONG)(ULONG_PTR)psoMask, (ULONG)(ULONG_PTR)psoColor));
    if (!pd || !pd->hwptr || psoColor || !psoMask) goto decline;
    cx = psoMask->sizlBitmap.cx;
    cy = psoMask->sizlBitmap.cy / 2;
    if (!cx || !cy || cx > pd->ptr_w || cy > pd->ptr_h || psoMask->iBitmapFormat != BMF_1BPP) goto decline;
    bpr = (cx + 7) / 8;
    size = FIELD_OFFSET(VIDEO_POINTER_ATTRIBUTES, Pixels) + bpr * cy * 2;
    pa = mem_alloc(size);
    if (!pa) goto decline;
    pa->Flags = VIDEO_MODE_MONO_POINTER;
    pa->Width = cx;
    pa->Height = cy;
    pa->WidthInBytes = bpr;
    pa->Enable = x != -1;
    pa->Column = (SHORT)(x - xHot);
    pa->Row = (SHORT)(y - yHot);
    /* the AND mask, then the XOR mask (rows of the 1 bpp mask bitmap) */
    dst = pa->Pixels;
    src = psoMask->pvScan0;
    for (row = 0; row < cy * 2; row++, dst += bpr, src += psoMask->lDelta)
        memcpy(dst, src, bpr);
    r = ioctl(pd->hDriver, IOCTL_VIDEO_SET_POINTER_ATTR, pa, size, NULL, 0, &r);
    if (r) {
        mem_free(pa);
        goto decline;
    }
    mem_free(pd->ptr_attr);
    pd->ptr_attr = pa;
    pd->ptr_size = size;
    pd->xhot = xHot;
    pd->yhot = yHot;
    pd->ptr_hw = 1;
    pd->ptr_shown = x != -1;
    return SPS_ACCEPT_NOEXCLUDE;
decline:
    if (pd) {
        ptr_hide(pd);
        pd->ptr_hw = 0;
    }
    return SPS_DECLINE;
}

VOID APIENTRY DrvMovePointer(SURFOBJ *pso, LONG x, LONG y, RECTL *prcl)
{
    ENTRY_TRACE("DrvMovePointer");
    PDEV *pd = (PDEV *)pso->dhpdev;
    VIDEO_POINTER_POSITION pp;
    ULONG r;

    (void)prcl;
    if (!pd || !pd->ptr_hw) return;
    if (x == -1) {
        ptr_hide(pd);
        return;
    }
    pp.Column = (SHORT)(x - pd->xhot);
    pp.Row = (SHORT)(y - pd->yhot);
    if (pd->ptr_attr) {
        pd->ptr_attr->Column = pp.Column;
        pd->ptr_attr->Row = pp.Row;
    }
    ioctl(pd->hDriver, IOCTL_VIDEO_SET_POINTER_POSITION, &pp, sizeof(pp), NULL, 0, &r);
    if (!pd->ptr_shown) {
        ioctl(pd->hDriver, IOCTL_VIDEO_ENABLE_POINTER, NULL, 0, NULL, 0, &r);
        pd->ptr_shown = 1;
    }
}

ULONG APIENTRY DrvDitherColor(DHPDEV dhpdev, ULONG iMode, ULONG rgb, ULONG *pul)
{
    ENTRY_TRACE("DrvDitherColor");
    TRACE(("DitherColor %x %x\n", iMode, rgb));
    return DCR_SOLID;
}

#ifndef NT3X
/* ------------------------------------------------------------------ */
/* DirectDraw (Windows NT 4.0 and later): the primary surface, page   */
/* flipping in video memory and off-screen surfaces (blits by the     */
/* DirectDraw HEL), vertical blank status                              */

static inline UCHAR in_port(USHORT p)
{
    UCHAR v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}

static BOOL dd_set_start(PDEV *pd, ULONG off)
{
    ULONG r;
    if (off == pd->start) return TRUE;
    if (ioctl(pd->hDriver, IOCTL_GW_SET_START, &off, sizeof(off), NULL, 0, &r)) return FALSE;
    pd->start = off;
    return TRUE;
}

/* lines of video memory after the visible screen */
static ULONG dd_heap_lines(PDEV *pd)
{
    ULONG lines = pd->stride ? pd->vram / (ULONG)pd->stride : 0;
    return lines > pd->h ? lines - pd->h : 0;
}

/* with a shadow frame buffer (no turning, scaling or colour tables: then
   there is no DirectDraw) GDI reads the shadow, so what DirectDraw puts on
   the screen is copied into it */
static int dd_is_screen(PDEV *pd, PDD_SURFACE_LOCAL s)
{
    return (s->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE) || s->lpGbl->fpVidMem == 0;
}

static void shadow_pull(PDEV *pd, const RECTL *rc)
{
    RECTL r = *rc;
    LONG y;
    if (!pd->shadowed || !pd->shadow || !pd->fb || pd->start) return;
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    if (r.right > (LONG)pd->w) r.right = (LONG)pd->w;
    if (r.bottom > (LONG)pd->h) r.bottom = (LONG)pd->h;
    for (y = r.top; y < r.bottom; y++)
        memcpy(pd->shadow + (ULONG)y * (ULONG)pd->sstride + (ULONG)r.left * pd->Bpp,
               (BYTE *)pd->fb + (ULONG)y * (ULONG)pd->stride + (ULONG)r.left * pd->Bpp, (ULONG)(r.right - r.left) * pd->Bpp);
}

static void shadow_dd_changed(PDEV *pd, PDD_SURFACE_LOCAL s, const RECTL *r)
{
    if (pd->shadowed && s && dd_is_screen(pd, s)) shadow_pull(pd, r);
}

static DWORD APIENTRY DdLock(PDD_LOCKDATA l)
{
    PDEV *pd = (PDEV *)l->lpDD->dhpdev;
    if (pd->shadowed && dd_is_screen(pd, l->lpDDSurface)) {
        if (l->bHasRect) pd->ddlock = l->rArea;
        else { pd->ddlock.left = pd->ddlock.top = 0; pd->ddlock.right = (LONG)pd->w; pd->ddlock.bottom = (LONG)pd->h; }
        pd->ddlocked = 1;
    }
    return DDHAL_DRIVER_NOTHANDLED;
}

#include "GWDDBLT.C"
#include "GWDDOVL.C"

static DWORD APIENTRY DdMapMemory(PDD_MAPMEMORYDATA d)
{
    PDEV *pd = (PDEV *)d->lpDD->dhpdev;
    ULONG r;
    if (d->bMap) {
        VIDEO_SHARE_MEMORY sm;
        VIDEO_SHARE_MEMORY_INFORMATION si;
        sm.ProcessHandle = d->hProcess;
        sm.ViewOffset = 0;
        sm.ViewSize = pd->vram;
        sm.RequestedVirtualAddress = NULL;
        if (ioctl(pd->hDriver, IOCTL_VIDEO_SHARE_VIDEO_MEMORY, &sm, sizeof(sm), &si, sizeof(si), &r)) {
            d->ddRVal = DDERR_GENERIC;
            return DDHAL_DRIVER_HANDLED;
        }
        d->fpProcess = (FLATPTR)si.VirtualAddress;
    } else {
        VIDEO_SHARE_MEMORY sm;
        sm.ProcessHandle = d->hProcess;
        sm.ViewOffset = 0;
        sm.ViewSize = 0;
        sm.RequestedVirtualAddress = (PVOID)d->fpProcess;
        ioctl(pd->hDriver, IOCTL_VIDEO_UNSHARE_VIDEO_MEMORY, &sm, sizeof(sm), NULL, 0, &r);
        /* an application that ends while a back buffer is shown */
        dd_set_start(pd, 0);
    }
    d->ddRVal = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD APIENTRY DdFlip(PDD_FLIPDATA d)
{
    PDEV *pd = (PDEV *)d->lpDD->dhpdev;
    ULONG off = (ULONG)d->lpSurfTarg->lpGbl->fpVidMem;
    if (ovl_flip(d)) return DDHAL_DRIVER_HANDLED;
    d->ddRVal = off < pd->vram && dd_set_start(pd, off) ? DD_OK : DDERR_GENERIC;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD APIENTRY DdGetFlipStatus(PDD_GETFLIPSTATUSDATA d)
{
    d->ddRVal = DD_OK;              /* flips are done in the vertical retrace */
    return DDHAL_DRIVER_HANDLED;
}

static DWORD APIENTRY DdWaitForVerticalBlank(PDD_WAITFORVERTICALBLANKDATA d)
{
    ULONG n;
    switch (d->dwFlags) {
    case DDWAITVB_I_TESTVB:
        d->bIsInVB = (in_port(0x3DA) & 8) != 0;
        break;
    case DDWAITVB_BLOCKBEGIN:
        for (n = 0; n < 2000000 && (in_port(0x3DA) & 8); n++) ;
        for (n = 0; n < 2000000 && !(in_port(0x3DA) & 8); n++) ;
        break;
    case DDWAITVB_BLOCKEND:
        for (n = 0; n < 2000000 && !(in_port(0x3DA) & 8); n++) ;
        for (n = 0; n < 2000000 && (in_port(0x3DA) & 8); n++) ;
        break;
    default:
        d->ddRVal = DDERR_UNSUPPORTED;
        return DDHAL_DRIVER_HANDLED;
    }
    d->ddRVal = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}


/* surfaces in the format of the screen, and the YUV formats of ddblt.c
   (high and true colour screens) */
static DWORD APIENTRY DdCanCreateSurface(PDD_CANCREATESURFACEDATA d)
{
    PDEV *pd = (PDEV *)d->lpDD->dhpdev;
    DDPIXELFORMAT *pf = &d->lpDDSurfaceDesc->ddpfPixelFormat;
    d->ddRVal = DD_OK;
    if (d->bIsDifferentPixelFormat &&
        !((d->lpDDSurfaceDesc->dwFlags & DDSD_PIXELFORMAT) && (pf->dwFlags & DDPF_FOURCC) &&
          is_fourcc_ok(pf->dwFourCC) && pd->bpp >= 15 && g_engine >= DDI_DRIVER_VERSION_NT5))
        d->ddRVal = DDERR_INVALIDPIXELFORMAT;
    TRACE(("CanCreateSurface caps %x flags %x diff %u pf %x: %x\n", d->lpDDSurfaceDesc->ddsCaps.dwCaps,
           d->lpDDSurfaceDesc->dwFlags, d->bIsDifferentPixelFormat, pf->dwFlags, d->ddRVal));
    return DDHAL_DRIVER_HANDLED;
}

#if defined(DEVDEBUG) || defined(GWNT_E9)
static DWORD APIENTRY DdCreateSurfaceT(PDD_CREATESURFACEDATA c)
{
    DWORD r = DdCreateSurface(c), i;
    for (i = 0; i < c->dwSCnt; i++)
        TRACE(("CreateSurface %u: caps %x %ux%u fp %x -> %u %x\n", i, c->lplpSList[i]->ddsCaps.dwCaps,
               c->lplpSList[i]->lpGbl->wWidth, c->lplpSList[i]->lpGbl->wHeight,
               (ULONG)c->lplpSList[i]->lpGbl->fpVidMem, r, c->ddRVal));
    return r;
}
#define DdCreateSurface DdCreateSurfaceT
#endif

BOOL APIENTRY DrvGetDirectDrawInfo(DHPDEV dhpdev, DD_HALINFO *phi, DWORD *pdwNumHeaps,
                                   VIDEOMEMORY *pvmList, DWORD *pdwNumFourCC, DWORD *pdwFourCC)
{
    ENTRY_TRACE("DrvGetDirectDrawInfo");
    PDEV *pd = (PDEV *)dhpdev;
    ULONG lines = dd_heap_lines(pd), n;
    DD_HALINFO h;
    VIDEOMEMORYINFO *vi = &h.vmiData;
    DDNTCORECAPS *c = &h.ddCaps;

    TRACE(("GetDirectDrawInfo vram %x heap lines %u list %x\n", pd->vram, lines, (ULONG)(ULONG_PTR)pvmList));
    /* banked, turned, scaled or through colour tables: DirectDraw would
       write past what the driver does with the picture; a frame buffer in system
       memory would not be shown */
    if (!pd->fb || pd->kflush || pd->banked || pd->rot || pd->scaled || (pd->lut_on && pd->bpp > 8)) return FALSE;
    /* YUV surfaces and the overlay: Windows 2000 and later (NT 4.0's
       DirectDraw 3 does not make them with the driver's block sizes) */
    n = pd->bpp >= 15 && lines && g_engine >= DDI_DRIVER_VERSION_NT5 ? DD_NFOURCC : 0;
    *pdwNumFourCC = n;
    if (pdwFourCC && n) memcpy(pdwFourCC, dd_fourcc, sizeof(dd_fourcc));
    *pdwNumHeaps = lines ? 1 : 0;
    if (pvmList && lines) {
        memset(pvmList, 0, sizeof(*pvmList));
        pvmList->dwFlags = VIDMEM_ISRECTANGULAR;
        pvmList->fpStart = (FLATPTR)pd->h * pd->stride;
        pvmList->dwWidth = pd->stride;
        pvmList->dwHeight = lines;
    }
    memset(&h, 0, sizeof(h));
    vi->fpPrimary = 0;
    vi->dwDisplayWidth = pd->w;
    vi->dwDisplayHeight = pd->h;
    vi->lDisplayPitch = pd->stride;
    vi->ddpfDisplay.dwSize = sizeof(DDPIXELFORMAT);
    vi->ddpfDisplay.dwFlags = DDPF_RGB | (pd->bpp == 8 ? DDPF_PALETTEINDEXED8 : 0);
    vi->ddpfDisplay.dwRGBBitCount = pd->bpp;
    if (pd->bpp > 8) {
        vi->ddpfDisplay.dwRBitMask = pd->rmask;
        vi->ddpfDisplay.dwGBitMask = pd->gmask;
        vi->ddpfDisplay.dwBBitMask = pd->bmask;
    }
    vi->dwOffscreenAlign = 8;
    /* the alignments of the other surface types: Windows 2000 does not
       enable a HAL that has textures or Z buffers and leaves them 0 */
    vi->dwOverlayAlign = 8;
    vi->dwTextureAlign = 8;
    vi->dwZBufferAlign = 8;
    vi->dwAlphaAlign = 8;
    vi->pvPrimary = pd->fb;
    c->dwSize = sizeof(*c);
    /* 8 bpp: palettes of the primary surface go through GDI (DrvSetPalette).
       3DDEVICE: Direct3D's software rasterizers (RGB, MMX) may render into
       flip chains and off-screen surfaces in video memory (GPUWIN's own
       Direct3D drivers come with phase P4) */
    c->ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE |
                        (lines >= pd->h ? DDSCAPS_FLIP : 0);
    c->dwVidMemTotal = pd->vram;
    c->dwVidMemFree = lines * pd->stride;
    /* blits by the CPU in the driver (ddblt.c): copies, stretches, fills,
       source colour keys, YUV to RGB */
    c->dwCaps = DDCAPS_BLT | DDCAPS_BLTSTRETCH | DDCAPS_BLTCOLORFILL | DDCAPS_COLORKEY |
                (n ? DDCAPS_BLTFOURCC : 0);
    c->dwCaps2 = DDCAPS2_NOPAGELOCKREQUIRED | DDCAPS2_WIDESURFACES;
    c->dwCKeyCaps = DDCKEYCAPS_SRCBLT;
    c->dwFXCaps = DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHY | DDFXCAPS_BLTSHRINKX | DDFXCAPS_BLTSHRINKY |
                  DDFXCAPS_BLTSTRETCHXN | DDFXCAPS_BLTSTRETCHYN | DDFXCAPS_BLTSHRINKXN | DDFXCAPS_BLTSHRINKYN;
    c->dwRops[(SRCCOPY >> 16) / 32] |= 1UL << ((SRCCOPY >> 16) % 32);
    c->dwNumFourCCCodes = n;
    /* one emulated overlay (ddovl.c), YUV or RGB, with a destination key.
       Not DDSCAPS_OVERLAY in ddsCaps: Windows 2000 then turns the whole
       DirectDraw HAL off; overlay surfaces can be made without it */
    if (n) {
        c->dwCaps |= DDCAPS_OVERLAY | DDCAPS_OVERLAYSTRETCH | DDCAPS_OVERLAYFOURCC;
        c->dwCKeyCaps |= DDCKEYCAPS_DESTOVERLAY;
        c->dwFXCaps |= DDFXCAPS_OVERLAYSTRETCHX | DDFXCAPS_OVERLAYSTRETCHY | DDFXCAPS_OVERLAYSHRINKX |
                       DDFXCAPS_OVERLAYSHRINKY | DDFXCAPS_OVERLAYSTRETCHXN | DDFXCAPS_OVERLAYSTRETCHYN |
                       DDFXCAPS_OVERLAYSHRINKXN | DDFXCAPS_OVERLAYSHRINKYN;
        c->dwMaxVisibleOverlays = 1;
        c->dwMinOverlayStretch = 1;
        c->dwMaxOverlayStretch = 32000;
    }
    if (g_engine >= DDI_DRIVER_VERSION_NT5) {
        h.dwSize = sizeof(DD_HALINFO);
        n = sizeof(DD_HALINFO);
    } else {
        /* Windows NT 4.0 (DirectX 3): the older, shorter structure; only
           the part that is the same in every version is written (the
           rest is zero: no GetDriverInfo, no flags) */
        h.dwSize = sizeof(DD_HALINFO_V4);
        n = FIELD_OFFSET(DD_HALINFO, ddCaps) + FIELD_OFFSET(DDNTCORECAPS, dwMaxVideoPorts);
    }
    memcpy(phi, &h, n);
    return TRUE;
}

BOOL APIENTRY DrvEnableDirectDraw(DHPDEV dhpdev, DD_CALLBACKS *cb, DD_SURFACECALLBACKS *scb,
                                  DD_PALETTECALLBACKS *pcb)
{
    ENTRY_TRACE("DrvEnableDirectDraw");
    TRACE(("EnableDirectDraw\n"));
    yuv_init();
    cb->dwFlags = DDHAL_CB32_MAPMEMORY | DDHAL_CB32_WAITFORVERTICALBLANK | DDHAL_CB32_CANCREATESURFACE |
                  DDHAL_CB32_CREATESURFACE;
    cb->MapMemory = DdMapMemory;
    cb->WaitForVerticalBlank = DdWaitForVerticalBlank;
    cb->CanCreateSurface = DdCanCreateSurface;
    cb->CreateSurface = DdCreateSurface;
    scb->dwFlags = DDHAL_SURFCB32_FLIP | DDHAL_SURFCB32_GETFLIPSTATUS | DDHAL_SURFCB32_BLT |
                   DDHAL_SURFCB32_UPDATEOVERLAY | DDHAL_SURFCB32_SETOVERLAYPOSITION | DDHAL_SURFCB32_UNLOCK |
                   DDHAL_SURFCB32_DESTROYSURFACE | DDHAL_SURFCB32_LOCK;
    scb->Lock = DdLock;
    scb->Flip = DdFlip;
    scb->GetFlipStatus = DdGetFlipStatus;
    scb->Blt = DdBlt;
    scb->UpdateOverlay = DdUpdateOverlay;
    scb->SetOverlayPosition = DdSetOverlayPosition;
    scb->Unlock = DdUnlock;
    scb->DestroySurface = DdDestroySurface;
    return TRUE;
}

/* SetDeviceGammaRamp (Windows 2000 and later; DirectDraw gamma controls):
   the palette in 256 colours, the colour tables of the shadow otherwise */
BOOL APIENTRY DrvIcmSetDeviceGammaRamp(DHPDEV dhpdev, ULONG fmt, LPVOID ramp)
{
    ENTRY_TRACE("DrvIcmSetDeviceGammaRamp");
    PDEV *pd = (PDEV *)dhpdev;
    const WORD *rp = ramp;
    ULONG c, i, id = 1;
    if (fmt == IGRF_RGB_256WORDS && rp && pd->hwgam) {
        for (c = 0; c < 3; c++)
            for (i = 0; i < 256; i++) pd->ramp[c][i] = (BYTE)(rp[c * 256 + i] >> 8);
        return !ioctl(pd->hDriver, IOCTL_GW_SET_GAMMA, pd->ramp, sizeof(pd->ramp), NULL, 0, &i);
    }
    if (fmt != IGRF_RGB_256WORDS || !rp || pd->banked || (pd->bpp > 8 && !pd->shadowed)) return FALSE;
    for (c = 0; c < 3; c++)
        for (i = 0; i < 256; i++) {
            pd->lut[c][i] = (BYTE)(rp[c * 256 + i] >> 8);
            if (pd->lut[c][i] != i) id = 0;
        }
    pd->lut_on = !id;
    make_lut16(pd);
    if (pd->bpp == 8) load_palette(pd, 0, 256);
    else flush_rect(pd, 0, 0, (LONG)pd->w, (LONG)pd->h);
    return TRUE;
}

VOID APIENTRY DrvDisableDirectDraw(DHPDEV dhpdev)
{
    ENTRY_TRACE("DrvDisableDirectDraw");
    TRACE(("DisableDirectDraw\n"));
    ovl_reset();
    dd_set_start((PDEV *)dhpdev, 0);
}
#endif

EXPORT VOID APIENTRY DrvDisableDriver(VOID)
{
}


#if !defined(NT3X) && !defined(NT4) && !defined(NODDRAW)
/* Windows 2000 and later: the drawing calls a hooked screen must also take.
   Not in the NT 4.0 build (NT4): its win32k has no EngAlphaBlend,
   EngTransparentBlt and EngGradientFill, and does not load the DLL then */
BOOL APIENTRY DrvAlphaBlend(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd, RECTL *rs, BLENDOBJ *bl)
{
    PDEV *pd = devpd(dst);
    BOOL ok = EngAlphaBlend(punt(dst), punt(src), co, xo, rd, rs, bl);
    if (pd) flush(pd, rd, co);
    return ok;
}

BOOL APIENTRY DrvTransparentBlt(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *co, XLATEOBJ *xo, RECTL *rd, RECTL *rs,
                                ULONG trans, ULONG res)
{
    PDEV *pd = devpd(dst);
    BOOL ok = EngTransparentBlt(punt(dst), punt(src), co, xo, rd, rs, trans, res);
    if (pd) flush(pd, rd, co);
    return ok;
}

BOOL APIENTRY DrvGradientFill(SURFOBJ *dst, CLIPOBJ *co, XLATEOBJ *xo, TRIVERTEX *v, ULONG nv, PVOID mesh, ULONG nm,
                              RECTL *ext, POINTL *dith, ULONG mode)
{
    PDEV *pd = devpd(dst);
    BOOL ok = EngGradientFill(punt(dst), co, xo, v, nv, mesh, nm, ext, dith, mode);
    if (pd) flush(pd, ext, co);
    return ok;
}

BOOL APIENTRY DrvLineTo(SURFOBJ *so, CLIPOBJ *co, BRUSHOBJ *bo, LONG x1, LONG y1, LONG x2, LONG y2, RECTL *rb, MIX mix)
{
    PDEV *pd = devpd(so);
    BOOL ok = EngLineTo(punt(so), co, bo, x1, y1, x2, y2, rb, mix);
    if (pd && rb) {
        RECTL r = *rb;
        r.right++; r.bottom++;
        flush(pd, &r, co);
    }
    return ok;
}
#endif

static DRVFN fns[] = {
    { INDEX_DrvEnablePDEV,      (PFN)DrvEnablePDEV },
    { INDEX_DrvCompletePDEV,    (PFN)DrvCompletePDEV },
    { INDEX_DrvDisablePDEV,     (PFN)DrvDisablePDEV },
    { INDEX_DrvEnableSurface,   (PFN)DrvEnableSurface },
    { INDEX_DrvDisableSurface,  (PFN)DrvDisableSurface },
    { INDEX_DrvAssertMode,      (PFN)DrvAssertMode },
    { INDEX_DrvSetPalette,      (PFN)DrvSetPalette },
    /* the hooks of the screen: GPU fills and copies, and the shadow
       frame buffer (the hooks of its device surface) */
#ifndef NOBLTFN
    { INDEX_DrvBitBlt,          (PFN)DrvBitBlt },
    { INDEX_DrvCopyBits,        (PFN)DrvCopyBits },
#endif
#ifndef NODRAWFN
    { INDEX_DrvStretchBlt,      (PFN)DrvStretchBlt },
    { INDEX_DrvTextOut,         (PFN)DrvTextOut },
    { INDEX_DrvStrokePath,      (PFN)DrvStrokePath },
    { INDEX_DrvFillPath,        (PFN)DrvFillPath },
    { INDEX_DrvStrokeAndFillPath, (PFN)DrvStrokeAndFillPath },
    { INDEX_DrvPaint,           (PFN)DrvPaint },
#endif
#ifndef NOESCFN
    { INDEX_DrvEscape,          (PFN)DrvEscape },
#endif
#ifndef NOPTR
    { INDEX_DrvSetPointerShape, (PFN)DrvSetPointerShape },
    { INDEX_DrvMovePointer,     (PFN)DrvMovePointer },
#endif
#ifndef NODITHER
    { INDEX_DrvDitherColor,     (PFN)DrvDitherColor },
#endif
#ifndef NOGETMODES
    { INDEX_DrvGetModes,        (PFN)DrvGetModes },     /* not on NT 3.1/3.5 */
#endif
#if !defined(NT3X) && !defined(NODDRAW)
    /* last: Windows NT 4.0 (DirectX 3) and later */
    { INDEX_DrvGetDirectDrawInfo, (PFN)DrvGetDirectDrawInfo },
    { INDEX_DrvEnableDirectDraw,  (PFN)DrvEnableDirectDraw },
    { INDEX_DrvDisableDirectDraw, (PFN)DrvDisableDirectDraw },
#define NDDFN 3
    /* very last: Windows 2000 and later */
    { INDEX_DrvIcmSetDeviceGammaRamp, (PFN)DrvIcmSetDeviceGammaRamp },
#ifndef NT4
    /* the shadow and system-memory frame buffers: what these draw is flushed */
    { INDEX_DrvAlphaBlend,      (PFN)DrvAlphaBlend },
    { INDEX_DrvTransparentBlt,  (PFN)DrvTransparentBlt },
    { INDEX_DrvGradientFill,    (PFN)DrvGradientFill },
    { INDEX_DrvLineTo,          (PFN)DrvLineTo },
#define NT5FN 5
#else
#define NT5FN 1
#endif
#endif
};

/* OPENGL32.DLL asks for the name of the OpenGL driver: the registry
   (OpenGLDrivers\\GPUWIN) maps it to GWGL32.DLL; without that entry
   Microsoft's OpenGL runs */
#ifndef OPENGL_GETINFO
#define OPENGL_GETINFO 4353
#endif
ULONG APIENTRY DrvEscape(SURFOBJ *pso, ULONG iEsc, ULONG cjIn, PVOID pvIn, ULONG cjOut, PVOID pvOut)
{
    ENTRY_TRACE("DrvEscape");
    PDEV *pd = pso ? (PDEV *)pso->dhpdev : NULL;
    ULONG r;
    if (iEsc == QUERYESCSUPPORT) {
        ULONG q = cjIn >= sizeof(ULONG) && pvIn ? *(ULONG *)pvIn : 0;
        return q == GWESC_GET_INFO || q == GWESC_GET_OPTIONS || q == GWESC_GET_MODES || q == GWESC_GET_DISPLAYS ||
               q == GWESC_SET_LAYOUT || q == GWESC_WANT_MODE || q == OPENGL_GETINFO;
    }
    if (iEsc == OPENGL_GETINFO && pvOut && cjOut >= 2 * sizeof(ULONG) + 7 * sizeof(WCHAR)) {
        /* the version of the interface, of the driver, the name */
        static const WCHAR name[] = L"GPUWIN";
        ULONG *u = pvOut;
        int i;
        u[0] = g_engine < 0x20000 ? 1 : 2;
        u[1] = 1;
        for (i = 0; i < 7; i++) ((WCHAR *)(u + 2))[i] = name[i];
        return 1;
    }
    /* the control panel: what the miniport knows of the adapter and its options */
    if (pd && pvOut && (iEsc == GWESC_GET_INFO || iEsc == GWESC_GET_OPTIONS)) {
        ULONG code = iEsc == GWESC_GET_INFO ? IOCTL_GW_GET_INFO : IOCTL_GW_GET_OPTIONS;
        ULONG need = iEsc == GWESC_GET_INFO ? sizeof(GWNT_INFO) : sizeof(GWNT_OPTIONS);
        if (cjOut < need) return 0;
        return ioctl(pd->hDriver, code, NULL, 0, pvOut, need, &r) ? 0 : 1;
    }
    if (pd && pvOut && iEsc == GWESC_GET_DISPLAYS)
        return cjOut >= sizeof(GWNT_DISPLAYS) &&
               !ioctl(pd->hDriver, IOCTL_GW_GET_DISPLAYS, NULL, 0, pvOut, sizeof(GWNT_DISPLAYS), &r);
    if (iEsc == GWESC_WANT_MODE && pvIn && cjIn >= sizeof(GWNT_MODE)) {
        g_want = *(const GWNT_MODE *)pvIn;
        return 1;
    }
    if (pd && pvIn && iEsc == GWESC_SET_LAYOUT)
        return cjIn >= sizeof(GWNT_LAYOUT) &&
               !ioctl(pd->hDriver, IOCTL_GW_SET_LAYOUT, pvIn, sizeof(GWNT_LAYOUT), NULL, 0, &r);
    if (pd && pvOut && iEsc == GWESC_GET_MODES && cjOut >= sizeof(GWNT_MODES)) {
        GWNT_MODES *o = pvOut;
        ULONG n, i, room = (cjOut - sizeof(o->n)) / sizeof(o->m[0]);
        VIDEO_MODE_INFORMATION *m = get_modes(pd->hDriver, &n);
        if (!m) return 0;
        o->n = n;
        for (i = 0; i < n && i < room; i++) {
            o->m[i].w = (USHORT)m[i].VisScreenWidth;
            o->m[i].h = (USHORT)m[i].VisScreenHeight;
            o->m[i].bpp = (USHORT)mode_bpp(&m[i]);
            o->m[i].hz = (USHORT)m[i].Frequency;
        }
        mem_free(m);
        return 1;
    }
    return 0;
}

/* the functions GDI gets: fns, shortened for older engines */
static DRVFN fns_run[sizeof(fns) / sizeof(fns[0])];

EXPORT BOOL APIENTRY DrvEnableDriver(ULONG engine, ULONG cj, DRVENABLEDATA *ded)
{
    ULONG nfn = sizeof(fns) / sizeof(fns[0]), i;
    g_engine = engine;
    TRACE(("EnableDriver engine %x cj %u\n", engine, cj));
#ifdef GWNT_E9
    {   /* test builds: the DLL's address on QEMU's debug console */
        const char *t = "GPUWIN DLL: DrvEnableDriver at ";
        ULONG_PTR v = (ULONG_PTR)DrvEnableDriver;
        int k;
        while (*t) __asm__ __volatile__("outb %b0, $0xe9" : : "a"(*t++));
        for (k = sizeof(v) * 2 - 1; k >= 0; k--)
            __asm__ __volatile__("outb %b0, $0xe9" : : "a"("0123456789abcdef"[(v >> (k * 4)) & 15]));
        __asm__ __volatile__("outb %b0, $0xe9" : : "a"('\n'));
    }
#endif
#ifdef NT3X
    if (engine < 0x10002) nfn--;            /* NT 3.1 / 3.5: no DrvGetModes */
#endif
#ifdef NT5FN
    if (engine < DDI_DRIVER_VERSION_NT5) nfn -= NT5FN;
#endif
#if defined(NDDFN) && defined(NODDRAW4)
    if (engine < DDI_DRIVER_VERSION_NT5) nfn -= NDDFN;     /* NT 4.0: no DirectDraw */
#endif
    if (cj >= sizeof(ULONG))
#ifdef NT3X
        ded->iDriverVersion = engine >= 0x10002 ? 0x10002 : 0x10000;
#else
        ded->iDriverVersion = engine >= DDI_DRIVER_VERSION_NT5 ? DDI_DRIVER_VERSION_NT5 : DDI_DRIVER_VERSION_NT4;
#endif
    for (i = 0; i < nfn; i++) fns_run[i] = fns[i];
    if (cj >= 2 * sizeof(ULONG)) ded->c = nfn;
    if (cj >= sizeof(DRVENABLEDATA)) ded->pdrvfn = fns_run;
    return TRUE;
}
