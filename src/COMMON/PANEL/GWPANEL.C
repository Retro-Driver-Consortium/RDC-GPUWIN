/*
 * GWPANEL.C - the GPUWIN Control Panel for Win32: Windows NT 3.1 to 8.1
 * (x86, x64), 95, 98 and ME. Windows 1.x to 3.x have ../PANEL16.
 *
 * One window in the colours of the GPU's maker (GWUI.H, GWTHEME.H):
 *   Display      resolution, colors and refresh rate up to the highest, the
 *                monitor's native mode; a new mode goes back after 15 s
 *                unless it is kept
 *   Color        gamma, brightness and contrast, together or for red, green
 *                and blue alone; shown while they are changed
 *   Screen       turned desktop, small resolutions scaled, shadow buffer
 *   Driver       GPU drawing, hardware pointer, how the interrupt arrives
 *   Mouse        speed, double click, buttons, report rate
 *   3D graphics  the OpenGL, Vulkan and Direct3D drivers programs get
 *   Information  adapter, memory, driver, monitor, modes; a report
 *   Tests        full-screen pictures (GWTEST.H)
 *   About
 * OK and Apply save the pages that were changed.
 *
 * Built without the C runtime and with imports NT 3.1 and Windows 95 have;
 * the newer functions are looked up at run time.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include "GWPANEL.H"
#include "../NT/GWNTIO.H"
#include "../W9X/GWVXDAPI.H"
#include "../W16/GWESC16.H"
#define UI_THEMED
#define UI_TITLE "GPUWIN Control Panel"
#define UI_SHADOWNOTE "GPUWIN then draws through its shadow buffer; the GPU does not draw the desktop."
#include "GWUI.H"
#include "GWTHEME.H"
#include "GWTEST.H"

#ifndef GW_SVC
#define GW_SVC "gpuwin"                 /* the package's miniport service */
#endif
#define GW_VERSION "0.9"

enum { PG_DISPLAY, PG_MONITORS, PG_COLOR, PG_SCREEN, PG_DRIVER, PG_MOUSE, PG_3D, PG_INFO, PG_TESTS, PG_ABOUT, NPAGES };
static UIPAGE pages[NPAGES] = {
    { "&Display", "Display", UIC_DISPLAY, 0 },
    { "&Monitors", "Monitors", UIC_MONITORS, 0 },
    { "&Color", "Color", UIC_COLOR, 0 },
    { "&Screen", "Screen", UIC_SCREEN, 0 },
    { "D&river", "Driver", UIC_DRIVER, 0 },
    { "M&ouse", "Mouse", UIC_MOUSE, 0 },
    { "&3D graphics", "OpenGL, Vulkan and DirectX", UIC_3D, 0 },
    { "In&formation", "Information", UIC_INFO, 0 },
    { "&Tests", "Tests", UIC_TESTS, 0 },
    { "&About", "About GPUWIN", UIC_ABOUT, 0 }
};
static const UICTL ctls[] = {
    { IDC_MODES, IDC_STATUS, PG_DISPLAY }, { IDL_DISPLAY, IDL_DISPLAY + 9, PG_DISPLAY },
    { IDC_NLAYOUT, IDC_NPICTURE, PG_MONITORS }, { IDL_MONITORS, IDL_MONITORS + 9, PG_MONITORS },
    { IDC_FCHAN, IDC_FNOTE, PG_COLOR }, { IDL_COLOR, IDL_COLOR + 9, PG_COLOR },
    { IDC_SROT, IDC_SNOTE, PG_SCREEN }, { IDL_SCREEN, IDL_SCREEN + 9, PG_SCREEN },
    { IDC_DACCEL, IDC_DNOTE, PG_DRIVER }, { IDL_DRIVER, IDL_DRIVER + 9, PG_DRIVER },
    { IDC_MSPEED, IDC_MTEST, PG_MOUSE }, { IDL_MOUSE, IDL_MOUSE + 9, PG_MOUSE },
    { IDC_GGL, IDC_GTEST, PG_3D }, { IDL_3D, IDL_3D + 9, PG_3D },
    { IDC_REPORT, IDC_REPORT, PG_INFO }, { IDC_TBARS, IDC_TMOUSE, PG_TESTS }
};
#define NCTLS (sizeof(ctls) / sizeof(ctls[0]))
static int start_page = PG_DISPLAY;

static HINSTANCE hinst;
#include "GWAPIS.H"
#include "GWWINVER.H"
static int ntmaj, ntmin, is9x;
static char exedir[MAX_PATH];
static char devkey[300];                /* the device key under HKLM, "" = none (NT) */
static GWNT_INFO info;
static int have_info;                   /* a GPUWIN display driver answers */
static int bios9x;                      /* ... on the video BIOS (9x) */

/* ---------------- no C runtime ---------------- */

void *memset(void *d, int c, size_t n)
{
    BYTE *p = d;
    while (n--) *p++ = (BYTE)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    BYTE *p = d;
    const BYTE *q = s;
    while (n--) *p++ = *q++;
    return d;
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char *d, const char *s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void scat(char *d, const char *s, int max) { int n = slen(d); scpy(d + n, s, max - n); }
static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int sipre(const char *s, const char *pre)        /* s starts with pre */
{
    while (*pre) if (lower(*s++) != lower(*pre++)) return 0;
    return 1;
}

static const char *sistr(const char *s, const char *w)
{
    for (; *s; s++) if (sipre(s, w)) return s;
    return NULL;
}

/* ---------------- functions Windows may not have ---------------- */

typedef BOOL (WINAPI *PEDS)(LPCSTR, DWORD, DEVMODEA *);
typedef LONG (WINAPI *PCDS)(DEVMODEA *, DWORD);
typedef BOOL (WINAPI *PRAMP)(HDC, LPVOID);
typedef int (WINAPI *PEXTESC)(HDC, int, int, LPCSTR, int, LPSTR);
typedef BOOL (WINAPI *PGVE)(OSVERSIONINFOA *);
static PEDS pEnumDS;
static PCDS pChangeDS;
/* a mode on trial. The taskbar of Windows 95/98 and 2000 keeps its old place when the change is a
   temporary one, so there it is a kept one, and the old mode is kept again after it */
#define CDS_TRY (is9x || (ntmaj == 5 && !ntmin) ? CDS_UPDATEREGISTRY : 0)
static PRAMP pSetRamp, pGetRamp;
static PEXTESC pExtEscape;
static PGVE pGetVersionEx;

static void load_imports(void)
{
    HMODULE u = GetModuleHandleA("USER32.DLL"), g = GetModuleHandleA("GDI32.DLL"), k = GetModuleHandleA("KERNEL32.DLL");
    OSVERSIONINFOA ov;
    DWORD v = GetVersion();
    pGetVersionEx = (PGVE)GetProcAddress(k, "GetVersionExA");
    ntmaj = (int)(v & 0xFF);
    ntmin = (int)((v >> 8) & 0xFF);
    ov.dwOSVersionInfoSize = sizeof(ov);
    is9x = pGetVersionEx && pGetVersionEx(&ov) && ov.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS;
    /* (NT 3.51 has the first two, but changes modes only with a restart) */
    if (ntmaj >= 4) {
        pEnumDS = (PEDS)GetProcAddress(u, "EnumDisplaySettingsA");
        pChangeDS = (PCDS)GetProcAddress(u, "ChangeDisplaySettingsA");
    }
    pSetRamp = (PRAMP)GetProcAddress(g, "SetDeviceGammaRamp");
    pGetRamp = (PRAMP)GetProcAddress(g, "GetDeviceGammaRamp");
    pExtEscape = (PEXTESC)GetProcAddress(g, "ExtEscape");
}

/* ---------------- settings: the device key (NT), [GPUWIN] of SYSTEM.INI (9x) ---------------- */

/* HARDWARE\DEVICEMAP\VIDEO names the device key of every video miniport: the
   first one of this package's service, else of any GPUWIN package's */
static void find_device(void)
{
    static const char *const svcs[] = { GW_SVC, "gwamd", "gwintel", "gwnv", "gwvirt", "gwother", "gpuwin" };
    HKEY k, dk;
    char name[64], val[300], vk[320], svc[64];
    DWORD i, nl, vl, type;
    int p;

    devkey[0] = 0;
    if (is9x || RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\VIDEO", 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    for (p = 0; p < (int)(sizeof(svcs) / sizeof(svcs[0])) && !devkey[0]; p++)
        for (i = 0; ; i++) {
            const char *m;
            nl = sizeof(name); vl = sizeof(val) - 1;
            if (RegEnumValueA(k, i, name, &nl, NULL, &type, (BYTE *)val, &vl) != ERROR_SUCCESS) break;
            val[vl] = 0;
            if (type != REG_SZ || !sipre(name, "\\Device\\Video") || !(m = sistr(val, "\\Machine\\"))) continue;
            m += 9;
            svc[0] = 0;
            if (sistr(m, "\\Services\\")) {
                scpy(svc, sistr(m, "\\Services\\") + 10, sizeof(svc));
                if (sistr(svc, "\\")) *(char *)sistr(svc, "\\") = 0;
            } else {
                /* 2000 and later: Control\Video\{..}\0000, whose Video subkey names the service */
                scpy(vk, m, sizeof(vk)); scat(vk, "\\Video", sizeof(vk));
                vl = sizeof(svc) - 1;
                if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, vk, 0, KEY_READ, &dk) != ERROR_SUCCESS) continue;
                if (RegQueryValueExA(dk, "Service", NULL, NULL, (BYTE *)svc, &vl) == ERROR_SUCCESS) svc[vl] = 0;
                RegCloseKey(dk);
            }
            if (lstrcmpiA(svc, svcs[p])) continue;
            scpy(devkey, m, sizeof(devkey));
            break;
        }
    RegCloseKey(k);
}

static int can_save(void) { return is9x ? have_info : devkey[0] != 0; }

/* name: the value without "Gpuwin." */
static int cfg_get(const char *name, int def)
{
    char b[64];
    HKEY k;
    DWORD v, l = sizeof(v), t;
    int r = def;
    if (is9x) return (int)GetPrivateProfileIntA("GPUWIN", name, def, "SYSTEM.INI");
    if (!devkey[0] || RegOpenKeyExA(HKEY_LOCAL_MACHINE, devkey, 0, KEY_READ, &k) != ERROR_SUCCESS) return def;
    scpy(b, "Gpuwin.", sizeof(b)); scat(b, name, sizeof(b));
    if (RegQueryValueExA(k, b, NULL, &t, (BYTE *)&v, &l) == ERROR_SUCCESS && t == REG_DWORD) r = (int)v;
    RegCloseKey(k);
    return r;
}

static int cfg_err;                     /* a setting could not be written */

static void cfg_set(const char *name, int v)
{
    char b[64];
    HKEY k;
    LONG r = 1;
    if (is9x) {
        wsprintfA(b, "%d", v);
        if (!WritePrivateProfileStringA("GPUWIN", name, b, "SYSTEM.INI")) cfg_err = 1;
        return;
    }
    if (devkey[0] && RegOpenKeyExA(HKEY_LOCAL_MACHINE, devkey, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        if (sipre(name, "DefaultSettings")) scpy(b, name, sizeof(b));
        else { scpy(b, "Gpuwin.", sizeof(b)); scat(b, name, sizeof(b)); }
        r = RegSetValueExA(k, b, 0, REG_DWORD, (BYTE *)&v, sizeof(v));
        RegCloseKey(k);
    }
    if (r) cfg_err = 1;
}

/* a table; n = 0: away with it */
static void cfg_bin(const char *name, const void *p, DWORD n)
{
    HKEY k;
    LONG r = 1;
    if (devkey[0] && RegOpenKeyExA(HKEY_LOCAL_MACHINE, devkey, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        if (n) r = RegSetValueExA(k, name, 0, REG_BINARY, p, n);
        else { RegDeleteValueA(k, name); r = 0; }
        RegCloseKey(k);
    }
    if (r) cfg_err = 1;
}

static int cfg_getbin(const char *name, void *p, DWORD n)
{
    HKEY k;
    DWORD l = n, t;
    int ok = 0;
    if (devkey[0] && RegOpenKeyExA(HKEY_LOCAL_MACHINE, devkey, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExA(k, name, NULL, &t, p, &l) == ERROR_SUCCESS && t == REG_BINARY && l == n;
        RegCloseKey(k);
    }
    return ok;
}

static void no_rights(HWND d)
{
    MessageBoxA(d, is9x ? "SYSTEM.INI could not be written." :
                "The settings could not be written (administrator rights are needed).", "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
}

/* ---------------- the driver ---------------- */

/* GPUWIN_GETINFO of the 16-bit driver */
#pragma pack(push, 1)
typedef struct {
    WORD size, version, mode, width, height, bpp, pitch, access, vbever, refresh, dpi, memkb;
    char oem[64];
} INFO16;
#pragma pack(pop)
static INFO16 i16;

/* Windows 9x: a question to the GPU driver (GWV_* through the display driver's Escape) */
static int ask_gpu(HDC dc, unsigned fn, unsigned cx, void *out, unsigned outlen, GWESCCALL *ret)
{
    static struct { GWESCCALL c; BYTE d[GWESC_MAX]; } i, o;
    memset(&i.c, 0, sizeof(i.c));
    memset(&o, 0, sizeof(o));
    i.c.ax = (WORD)fn; i.c.cx = (WORD)cx; i.c.outlen = (WORD)outlen;
    if (pExtEscape(dc, GPUWIN_GW, sizeof(i), (LPCSTR)&i, sizeof(o), (LPSTR)&o) <= 0 || o.c.ax) return 0;
    if (out) memcpy(out, o.d, outlen);
    if (ret) *ret = o.c;
    return 1;
}

static void query_driver(void)
{
    HDC dc = GetDC(NULL);
    DWORD q = is9x ? GPUWIN_GW : GWESC_GET_INFO;
    GWV_INFO_T v;
    GWESCCALL r;

    have_info = bios9x = 0;
    memset(&info, 0, sizeof(info));
    if (dc && pExtEscape && pExtEscape(dc, QUERYESCSUPPORT, sizeof(q), (LPCSTR)&q, 0, NULL) > 0) {
        if (!is9x)
            have_info = pExtEscape(dc, GWESC_GET_INFO, 0, NULL, sizeof(info), (LPSTR)&info) > 0 &&
                        info.version == GWNT_INFO_VERSION;
        else {
            memset(&i16, 0, sizeof(i16));
            pExtEscape(dc, GPUWIN_GETINFO, 0, NULL, sizeof(i16), (LPSTR)&i16);
            info.cur_pitch = i16.pitch;
            info.cur_hz_x100 = i16.refresh;
            if (ask_gpu(dc, GWV_INFO, 0, &v, sizeof(v), NULL)) {
                info.caps = v.caps;
                info.vendor = v.vendor; info.device = v.device;
                info.subvendor = v.subvendor; info.subdevice = v.subdevice;
                info.revision = v.revision; info.bus = v.bus; info.slot = v.slot; info.func = v.func;
                memcpy(info.name, v.name, sizeof(info.name));
                memcpy(info.driver, v.driver, sizeof(info.driver));
                info.fb_size = v.fb_size;
                info.cursor_w = v.cursor_w; info.cursor_h = v.cursor_h;
                info.edid_len = v.edid_len <= sizeof(info.edid) ? v.edid_len : 0;
                memcpy(info.edid, v.edid, sizeof(info.edid));
                info.vram_kb = v.vram_kb; info.irq_used = v.irq_used;
                if (ask_gpu(dc, GWV_MODES, 0, NULL, 0, &r)) info.nmodes = r.si;
                have_info = 1;
            } else if (i16.size) {
                /* the display driver runs on the video BIOS */
                memcpy(info.name, i16.oem, sizeof(info.name));
                scpy(info.driver, "video BIOS", sizeof(info.driver));
                info.fb_size = (DWORD)i16.memkb << 10;
                have_info = bios9x = 1;
            }
        }
    }
    info.name[sizeof(info.name) - 1] = 0;
    info.driver[sizeof(info.driver) - 1] = 0;
    if (dc) ReleaseDC(NULL, dc);
}

/* ---------------- the monitor (EDID) ---------------- */

static int nat_w, nat_h, nat_hz;
static char mon_name[16], mon_id[10];

/* texts of a BIOS or a monitor: spaces for bytes no font has, and no double ones */
static void clean_text(char *t)
{
    char *s = t, *o = t;
    int sp = 1;
    for (; *s; s++) {
        int c = (BYTE)*s;
        if (c < 33 || c > 126) c = ' ';
        if (c == ' ' && sp) continue;
        sp = c == ' ';
        *o++ = (char)c;
    }
    while (o > t && o[-1] == ' ') o--;
    *o = 0;
}

static void read_edid(void)
{
    const BYTE *e = info.edid, *t = e + 54;
    int i, j;
    DWORD clk, tot;
    nat_w = nat_h = nat_hz = 0;
    mon_name[0] = mon_id[0] = 0;
    if (info.edid_len < 128 || e[0] || e[1] != 0xFF) return;
    if (t[0] | t[1]) {
        nat_w = t[2] | ((t[4] & 0xF0) << 4);
        nat_h = t[5] | ((t[7] & 0xF0) << 4);
        clk = (DWORD)(t[0] | (t[1] << 8)) * 10000UL;
        tot = (DWORD)(nat_w + (t[3] | ((t[4] & 15) << 8))) * (DWORD)(nat_h + (t[6] | ((t[7] & 15) << 8)));
        if (tot) nat_hz = (int)((clk + tot / 2) / tot);
        if (t[17] & 0x80) { nat_h *= 2; }               /* interlaced: the lines of a frame */
    }
    for (i = 54; i <= 108; i += 18)
        if (!e[i] && !e[i + 1] && e[i + 3] == 0xFC) {
            for (j = 0; j < 13 && e[i + 5 + j] != 0x0A; j++) mon_name[j] = (char)e[i + 5 + j];
            mon_name[j] = 0;
        }
    clean_text(mon_name);
    wsprintfA(mon_id, "%c%c%c%04X", '@' + ((e[8] >> 2) & 31), '@' + (((e[8] & 3) << 3) | (e[9] >> 5)), '@' + (e[9] & 31),
              e[10] | (e[11] << 8));
}

/* ---------------- page Display ---------------- */

typedef struct { WORD w, h, bpp, hz; } MODE;
#define MAXMODES 8000
static MODE md[MAXMODES];
static int nmd;
static int cur_w, cur_h, cur_bpp, cur_hz;
static int sel_w, sel_h;
static char cur_line[90];

static const char *depth_name(int bpp)
{
    switch (bpp) {
    case 4: return "4 bit (16 colors)";
    case 8: return "8 bit (256 colors)";
    case 15: return "15 bit (32768 colors)";
    case 16: return "16 bit (65536 colors)";
    case 24: return "24 bit (16.7 million colors)";
    case 32: return "32 bit (16.7 million colors)";
    }
    return "?";
}

static void mode_add(int w, int h, int bpp, int hz)
{
    int i;
    if (nmd == MAXMODES || w < 320 || h < 200 || bpp < 4) return;
    /* drivers list a mode once for each timing: next to each other */
    for (i = nmd - 1; i >= 0 && i >= nmd - 8; i--)
        if (md[i].w == w && md[i].h == h && md[i].bpp == bpp && md[i].hz == hz) return;
    md[nmd].w = (WORD)w; md[nmd].h = (WORD)h; md[nmd].bpp = (WORD)bpp; md[nmd].hz = (WORD)hz;
    nmd++;
}

/* Windows 9x lists its modes without refresh rates: those are the GPU driver's */
static void load_modes9x(HDC dc)
{
    static GWV_MODE_T gm[4096], part[GWESC_MAX / sizeof(GWV_MODE_T)];
    unsigned n = 0, k;
    GWESCCALL r;
    DEVMODEA dm;
    DWORD i;
    while (ask_gpu(dc, GWV_MODES, n, part, sizeof(part), &r) && r.dx) {
        for (k = 0; k < r.dx && n < sizeof(gm) / sizeof(gm[0]); k++) gm[n++] = part[k];
        if (n >= r.si || n == sizeof(gm) / sizeof(gm[0])) break;
    }
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    for (i = 0; pEnumDS(NULL, i, &dm); i++) {
        int found = 0;
        for (k = 0; k < n; k++)
            if (gm[k].w == dm.dmPelsWidth && gm[k].h == dm.dmPelsHeight &&
                (gm[k].bpp == dm.dmBitsPerPel || (gm[k].bpp == 15 && dm.dmBitsPerPel == 16 && !found))) {
                mode_add(gm[k].w, gm[k].h, dm.dmBitsPerPel, gm[k].hz);
                if (gm[k].bpp == dm.dmBitsPerPel) found = 1;
            }
        if (!found) mode_add(dm.dmPelsWidth, dm.dmPelsHeight, dm.dmBitsPerPel, 0);
    }
}

/* NT 4.0 takes only some of the driver's modes into its list: this one from now on */
static void want_mode(int w, int h, int bpp, int hz)
{
    GWNT_MODE m;
    DEVMODEA dm;
    HDC dc;

    if (is9x || ntmaj != 4 || !pExtEscape) return;
    memset(&m, 0, sizeof(m));
    m.w = (WORD)w; m.h = (WORD)h; m.bpp = (WORD)bpp; m.hz = (WORD)(hz > 1 ? hz : 0);
    dc = GetDC(NULL);
    pExtEscape(dc, GWESC_WANT_MODE, sizeof(m), (LPCSTR)&m, 0, NULL);
    ReleaseDC(NULL, dc);
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (pEnumDS) pEnumDS(NULL, 0, &dm);         /* Windows asks the driver again */
}

static void load_modes(void)
{
    HDC dc = GetDC(NULL);
    static struct { DWORD n; GWNT_MODE m[MAXMODES]; } x;
    DEVMODEA dm;
    DWORD i;
    nmd = 0;
    if (is9x && pExtEscape && pEnumDS && have_info && !bios9x) load_modes9x(dc);
    else if (pEnumDS && !(ntmaj == 4 && have_info && pExtEscape)) {
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        for (i = 0; pEnumDS(NULL, i, &dm); i++)
            mode_add(dm.dmPelsWidth, dm.dmPelsHeight, dm.dmBitsPerPel, dm.dmDisplayFrequency > 1 ? dm.dmDisplayFrequency : 0);
    } else if (have_info && pExtEscape && pExtEscape(dc, GWESC_GET_MODES, 0, NULL, sizeof(x), (LPSTR)&x) > 0)
        for (i = 0; i < x.n && i < MAXMODES; i++) mode_add(x.m[i].w, x.m[i].h, x.m[i].bpp, x.m[i].hz);
    ReleaseDC(NULL, dc);
}

static void current_mode(HWND d)
{
    HDC dc = GetDC(NULL);
    char b[120];
    cur_w = GetDeviceCaps(dc, HORZRES);
    cur_h = GetDeviceCaps(dc, VERTRES);
    cur_bpp = GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES);
    cur_hz = !is9x && ntmaj >= 4 ? GetDeviceCaps(dc, 116 /* VREFRESH */) : 0;
    ReleaseDC(NULL, dc);
    if (have_info && info.cur_hz_x100) cur_hz = (int)((info.cur_hz_x100 + 50) / 100);
    if (cur_hz > 1) wsprintfA(cur_line, "%d x %d, %s, %d Hz", cur_w, cur_h, depth_name(cur_bpp), cur_hz);
    else wsprintfA(cur_line, "%d x %d, %s", cur_w, cur_h, depth_name(cur_bpp));
    wsprintfA(b, "Active: %s", cur_line);
    SetDlgItemTextA(d, IDC_CURRENT, b);
}

static int sel_data(HWND d, int id)
{
    LRESULT i = SendDlgItemMessageA(d, id, CB_GETCURSEL, 0, 0);
    return i < 0 ? 0 : (int)SendDlgItemMessageA(d, id, CB_GETITEMDATA, i, 0);
}

/* the rates of the resolution and depth chosen, the highest at the end; the
   wanted one, else the nearest below it, else the highest */
static void fill_refresh(HWND d, int want)
{
    WORD hz[256];
    char b[24];
    int bpp = sel_data(d, IDC_DEPTH), i, k, n = 0, pick = -1;
    for (i = 0; i < nmd; i++)
        if (md[i].w == sel_w && md[i].h == sel_h && md[i].bpp == bpp && n < 256) {
            for (k = n; k > 0 && hz[k - 1] >= md[i].hz; k--) ;
            if (k < n && hz[k] == md[i].hz) continue;
            { int j; for (j = n; j > k; j--) hz[j] = hz[j - 1]; }
            hz[k] = md[i].hz;
            n++;
        }
    SendDlgItemMessageA(d, IDC_REFRESH, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < n; i++) {
        LRESULT x;
        if (hz[i] > 1) wsprintfA(b, "%d Hz", hz[i]);
        else scpy(b, "Default", sizeof(b));
        x = SendDlgItemMessageA(d, IDC_REFRESH, CB_ADDSTRING, 0, (LPARAM)b);
        SendDlgItemMessageA(d, IDC_REFRESH, CB_SETITEMDATA, x, hz[i]);
        if (want > 1 && hz[i] <= want && want - hz[i] <= 15) pick = i;
    }
    SendDlgItemMessageA(d, IDC_REFRESH, CB_SETCURSEL, pick < 0 ? n - 1 : pick, 0);
}

static void fill_depth(HWND d, int want_bpp, int want_hz)
{
    static const int order[6] = { 4, 8, 15, 16, 24, 32 };
    int k, i, pick = -1, n = 0;
    SendDlgItemMessageA(d, IDC_DEPTH, CB_RESETCONTENT, 0, 0);
    for (k = 0; k < 6; k++)
        for (i = 0; i < nmd; i++)
            if (md[i].w == sel_w && md[i].h == sel_h && md[i].bpp == order[k]) {
                LRESULT x = SendDlgItemMessageA(d, IDC_DEPTH, CB_ADDSTRING, 0, (LPARAM)depth_name(order[k]));
                SendDlgItemMessageA(d, IDC_DEPTH, CB_SETITEMDATA, x, order[k]);
                if (order[k] == want_bpp) pick = n;
                n++;
                break;
            }
    SendDlgItemMessageA(d, IDC_DEPTH, CB_SETCURSEL, pick < 0 ? n - 1 : pick, 0);
    fill_refresh(d, want_hz);
}

/* the resolutions, sorted, each once */
static void fill_modes(HWND d, int w, int h, int bpp, int hz)
{
    static DWORD r[1000];
    char b[40];
    int i, k, n = 0, pick = 0;
    for (i = 0; i < nmd && n < 1000; i++) {
        DWORD v = (DWORD)md[i].w << 16 | md[i].h;
        for (k = n; k > 0 && r[k - 1] >= v; k--) ;
        if (k < n && r[k] == v) continue;
        { int j; for (j = n; j > k; j--) r[j] = r[j - 1]; }
        r[k] = v;
        n++;
    }
    SendDlgItemMessageA(d, IDC_MODES, WM_SETREDRAW, FALSE, 0);
    SendDlgItemMessageA(d, IDC_MODES, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < n; i++) {
        int rw = (int)(r[i] >> 16), rh = (int)(r[i] & 0xFFFF);
        wsprintfA(b, "%d x %d%s", rw, rh, rw == nat_w && rh == nat_h ? "  (native)" : "");
        SendDlgItemMessageA(d, IDC_MODES, LB_ADDSTRING, 0, (LPARAM)b);
        SendDlgItemMessageA(d, IDC_MODES, LB_SETITEMDATA, i, MAKELONG(rw, rh));
        if (rw == w && rh == h) pick = i;
    }
    SendDlgItemMessageA(d, IDC_MODES, LB_SETCURSEL, pick, 0);
    SendDlgItemMessageA(d, IDC_MODES, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(GetDlgItem(d, IDC_MODES), NULL, TRUE);
    if (n) { sel_w = (int)(r[pick] >> 16); sel_h = (int)(r[pick] & 0xFFFF); }
    fill_depth(d, bpp, hz);
}

/* everything the page shows, as one number */
static long disp_state(HWND d)
{
    return (long)SendDlgItemMessageA(d, IDC_MODES, LB_GETCURSEL, 0, 0) * 4096 +
           (long)SendDlgItemMessageA(d, IDC_DEPTH, CB_GETCURSEL, 0, 0) * 256 +
           (long)SendDlgItemMessageA(d, IDC_REFRESH, CB_GETCURSEL, 0, 0);
}
static long d_state0;
static int d_rates0;

/* 9x: the refresh rate of the mode that is set (0 default, 1 highest) */
static int refresh16(int hz)
{
    HDC dc = GetDC(NULL);
    WORD w = (WORD)hz;
    int r = 0;
    if (dc && pExtEscape) r = pExtEscape(dc, GPUWIN_REFRESH, sizeof(w), (LPCSTR)&w, 0, NULL);
    if (dc) ReleaseDC(NULL, dc);
    return r;
}

/* the question after a new mode: 15 seconds, then back */
static int keep_left;

static void keep_text(HWND d)
{
    char b[120];
    wsprintfA(b, "Is the picture all right? The old mode comes back in %d seconds.", keep_left);
    SetDlgItemTextA(d, IDC_KTEXT, b);
}

/* Enter presses the button that has the focus, not OK */
static INT_PTR def_button(HWND d)
{
    HWND f = GetFocus();
    int id = f && GetParent(f) == d ? GetDlgCtrlID(f) : 0;
    char c[16];
    if (!id || !GetClassNameA(f, c, sizeof(c)) || lstrcmpiA(c, "Button") ||
        (GetWindowLongA(f, GWL_STYLE) & 15) != BS_OWNERDRAW || (id >= UI_NAVID && id < UI_NAVID + NPAGES)) return FALSE;
    SetWindowLongPtrA(d, DWLP_MSGRESULT, MAKELONG(id, DC_HASDEFID));
    return TRUE;
}

static INT_PTR CALLBACK keep_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    RECT r, s;
    switch (msg) {
    case WM_INITDIALOG:
        keep_left = 15;
        keep_text(d);
        GetWindowRect(d, &r);
        SystemParametersInfoA(SPI_GETWORKAREA, 0, &s, 0);
        MoveWindow(d, (GetSystemMetrics(SM_CXSCREEN) - (r.right - r.left)) / 2,
                   (GetSystemMetrics(SM_CYSCREEN) - (r.bottom - r.top)) / 2, r.right - r.left, r.bottom - r.top, FALSE);
        SetTimer(d, 1, 1000, NULL);
        SetFocus(GetDlgItem(d, IDCANCEL));
        return FALSE;
    case WM_ERASEBKGND:
        GetClientRect(d, &r);
        ui_fill((HDC)wp, 0, 0, r.right, r.bottom, PB_WHITE);
        ui_grad((HDC)wp, 0, 0, r.right, UY(3), PB_BRIGHT, PB_MAIN, 1);
        return TRUE;
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)wp, PB_WHITE);
        SetTextColor((HDC)wp, ui_ink(PB_TEXT));
        return (INT_PTR)GetStockObject(WHITE_BRUSH);
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *di = (DRAWITEMSTRUCT *)lp;
        char b[40];
        GetWindowTextA(di->hwndItem, b, sizeof(b));
        ui_button(di->hDC, &di->rcItem, (int)di->CtlID, b, di->CtlID == IDOK, di->itemState & ODS_SELECTED,
                  di->itemState & ODS_FOCUS, 0);
        return TRUE;
    }
    case DM_GETDEFID:
        return def_button(d);
    case WM_TIMER:
        if (--keep_left <= 0) EndDialog(d, 0);
        else keep_text(d);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) EndDialog(d, LOWORD(wp) == IDOK);
        return TRUE;
    }
    return FALSE;
}

/* 0: not possible or taken back, 1: done, 2: with the next start of Windows */
static int apply_display(HWND d)
{
    int w = sel_w, h = sel_h, bpp = sel_data(d, IDC_DEPTH), hz = sel_data(d, IDC_REFRESH);
    int same = w == cur_w && h == cur_h && bpp == cur_bpp;
    DEVMODEA dm, old;
    LONG r = DISP_CHANGE_SUCCESSFUL;

    if (!w || !h || !bpp || (same && (hz <= 1 || hz == cur_hz))) return 1;
    if (!pChangeDS) {
        /* NT 3.x: what the display driver starts with */
        cfg_set("DefaultSettings.XResolution", w);
        cfg_set("DefaultSettings.YResolution", h);
        cfg_set("DefaultSettings.BitsPerPel", bpp);
        cfg_set("DefaultSettings.VRefresh", hz ? hz : 60);
        return 2;
    }
    memset(&old, 0, sizeof(old));
    old.dmSize = sizeof(old);
    if (!pEnumDS || !pEnumDS(NULL, (DWORD)-1 /* ENUM_CURRENT_SETTINGS */, &old)) {
        old.dmPelsWidth = cur_w; old.dmPelsHeight = cur_h; old.dmBitsPerPel = cur_bpp; old.dmDisplayFrequency = cur_hz;
    }
    old.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (!is9x && old.dmDisplayFrequency > 1 ? DM_DISPLAYFREQUENCY : 0);
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmSpecVersion = DM_SPECVERSION;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (!is9x && hz > 1 ? DM_DISPLAYFREQUENCY : 0);
    dm.dmPelsWidth = w; dm.dmPelsHeight = h; dm.dmBitsPerPel = bpp; dm.dmDisplayFrequency = is9x ? 0 : hz;
    want_mode(w, h, bpp, hz);
    if (!(is9x && same)) r = pChangeDS(&dm, CDS_TRY);         /* 9x: a new rate alone is the driver's affair */
    if (r == DISP_CHANGE_RESTART) {
        pChangeDS(&dm, CDS_UPDATEREGISTRY);
        return 2;
    }
    if (r != DISP_CHANGE_SUCCESSFUL) {
        char b[80];
        wsprintfA(b, "Windows did not set this mode (error %ld).", r);
        MessageBoxA(d, b, "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
        return 0;
    }
    if (is9x && hz) refresh16(hz);
    if (DialogBoxParamA(hinst, MAKEINTRESOURCEA(IDD_KEEP), d, keep_proc, 0) == 1) {
        if (!(is9x && same)) pChangeDS(&dm, CDS_UPDATEREGISTRY);
        if (is9x) {
            cfg_set("Refresh", hz);
            refresh16(hz);
        }
        return 1;
    }
    if (!(is9x && same)) pChangeDS(&old, CDS_TRY);
    if (is9x && cur_hz) refresh16(cur_hz);
    return 0;
}

#include "GWPMON.H"

/* the display driver reads its settings when it is enabled: through another
   colour depth (or rate) of this size and back. 0: not possible */
static int reenable(int turn)
{
    DEVMODEA dm, t;
    DWORD i;
    int found = 0, w = cur_w, h = cur_h;
    if (!pChangeDS || !pEnumDS || is9x) return 0;
    if (turn) { w = cur_h; h = cur_w; }
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmSpecVersion = DM_SPECVERSION;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (cur_hz > 1 ? DM_DISPLAYFREQUENCY : 0);
    dm.dmPelsWidth = w; dm.dmPelsHeight = h; dm.dmBitsPerPel = cur_bpp; dm.dmDisplayFrequency = cur_hz > 1 ? cur_hz : 0;
    if (!turn) {
        memset(&t, 0, sizeof(t));
        t.dmSize = sizeof(t);
        for (i = 0; !found && pEnumDS(NULL, i, &t); i++)
            found = (int)t.dmPelsWidth == w && (int)t.dmPelsHeight == h && (int)t.dmBitsPerPel != cur_bpp && t.dmBitsPerPel >= 8;
        for (i = 0; !found && pEnumDS(NULL, i, &t); i++)
            found = (int)t.dmPelsWidth == w && (int)t.dmPelsHeight == h && (int)t.dmBitsPerPel == cur_bpp &&
                    (int)t.dmDisplayFrequency != cur_hz;
        if (found) {
            t.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
            pChangeDS(&t, 0);
        }
    }
    return pChangeDS(&dm, CDS_UPDATEREGISTRY | 0x40000000 /* CDS_RESET */) == DISP_CHANGE_SUCCESSFUL;
}

/* ---------------- page Color ---------------- */

/* natural logarithm and exponential: enough for colour tables */
static double f_ln(double x)
{
    double y, y2, t, sum = 0;
    int k = 0, i;
    if (x <= 0) return -700;
    while (x > 1.5) { x /= 2; k++; }
    while (x < 0.75) { x *= 2; k--; }
    y = (x - 1) / (x + 1); y2 = y * y; t = y;
    for (i = 1; i < 60; i += 2) { sum += t / i; t *= y2; }
    return 2 * sum + k * 0.6931471805599453;
}

static double f_exp(double y)
{
    double t = 1, sum = 1;
    int n = 0, i;
    if (y < -700) return 0;
    while (y < -0.5) { y += 0.6931471805599453; n++; }
    while (y > 0.5) { y -= 0.6931471805599453; n--; }
    for (i = 1; i < 30; i++) { t *= y / i; sum += t; }
    for (; n > 0; n--) sum /= 2;
    for (; n < 0; n++) sum *= 2;
    return sum;
}

typedef struct { int g, b, c; } COL;    /* gamma (1/100), brightness (-100 .. 100), contrast (percent) */
static COL f_all = { 100, 0, 100 }, f_ch[3] = { { 100, 0, 100 }, { 100, 0, 100 }, { 100, 0, 100 } };
static COL f0_all, f0_ch[3];
static int f_chan;                      /* 0 all, 1 .. 3 red, green, blue */
static BYTE f_lut[3][256];
static WORD ramp0[3][256];              /* the ramp when the program started */
static int have_ramp0;

static void make_lut(BYTE *lut, int gamma, int bright, int contr)
{
    int i;
    for (i = 0; i < 256; i++) {
        double x = i / 255.0, y;
        y = i ? f_exp(f_ln(x) * 100.0 / gamma) : 0;
        y = (y - 0.5) * contr / 100.0 + 0.5 + bright / 200.0;
        if (y < 0) y = 0;
        if (y > 1) y = 1;
        lut[i] = (BYTE)(int)(y * 255 + 0.5);
    }
}

static void make_luts(void)
{
    int c;
    for (c = 0; c < 3; c++)
        make_lut(f_lut[c], f_all.g * f_ch[c].g / 100, f_all.b + f_ch[c].b, f_all.c * f_ch[c].c / 100);
}

/* on the screen at once; 0: not possible here */
static int color_live(void)
{
    HDC dc = GetDC(NULL);
    int c, i, r = 0;
    if (dc && is9x && pExtEscape && have_info) {
        WORD w[3];
        w[0] = (WORD)f_all.g; w[1] = (WORD)(f_all.b + 1000); w[2] = (WORD)f_all.c;
        r = pExtEscape(dc, GPUWIN_COLOR, sizeof(w), (LPCSTR)w, 0, NULL) == 1;
    } else if (dc && !is9x && pSetRamp && devkey[0]) {
        WORD t[3][256];
        for (c = 0; c < 3; c++) for (i = 0; i < 256; i++) t[c][i] = (WORD)(f_lut[c][i] * 257);
        r = pSetRamp(dc, t);
    }
    if (dc) ReleaseDC(NULL, dc);
    return r;
}

static int f_preview(int i) { return f_lut[f_chan ? f_chan - 1 : 1][i & 255]; }

static void f_values(HWND d, int live)
{
    COL *v = f_chan ? &f_ch[f_chan - 1] : &f_all;
    char b[16];
    wsprintfA(b, "%d.%02d", v->g / 100, v->g % 100);
    SetDlgItemTextA(d, IDC_FGAMMAV, b);
    wsprintfA(b, "%d", v->b);
    SetDlgItemTextA(d, IDC_FBRIGHTV, b);
    wsprintfA(b, "%d%%", v->c);
    SetDlgItemTextA(d, IDC_FCONTRV, b);
    make_luts();
    InvalidateRect(GetDlgItem(d, IDC_FPREVIEW), NULL, FALSE);
    InvalidateRect(GetDlgItem(d, IDC_FRAMPS), NULL, FALSE);
    if (live) color_live();
}

static void f_bar(HWND d, int id, int lo, int hi, int v)
{
    SetScrollRange(GetDlgItem(d, id), SB_CTL, lo, hi, FALSE);
    SetScrollPos(GetDlgItem(d, id), SB_CTL, v, TRUE);
}

static void f_show(HWND d, int live)
{
    COL *v = f_chan ? &f_ch[f_chan - 1] : &f_all;
    f_bar(d, IDC_FGAMMA, 30, 300, v->g);
    f_bar(d, IDC_FBRIGHT, -100, 100, v->b);
    f_bar(d, IDC_FCONTR, 20, 300, v->c);
    f_values(d, live);
}

static void c_combo(HWND d, int id, const char *const *n, int k, int sel)
{
    int i;
    SendDlgItemMessageA(d, id, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < k; i++) SendDlgItemMessageA(d, id, CB_ADDSTRING, 0, (LPARAM)n[i]);
    SendDlgItemMessageA(d, id, CB_SETCURSEL, sel, 0);
}

static int in(int v, int lo, int hi, int def) { return v >= lo && v <= hi ? v : def; }

static void f_init(HWND d)
{
    static const char *const ch[4] = { "All", "Red", "Green", "Blue" };
    int c;
    HDC dc;
    f_all.g = in(cfg_get("Gamma", 100), 30, 300, 100);
    f_all.b = is9x ? in(cfg_get("Brightness", 0), -100, 100, 0) : in(cfg_get("Brightness", 1000), 900, 1100, 1000) - 1000;
    f_all.c = in(cfg_get("Contrast", 100), 20, 300, 100);
    if (cfg_getbin("Gpuwin.Channels", f_ch, sizeof(f_ch)))
        for (c = 0; c < 3; c++) {
            f_ch[c].g = in(f_ch[c].g, 30, 300, 100); f_ch[c].b = in(f_ch[c].b, -100, 100, 0);
            f_ch[c].c = in(f_ch[c].c, 20, 300, 100);
        }
    f0_all = f_all;
    for (c = 0; c < 3; c++) f0_ch[c] = f_ch[c];
    dc = GetDC(NULL);
    if (dc && !is9x && pGetRamp) have_ramp0 = pGetRamp(dc, ramp0);
    if (dc) ReleaseDC(NULL, dc);
    c_combo(d, IDC_FCHAN, ch, is9x ? 1 : 4, 0);
    f_show(d, 0);
    SetDlgItemTextA(d, IDC_FNOTE, !can_save() ? "GPUWIN is not the active display driver." : ntmaj >= 4 ?
                    "The screen shows every change at once; OK or Apply keeps it for the next start of Windows." :
                    "Windows NT 3.x: the settings take effect after a restart.");
}

static int f_changed(void)
{
    int c, r = f_all.g != f0_all.g || f_all.b != f0_all.b || f_all.c != f0_all.c;
    for (c = 0; c < 3; c++) r |= f_ch[c].g != f0_ch[c].g || f_ch[c].b != f0_ch[c].b || f_ch[c].c != f0_ch[c].c;
    return r;
}

/* back to what was there: Cancel */
static void f_undo(void)
{
    HDC dc;
    int c;
    if (!f_changed()) return;
    f_all = f0_all;
    for (c = 0; c < 3; c++) f_ch[c] = f0_ch[c];
    make_luts();
    if (is9x || !have_ramp0) { color_live(); return; }
    dc = GetDC(NULL);
    if (dc) { pSetRamp(dc, ramp0); ReleaseDC(NULL, dc); }
}

/* 1: done, 2: with the next start of Windows */
static int f_apply(void)
{
    BYTE id[256];
    int c, i, ident = 1, plain = 1, live;
    cfg_set("Gamma", f_all.g);
    cfg_set("Brightness", is9x ? f_all.b : f_all.b + 1000);
    cfg_set("Contrast", f_all.c);
    make_luts();
    if (!is9x) {
        for (i = 0; i < 256; i++) id[i] = (BYTE)i;
        for (c = 0; c < 3; c++) {
            for (i = 0; i < 256; i++) if (f_lut[c][i] != id[i]) ident = 0;
            if (f_ch[c].g != 100 || f_ch[c].b || f_ch[c].c != 100) plain = 0;
        }
        /* the tables the driver starts with */
        cfg_bin("Gpuwin.Lut", f_lut, ident ? 0 : sizeof(f_lut));
        cfg_bin("Gpuwin.Channels", f_ch, plain ? 0 : sizeof(f_ch));
    }
    live = color_live();
    f0_all = f_all;
    for (c = 0; c < 3; c++) f0_ch[c] = f_ch[c];
    if (live) {
        HDC dc = GetDC(NULL);
        if (dc && !is9x && pGetRamp) have_ramp0 = pGetRamp(dc, ramp0);
        if (dc) ReleaseDC(NULL, dc);
        return 1;
    }
    return reenable(0) ? 1 : 2;
}

static void f_scroll(HWND d, HWND bar, int code, int pos)
{
    COL *f = f_chan ? &f_ch[f_chan - 1] : &f_all;
    int id = GetDlgCtrlID(bar), *v, lo, hi, step, page;
    if (id == IDC_FGAMMA) { v = &f->g; lo = 30; hi = 300; step = 5; page = 25; }
    else if (id == IDC_FBRIGHT) { v = &f->b; lo = -100; hi = 100; step = 1; page = 10; }
    else if (id == IDC_FCONTR) { v = &f->c; lo = 20; hi = 300; step = 5; page = 25; }
    else return;
    switch (code) {
    case SB_LINELEFT: *v -= step; break;
    case SB_LINERIGHT: *v += step; break;
    case SB_PAGELEFT: *v -= page; break;
    case SB_PAGERIGHT: *v += page; break;
    case SB_THUMBTRACK: case SB_THUMBPOSITION: *v = pos; break;
    case SB_LEFT: *v = lo; break;
    case SB_RIGHT: *v = hi; break;
    default: return;
    }
    if (*v < lo) *v = lo;
    if (*v > hi) *v = hi;
    SetScrollPos(bar, SB_CTL, *v, TRUE);
    f_values(d, 1);
}

/* ---------------- pages Screen and Driver ---------------- */

static int s_rot, s_scale, s_shadow, s0_rot, s0_scale, s0_shadow;
static int v_accel, v_cur, v_irq, v_poll, v_debug, v0_accel, v0_cur, v0_irq, v0_poll, v0_debug;
static const int poll_us[4] = { 1000, 500, 250, 2000 };

static void s_init(HWND d)
{
    static const char *const rot[4] = { "Normal", "90 degrees clockwise", "180 degrees (upside down)",
                                        "90 degrees counter-clockwise" };
    static const char *const scale[3] = { "Set as they are", "Scaled to the native mode (aspect kept)",
                                          "Scaled to the native mode (full screen)" };
    static const char *const shadow[3] = { "Automatic", "On", "Off" };
    int v = cfg_get("Rotate", 0);
    s_rot = v == 90 || v == 180 || v == 270 ? v / 90 : 0;
    s_scale = in(cfg_get("Scale", 0), 0, 2, 0);
    s_shadow = is9x ? (cfg_get("ShadowBuffer", 1) ? 0 : 2) : in(cfg_get("Shadow", 0), 0, 2, 0);
    s0_rot = s_rot; s0_scale = s_scale; s0_shadow = s_shadow;
    c_combo(d, IDC_SROT, rot, 4, s_rot);
    c_combo(d, IDC_SSCALE, scale, 3, s_scale);
    c_combo(d, IDC_SSHADOW, shadow, 3, s_shadow);
    SetDlgItemTextA(d, IDC_SNOTE, !can_save() ? "GPUWIN is not the active display driver." : !is9x && ntmaj >= 4 ?
                    "Apply switches the display to them." : "The settings take effect after a restart of Windows.");
}

static void v_init(HWND d)
{
    static const char *const irq[4] = { "Automatic: MSI-X, MSI, INTx, polling", "MSI, INTx, polling", "INTx, polling", "Polling only" };
    static const char *const poll[4] = { "Poll 1000 times a second", "Poll 2000 times a second", "Poll 4000 times a second",
                                         "Poll 500 times a second" };
    static const char *const used[5] = { "The GPU's interrupt is not in use.", "The GPU is polled: it has no interrupt Windows can use.",
                                         "The GPU's interrupt arrives as INTx.", "The GPU's interrupt arrives as MSI.",
                                         "The GPU's interrupt arrives as MSI-X." };
    char b[300];
    int us = cfg_get("PollUs", 1000);
    v_accel = cfg_get("Accel", 1) != 0;
    v_cur = cfg_get("HwCursor", 1) != 0;
    v_irq = 4 - in(cfg_get("IrqRoute", 4), 1, 4, 4);
    v_poll = us <= 300 ? 2 : us <= 700 ? 1 : us <= 1500 ? 0 : 3;
    v_debug = cfg_get("Debug", 0) != 0;
    v0_accel = v_accel; v0_cur = v_cur; v0_irq = v_irq; v0_poll = v_poll; v0_debug = v_debug;
    CheckDlgButton(d, IDC_DACCEL, v_accel);
    CheckDlgButton(d, IDC_DCURSOR, v_cur);
    CheckDlgButton(d, IDC_DDEBUG, v_debug);
    c_combo(d, IDC_DIRQ, irq, 4, v_irq);
    c_combo(d, IDC_DPOLL, poll, 4, v_poll);
    b[0] = 0;
    if (!can_save()) scpy(b, "GPUWIN is not the active display driver.", sizeof(b));
    else if (is9x) scpy(b, "The settings take effect after a restart of Windows. On Windows 9x the driver polls the GPU.", sizeof(b));
    else if (have_info) {
        scpy(b, used[info.irq_used < 5 ? info.irq_used : 0], sizeof(b));
        scat(b, ntmaj >= 4 ? " Drawing and pointer change at once with Apply, interrupts and the log with the next start of Windows."
                           : " The settings take effect after a restart of Windows.", sizeof(b));
    }
    SetDlgItemTextA(d, IDC_DNOTE, b);
}

static int sv_changed(void)
{
    return s_rot != s0_rot || s_scale != s0_scale || s_shadow != s0_shadow || v_accel != v0_accel || v_cur != v0_cur ||
           v_irq != v0_irq || v_poll != v0_poll || v_debug != v0_debug;
}

/* both pages; 1: done, 2: with the next start of Windows */
static int sv_apply(void)
{
    int turn = (s_rot & 1) != (s0_rot & 1), again = 0, live;
    live = s_rot != s0_rot || s_scale != s0_scale || s_shadow != s0_shadow || v_accel != v0_accel || v_cur != v0_cur;
    if (v_irq != v0_irq || v_poll != v0_poll || v_debug != v0_debug || is9x) again = 1;
    if (s_rot != s0_rot) cfg_set("Rotate", s_rot * 90);
    if (s_scale != s0_scale) cfg_set("Scale", s_scale);
    if (s_shadow != s0_shadow) { if (is9x) cfg_set("ShadowBuffer", s_shadow != 2); else cfg_set("Shadow", s_shadow); }
    if (v_accel != v0_accel) cfg_set("Accel", v_accel);
    if (v_cur != v0_cur) cfg_set("HwCursor", v_cur);
    if (v_irq != v0_irq) cfg_set("IrqRoute", 4 - v_irq);
    if (v_poll != v0_poll) cfg_set("PollUs", poll_us[v_poll]);
    if (v_debug != v0_debug) cfg_set("Debug", v_debug);
    if (turn && !is9x && ntmaj == 3) {
        /* the desktop's size Windows asks for at the next start */
        cfg_set("DefaultSettings.XResolution", cur_h);
        cfg_set("DefaultSettings.YResolution", cur_w);
    }
    if (live && !reenable(turn)) again = 1;
    s0_rot = s_rot; s0_scale = s_scale; s0_shadow = s_shadow;
    v0_accel = v_accel; v0_cur = v_cur; v0_irq = v_irq; v0_poll = v_poll; v0_debug = v_debug;
    return again ? 2 : 1;
}

/* ---------------- page Mouse ----------------
   Windows' own settings; how the pointer looks stays Windows' affair */
static const int ms_th1[5] = { 0, 10, 6, 4, 2 }, ms_th2[5] = { 0, 0, 10, 6, 4 }, ms_acc[5] = { 0, 1, 1, 2, 2 };
static const char *const ms_names[5] = { "Slowest", "Slow", "Normal", "Fast", "Fastest" };
static const int md_ms[3] = { 900, 500, 300 };
static const char *const md_names[3] = { "Slow", "Normal", "Fast" };
static int m_state0;

static void m_list(HWND d, int id, const char *const *n, int k, int sel)
{
    int i;
    SendDlgItemMessageA(d, id, LB_RESETCONTENT, 0, 0);
    for (i = 0; i < k; i++) SendDlgItemMessageA(d, id, LB_ADDSTRING, 0, (LPARAM)n[i]);
    SendDlgItemMessageA(d, id, LB_SETCURSEL, sel, 0);
}

static void m_init(HWND d)
{
    int v[3], i, best = 2, bd = 32767, dbl = (int)GetDoubleClickTime();
    if (!SystemParametersInfoA(SPI_GETMOUSE, 0, v, 0)) { v[0] = 6; v[1] = 10; v[2] = 1; }
    for (i = 0; i < 5; i++) {
        int x = (v[2] - ms_acc[i]) * 8;
        if (x < 0) x = -x;
        x += v[0] > ms_th1[i] ? v[0] - ms_th1[i] : ms_th1[i] - v[0];
        if (x < bd) { bd = x; best = i; }
    }
    m_list(d, IDC_MSPEED, ms_names, 5, best);
    m_list(d, IDC_MDBL, md_names, 3, dbl >= 700 ? 0 : dbl >= 400 ? 1 : 2);
    CheckDlgButton(d, IDC_MSWAP, GetSystemMetrics(SM_SWAPBUTTON) ? BST_CHECKED : BST_UNCHECKED);
    {
        char b[160];
        scpy(b, ntmaj >= 4 ? "How the pointer looks is a setting of Windows (Pointers)." : "Windows NT 3.x has one pointer.", sizeof(b));
        if (have_info && (info.caps & GWV_CAP_CURSOR)) scat(b, " The GPU shows it (hardware pointer).", sizeof(b));
        SetDlgItemTextA(d, IDC_MNOTE, b);
    }
    if (ntmaj < 4) EnableWindow(GetDlgItem(d, IDC_MPANEL), FALSE);
}

static int m_state(HWND d)
{
    return (int)SendDlgItemMessageA(d, IDC_MSPEED, LB_GETCURSEL, 0, 0) |
           (int)SendDlgItemMessageA(d, IDC_MDBL, LB_GETCURSEL, 0, 0) << 4 |
           (IsDlgButtonChecked(d, IDC_MSWAP) == BST_CHECKED ? 256 : 0);
}

static void m_save(HWND d)
{
    int sp = in((int)SendDlgItemMessageA(d, IDC_MSPEED, LB_GETCURSEL, 0, 0), 0, 4, 2);
    int db = in((int)SendDlgItemMessageA(d, IDC_MDBL, LB_GETCURSEL, 0, 0), 0, 2, 1);
    int v[3];
    v[0] = ms_th1[sp]; v[1] = ms_th2[sp]; v[2] = ms_acc[sp];
    SystemParametersInfoA(SPI_SETMOUSE, 0, v, SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE);
    SystemParametersInfoA(SPI_SETDOUBLECLICKTIME, (UINT)md_ms[db], NULL, SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE);
    SystemParametersInfoA(SPI_SETMOUSEBUTTONSWAP, IsDlgButtonChecked(d, IDC_MSWAP) == BST_CHECKED, NULL,
                          SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE);
}

/* ---------------- page 3D graphics ----------------
   [GPUWIN] OpenGL of SYSTEM.INI, read by the package's OpenGL driver when a
   program starts OpenGL: 1 automatic (the GPU where it can, else the
   processor), 2 the GPU, 3 the processor. On Windows 9x also 0, Microsoft's
   OpenGL: read by the display driver when Windows starts */
static const int g_gl_vals[4] = { 1, 2, 3, 0 };
static int g_gl, g_have;

static int g_find(const char *name, char *path)
{
    scpy(path, exedir, MAX_PATH);
    scat(path, name, MAX_PATH);
    if (GetFileAttributesA(path) != 0xFFFFFFFF) return 1;
    GetSystemDirectoryA(path, MAX_PATH);
    scat(path, "\\", MAX_PATH);
    scat(path, name, MAX_PATH);
    return GetFileAttributesA(path) != 0xFFFFFFFF;
}

static void g_init(HWND d)
{
    static const char *const gl[4] = { "Automatic", "Graphics chip", "Processor (OpenGL 4.6, needs SSE2)",
                                       "Microsoft's OpenGL 1.1" };
    int i, v = (int)GetPrivateProfileIntA("GPUWIN", "OpenGL", 1, "SYSTEM.INI");
    char path[MAX_PATH];
    g_have = g_find(GW_SVC "GL.DLL", path);
    for (g_gl = i = 0; i < (is9x ? 4 : 3); i++) if (g_gl_vals[i] == v) g_gl = i;
    c_combo(d, IDC_GGL, gl, is9x ? 4 : 3, g_gl);
    if (!g_have) EnableWindow(GetDlgItem(d, IDC_GGL), FALSE);
    EnableWindow(GetDlgItem(d, IDC_GDXDIAG), g_find("DXDIAG.EXE", path));
    EnableWindow(GetDlgItem(d, IDC_GTEST), g_find("GW3D.EXE", path));
    SetDlgItemTextA(d, IDC_GTEXT, "Query lists the OpenGL, Vulkan and Direct3D drivers programs get.");
}

static void g_run(HWND d, const char *name)
{
    char path[MAX_PATH];
    if (!g_find(name, path) || WinExec(path, SW_SHOWNORMAL) < 32)
        MessageBoxA(d, "The program could not be started.", "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
}

static void g_save(HWND d)
{
    char b[8];
    int gl = (int)SendDlgItemMessageA(d, IDC_GGL, CB_GETCURSEL, 0, 0);
    if (gl < 0 || gl == g_gl) return;
    wsprintfA(b, "%d", g_gl_vals[gl]);
    if (WritePrivateProfileStringA("GPUWIN", "OpenGL", b, "SYSTEM.INI")) g_gl = gl;
    else no_rights(d);
}

/* ---------------- page Information ---------------- */

#define INFO_MAX 13
static const char *info_name[INFO_MAX];
static char info_val[INFO_MAX][120];
static int ninfo;

static void info_add(const char *name, const char *val)
{
    if (ninfo >= INFO_MAX) return;
    scpy(info_val[ninfo], val, sizeof(info_val[0]));
    info_name[ninfo++] = name;
}

static void size_text(char *b, DWORD kb)
{
    if (kb >= 1024 * 1024 && !(kb % (1024 * 1024))) wsprintfA(b, "%lu GB", kb >> 20);
    else if (kb >= 1024) wsprintfA(b, "%lu MB", kb >> 10);
    else wsprintfA(b, "%lu KB", kb);
}

static void build_info(void)
{
    static const char *const irq[5] = { "none", "polled", "INTx", "MSI", "MSI-X" };
    char b[260], c[40];
    ninfo = 0;
    if (have_info) {
        clean_text(info.name);
        info_add("Adapter", info.name[0] ? info.name : "(no name)");
        scpy(ui_sub, info.name[0] ? info.name : theme_package[GW_PANEL_VENDOR], sizeof(ui_sub));
        if (bios9x) {
            wsprintfA(b, "GPUWIN on the video BIOS (VBE %d.%d)", i16.vbever >> 8, i16.vbever & 255);
            info_add("Driver", b);
        } else {
            wsprintfA(b, "%04X:%04X (%04X:%04X), revision %02X, bus %d, device %d, function %d", info.vendor, info.device,
                      info.subvendor, info.subdevice, info.revision, info.bus, info.slot, info.func);
            info_add("PCI", b);
            wsprintfA(b, "%s of Linux", info.driver);
            info_add("Driver", b);
        }
        if (info.vram_kb) size_text(b, info.vram_kb);
        else if (info.vendor == 0x8086) scpy(b, "shared with Windows", sizeof(b));
        else size_text(b, info.fb_size >> 10);
        info_add("Video memory", b);
        if (!bios9x) {
            b[0] = 0;
            if (info.caps & GWV_CAP_FILL) scat(b, "fills, ", sizeof(b));
            if (info.caps & GWV_CAP_COPY) scat(b, "copies, ", sizeof(b));
            if (info.caps & GWV_CAP_MONO) scat(b, "text, ", sizeof(b));
            if (info.caps & GWV_CAP_CURSOR) {
                wsprintfA(c, "pointer (%d x %d), ", info.cursor_w, info.cursor_h);
                scat(b, c, sizeof(b));
            }
            if (info.caps & GWV_CAP_GAMMA) scat(b, "color ramp, ", sizeof(b));
            if (b[0]) b[slen(b) - 2] = 0; else scpy(b, "nothing: the processor draws", sizeof(b));
            info_add("GPU draws", b);
            info_add("Interrupt", irq[info.irq_used < 5 ? info.irq_used : 0]);
        }
        if (info.nmodes) {
            wsprintfA(b, "%lu", (DWORD)info.nmodes);
            info_add("Modes", b);
        }
        if (mon_id[0]) {
            wsprintfA(b, "%s (%s), %s", mon_name[0] ? mon_name : "unnamed", mon_id, (info.edid[20] & 0x80) ? "digital" : "analog");
            info_add("Monitor", b);
            if (nat_w) {
                wsprintfA(b, nat_hz ? "%d x %d at %d Hz" : "%d x %d", nat_w, nat_h, nat_hz);
                info_add("Native mode", b);
            }
        } else
            info_add("Monitor", "no EDID");
    } else {
        scpy(ui_sub, theme_package[GW_PANEL_VENDOR], sizeof(ui_sub));
        info_add("Driver", devkey[0] ? "installed; it answers after a restart of Windows" : "GPUWIN is not the active display driver");
    }
    info_add("Active mode", cur_line);
    gw_winver(b);
    info_add("Windows", b);
    wsprintfA(b, "%s %s", theme_package[GW_PANEL_VENDOR], GW_VERSION);
    info_add("Package", b);
}

static void paint_info(HDC dc)
{
    int i, y = UY(51), h = UY(11);
    for (i = 0; i < ninfo; i++, y += h) {
        if (!(i & 1)) ui_fill(dc, UX(UI_PX), y - UY(1), UX(UI_PAGEW), h, PB_PALE);
        ui_text(dc, UX(UI_PX + 3), y, info_name[i], PB_GREY);
        ui_textfit(dc, UX(UI_PX + 58), y, UX(UI_PAGEW - 60), info_val[i], PB_TEXT);
    }
}

static HANDLE rep;
static void r_add(const char *fmt, ...)
{
    char b[1100];
    va_list ap;
    DWORD n;
    va_start(ap, fmt);
    wvsprintfA(b, fmt, ap);
    va_end(ap);
    WriteFile(rep, b, (DWORD)slen(b), &n, NULL);
}

static void save_report(HWND d)
{
    char path[MAX_PATH], b[MAX_PATH + 40];
    int i, k;
    DWORD n;
    scpy(path, exedir, sizeof(path));
    scat(path, "GWREPORT.TXT", sizeof(path));
    rep = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (rep == INVALID_HANDLE_VALUE) {
        GetWindowsDirectoryA(path, sizeof(path));
        scat(path, "\\GWREPORT.TXT", sizeof(path));
        rep = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (rep == INVALID_HANDLE_VALUE) {
        MessageBoxA(d, "The report could not be written.", "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
        return;
    }
    r_add("GPUWIN report\r\n\r\n");
    for (i = 0; i < ninfo; i++) r_add("%s: %s\r\n", info_name[i], info_val[i]);
    if (t_fps[0]) r_add("Moving bar: %s\r\n", t_fps);
    if (t_mps[0]) r_add("Mouse: %s\r\n", t_mps);
    if (have_info) {
        r_add("Capabilities: %08lX, frame buffer %lu KB, pitch %lu, %lu.%02lu Hz, pixel clock %lu kHz\r\n", (DWORD)info.caps,
              (DWORD)info.fb_size >> 10, (DWORD)info.cur_pitch, (DWORD)info.cur_hz_x100 / 100, (DWORD)info.cur_hz_x100 % 100,
              (DWORD)info.cur_pixclock_khz);
        r_add("Settings: gamma %d, brightness %d, contrast %d, rotate %d, scale %d, shadow %d, GPU drawing %d, pointer %d, "
              "interrupts %d, polling %d us\r\n", f0_all.g, f0_all.b, f0_all.c, s0_rot * 90, s0_scale, s0_shadow, v0_accel,
              v0_cur, 4 - v0_irq, poll_us[v0_poll]);
        if (devkey[0]) r_add("Key: %s\r\n", devkey);
        r_add("\r\nEDID:");
        for (i = 0; i < (int)info.edid_len && i < (int)sizeof(info.edid); i++) r_add("%s%02X", i % 16 ? " " : "\r\n  ", info.edid[i]);
        r_add("\r\n");
    }
    r_add("\r\nModes:\r\n");
    for (i = 0; i < nmd; i = k) {
        r_add("  %u x %u, %u bit:", md[i].w, md[i].h, md[i].bpp);
        for (k = i; k < nmd && md[k].w == md[i].w && md[k].h == md[i].h && md[k].bpp == md[i].bpp; k++)
            if (md[k].hz > 1) r_add(" %u", md[k].hz);
        r_add("%s\r\n", md[i].hz > 1 ? " Hz" : "");
    }
    if (tx_len) { r_add("\r\n"); WriteFile(rep, tx, (DWORD)tx_len, &n, NULL); }
    CloseHandle(rep);
    wsprintfA(b, "The report is in %s.", path);
    MessageBoxA(d, b, "GPUWIN", MB_OK | MB_ICONINFORMATION);
}

/* ---------------- pages Tests and About ---------------- */

static void paint_tests(HDC dc)
{
    static const char *const t[5] = { "Every color bar pure, the grey steps even.",
        "From black to full red, green, blue and white.",
        "Circles round, lines of one pixel sharp.",
        "The bar should glide; its rate is shown.",
        "Move the mouse in circles." };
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
        "OpenGL and Vulkan: the Mesa project (MIT licence). GPU firmware: linux-firmware, see FIRMWARE in the package.",
        "Names of makers only say which hardware is meant: GPUWIN is not made or endorsed by them." };
    int i, y = UY(52), x, w;
    x = UX(UI_PX + 10) + ui_glyph(dc, UX(UI_PX + 6), UY(57), UY(34)) + UX(6);
    w = UX(UI_PX + UI_PAGEW) - x;
    for (i = 0; i < (int)(sizeof(t) / sizeof(t[0])); i++)
        y += ui_para(dc, x, y, w, t[i], i ? PB_TEXT : PB_MAIN) + (i ? UY(7) : UY(2));
}

/* ---------------- the window ---------------- */

static void draw_item(HWND d, DRAWITEMSTRUCT *di)
{
    RECT *r = &di->rcItem;
    HDC dc = di->hDC;
    int id = (int)di->CtlID, w = r->right - r->left, h = r->bottom - r->top;
    char b[60];
    HFONT f = UI_FONT(d);
    if (f) f = SelectObject(dc, f);
    switch (id) {
    case IDC_NPICTURE: mon_paint(d, dc, r); break;
    case IDC_FPREVIEW: ui_curve(dc, r->left, r->top, w, h, f_preview); break;
    case IDC_FRAMPS: ui_ramps(dc, r->left, r->top, w, h, f_preview); break;
    case IDC_SPREVIEW: ui_monitor(dc, r, s_rot, s_scale); break;
    default:
        b[0] = 0;
        GetWindowTextA(di->hwndItem, b, sizeof(b));
        ui_button(dc, r, id, b, id == IDOK || id == IDC_APPLY, di->itemState & ODS_SELECTED, di->itemState & ODS_FOCUS,
                  di->itemState & ODS_DISABLED);
        break;
    }
    if (f) SelectObject(dc, f);
}

static void paint_page(HWND d, HDC dc)
{
    HFONT f;
    ui_frame(d, dc);
    f = UI_FONT(d);
    if (f) f = SelectObject(dc, f);
    if (ui_page == PG_INFO) paint_info(dc);
    if (ui_page == PG_TESTS) paint_tests(dc);
    if (ui_page == PG_ABOUT) paint_about(dc);
    if (f) SelectObject(dc, f);
}

static void enable(HWND d, int a, int b, int on)
{
    for (; a <= b; a++) if (GetDlgItem(d, a)) EnableWindow(GetDlgItem(d, a), on);
}

static void main_init(HWND d)
{
    SendMessageA(d, WM_SETICON, 1, (LPARAM)LoadIconA(hinst, MAKEINTRESOURCEA(IDI_APP)));
    ui_init(d, pages, NPAGES, ctls, NCTLS);
    ui_arrange(d);
    ui_list(d, IDC_MODES, 88, 60, 118, 124);
    ui_list(d, IDC_MSPEED, 88, 60, 100, 47);
    ui_list(d, IDC_MDBL, 200, 60, 100, 31);
    t_register(hinst);
    current_mode(d);
    load_modes();
    build_info();
    fill_modes(d, cur_w, cur_h, cur_bpp, cur_hz);
    d_rates0 = cfg_get("AllRates", 0) != 0;
    CheckDlgButton(d, IDC_ALLRATES, d_rates0);
    mon_init(d);
    f_init(d);
    s_init(d);
    v_init(d);
    m_init(d);
    g_init(d);
    if (!nat_w) enable(d, IDC_NATIVE, IDC_NATIVE, FALSE);
    if (is9x) {                         /* its driver always lists every rate the monitor has */
        DestroyWindow(GetDlgItem(d, IDC_ALLRATES));
        DestroyWindow(GetDlgItem(d, 303));
        enable(d, IDC_DIRQ, IDC_DPOLL, FALSE);
    }
    if (!can_save()) {
        enable(d, IDC_ALLRATES, IDC_ALLRATES, FALSE);
        enable(d, IDC_FCHAN, IDC_FCONTR, FALSE);
        enable(d, IDC_FDEFAULT, IDC_FDEFAULT, FALSE);
        enable(d, IDC_SROT, IDC_SSHADOW, FALSE);
        enable(d, IDC_DACCEL, IDC_DDEBUG, FALSE);
        if (!pChangeDS) enable(d, IDC_MODES, IDC_REFRESH, FALSE);
        SetDlgItemTextA(d, IDC_STATUS, "GPUWIN is not the active display driver.");
    } else if (ntmaj == 3 && !is9x)
        SetDlgItemTextA(d, IDC_STATUS, "Windows NT 3.x: a new mode takes effect after a restart.");
    d_state0 = disp_state(d);
    m_state0 = m_state(d);
    ui_show(d, start_page);
    SetFocus(GetDlgItem(d, UI_NAVID + start_page));
}

static void restart(HWND d)
{
    HANDLE tok;
    if (MessageBoxA(d, "The new settings take effect after a restart.\r\nRestart Windows now?", "GPUWIN",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    if (!is9x && OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        TOKEN_PRIVILEGES tp;
        tp.PrivilegeCount = 1;
        if (LookupPrivilegeValueA(NULL, "SeShutdownPrivilege", &tp.Privileges[0].Luid)) {
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
        }
        CloseHandle(tok);
    }
    ExitWindowsEx(EWX_REBOOT, 0);
}

/* saves what was changed; 0: not possible, 1: done, 2: with the next start of Windows */
static int save_pages(HWND d)
{
    int again = 0, r, i = m_state(d);
    cfg_err = 0;
    if (i != m_state0) {
        m_save(d);
        m_state0 = i;
    }
    g_save(d);
    i = IsDlgButtonChecked(d, IDC_ALLRATES) == BST_CHECKED;
    if (can_save() && !is9x && i != d_rates0) {
        cfg_set("AllRates", i);
        d_rates0 = i;
        again = 1;
    }
    if (can_save() && f_changed() && f_apply() == 2) again = 1;
    if (can_save() && sv_changed()) {
        if (sv_apply() == 2) again = 1;
        query_driver();
        current_mode(d);
    }
    if (mon_choice(d) != n_choice0) {
        r = mon_apply(d, mon_choice(d));
        query_driver();
        current_mode(d);
        mon_init(d);
        load_modes();
        fill_modes(d, cur_w, cur_h, cur_bpp, cur_hz);
        d_state0 = disp_state(d);
        if (!r) {
            ui_show(d, PG_MONITORS);
            return 0;
        }
        if (r == 2) again = 1;
    }
    if (disp_state(d) != d_state0) {
        r = apply_display(d);
        query_driver();
        current_mode(d);
        if (!r) {
            fill_modes(d, cur_w, cur_h, cur_bpp, cur_hz);
            d_state0 = disp_state(d);
            ui_show(d, PG_DISPLAY);
            return 0;
        }
        if (r == 2) again = 1;
        d_state0 = disp_state(d);
    }
    if (cfg_err) { no_rights(d); return 0; }
    return again ? 2 : 1;
}

static INT_PTR CALLBACK main_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    int id, v;
    switch (msg) {
    case WM_INITDIALOG:
        main_init(d);
        return FALSE;                   /* the focus is set */
    case WM_ERASEBKGND:
        paint_page(d, (HDC)wp);
        return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        id = GetDlgCtrlID((HWND)lp);
        SetBkColor((HDC)wp, PB_WHITE);
        SetTextColor((HDC)wp, ui_ink(id == 303 || id == IDC_FNOTE || id == IDC_NNOTE || id == IDC_SNOTE || id == IDC_DNOTE || id == IDC_MNOTE ||
                     id == IDC_STATUS ? PB_GREY : id >= IDL_DISPLAY && id < IDL_3D + 10 ? PB_MAIN : PB_TEXT));
        return (INT_PTR)GetStockObject(WHITE_BRUSH);
    case WM_DRAWITEM:
        draw_item(d, (DRAWITEMSTRUCT *)lp);
        return TRUE;
    case DM_GETDEFID:
        return def_button(d);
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
    case WM_HSCROLL:
        f_scroll(d, (HWND)lp, LOWORD(wp), (short)HIWORD(wp));
        return TRUE;
    case WM_COMMAND:
        id = LOWORD(wp);
        if (id >= UI_NAVID && id < UI_NAVID + NPAGES) {
            if (id - UI_NAVID != ui_page) ui_show(d, id - UI_NAVID);
            return TRUE;
        }
        switch (id) {
        case IDC_MODES:
            if (HIWORD(wp) == LBN_SELCHANGE) {
                DWORD x = (DWORD)SendDlgItemMessageA(d, IDC_MODES, LB_GETITEMDATA,
                                                     SendDlgItemMessageA(d, IDC_MODES, LB_GETCURSEL, 0, 0), 0);
                int b = sel_data(d, IDC_DEPTH), hz = sel_data(d, IDC_REFRESH);
                sel_w = LOWORD(x); sel_h = HIWORD(x);
                fill_depth(d, b, hz);
            }
            return TRUE;
        case IDC_DEPTH:
            if (HIWORD(wp) == CBN_SELCHANGE) fill_refresh(d, sel_data(d, IDC_REFRESH));
            return TRUE;
        case IDC_NATIVE:
            fill_modes(d, nat_w, nat_h, sel_data(d, IDC_DEPTH), nat_hz);
            return TRUE;
        case IDC_FCHAN:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                f_chan = in((int)SendDlgItemMessageA(d, IDC_FCHAN, CB_GETCURSEL, 0, 0), 0, 3, 0);
                f_show(d, 0);
            }
            return TRUE;
        case IDC_FDEFAULT:
            f_all.g = f_all.c = 100; f_all.b = 0;
            for (v = 0; v < 3; v++) f_ch[v] = f_all;
            f_show(d, 1);
            return TRUE;
        case IDC_SROT: case IDC_SSCALE: case IDC_SSHADOW: case IDC_DIRQ: case IDC_DPOLL:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                v = (int)SendDlgItemMessageA(d, id, CB_GETCURSEL, 0, 0);
                if (v < 0) v = 0;
                if (id == IDC_SROT) s_rot = v;
                else if (id == IDC_SSCALE) s_scale = v;
                else if (id == IDC_SSHADOW) s_shadow = v;
                else if (id == IDC_DIRQ) v_irq = v;
                else v_poll = v;
                InvalidateRect(GetDlgItem(d, IDC_SPREVIEW), NULL, FALSE);
            }
            return TRUE;
        case IDC_DACCEL: v_accel = IsDlgButtonChecked(d, id) == BST_CHECKED; return TRUE;
        case IDC_DCURSOR: v_cur = IsDlgButtonChecked(d, id) == BST_CHECKED; return TRUE;
        case IDC_DDEBUG: v_debug = IsDlgButtonChecked(d, id) == BST_CHECKED; return TRUE;
        case IDC_MPANEL:
            WinExec("control.exe main.cpl", SW_SHOWNORMAL);
            return TRUE;
        case IDC_NLAYOUT:
            if (HIWORD(wp) == CBN_SELCHANGE) mon_note(d);
            return TRUE;
        case IDC_GQUERY:
            api_report(GetDlgItem(d, IDC_GTEXT));
            return TRUE;
        case IDC_GDXDIAG:
            g_run(d, "DXDIAG.EXE");
            return TRUE;
        case IDC_GTEST:
            g_run(d, "GW3D.EXE");
            return TRUE;
        case IDC_REPORT:
            save_report(d);
            return TRUE;
        case IDC_MTEST:
        case IDC_TBARS: case IDC_TGRAD: case IDC_TSHARP: case IDC_TMOVE: case IDC_TMOUSE:
            t_run(d, hinst, id == IDC_MTEST ? 4 : id - IDC_TBARS);
            InvalidateRect(d, NULL, TRUE);
            return TRUE;
        case IDC_APPLY:
        case IDOK:
            v = save_pages(d);
            if (!v) return TRUE;
            if (v == 2) restart(d);
            if (id == IDOK) {
                EndDialog(d, 1);
                return TRUE;
            }
            build_info();
            ui_arrange(d);
            InvalidateRect(d, NULL, TRUE);
            return TRUE;
        case IDCANCEL:
            f_undo();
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

/* the command line: /P<n> a page by its number, /MOUSE, /MONITORS, /SWITCH
   the small window that switches monitors, /V<n> the colours of
   another maker (pictures for the documents) */
void __stdcall gwpanel_start(void)
{
    const char *c = GetCommandLineA();
    int theme = -1, sw = 0;
    char *p;

    hinst = GetModuleHandleA(NULL);
    for (; *c; c++)
        if (*c == '/' || *c == '-') {
            if (lower(c[1]) == 'p' && c[2] >= '0' && c[2] < '0' + NPAGES) start_page = c[2] - '0';
            else if (lower(c[1]) == 'm' && lower(c[2]) == 'o') start_page = lower(c[3]) == 'n' ? PG_MONITORS : PG_MOUSE;
            else if (lower(c[1]) == 's' && lower(c[2]) == 'w') sw = 1;
            else if (lower(c[1]) == 'v' && c[2] >= '0' && c[2] <= '5') theme = c[2] - '0';
        }
    GetModuleFileNameA(NULL, exedir, sizeof(exedir));
    for (p = exedir + slen(exedir); p > exedir && p[-1] != '\\'; p--) ;
    *p = 0;
    load_imports();
    query_driver();
    read_edid();
    find_device();
    ui_th = &themes[theme >= 0 ? theme : have_info && !bios9x ? theme_of(info.vendor, sistr(info.driver, "amdgpu") != NULL) :
                    GW_PANEL_VENDOR];
    if (sw) {
        qw_run();
        ExitProcess(0);
    }
    DialogBoxParamA(hinst, MAKEINTRESOURCEA(IDD_MAIN), NULL, main_proc, 0);
    ExitProcess(0);
}
