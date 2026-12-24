/*
 * GWPANEL.C - the GPUWIN Control Panel for 16-bit Windows (1.01 to 3.11).
 * Win32 and Windows 9x have ../PANEL.
 *
 * The same window as there (../PANEL/GWUI.H), in the colours of the GPU's
 * maker, with a page each for the display mode, the colours, the screen and
 * the driver (Windows 3.x), the mouse, the information about the adapter,
 * full-screen tests and the licences. OK and Apply save the pages that were
 * changed.
 *
 * Built twice: for Windows 3.x, and with OLDWIN for Windows 1.x and 2.x
 * (NEFIX.PY marks a copy for each), which have no combo boxes, no fonts in
 * dialog boxes and own-drawn buttons as BS_USERBUTTON; only functions of
 * Windows 1.01 there. It asks the display driver through its Escapes
 * (../W16/GWESC16.H).
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <string.h>
#include "../PANEL/GWPANEL.H"
#include "../W9X/GWVXDAPI.H"
#include "../W16/GWESC16.H"

int o_sprintf(char *out, const char *fmt, ...);
#define sprintf o_sprintf
#define UI_THEMED
#define UI_CURVES
#define UI_TITLE "GPUWIN Control Panel"
#define UI_SHADOWNOTE "GPUWIN then draws through its shadow buffer; the GPU does not draw the desktop."
#include "../PANEL/GWUI.H"
#include "../PANEL/GWTHEME.H"
#include "../PANEL/GWTEST.H"
#include "../PANEL/GWWINVER.H"

#define GW_VERSION "0.9"

enum { PG_DISPLAY, PG_COLOR, PG_SCREEN, PG_DRIVER, PG_MOUSE, PG_INFO, PG_TESTS, PG_ABOUT, NPAGES };
static UIPAGE pages[NPAGES] = {
    { "&Display", "Display", UIC_DISPLAY, 0 },
    { "&Color", "Color", UIC_COLOR, 0 },
#ifdef OLDWIN
    { "&Screen", "Screen", UIC_SCREEN, 1 },         /* not in the driver of Windows 1.x and 2.x */
    { "D&river", "Driver", UIC_DRIVER, 1 },
    { "&Mouse", "Mouse", UIC_MOUSE, 0 },
    { "In&fo", "Information", UIC_INFO, 0 },
#else
    { "&Screen", "Screen", UIC_SCREEN, 0 },
    { "D&river", "Driver", UIC_DRIVER, 0 },
    { "&Mouse", "Mouse", UIC_MOUSE, 0 },
    { "In&formation", "Information", UIC_INFO, 0 },
#endif
    { "&Tests", "Tests", UIC_TESTS, 0 },
    { "&About", "About GPUWIN", UIC_ABOUT, 0 }
};
static const UICTL ctls[] = {
    { IDC_MODES, IDC_STATUS, PG_DISPLAY }, { IDL_DISPLAY, IDL_DISPLAY + 9, PG_DISPLAY },
    { IDC_FGAMMA, IDC_FNOTE, PG_COLOR }, { IDL_COLOR, IDL_COLOR + 9, PG_COLOR },
    { IDC_SROT, IDC_SNOTE, PG_SCREEN }, { IDL_SCREEN, IDL_SCREEN + 9, PG_SCREEN },
    { IDC_DACCEL, IDC_DNOTE, PG_DRIVER }, { IDL_DRIVER, IDL_DRIVER + 9, PG_DRIVER },
    { IDC_MSPEED, IDC_MTEST, PG_MOUSE }, { IDL_MOUSE, IDL_MOUSE + 9, PG_MOUSE },
    { IDC_REPORT, IDC_REPORT, PG_INFO }, { IDC_TBARS, IDC_TMOUSE, PG_TESTS }
};
#define NCTLS (sizeof(ctls) / sizeof(ctls[0]))
static int start_page = PG_DISPLAY;

typedef struct {
    WORD size, version, mode, width, height, bpp, pitch, access, vbever, refresh, dpi, memkb;
    char oem[64];
} DRVINFO;
typedef struct { WORD w, h; BYTE bpp, format; WORD hz, hz_x100, timing; DWORD clock; } MODE;

static HANDLE hinst;
static WORD winver;                     /* 0x0101, 0x0203, 0x030A */
static DRVINFO drv;
static GWV_INFO_T gpu;
static BYTE have_drv, have_gpu;
static WORD nat_w, nat_h, nat_hz;
static char mon_name[16], mon_id[10];
static char s[220];                     /* texts */

#ifdef OLDWIN
void FAR PASCAL EXITWIN(void);          /* USER.2: ExitWindows of 1.x and 2.x */
/* list boxes take the place of the combo boxes; they keep no data of the program's */
#define XB_ADD   LB_ADDSTRING
#define XB_RESET LB_RESETCONTENT
#define XB_GET   LB_GETCURSEL
#define XB_SET   LB_SETCURSEL
#define XBN_SEL  LBN_SELCHANGE
#else
#define XB_ADD   CB_ADDSTRING
#define XB_RESET CB_RESETCONTENT
#define XB_GET   CB_GETCURSEL
#define XB_SET   CB_SETCURSEL
#define XBN_SEL  CBN_SELCHANGE
#endif

/* ---------------- the driver ---------------- */

static struct { GWESCCALL c; BYTE d[GWESC_MAX]; } ein, eout;

static int esc_has(HDC dc, WORD e)
{
    return Escape(dc, QUERYESCSUPPORT, sizeof(WORD), (LPSTR)&e, NULL) > 0;
}

static int gpu_call(HDC dc, WORD fn, WORD cx, WORD outlen)
{
    memset(&ein.c, 0, sizeof(ein.c));
    ein.c.ax = fn;
    ein.c.cx = cx;
    ein.c.outlen = outlen;
    return Escape(dc, GPUWIN_GW, sizeof(ein.c), (LPSTR)&ein, (LPSTR)&eout) > 0 && !eout.c.ax;
}

/* every mode, one after the other; NULL at the end */
static HDC m_dc;
static WORD m_next, m_total, m_have, m_at;

static void modes_first(void)
{
    m_dc = GetDC(NULL);
    m_next = m_have = m_at = 0;
    m_total = 1;
}

static MODE *modes_next(void)
{
    if (m_at >= m_have) {
        m_at = m_have = 0;
        if (have_gpu && m_next < m_total && gpu_call(m_dc, GWV_MODES, m_next, GWESC_MAX)) {
            m_have = eout.c.dx;
            m_total = eout.c.si;
            m_next += m_have;
        }
        if (!m_have) {
            ReleaseDC(NULL, m_dc);
            return NULL;
        }
    }
    return (MODE *)eout.d + m_at++;
}

/* texts of a BIOS or a monitor: spaces for bytes no font has, and no double ones */
static void clean_text(char *t)
{
    char *p = t, *o = t;
    int sp = 1, c;
    for (; *p; p++) {
        c = (BYTE)*p;
        if (c < 33 || c > 126) c = ' ';
        if (c == ' ' && sp) continue;
        sp = c == ' ';
        *o++ = (char)c;
    }
    while (o > t && o[-1] == ' ') o--;
    *o = 0;
}

static void read_gpu(void)
{
    HDC dc = GetDC(NULL);
    const BYTE *t = gpu.edid + 54, *e = gpu.edid;
    int i, k;

    have_drv = have_gpu = 0;
    nat_w = nat_h = nat_hz = 0;
    mon_name[0] = mon_id[0] = 0;
    if (esc_has(dc, GPUWIN_GETINFO)) {
        drv.size = 0;
        have_drv = Escape(dc, GPUWIN_GETINFO, 0, NULL, (LPSTR)&drv) > 0 && drv.size == sizeof(drv);
        drv.oem[63] = 0;
        clean_text(drv.oem);
    }
    if (have_drv && esc_has(dc, GPUWIN_GW) && gpu_call(dc, GWV_INFO, 0, sizeof(gpu))) {
        memcpy(&gpu, eout.d, sizeof(gpu));
        have_gpu = 1;
        gpu.name[63] = 0;
        gpu.driver[15] = 0;
        clean_text(gpu.name);
        if (gpu.edid_len >= 128 && !e[0] && e[1] == 0xFF) {
            if (t[0] | t[1]) {
                DWORD px, tot;
                nat_w = t[2] | ((t[4] & 0xF0) << 4);
                nat_h = t[5] | ((t[7] & 0xF0) << 4);
                px = (DWORD)(WORD)(t[0] | (t[1] << 8)) * 10000UL;
                tot = (DWORD)(nat_w + (WORD)(t[3] | ((t[4] & 15) << 8))) * (nat_h + (WORD)(t[6] | ((t[7] & 15) << 8)));
                if (tot) nat_hz = (WORD)((px + tot / 2) / tot);
            }
            for (i = 54; i < 126; i += 18)
                if (!e[i] && !e[i + 1] && e[i + 3] == 0xFC) {
                    for (k = 0; k < 13 && e[i + 5 + k] != 10; k++) mon_name[k] = e[i + 5 + k];
                    mon_name[k] = 0;
                }
            clean_text(mon_name);
            sprintf(mon_id, "%c%c%c%04X", '@' + ((e[8] >> 2) & 31), '@' + (((e[8] & 3) << 3) | (e[9] >> 5)),
                    '@' + (e[9] & 31), e[10] | (e[11] << 8));
        }
    }
    ReleaseDC(NULL, dc);
}

/* ---------------- settings: SYSTEM.INI, WIN.INI on Windows 1.x and 2.x ---------------- */

static void put_ini(const char *key, int v)
{
    char b[12];
    sprintf(b, "%d", v);
#ifdef OLDWIN
    WriteProfileString("GPUWIN", (LPSTR)key, b);
#else
    WritePrivateProfileString("GPUWIN", key, b, "SYSTEM.INI");
#endif
}

static int get_ini(const char *key, int def, int lo, int hi)
{
    int v;
#ifdef OLDWIN
    v = GetProfileInt("GPUWIN", (LPSTR)key, def);
#else
    v = GetPrivateProfileInt("GPUWIN", key, def, "SYSTEM.INI");
#endif
    return v < lo || v > hi ? def : v;
}

/* ---------------- page Display ---------------- */

#define MAXRES 160
static WORD res_w[MAXRES], res_h[MAXRES], rates[100];
static BYTE depths[6];
static int nres, ndepth, nrate;
static DWORD nmodes;
static int cur_depth, cur_hz;           /* wanted when the lists are made again */
static const WORD usual[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 },
                                 { 1280, 960 }, { 1280, 1024 }, { 1366, 768 }, { 1400, 1050 }, { 1440, 900 },
                                 { 1600, 900 }, { 1600, 1200 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 } };

static void x_reset(HWND d, int id, WORD m)
{
    SendDlgItemMessage(d, id, m, 0, 0L);
}

static void x_add(HWND d, int id, WORD m, const char *t)
{
    SendDlgItemMessage(d, id, m, 0, (LONG)(LPSTR)t);
}

static int x_sel(HWND d, int id, WORD m)
{
    int r = (int)SendDlgItemMessage(d, id, m, 0, 0L);
    return r < 0 ? 0 : r;
}

static void add_res(WORD w, WORD h)
{
    int i, k;
    for (i = 0; i < nres; i++) {
        if (res_w[i] == w && res_h[i] == h) return;
        if (res_w[i] > w || (res_w[i] == w && res_h[i] > h)) break;
    }
    if (nres == MAXRES) return;
    for (k = nres; k > i; k--) { res_w[k] = res_w[k - 1]; res_h[k] = res_h[k - 1]; }
    res_w[i] = w; res_h[i] = h;
    nres++;
}

static void fill_res(HWND d, WORD w, WORD h)
{
    MODE *m;
    int i, sel = 0;
    nres = 0;
    nmodes = 0;
    modes_first();
    while ((m = modes_next()) != NULL) { add_res(m->w, m->h); nmodes++; }
    if (!nmodes)
        for (i = 0; i < sizeof(usual) / sizeof(usual[0]); i++) add_res(usual[i][0], usual[i][1]);
    x_reset(d, IDC_MODES, LB_RESETCONTENT);
    for (i = 0; i < nres; i++) {
        sprintf(s, "%u x %u%s", res_w[i], res_h[i], nat_w && res_w[i] == nat_w && res_h[i] == nat_h ?
#ifdef OLDWIN
                " *" : "");
#else
                "  (native)" : "");
#endif
        x_add(d, IDC_MODES, LB_ADDSTRING, s);
        if (res_w[i] == w && res_h[i] == h) sel = i;
    }
    SendDlgItemMessage(d, IDC_MODES, LB_SETCURSEL, sel, 0L);
}

static void fill_rate(HWND d)
{
    int i, k, r = x_sel(d, IDC_MODES, LB_GETCURSEL), sel = 0;
    BYTE bpp = ndepth ? depths[x_sel(d, IDC_DEPTH, XB_GET)] : 16;
    MODE *m;
    nrate = 0;
    modes_first();
    while ((m = modes_next()) != NULL)
        if (nres && m->w == res_w[r] && m->h == res_h[r] && m->bpp == bpp) {
            for (i = 0; i < nrate && rates[i] < m->hz; i++) ;
            if ((i < nrate && rates[i] == m->hz) || nrate == 100) continue;
            for (k = nrate; k > i; k--) rates[k] = rates[k - 1];
            rates[i] = m->hz;
            nrate++;
        }
    x_reset(d, IDC_REFRESH, XB_RESET);
    x_add(d, IDC_REFRESH, XB_ADD, "Default");
    if (nrate) {
#ifdef OLDWIN
        x_add(d, IDC_REFRESH, XB_ADD, "Highest");
#else
        sprintf(s, "Highest (%u Hz)", rates[nrate - 1]);
        x_add(d, IDC_REFRESH, XB_ADD, s);
#endif
        if (cur_hz == 1) sel = 1;
    }
    for (i = 0; i < nrate; i++) {
        sprintf(s, "%u Hz", rates[i]);
        x_add(d, IDC_REFRESH, XB_ADD, s);
        if ((int)rates[i] == cur_hz) sel = i + 2;
    }
    SendDlgItemMessage(d, IDC_REFRESH, XB_SET, sel, 0L);
}

static int rate_sel(HWND d)
{
    int i = x_sel(d, IDC_REFRESH, XB_GET);
    return i < 2 ? i : (int)rates[i - 2];
}

static void fill_depth(HWND d)
{
    static const BYTE all[5] = { 8, 15, 16, 24, 32 };
#ifdef OLDWIN
    static const char *const nm[5] = { "256", "32768", "65536", "16.7M (24)", "16.7M (32)" };
#else
    static const char *const nm[5] = { "8 bit (256 colors)", "15 bit (32768 colors)", "16 bit (65536 colors)",
                                       "24 bit (16.7 million colors)", "32 bit (16.7 million colors)" };
#endif
    BYTE have[5];
    int i, r = x_sel(d, IDC_MODES, LB_GETCURSEL), sel = -1;
    MODE *m;
    memset(have, !nmodes, sizeof(have));
    modes_first();
    while ((m = modes_next()) != NULL)
        if (nres && m->w == res_w[r] && m->h == res_h[r])
            for (i = 0; i < 5; i++) if (all[i] == m->bpp) have[i] = 1;
    x_reset(d, IDC_DEPTH, XB_RESET);
    ndepth = 0;
    for (i = 0; i < 5; i++)
        if (have[i]) {
            x_add(d, IDC_DEPTH, XB_ADD, nm[i]);
            if (all[i] == cur_depth) sel = ndepth;
            depths[ndepth++] = all[i];
        }
    SendDlgItemMessage(d, IDC_DEPTH, XB_SET, sel < 0 ? ndepth - 1 : sel, 0L);
    fill_rate(d);
}

static void hz_text(char *t, WORD x100)
{
    if (x100 % 100 > 2 && x100 % 100 < 98) sprintf(t, "%u.%02u Hz", x100 / 100, x100 % 100);
    else if (x100) sprintf(t, "%u Hz", (x100 + 50) / 100);
    else strcpy(t, "rate of the video BIOS");
}

static char cur_line[90];

static void show_current(HWND d)
{
    char t[30];
    if (have_drv) {
        hz_text(t, drv.refresh);
        sprintf(cur_line, "%u x %u, %u bit, %s", drv.width, drv.height, drv.bpp, t);
    } else {
        HDC dc = GetDC(NULL);
        sprintf(cur_line, "%d x %d, %d bit", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES));
        ReleaseDC(NULL, dc);
    }
    sprintf(s, "Active: %s", cur_line);
    SetDlgItemText(d, IDC_CURRENT, s);
}

/* everything the page shows, as one number */
static long disp_state(HWND d)
{
    long v = x_sel(d, IDC_MODES, LB_GETCURSEL);
    v = v * 8 + x_sel(d, IDC_DEPTH, XB_GET);
#ifndef OLDWIN
    v = v * 4 + (IsDlgButtonChecked(d, IDC_DSMALL) ? 1 : IsDlgButtonChecked(d, IDC_DLARGE) ? 2 : 0);
#endif
    return v;
}
static long d_state0;
static int d_rate0;

static void disp_init(HWND d)
{
    WORD w = get_ini("Width", 0, 0, 32000), h = get_ini("Height", 0, 0, 32000);
    if (!w || !h) { w = have_drv ? drv.width : 640; h = have_drv ? drv.height : 480; }
    cur_depth = get_ini("Depth", have_drv ? drv.bpp : 16, 1, 32);
    cur_hz = get_ini("Refresh", 0, 0, 1000);
    fill_res(d, w, h);
    fill_depth(d);
#ifndef OLDWIN
    {
        int dpi = get_ini("DPI", 0, 0, 480);
        if (!dpi) dpi = have_drv ? drv.dpi : 96;
        CheckRadioButton(d, IDC_DSMALL, IDC_DLARGE, dpi > 108 ? IDC_DLARGE : IDC_DSMALL);
    }
#endif
    if (nmodes)
#ifdef OLDWIN
        sprintf(s, nat_w ? "%lu modes. *: the monitor's native mode." : "%lu modes.", nmodes);
#else
        sprintf(s, "%lu modes, each tested against the GPU and the monitor.", nmodes);
#endif
    else if (!have_drv) strcpy(s, "GPUWIN is not the active display driver.");
    else strcpy(s, winver >= 0x0300 ? "The GPU driver does not run: the usual sizes, set by the video BIOS."
                                    : "GWDOS.COM does not run: the usual sizes, set by the video BIOS.");
    SetDlgItemText(d, IDC_STATUS, s);
    if (!nat_w) EnableWindow(GetDlgItem(d, IDC_NATIVE), FALSE);
    d_state0 = disp_state(d);
    d_rate0 = rate_sel(d);
}

/* 1: done, 2: with the next start of Windows */
static int disp_save(HWND d)
{
    int r = x_sel(d, IDC_MODES, LB_GETCURSEL), hz = rate_sel(d), again = 0;
    if (disp_state(d) != d_state0) {
        put_ini("Width", res_w[r]);
        put_ini("Height", res_h[r]);
        put_ini("Depth", ndepth ? depths[x_sel(d, IDC_DEPTH, XB_GET)] : 16);
        put_ini("Mode", 0);
#ifndef OLDWIN
        put_ini("DPI", IsDlgButtonChecked(d, IDC_DLARGE) ? 120 : 96);
#endif
        d_state0 = disp_state(d);
        again = 1;
    }
    if (hz != d_rate0) {
        put_ini("Refresh", hz);
        d_rate0 = hz;
        if (!again && have_gpu) {       /* the mode stays: the new rate at once */
            HDC dc = GetDC(NULL);
            WORD w = hz;
            int got = Escape(dc, GPUWIN_REFRESH, sizeof(w), (LPSTR)&w, NULL);
            ReleaseDC(NULL, dc);
            if (got <= 0) again = 1;
            else read_gpu();
        } else
            again = 1;
    }
    return again ? 2 : 1;
}

/* ---------------- page Color ---------------- */

static int c_gam = 100, c_bri, c_con = 100, c0_gam, c0_bri, c0_con, c_live;

/* x^(100 / gamma) with integers: 16.16 logarithm and exponential */
static long c_lg2(unsigned long v)
{
    long r = 0;
    int k;
    while (v >= 0x20000UL) { v >>= 1; r += 0x10000L; }
    while (v < 0x10000UL) { v <<= 1; r -= 0x10000L; }
    v >>= 1;
    for (k = 15; k >= 0; k--) {
        v = (v * v) >> 15;
        if (v >= 0x10000UL) { v >>= 1; r += 1L << k; }
    }
    return r;
}

static unsigned long c_ex2(long e)
{
    static const unsigned t[15] = { 46341, 38968, 35734, 34219, 33486, 33125, 32946, 32857,
                                    32813, 32790, 32779, 32774, 32771, 32769, 32769 };
    long ip = e >> 16;
    unsigned f = (unsigned)(e & 0xFFFF);
    unsigned long r = 0x8000UL;
    int k;
    for (k = 0; k < 15; k++)
        if (f & (0x8000U >> k)) r = (r * t[k]) >> 15;
    r <<= 1;
    if (ip < -31) return 0;
    return ip < 0 ? r >> (int)-ip : r;
}

static int c_curve(int i)
{
    long y;
    if (!i) y = 0;
    else if (c_gam == 100) y = ((unsigned long)i << 16) / 255;
    else y = (long)c_ex2(c_lg2(((unsigned long)i << 16) / 255) * 100 / (long)c_gam);
    y = (y - 32768L) * (long)c_con / 100 + 32768L + (long)c_bri * 65536L / 200;
    if (y < 0) y = 0;
    if (y > 65536L) y = 65536L;
    return (int)((y * 255 + 32768L) >> 16);
}

/* the bars: straight while the screen itself is bent */
static int c_bars(int i) { return c_live == 1 ? i : c_curve(i); }

/* 1 shown, 2 kept but not shown in this mode, 0 GPUWIN not active */
static int c_send(void)
{
    HDC dc = GetDC(NULL);
    WORD a[3];
    int r = 0;
    a[0] = c_gam; a[1] = c_bri + 1000; a[2] = c_con;
    if (esc_has(dc, GPUWIN_COLOR)) r = Escape(dc, GPUWIN_COLOR, sizeof(a), (LPSTR)a, NULL);
    ReleaseDC(NULL, dc);
    return r;
}

static void c_show(HWND d)
{
    sprintf(s, "%d.%02d", c_gam / 100, c_gam % 100); SetDlgItemText(d, IDC_FGAMMAV, s);
    sprintf(s, "%d", c_bri); SetDlgItemText(d, IDC_FBRIGHTV, s);
    sprintf(s, "%d%%", c_con); SetDlgItemText(d, IDC_FCONTRV, s);
    SetScrollPos(GetDlgItem(d, IDC_FGAMMA), SB_CTL, c_gam, TRUE);
    SetScrollPos(GetDlgItem(d, IDC_FBRIGHT), SB_CTL, c_bri + 100, TRUE);
    SetScrollPos(GetDlgItem(d, IDC_FCONTR), SB_CTL, c_con, TRUE);
    SetDlgItemText(d, IDC_FNOTE, c_live == 1 ? "The screen shows every change at once." :
                   c_live == 2 ? "In this mode the settings take effect when Windows is started again." :
                   "GPUWIN is not the active display driver.");
    InvalidateRect(GetDlgItem(d, IDC_FPREVIEW), NULL, FALSE);
    InvalidateRect(GetDlgItem(d, IDC_FRAMPS), NULL, FALSE);
}

static void c_scroll(HWND d, HWND bar, WORD code, int pos)
{
    int id = ui_id(bar), *v, lo, hi, step;
    if (id == IDC_FGAMMA) { v = &c_gam; lo = 30; hi = 300; step = 20; }
    else if (id == IDC_FBRIGHT) { v = &c_bri; lo = -100; hi = 100; step = 10; pos -= 100; }
    else if (id == IDC_FCONTR) { v = &c_con; lo = 20; hi = 300; step = 20; }
    else return;
    switch (code) {
    case SB_LINEUP: *v -= 1; break;
    case SB_LINEDOWN: *v += 1; break;
    case SB_PAGEUP: *v -= step; break;
    case SB_PAGEDOWN: *v += step; break;
    case SB_THUMBTRACK: case SB_THUMBPOSITION: *v = pos; break;
    case SB_TOP: *v = lo; break;
    case SB_BOTTOM: *v = hi; break;
    default: return;
    }
    if (*v < lo) *v = lo;
    if (*v > hi) *v = hi;
    c_live = c_send();
    c_show(d);
}

static void c_init(HWND d)
{
    c0_gam = c_gam = get_ini("Gamma", 100, 30, 300);
    c0_bri = c_bri = get_ini("Brightness", 0, -100, 100);
    c0_con = c_con = get_ini("Contrast", 100, 20, 300);
    SetScrollRange(GetDlgItem(d, IDC_FGAMMA), SB_CTL, 30, 300, FALSE);
    SetScrollRange(GetDlgItem(d, IDC_FBRIGHT), SB_CTL, 0, 200, FALSE);
    SetScrollRange(GetDlgItem(d, IDC_FCONTR), SB_CTL, 20, 300, FALSE);
    c_live = have_drv ? c_send() : 0;
    c_show(d);
}

static int c_changed(void) { return c_gam != c0_gam || c_bri != c0_bri || c_con != c0_con; }

static int c_save(void)
{
    put_ini("Gamma", c_gam); put_ini("Brightness", c_bri); put_ini("Contrast", c_con);
    c0_gam = c_gam; c0_bri = c_bri; c0_con = c_con;
    c_live = c_send();
    return c_live == 1 ? 1 : 2;
}

/* ---------------- pages Screen and Driver (Windows 3.x) ---------------- */

#ifndef OLDWIN
static int s_rot, s_scale, s_shadow, s0_rot, s0_scale, s0_shadow;
static int v_state0;

static void combo(HWND d, int id, const char *const *n, int k, int sel)
{
    int i;
    x_reset(d, id, CB_RESETCONTENT);
    for (i = 0; i < k; i++) x_add(d, id, CB_ADDSTRING, n[i]);
    SendDlgItemMessage(d, id, CB_SETCURSEL, sel, 0L);
}

static int v_state(HWND d)
{
    return (IsDlgButtonChecked(d, IDC_DGPU) ? 1 : 0) | (IsDlgButtonChecked(d, IDC_DACCEL) ? 2 : 0) |
           (IsDlgButtonChecked(d, IDC_DCURSOR) ? 4 : 0) | (IsDlgButtonChecked(d, IDC_DDEBUG) ? 8 : 0);
}

static void sv_init(HWND d)
{
    static const char *const rot[4] = { "Normal", "90 degrees clockwise", "180 degrees (upside down)",
                                        "90 degrees counter-clockwise" };
    static const char *const scale[3] = { "Set as they are", "Scaled to the native mode (aspect kept)",
                                          "Scaled to the native mode (full screen)" };
    static const char *const shadow[2] = { "Automatic", "Off" };
    int v = get_ini("Rotate", 0, 0, 270);
    s0_rot = s_rot = v == 90 || v == 180 || v == 270 ? v / 90 : 0;
    s0_scale = s_scale = get_ini("Scale", 0, 0, 2);
    s0_shadow = s_shadow = !get_ini("ShadowBuffer", 1, 0, 1);
    combo(d, IDC_SROT, rot, 4, s_rot);
    combo(d, IDC_SSCALE, scale, 3, s_scale);
    combo(d, IDC_SSHADOW, shadow, 2, s_shadow);
    SetDlgItemText(d, IDC_SNOTE, "The settings take effect when Windows is started again.");
    CheckDlgButton(d, IDC_DGPU, get_ini("GpuDriver", 1, 0, 1));
    CheckDlgButton(d, IDC_DACCEL, get_ini("Accel", 1, 0, 1));
    CheckDlgButton(d, IDC_DCURSOR, get_ini("HwCursor", 1, 0, 1));
    CheckDlgButton(d, IDC_DDEBUG, get_ini("Debug", 0, 0, 9) != 0);
    SetDlgItemText(d, IDC_DNOTE, have_gpu ? "The GPU driver runs. The settings take effect when Windows is started again." :
                   "The GPU driver does not run: it needs a GPU this package knows and Windows in 386 enhanced mode. "
                   "The settings take effect when Windows is started again.");
    v_state0 = v_state(d);
}

/* 1: nothing changed, 2: with the next start of Windows */
static int sv_save(HWND d)
{
    int again = 0, v = v_state(d);
    if (s_rot != s0_rot || s_scale != s0_scale || s_shadow != s0_shadow) {
        put_ini("Rotate", s_rot * 90);
        put_ini("Scale", s_scale);
        put_ini("ShadowBuffer", !s_shadow);
        s0_rot = s_rot; s0_scale = s_scale; s0_shadow = s_shadow;
        again = 1;
    }
    if (v != v_state0) {
        put_ini("GpuDriver", v & 1);
        put_ini("Accel", (v & 2) != 0);
        put_ini("HwCursor", (v & 4) != 0);
        put_ini("Debug", (v & 8) != 0);
        v_state0 = v;
        again = 1;
    }
    return again ? 2 : 1;
}
#endif

/* ---------------- page Mouse ----------------
   Windows' own settings; how the pointer looks stays Windows' affair */
static const int ms_th1[5] = { 0, 10, 6, 4, 2 }, ms_th2[5] = { 0, 0, 10, 6, 4 }, ms_acc[5] = { 0, 1, 1, 2, 2 };
static const char *const ms_names[5] = { "Slowest", "Slow", "Normal", "Fast", "Fastest" };
static const int md_ms[3] = { 900, 500, 300 };
static const char *const md_names[3] = { "Slow", "Normal", "Fast" };
static int m_state0;

#ifndef OLDWIN
typedef BOOL (FAR PASCAL *PSPI)(WORD, WORD, LPVOID, WORD);
static PSPI get_spi(void)               /* Windows 3.1 */
{
    return (PSPI)GetProcAddress(GetModuleHandle("USER"), "SystemParametersInfo");
}
#endif

static void m_init(HWND d)
{
    int m[3], i, best = 2, bd = 32767, v, dbl;
    m[0] = GetProfileInt("windows", "MouseThreshold1", 6);
    m[1] = GetProfileInt("windows", "MouseThreshold2", 10);
    m[2] = GetProfileInt("windows", "MouseSpeed", 1);
#ifndef OLDWIN
    {
        PSPI spi = get_spi();
        int x[3];
        if (spi && spi(3 /* SPI_GETMOUSE */, 0, (LPVOID)x, 0)) { m[0] = x[0]; m[1] = x[1]; m[2] = x[2]; }
    }
#endif
    for (i = 0; i < 5; i++) {
        v = (m[2] - ms_acc[i]) * 8;
        if (v < 0) v = -v;
        v += m[0] > ms_th1[i] ? m[0] - ms_th1[i] : ms_th1[i] - m[0];
        if (v < bd) { bd = v; best = i; }
    }
    x_reset(d, IDC_MSPEED, LB_RESETCONTENT);
    for (i = 0; i < 5; i++) x_add(d, IDC_MSPEED, LB_ADDSTRING, ms_names[i]);
    SendDlgItemMessage(d, IDC_MSPEED, LB_SETCURSEL, best, 0L);
    dbl = GetProfileInt("windows", "DoubleClickSpeed", 452);
    x_reset(d, IDC_MDBL, LB_RESETCONTENT);
    for (i = 0; i < 3; i++) x_add(d, IDC_MDBL, LB_ADDSTRING, md_names[i]);
    SendDlgItemMessage(d, IDC_MDBL, LB_SETCURSEL, dbl >= 700 ? 0 : dbl >= 400 ? 1 : 2, 0L);
    CheckDlgButton(d, IDC_MSWAP, GetProfileInt("windows", "SwapMouseButtons", 0) != 0);
    SetDlgItemText(d, IDC_MNOTE, have_gpu && (gpu.caps & GWV_CAP_CURSOR) ? "The GPU shows the pointer (hardware pointer)." :
                   have_drv ? "GPUWIN draws the pointer." : "");
}

static int m_state(HWND d)
{
    return x_sel(d, IDC_MSPEED, LB_GETCURSEL) | x_sel(d, IDC_MDBL, LB_GETCURSEL) << 4 |
           (IsDlgButtonChecked(d, IDC_MSWAP) ? 256 : 0);
}

/* 1: done, 2: with the next start of Windows */
static int m_save(HWND d)
{
    int v = m_state(d), sp = v & 15, db = (v >> 4) & 15, sw = v >> 8;
    if (v == m_state0) return 1;
    m_state0 = v;
    sprintf(s, "%d", ms_th1[sp]); WriteProfileString("windows", "MouseThreshold1", s);
    sprintf(s, "%d", ms_th2[sp]); WriteProfileString("windows", "MouseThreshold2", s);
    sprintf(s, "%d", ms_acc[sp]); WriteProfileString("windows", "MouseSpeed", s);
    sprintf(s, "%d", md_ms[db]); WriteProfileString("windows", "DoubleClickSpeed", s);
    WriteProfileString("windows", "SwapMouseButtons", sw ? "1" : "0");
#ifdef OLDWIN
    return 2;                           /* they read them at their start */
#else
    {
        PSPI spi = get_spi();
        int m[3];
        m[0] = ms_th1[sp]; m[1] = ms_th2[sp]; m[2] = ms_acc[sp];
        SetDoubleClickTime(md_ms[db]);
        SwapMouseButton(sw);
        if (spi) spi(4 /* SPI_SETMOUSE */, 0, (LPVOID)m, 0);
        return spi ? 1 : 2;
    }
#endif
}

/* ---------------- pages Information, Tests and About ---------------- */

#define INFO_MAX 13
static const char *info_name[INFO_MAX];
static char info_val[INFO_MAX][80];
static int ninfo;

static void info_add(const char *n, const char *v)
{
    if (ninfo == INFO_MAX) return;
    info_name[ninfo] = n;
    strncpy(info_val[ninfo], v, 79);
    ninfo++;
}

static void build_info(void)
{
    ninfo = 0;
    if (!have_drv) {
        strcpy(ui_sub, theme_package[GW_PANEL_VENDOR]);
        info_add("Driver", "GPUWIN is not the active display driver");
#ifdef OLDWIN
        info_add("Setup", "run GWINST from MS-DOS");
#else
        info_add("Installation", "GWINST from MS-DOS, or Windows Setup");
#endif
    } else if (have_gpu) {
        strcpy(ui_sub, gpu.name);
        info_add("Adapter", gpu.name);
        sprintf(s, "%04X:%04X (%04X:%04X), revision %02X", gpu.vendor, gpu.device, gpu.subvendor, gpu.subdevice, gpu.revision);
        info_add("PCI", s);
        sprintf(s, "%s of Linux", gpu.driver);
        info_add("Driver", s);
        if (gpu.vram_kb) sprintf(s, "%lu MB", (gpu.vram_kb + 512) >> 10);
        else if (gpu.vendor == 0x8086) strcpy(s, "shared with Windows");
        else sprintf(s, "%lu KB", gpu.fb_size >> 10);
        info_add("Video memory", s);
        s[0] = 0;
        if (gpu.caps & GWV_CAP_FILL) strcat(s, "fills, ");
        if (gpu.caps & GWV_CAP_COPY) strcat(s, "copies, ");
        if (gpu.caps & GWV_CAP_MONO) strcat(s, "text, ");
        if (gpu.caps & GWV_CAP_CURSOR) strcat(s, "pointer, ");
        if (gpu.caps & GWV_CAP_GAMMA) strcat(s, "color ramp, ");
        if (s[0]) s[strlen(s) - 2] = 0; else strcpy(s, "nothing: the processor draws");
        info_add("GPU draws", s);
        sprintf(s, "%lu", nmodes);
        info_add("Modes", s);
        if (mon_id[0]) {
            sprintf(s, "%s (%s)", mon_name[0] ? mon_name : "unnamed", mon_id);
            info_add("Monitor", s);
            if (nat_w) {
                sprintf(s, "%u x %u at %u Hz", nat_w, nat_h, nat_hz);
                info_add("Native mode", s);
            }
        } else
            info_add("Monitor", "no EDID");
    } else {
        strcpy(ui_sub, drv.oem[0] ? drv.oem : theme_package[GW_PANEL_VENDOR]);
        info_add("Adapter", drv.oem[0] ? drv.oem : "(no name in the video BIOS)");
        sprintf(s, "GPUWIN on the video BIOS (VBE %u.%u)", drv.vbever >> 8, drv.vbever & 255);
        info_add("Driver", s);
        sprintf(s, "%u KB", drv.memkb);
        info_add("Video memory", s);
        info_add("GPU driver", winver >= 0x0300 ? "does not run (386 enhanced mode?)" : "does not run (GWDOS.COM)");
    }
    info_add("Active mode", cur_line);
    gw_winver(s);
    info_add("Windows", s);
    sprintf(s, "%s %s", theme_package[GW_PANEL_VENDOR], GW_VERSION);
    info_add("Package", s);
}

static void paint_info(HDC dc)
{
    int i, y = UY(51), h = UY(11);
#ifdef OLDWIN
    int c = 64;
#else
    int c = 58;
#endif
    for (i = 0; i < ninfo; i++, y += h) {
        if (!(i & 1)) ui_fill(dc, UX(UI_PX), y - UY(1), UX(UI_PAGEW), h, PB_PALE);
        ui_text(dc, UX(UI_PX + 3), y, info_name[i], PB_GREY);
        ui_textfit(dc, UX(UI_PX + c), y, UX(UI_PAGEW - c - 2), info_val[i], PB_TEXT);
    }
}

static void paint_tests(HDC dc)
{
#ifdef OLDWIN
    static const char *const t[5] = { "Bars pure, greys even", "Smooth from black", "Circles round", "It should glide",
                                      "Move the mouse" };
#else
    static const char *const t[5] = { "Every color bar pure, the grey steps even.",
        "From black to full red, green, blue and white.", "Circles round, lines of one pixel sharp.",
        "The bar should glide; its rate is shown.", "Move the mouse in circles." };
#endif
    int i;
    for (i = 0; i < 5; i++) {
        const char *u = i == 3 && t_fps[0] ? t_fps : i == 4 && t_mps[0] ? t_mps : t[i];
        ui_text(dc, UX(UI_PX + 118), UY(56 + 22 * i), u, u == t[i] ? PB_GREY : PB_MAIN);
    }
    ui_text(dc, UX(UI_PX), UY(168), "Full screen. Space: next picture. Esc or a click: close.", PB_GREY);
}

static void paint_about(HDC dc)
{
    static const char *const t[] = {
        "GPUWIN: the graphics drivers of Linux for Windows",
        "Version " GW_VERSION ", for Windows 1.0 to 8.1. Retro-Driver-Consortium, by ages2001.",
        "GPUWIN's own code: GNU General Public License, version 2 or later. The drivers are Linux code, version 2: "
        "so are the driver files.",
        "GPU firmware: linux-firmware, see FIRMWARE in the package.",
        "Names of makers only say which hardware is meant: GPUWIN is not made or endorsed by them." };
    int i, y = UY(52), x, w;
    x = UX(UI_PX + 10) + ui_glyph(dc, UX(UI_PX + 6), UY(57), UY(34)) + UX(6);
    w = UX(UI_PX + UI_PAGEW) - x;
    for (i = 0; i < (int)(sizeof(t) / sizeof(t[0])); i++)
        y += ui_para(dc, x, y, w, t[i], i ? PB_TEXT : PB_MAIN) + (i ? UY(6) : UY(2));
}

static int rep;
static void r_out(void) { _lwrite(rep, s, strlen(s)); }

static void save_report(HWND d)
{
    OFSTRUCT of;
    MODE *m;
    int i, k;
    WORD w = 0, h = 0, b = 0;
    rep = OpenFile("GWREPORT.TXT", &of, OF_CREATE | OF_WRITE);
    if (rep == -1) {
        MessageBox(d, "GWREPORT.TXT could not be written.", "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
        return;
    }
    strcpy(s, "GPUWIN report\r\n\r\n"); r_out();
    for (i = 0; i < ninfo; i++) { sprintf(s, "%s: %s\r\n", info_name[i], info_val[i]); r_out(); }
    if (t_fps[0]) { sprintf(s, "Moving bar: %s\r\n", t_fps); r_out(); }
    if (t_mps[0]) { sprintf(s, "Mouse: %s\r\n", t_mps); r_out(); }
    if (have_gpu) {
        sprintf(s, "Frame buffer: %lu KB at %lx, capabilities %lx\r\nEDID:", gpu.fb_size >> 10, gpu.fb_phys, gpu.caps); r_out();
        for (i = 0; i < (int)gpu.edid_len && i < 256; i += 16) {
            strcpy(s, "\r\n "); r_out();
            for (k = 0; k < 16; k++) { sprintf(s, " %02X", gpu.edid[i + k]); r_out(); }
        }
        strcpy(s, "\r\n\r\nModes:"); r_out();
        modes_first();
        while ((m = modes_next()) != NULL) {
            if (m->w != w || m->h != h || m->bpp != b) { sprintf(s, "\r\n  %u x %u, %u bit:", w = m->w, h = m->h, b = m->bpp); r_out(); }
            sprintf(s, " %u.%02u", m->hz_x100 / 100, m->hz_x100 % 100); r_out();
        }
        strcpy(s, " Hz\r\n"); r_out();
    }
    _lclose(rep);
    MessageBox(d, "The report is in GWREPORT.TXT.", "GPUWIN", MB_OK);
}

/* ---------------- the window ---------------- */

static const char *button_text(int id)
{
    switch (id) {
    case IDOK: return "OK";
    case IDCANCEL: return "Cancel";
    case IDC_APPLY: return "Apply";
    case IDC_FDEFAULT: return "D&efaults";
#ifdef OLDWIN
    case IDC_REPORT: return "Report";
    case IDC_NATIVE: return "Native";
    case IDC_MTEST: return "Rate test";
    case IDC_TSHARP: return "Geometry";
    case IDC_TMOVE: return "Moving bar";
    case IDC_TMOUSE: return "Mouse";
#else
    case IDC_REPORT: return "Save re&port";
    case IDC_NATIVE: return "&Native mode";
    case IDC_MTEST: return "Report ra&te test";
    case IDC_TSHARP: return "S&harpness and geometry";
    case IDC_TMOVE: return "Mo&ving bar (frame rate)";
    case IDC_TMOUSE: return "Mo&use report rate";
#endif
    case IDC_TBARS: return "Color &bars";
    case IDC_TGRAD: return "&Gradients";
    }
    return "";
}

static int is_own(int id)               /* a button or picture the program draws */
{
    return (id >= UI_NAVID && id < UI_NAVID + NPAGES) || id == IDC_FPREVIEW || id == IDC_FRAMPS || id == IDC_SPREVIEW ||
           button_text(id)[0];
}

static void draw_item(HWND d, HDC dc, RECT FAR *r, int id, int down, int focus, int off)
{
#ifndef OLDWIN
    HFONT f = UI_FONT(d);
    if (f) f = SelectObject(dc, f);
#endif
    switch (id) {
    case IDC_FPREVIEW: ui_curve(dc, r->left, r->top, r->right - r->left, r->bottom - r->top, c_curve); break;
    case IDC_FRAMPS: ui_ramps(dc, r->left, r->top, r->right - r->left, r->bottom - r->top, c_bars); break;
#ifndef OLDWIN
    case IDC_SPREVIEW: ui_monitor(dc, r, s_rot, s_scale); break;
#endif
    default: ui_button(dc, r, id, button_text(id), id == IDOK || id == IDC_APPLY, down, focus, off); break;
    }
#ifndef OLDWIN
    if (f) SelectObject(dc, f);
#endif
    (void)d;
}

static void paint_page(HWND d, HDC dc)
{
#ifndef OLDWIN
    HFONT f;
#endif
    ui_frame(d, dc);
#ifndef OLDWIN
    f = UI_FONT(d);
    if (f) f = SelectObject(dc, f);
#endif
    if (ui_page == PG_INFO) paint_info(dc);
    if (ui_page == PG_TESTS) paint_tests(dc);
    if (ui_page == PG_ABOUT) paint_about(dc);
#ifndef OLDWIN
    if (f) SelectObject(dc, f);
#endif
}

static void main_init(HWND d)
{
    int i;
    ui_init(d, pages, NPAGES, ctls, NCTLS);
    t_register(hinst);
    show_current(d);
    disp_init(d);
    c_init(d);
#ifndef OLDWIN
    ui_list(d, IDC_MODES, 88, 60, 118, 124);
    ui_list(d, IDC_MSPEED, 88, 60, 100, 47);
    ui_list(d, IDC_MDBL, 200, 60, 100, 31);
    sv_init(d);
#endif
    m_init(d);
    m_state0 = m_state(d);
    build_info();
    if (!have_drv) {                    /* what only the driver could use */
        static const int ids[] = { IDC_MODES, IDC_DEPTH, IDC_REFRESH, IDC_FGAMMA, IDC_FBRIGHT, IDC_FCONTR, IDC_FDEFAULT,
                                   IDC_SROT, IDC_SSCALE, IDC_SSHADOW, IDC_DGPU, IDC_DACCEL, IDC_DCURSOR, IDC_DDEBUG,
                                   IDC_DSMALL, IDC_DLARGE };
        for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
            if (GetDlgItem(d, ids[i])) EnableWindow(GetDlgItem(d, ids[i]), FALSE);
    }
    ui_arrange(d);
    if (pages[start_page].hidden) start_page = PG_DISPLAY;
    ui_show(d, start_page);
    SetFocus(GetDlgItem(d, UI_NAVID + start_page));
}

/* saves what was changed; 1: done, 2: Windows has to start again for it */
static int save_pages(HWND d)
{
    int again = m_save(d) == 2;
    if (have_drv) {
        if (c_changed() && c_save() == 2) again = 1;
#ifndef OLDWIN
        if (sv_save(d) == 2) again = 1;
#endif
        if (disp_save(d) == 2) again = 1;
    }
    return again ? 2 : 1;
}

BOOL FAR PASCAL __export MainProc(HWND d, unsigned msg, WORD wp, LONG lp)
{
    int i;
    switch (msg) {
    case WM_INITDIALOG:
        main_init(d);
        return FALSE;                   /* the focus is set */
    case WM_ERASEBKGND:
        paint_page(d, (HDC)wp);
        return TRUE;
    case WM_CTLCOLOR:
        i = HIWORD(lp);
        if (i != CTLCOLOR_STATIC && i != CTLCOLOR_BTN) break;
#ifdef OLDWIN
        /* the static control of Windows 1.x jumps to nowhere with a brush */
        if (i == CTLCOLOR_STATIC && winver < 0x0200) break;
#endif
        SetBkColor((HDC)wp, PB_WHITE);
        i = i == CTLCOLOR_STATIC ? ui_id((HWND)LOWORD(lp)) : 0;
        SetTextColor((HDC)wp, ui_ink(i == IDC_STATUS || i == IDC_FNOTE || i == IDC_SNOTE || i == IDC_DNOTE || i == IDC_MNOTE ?
                     PB_GREY : i >= IDL_DISPLAY && i < IDL_3D + 10 ? PB_MAIN : PB_TEXT));
        return (BOOL)GetStockObject(WHITE_BRUSH);
#ifndef OLDWIN
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT FAR *di = (DRAWITEMSTRUCT FAR *)lp;
        draw_item(d, di->hDC, &di->rcItem, di->CtlID, di->itemState & ODS_SELECTED, di->itemState & ODS_FOCUS,
                  di->itemState & ODS_DISABLED);
        return TRUE;
    }
    case WM_QUERYNEWPALETTE:
    case WM_PALETTECHANGED:
        if (ui_pal && !(msg == WM_PALETTECHANGED && (HWND)wp == d)) {
            HDC dc = GetDC(d);
            HPALETTE o = SelectPalette(dc, ui_pal, FALSE);
            if (RealizePalette(dc)) InvalidateRect(d, NULL, TRUE);
            SelectPalette(dc, o, FALSE);
            ReleaseDC(d, dc);
        }
        return TRUE;
#endif
    case WM_HSCROLL:
        c_scroll(d, (HWND)HIWORD(lp), wp, (int)LOWORD(lp));
        return TRUE;
    case WM_COMMAND:
#ifdef OLDWIN
        /* the program's own buttons (BS_USERBUTTON): 1 paint, 2 pressed, 3 released, 4 disabled */
        if (LOWORD(lp) && HIWORD(lp) >= 1 && HIWORD(lp) <= 4 && is_own(wp)) {
            HWND c = (HWND)LOWORD(lp);
            HDC dc = GetDC(c);
            RECT r;
            GetClientRect(c, &r);
            draw_item(d, dc, &r, wp, HIWORD(lp) == 2, GetFocus() == c, !IsWindowEnabled(c));
            ReleaseDC(c, dc);
            return TRUE;
        }
#endif
        if (wp >= UI_NAVID && wp < UI_NAVID + NPAGES) {
            if ((int)wp - UI_NAVID != ui_page) ui_show(d, wp - UI_NAVID);
            return TRUE;
        }
        switch (wp) {
        case IDC_MODES:
            if (HIWORD(lp) == LBN_SELCHANGE) {
                if (ndepth) cur_depth = depths[x_sel(d, IDC_DEPTH, XB_GET)];
                cur_hz = rate_sel(d);
                fill_depth(d);
            }
            return TRUE;
        case IDC_DEPTH:
            if (HIWORD(lp) == XBN_SEL) {
                cur_hz = rate_sel(d);
                fill_rate(d);
            }
            return TRUE;
        case IDC_NATIVE:
            cur_depth = depths[x_sel(d, IDC_DEPTH, XB_GET)];
            cur_hz = rate_sel(d);
            for (i = 0; i < nres; i++)
                if (res_w[i] == nat_w && res_h[i] == nat_h) SendDlgItemMessage(d, IDC_MODES, LB_SETCURSEL, i, 0L);
            fill_depth(d);
            return TRUE;
        case IDC_FDEFAULT:
            c_gam = c_con = 100; c_bri = 0;
            c_live = c_send();
            c_show(d);
            return TRUE;
#ifdef OLDWIN
        case IDC_MSWAP:                 /* a plain check box */
            CheckDlgButton(d, wp, !IsDlgButtonChecked(d, wp));
            return TRUE;
#else
        case IDC_SROT: case IDC_SSCALE: case IDC_SSHADOW:
            if (HIWORD(lp) == CBN_SELCHANGE) {
                i = x_sel(d, wp, CB_GETCURSEL);
                if (wp == IDC_SROT) s_rot = i; else if (wp == IDC_SSCALE) s_scale = i; else s_shadow = i;
                InvalidateRect(GetDlgItem(d, IDC_SPREVIEW), NULL, FALSE);
            }
            return TRUE;
#endif
        case IDC_REPORT:
            save_report(d);
            return TRUE;
        case IDC_MTEST:
        case IDC_TBARS: case IDC_TGRAD: case IDC_TSHARP: case IDC_TMOVE: case IDC_TMOUSE:
            t_run(d, hinst, wp == IDC_MTEST ? 4 : wp - IDC_TBARS);
            InvalidateRect(d, NULL, TRUE);
            return TRUE;
        case IDC_APPLY:
        case IDOK:
            i = save_pages(d);
            if (i == 2 && MessageBox(d, "The settings take effect when Windows is started again.\n\n"
#ifdef OLDWIN
                                     "End Windows now?",
#else
                                     "Restart Windows now?",
#endif
                                     "GPUWIN", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                EndDialog(d, 2);
                return TRUE;
            }
            if (wp == IDOK) {
                EndDialog(d, 1);
                return TRUE;
            }
            show_current(d);
            build_info();
            InvalidateRect(d, NULL, TRUE);
            return TRUE;
        case IDCANCEL:
            if (c_changed()) {          /* the colours of before */
                c_gam = c0_gam; c_bri = c0_bri; c_con = c0_con;
                c_send();
            }
            EndDialog(d, 0);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        ui_done();
        break;
    }
    return FALSE;
}

/* the command line: /P<n> a page by its number, /V<n> the colours of another maker */
int PASCAL WinMain(HANDLE hi, HANDLE hp, LPSTR cmd, int show)
{
    FARPROC fp;
    WORD v = (WORD)GetVersion();
    int r, theme = -1;

    winver = (v << 8) | (v >> 8);
    hinst = hi;
    for (; *cmd; cmd++)
        if (*cmd == '/' || *cmd == '-') {
            if ((cmd[1] | 0x20) == 'p' && cmd[2] >= '0' && cmd[2] < '0' + NPAGES) start_page = cmd[2] - '0';
            if ((cmd[1] | 0x20) == 'v' && cmd[2] >= '0' && cmd[2] <= '5') theme = cmd[2] - '0';
        }
    read_gpu();
    ui_th = &themes[theme >= 0 ? theme : have_gpu ? theme_of(gpu.vendor, !strcmp(gpu.driver, "amdgpu")) : GW_PANEL_VENDOR];
    fp = MakeProcInstance((FARPROC)MainProc, hi);
    r = DialogBox(hi, MAKEINTRESOURCE(IDD_MAIN), NULL, fp);
    FreeProcInstance(fp);
    if (r == 2)
#ifdef OLDWIN
        EXITWIN();
#else
        ExitWindows(0x42 /* EW_RESTARTWINDOWS */, 0);
#endif
    (void)hp; (void)show;
    return 0;
}
