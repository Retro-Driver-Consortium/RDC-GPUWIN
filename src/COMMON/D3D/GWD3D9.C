/*
 * GWD3D9.C - D3D9.DLL of its own: Direct3D 9 for Windows versions that
 * Microsoft's runtime does not run on (NT 3.x, NT 4.0, Windows 95), and next
 * to a program on any other. The device is nine's (../NINE), in the DLL with
 * the gallium driver: a GPU's, or gwsw3d.dll (WVBGLM.DLL) on the processor.
 * Here are the object programs begin with, the modes, the window or full
 * screen and the way of a picture to it (GDI, in step with the monitor).
 *
 * The driver DLL is the first of these that loads: GWD3D_DRIVER in the
 * environment; [GPUWIN] Direct3D= or [WINVBE] Direct3D= of SYSTEM.INI;
 * gwhw3d.dll beside this DLL, if it finds a graphics chip it can use;
 * WVBGLM.DLL and gwsw3d.dll there.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include "d3dadapter9.h"
#include "GWPACE.H"
#include "GWSIMD.H"

typedef HRESULT (WINAPI *ADAPTER)(HDC, const D3DADAPTER_IDENTIFIER9 *, ID3DAdapter9 **);
typedef void (WINAPI *SHOW)(D3DWindowBuffer *, HDC);

static HINSTANCE self;
static CRITICAL_SECTION lk;
static HMODULE drv;
static ADAPTER p_adapter;
static SHOW p_show;
static ID3DAdapter9 *adapter;           /* one: the primary display */
static D3DADAPTER_IDENTIFIER9 ident;

/* ---- no C runtime ------------------------------------------------------- */

void *memset(void *d, int c, size_t n) { BYTE *p = d; while (n--) *p++ = (BYTE)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { BYTE *p = d; const BYTE *q = s; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n)
{
    const BYTE *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p < *q ? -1 : 1;
    return 0;
}
static void *get(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void put(void *p) { HeapFree(GetProcessHeap(), 0, p); }

/* ---- functions Windows may not have -------------------------------------- */

static BOOL (WINAPI *p_eds)(LPCSTR, DWORD, DEVMODEA *);
static LONG (WINAPI *p_cds)(DEVMODEA *, DWORD);
static BOOL (WINAPI *p_ramp)(HDC, LPVOID);
static HMONITOR (WINAPI *p_mon)(POINT, DWORD);
static BOOL (WINAPI *p_edd)(LPCSTR, DWORD, void *, DWORD);

static void imports(void)
{
    HMODULE u = GetModuleHandleA("USER32.DLL"), g = GetModuleHandleA("GDI32.DLL");
    p_eds = (void *)GetProcAddress(u, "EnumDisplaySettingsA");
    p_cds = (void *)GetProcAddress(u, "ChangeDisplaySettingsA");
    p_mon = (void *)GetProcAddress(u, "MonitorFromPoint");
    /* NT 3.51 has a function of this name too, which calls back for every device */
    if (LOBYTE(GetVersion()) >= 4) p_edd = (void *)GetProcAddress(u, "EnumDisplayDevicesA");
    p_ramp = (void *)GetProcAddress(g, "SetDeviceGammaRamp");
}

static D3DFORMAT fmt_of(int bpp)
{
    HDC dc;
    int c;
    if (bpp == 16) {
        dc = GetDC(NULL);
        c = GetDeviceCaps(dc, COLORRES);
        ReleaseDC(NULL, dc);
        return c == 15 ? D3DFMT_X1R5G5B5 : D3DFMT_R5G6B5;
    }
    return bpp == 15 ? D3DFMT_X1R5G5B5 : bpp == 32 || bpp == 24 ? D3DFMT_X8R8G8B8 : D3DFMT_UNKNOWN;
}

/* the mode the desktop has now */
static void mode_now(D3DDISPLAYMODEEX *m)
{
    HDC dc = GetDC(NULL);
    int bpp = GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES);
    m->Size = sizeof(*m);
    m->Width = GetSystemMetrics(SM_CXSCREEN);
    m->Height = GetSystemMetrics(SM_CYSCREEN);
    m->RefreshRate = GetDeviceCaps(dc, 116);
    if (m->RefreshRate <= 1) m->RefreshRate = 60;
    m->Format = fmt_of(bpp);
    m->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    ReleaseDC(NULL, dc);
}

/* the n-th mode of a format; the number of them where n is beyond it */
static UINT mode_n(D3DFORMAT f, UINT n, D3DDISPLAYMODEEX *out)
{
    DEVMODEA d;
    UINT i, k = 0;
    int want = f == D3DFMT_R5G6B5 || f == D3DFMT_X1R5G5B5 ? 16 : f == D3DFMT_X8R8G8B8 || f == D3DFMT_A8R8G8B8 ? 32 : 0;
    if (!want) return 0;
    if (!p_eds) {
        D3DDISPLAYMODEEX m;
        mode_now(&m);
        if (m.Format != f) return 0;
        if (out && !n) *out = m;
        return 1;
    }
    memset(&d, 0, sizeof(d));
    for (i = 0; i < 20000; i++) {
        d.dmSize = sizeof(d);
        if (!p_eds(NULL, i, &d)) break;
        if ((int)d.dmBitsPerPel != want || (want == 16 && f == D3DFMT_X1R5G5B5)) continue;
        if (d.dmPelsWidth < 320 || d.dmPelsHeight < 200) continue;
        if (k == n && out) {
            out->Size = sizeof(*out);
            out->Width = d.dmPelsWidth;
            out->Height = d.dmPelsHeight;
            out->RefreshRate = d.dmDisplayFrequency > 1 ? d.dmDisplayFrequency : 60;
            out->Format = f;
            out->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
        }
        k++;
    }
    return k;
}

/* ---- the driver --------------------------------------------------------- */

static HMODULE load(const char *name)
{
    UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    HMODULE m = LoadLibraryExA(name, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    SetErrorMode(mode);
    return m;
}

static HMODULE try_load(const char *name)
{
    HMODULE m = load(name);
    if (m) {
        p_adapter = (ADAPTER)(void *)GetProcAddress(m, "GwNineAdapter");
        p_show = (SHOW)(void *)GetProcAddress(m, "GwNineShow");
        if (p_adapter && p_show) return m;
        FreeLibrary(m);
    }
    return NULL;
}

/* lstrcpynA, which NT 3.1 does not have */
static void copy_text(char *d, const char *s, int n)
{
    while (--n > 0 && *s) *d++ = *s++;
    *d = 0;
}

/* the DLL <name> in the folder of this one: nine's, or any */
static HMODULE beside(const char *name, int nine)
{
    char p[MAX_PATH + 16];
    int n = GetModuleFileNameA(self, p, MAX_PATH);
    while (n > 0 && p[n - 1] != '\\') n--;
    copy_text(p + n, name, 16);
    return nine ? try_load(p) : load(p);
}

static int named;                       /* Windows told the name of the card */

static void fill_ident(void)
{
    struct { DWORD cb; char name[32], string[128]; DWORD flags; char id[128], key[128]; } d;
    int i;
    const char *q;

    lstrcpyA(ident.Driver, "gwd3d9.dll");
    lstrcpyA(ident.Description, "GPUWIN");
    lstrcpyA(ident.DeviceName, "\\\\.\\DISPLAY1");
    ident.DriverVersion.HighPart = 6 << 16 | 14;        /* as the drivers for Direct3D 9 of Windows XP */
    ident.DriverVersion.LowPart = 10 << 16 | 4363;
    ident.WHQLLevel = 0;
    ident.DeviceIdentifier.Data1 = 0x4757494e;
    if (!p_edd) return;
    for (i = 0; i < 8; i++) {
        memset(&d, 0, sizeof(d));
        d.cb = sizeof(d);
        if (!p_edd(NULL, i, &d, 0)) break;
        if (!(d.flags & 4)) continue;           /* DISPLAY_DEVICE_PRIMARY_DEVICE */
        copy_text(ident.Description, d.string, sizeof(ident.Description));
        named = d.string[0] != 0;
        copy_text(ident.DeviceName, d.name, sizeof(ident.DeviceName));
        for (q = d.id; *q; q++) {               /* PCI\VEN_1002&DEV_67DF&SUBSYS_... */
            DWORD v = 0;
            int k;
            if (*q != '_') continue;
            for (k = 1; k < 9; k++) {
                char c = q[k] | 32;
                if (c >= '0' && c <= '9') v = v * 16 + c - '0';
                else if (c >= 'a' && c <= 'f') v = v * 16 + c - 'a' + 10;
                else break;
            }
            if (q[-1] == 'N') ident.VendorId = v;
            else if (q[-1] == 'V' && q[-2] == 'E' && q[-3] == 'D') ident.DeviceId = v;
            else if (q[-1] == 'S') ident.SubSysId = v;
        }
        break;
    }
}

/* nine's adapter for the screen */
static int adapt(void)
{
    HDC dc = GetDC(NULL);
    if (FAILED(p_adapter(dc, &ident, &adapter))) adapter = NULL;
    ReleaseDC(NULL, dc);
    return adapter != NULL;
}

static int start(void)
{
    char v[MAX_PATH];

    EnterCriticalSection(&lk);
    if (!drv) {
        imports();
        fill_ident();
        if (GetEnvironmentVariableA("GWD3D_DRIVER", v, sizeof(v)) && v[0]) drv = try_load(v);
        if (!drv && GetPrivateProfileStringA("GPUWIN", "Direct3D", "", v, sizeof(v), "SYSTEM.INI")) drv = try_load(v);
        if (!drv && GetPrivateProfileStringA("WINVBE", "Direct3D", "", v, sizeof(v), "SYSTEM.INI")) drv = try_load(v);
        /* the graphics chip; without one it knows the DLL stays, unused */
        if (!drv && (drv = beside("gwhw3d.dll", 1)) != NULL && !adapt()) drv = NULL;
        /* the two that calculate with the processor need SSE2 (GWSIMD.H) */
        if (!drv && gw_simd() & GW_SIMD_SSE2 && (drv = beside("WVBGLM.DLL", 1)) != NULL && !named)
            lstrcpyA(ident.Description, "WINVBE Universal VESA/VGA/SVGA");
        if (!drv && gw_simd() & GW_SIMD_SSE2) drv = beside("gwsw3d.dll", 1);
    }
    if (drv && !adapter) adapt();
    LeaveCriticalSection(&lk);
    return adapter != NULL;
}

/* ---- a window (ID3DPresent) ---------------------------------------------- */

typedef struct {
    ID3DPresentVtbl *v;
    LONG refs;
    HWND focus, wnd;
    D3DPRESENT_PARAMETERS pp;
    struct gw_pace pace;
    int full;                           /* full screen: the mode was changed and the window covers it */
    LONG style, exstyle;
    RECT where;
} PRES;

static HRESULT WINAPI P_QueryInterface(ID3DPresent *t, REFIID r, void **o) { (void)r; *o = t; ID3DPresent_AddRef(t); return S_OK; }
static ULONG WINAPI P_AddRef(ID3DPresent *t) { return InterlockedIncrement(&((PRES *)t)->refs), ((PRES *)t)->refs; }

static void windowed(PRES *p)
{
    if (!p->full) return;
    p->full = 0;
    if (p_cds) p_cds(NULL, 0);
    if (IsWindow(p->wnd)) {
        SetWindowLongA(p->wnd, GWL_STYLE, p->style);
        SetWindowLongA(p->wnd, GWL_EXSTYLE, p->exstyle);
        SetWindowPos(p->wnd, p->exstyle & WS_EX_TOPMOST ? HWND_TOPMOST : HWND_NOTOPMOST, p->where.left, p->where.top,
                     p->where.right - p->where.left, p->where.bottom - p->where.top, SWP_FRAMECHANGED | SWP_NOACTIVATE);
    }
}

static ULONG WINAPI P_Release(ID3DPresent *t)
{
    PRES *p = (PRES *)t;
    LONG n;
    InterlockedDecrement(&p->refs);
    n = p->refs;
    if (!n) {
        windowed(p);
        put(p);
    }
    return n;
}

static HRESULT WINAPI P_SetPresentParameters(ID3DPresent *t, D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mx)
{
    PRES *p = (PRES *)t;
    RECT r;
    DEVMODEA d;

    (void)mx;
    if (pp->hDeviceWindow) p->wnd = pp->hDeviceWindow;
    if (!p->wnd) p->wnd = p->focus;
    if (pp->Windowed) {
        windowed(p);
        if (!pp->BackBufferWidth || !pp->BackBufferHeight) {
            GetClientRect(p->wnd, &r);
            if (!pp->BackBufferWidth) pp->BackBufferWidth = r.right ? r.right : 8;
            if (!pp->BackBufferHeight) pp->BackBufferHeight = r.bottom ? r.bottom : 8;
        }
        if (pp->BackBufferFormat == D3DFMT_UNKNOWN) pp->BackBufferFormat = D3DFMT_X8R8G8B8;
    } else {
        if (!pp->BackBufferWidth || !pp->BackBufferHeight) return D3DERR_INVALIDCALL;
        if (!p->full) {
            p->style = GetWindowLongA(p->wnd, GWL_STYLE);
            p->exstyle = GetWindowLongA(p->wnd, GWL_EXSTYLE);
            GetWindowRect(p->wnd, &p->where);
        }
        if ((UINT)GetSystemMetrics(SM_CXSCREEN) != pp->BackBufferWidth || (UINT)GetSystemMetrics(SM_CYSCREEN) != pp->BackBufferHeight ||
            pp->FullScreen_RefreshRateInHz) {
            memset(&d, 0, sizeof(d));
            d.dmSize = sizeof(d);
            d.dmPelsWidth = pp->BackBufferWidth;
            d.dmPelsHeight = pp->BackBufferHeight;
            d.dmBitsPerPel = pp->BackBufferFormat == D3DFMT_R5G6B5 || pp->BackBufferFormat == D3DFMT_X1R5G5B5 ||
                             pp->BackBufferFormat == D3DFMT_A1R5G5B5 ? 16 : 32;
            d.dmDisplayFrequency = pp->FullScreen_RefreshRateInHz;
            d.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (d.dmDisplayFrequency ? DM_DISPLAYFREQUENCY : 0);
            if (!p_cds || p_cds(&d, 4 /* CDS_FULLSCREEN */)) {
                /* a size the desktop cannot take: GwNineShow's picture is then in the upper left corner */
                d.dmFields &= ~DM_DISPLAYFREQUENCY;
                if (p_cds) p_cds(&d, 4);
            }
        }
        p->full = 1;
        SetWindowLongA(p->wnd, GWL_STYLE, (p->style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_BORDER | WS_DLGFRAME)) |
                                          WS_POPUP | WS_VISIBLE);
        SetWindowLongA(p->wnd, GWL_EXSTYLE, p->exstyle & ~(WS_EX_DLGMODALFRAME));
        SetWindowPos(p->wnd, HWND_TOPMOST, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    if (!pp->BackBufferCount) pp->BackBufferCount = 1;
    p->pp = *pp;
    return D3D_OK;
}

static HRESULT WINAPI P_NewBuffer(ID3DPresent *t, int fd, int w, int h, int s, int dp, int bpp, D3DWindowBuffer **o)
{
    (void)t; (void)fd; (void)w; (void)h; (void)s; (void)dp; (void)bpp;
    *o = NULL;
    return D3DERR_NOTAVAILABLE;
}
static HRESULT WINAPI P_DestroyBuffer(ID3DPresent *t, D3DWindowBuffer *b) { (void)t; (void)b; return D3D_OK; }
static HRESULT WINAPI P_WaitReleased(ID3DPresent *t, D3DWindowBuffer *b) { (void)t; (void)b; return D3D_OK; }
static HRESULT WINAPI P_FrontBufferCopy(ID3DPresent *t, D3DWindowBuffer *b) { (void)t; (void)b; return D3DERR_NOTAVAILABLE; }

static HRESULT WINAPI P_PresentBuffer(ID3DPresent *t, D3DWindowBuffer *b, HWND over, const RECT *src, const RECT *dst,
                                      const RGNDATA *dirty, DWORD flags)
{
    PRES *p = (PRES *)t;
    HWND w = over ? over : p->wnd;
    HDC dc = GetDC(w);
    UINT n;

    (void)src; (void)dirty; (void)flags;
    if (!dc) return D3D_OK;
    switch (p->pp.PresentationInterval) {
    case D3DPRESENT_INTERVAL_IMMEDIATE: n = 0; break;
    case D3DPRESENT_INTERVAL_TWO: n = 2; break;
    case D3DPRESENT_INTERVAL_THREE: n = 3; break;
    case D3DPRESENT_INTERVAL_FOUR: n = 4; break;
    default: n = 1;
    }
    gw_pace(&p->pace, dc, n);
    if (dst) SetViewportOrgEx(dc, dst->left, dst->top, NULL);
    p_show(b, dc);
    ReleaseDC(w, dc);
    return D3D_OK;
}

static HRESULT WINAPI P_GetRasterStatus(ID3DPresent *t, D3DRASTER_STATUS *r)
{
    LARGE_INTEGER q, f;
    D3DDISPLAYMODEEX m;
    (void)t;
    mode_now(&m);
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    q.QuadPart = q.QuadPart * m.RefreshRate % f.QuadPart;       /* an even walk down the picture */
    r->ScanLine = (UINT)(q.QuadPart * (m.Height + m.Height / 20) / f.QuadPart);
    r->InVBlank = r->ScanLine >= m.Height;
    if (r->InVBlank) r->ScanLine = 0;
    return D3D_OK;
}

static HRESULT WINAPI P_GetDisplayMode(ID3DPresent *t, D3DDISPLAYMODEEX *m, D3DDISPLAYROTATION *rot)
{
    (void)t;
    mode_now(m);
    if (rot) *rot = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}

static HRESULT WINAPI P_GetPresentStats(ID3DPresent *t, D3DPRESENTSTATS *s) { (void)t; memset(s, 0, sizeof(*s)); return D3D_OK; }

static HRESULT WINAPI P_GetCursorPos(ID3DPresent *t, POINT *o)
{
    GetCursorPos(o);
    ScreenToClient(((PRES *)t)->wnd, o);
    return D3D_OK;
}

static HRESULT WINAPI P_SetCursorPos(ID3DPresent *t, POINT *o)
{
    POINT q = *o;
    if (((PRES *)t)->pp.Windowed) ClientToScreen(((PRES *)t)->wnd, &q);
    SetCursorPos(q.x, q.y);
    return D3D_OK;
}

static HRESULT WINAPI P_SetCursor(ID3DPresent *t, void *bits, POINT *hot, BOOL show)
{
    (void)t; (void)bits; (void)hot; (void)show;
    return D3DERR_NOTAVAILABLE;         /* nine draws it into the picture */
}

static HRESULT WINAPI P_SetGammaRamp(ID3DPresent *t, const D3DGAMMARAMP *r, HWND w)
{
    HDC dc;
    (void)t; (void)w;
    if (!p_ramp) return D3D_OK;
    dc = GetDC(NULL);
    p_ramp(dc, (void *)r);
    ReleaseDC(NULL, dc);
    return D3D_OK;
}

static HRESULT WINAPI P_GetWindowInfo(ID3DPresent *t, HWND w, int *x, int *y, int *dp)
{
    RECT r;
    if (!w) w = ((PRES *)t)->wnd;
    if (!GetClientRect(w, &r)) return D3DERR_INVALIDCALL;
    *x = r.right;
    *y = r.bottom;
    *dp = 24;
    return D3D_OK;
}

static BOOL WINAPI P_GetWindowOccluded(ID3DPresent *t) { (void)t; return FALSE; }
static BOOL WINAPI P_ResolutionMismatch(ID3DPresent *t) { (void)t; return FALSE; }

static HANDLE WINAPI P_CreateThread(ID3DPresent *t, void *f, void *a)
{
    DWORD id;
    (void)t;
    return CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)f, a, 0, &id);
}

static BOOL WINAPI P_WaitForThread(ID3DPresent *t, HANDLE h)
{
    (void)t;
    return WaitForSingleObject(h, INFINITE) == WAIT_OBJECT_0;
}

static HRESULT WINAPI P_SetPresentParameters2(ID3DPresent *t, D3DPRESENT_PARAMETERS2 *a) { (void)t; (void)a; return D3D_OK; }
static BOOL WINAPI P_IsBufferReleased(ID3DPresent *t, D3DWindowBuffer *b) { (void)t; (void)b; return TRUE; }
static HRESULT WINAPI P_WaitBufferReleaseEvent(ID3DPresent *t) { (void)t; Sleep(0); return D3D_OK; }

static ID3DPresentVtbl pres_vtbl = {
    P_QueryInterface, P_AddRef, P_Release, P_SetPresentParameters, P_NewBuffer, P_DestroyBuffer, P_WaitReleased,
    P_FrontBufferCopy, P_PresentBuffer, P_GetRasterStatus, P_GetDisplayMode, P_GetPresentStats, P_GetCursorPos, P_SetCursorPos,
    P_SetCursor, P_SetGammaRamp, P_GetWindowInfo, P_GetWindowOccluded, P_ResolutionMismatch, P_CreateThread, P_WaitForThread,
    P_SetPresentParameters2, P_IsBufferReleased, P_WaitBufferReleaseEvent
};

/* ---- the windows of a device (ID3DPresentGroup) --------------------------- */

typedef struct {
    ID3DPresentGroupVtbl *v;
    LONG refs;
    HWND focus;
    PRES *first;
} GROUP;

static PRES *new_pres(HWND focus)
{
    PRES *p = get(sizeof(*p));
    if (p) { p->v = &pres_vtbl; p->refs = 1; p->focus = focus; }
    return p;
}

static HRESULT WINAPI G_QueryInterface(ID3DPresentGroup *t, REFIID r, void **o) { (void)r; *o = t; ID3DPresentGroup_AddRef(t); return S_OK; }
static ULONG WINAPI G_AddRef(ID3DPresentGroup *t) { return InterlockedIncrement(&((GROUP *)t)->refs), ((GROUP *)t)->refs; }
static ULONG WINAPI G_Release(ID3DPresentGroup *t)
{
    GROUP *g = (GROUP *)t;
    LONG n;
    InterlockedDecrement(&g->refs);
    n = g->refs;
    if (!n) {
        if (g->first) P_Release((ID3DPresent *)g->first);
        put(g);
    }
    return n;
}
static UINT WINAPI G_GetMultiheadCount(ID3DPresentGroup *t) { (void)t; return 1; }
static HRESULT WINAPI G_GetPresent(ID3DPresentGroup *t, UINT i, ID3DPresent **o)
{
    GROUP *g = (GROUP *)t;
    if (i) return D3DERR_INVALIDCALL;
    if (!g->first) g->first = new_pres(g->focus);
    if (!g->first) return E_OUTOFMEMORY;
    P_AddRef((ID3DPresent *)g->first);
    *o = (ID3DPresent *)g->first;
    return D3D_OK;
}
static HRESULT WINAPI G_CreateAdditional(ID3DPresentGroup *t, D3DPRESENT_PARAMETERS *pp, ID3DPresent **o)
{
    (void)pp;
    *o = (ID3DPresent *)new_pres(((GROUP *)t)->focus);
    return *o ? D3D_OK : E_OUTOFMEMORY;
}
static void WINAPI G_GetVersion(ID3DPresentGroup *t, int *a, int *b) { (void)t; *a = 1; *b = 4; }

static ID3DPresentGroupVtbl group_vtbl = {
    G_QueryInterface, G_AddRef, G_Release, G_GetMultiheadCount, G_GetPresent, G_CreateAdditional, G_GetVersion
};

/* ---- IDirect3D9, IDirect3D9Ex ---------------------------------------------- */

typedef struct {
    IDirect3D9ExVtbl *v;
    LONG refs;
    int ex;
} D3D;

static const GUID iid_unk = { 0, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID iid_d3d9 = { 0x81BDCBCA, 0x64D4, 0x426D, { 0xAE, 0x8D, 0xAD, 0x01, 0x47, 0xF4, 0x27, 0x5C } };
static const GUID iid_d3d9ex = { 0x02177241, 0x69FC, 0x400C, { 0x8F, 0xF1, 0x93, 0xA4, 0x4D, 0xF6, 0x86, 0x1D } };

static HRESULT WINAPI D_QueryInterface(IDirect3D9Ex *t, REFIID r, void **o)
{
    D3D *d = (D3D *)t;
    *o = NULL;
    if (!memcmp(r, &iid_unk, 16) || !memcmp(r, &iid_d3d9, 16) || (d->ex && !memcmp(r, &iid_d3d9ex, 16))) {
        InterlockedIncrement(&d->refs);
        *o = t;
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI D_AddRef(IDirect3D9Ex *t) { return InterlockedIncrement(&((D3D *)t)->refs), ((D3D *)t)->refs; }
static ULONG WINAPI D_Release(IDirect3D9Ex *t)
{
    D3D *d = (D3D *)t;
    LONG n;
    InterlockedDecrement(&d->refs);
    n = d->refs;
    if (!n) put(d);
    return n;
}
static HRESULT WINAPI D_RegisterSoftwareDevice(IDirect3D9Ex *t, void *f) { (void)t; (void)f; return D3D_OK; }
static UINT WINAPI D_GetAdapterCount(IDirect3D9Ex *t) { (void)t; return 1; }
static HRESULT WINAPI D_GetAdapterIdentifier(IDirect3D9Ex *t, UINT a, DWORD f, D3DADAPTER_IDENTIFIER9 *o)
{
    (void)t; (void)f;
    if (a) return D3DERR_INVALIDCALL;
    *o = ident;
    return D3D_OK;
}
static UINT WINAPI D_GetAdapterModeCount(IDirect3D9Ex *t, UINT a, D3DFORMAT f) { (void)t; return a ? 0 : mode_n(f, ~0u, NULL); }
static HRESULT WINAPI D_EnumAdapterModes(IDirect3D9Ex *t, UINT a, D3DFORMAT f, UINT n, D3DDISPLAYMODE *o)
{
    D3DDISPLAYMODEEX m;
    (void)t;
    if (a || mode_n(f, n, &m) <= n) return D3DERR_INVALIDCALL;
    o->Width = m.Width; o->Height = m.Height; o->RefreshRate = m.RefreshRate; o->Format = m.Format;
    return D3D_OK;
}
static HRESULT WINAPI D_GetAdapterDisplayMode(IDirect3D9Ex *t, UINT a, D3DDISPLAYMODE *o)
{
    D3DDISPLAYMODEEX m;
    (void)t;
    if (a) return D3DERR_INVALIDCALL;
    mode_now(&m);
    o->Width = m.Width; o->Height = m.Height; o->RefreshRate = m.RefreshRate; o->Format = m.Format;
    return D3D_OK;
}
static HRESULT WINAPI D_CheckDeviceType(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, D3DFORMAT f, D3DFORMAT b, BOOL w)
{
    (void)t;
    return a ? D3DERR_INVALIDCALL : ID3DAdapter9_CheckDeviceType(adapter, k, f, b == D3DFMT_UNKNOWN && w ? f : b, w);
}
static HRESULT WINAPI D_CheckDeviceFormat(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, D3DFORMAT f, DWORD u, D3DRESOURCETYPE r, D3DFORMAT c)
{
    (void)t;
    return a ? D3DERR_INVALIDCALL : ID3DAdapter9_CheckDeviceFormat(adapter, k, f, u, r, c);
}
static HRESULT WINAPI D_CheckDeviceMultiSampleType(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, D3DFORMAT f, BOOL w, D3DMULTISAMPLE_TYPE m,
                                                   DWORD *q)
{
    (void)t;
    return a ? D3DERR_INVALIDCALL : ID3DAdapter9_CheckDeviceMultiSampleType(adapter, k, f, w, m, q);
}
static HRESULT WINAPI D_CheckDepthStencilMatch(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, D3DFORMAT f, D3DFORMAT r, D3DFORMAT z)
{
    (void)t;
    return a ? D3DERR_INVALIDCALL : ID3DAdapter9_CheckDepthStencilMatch(adapter, k, f, r, z);
}
static HRESULT WINAPI D_CheckDeviceFormatConversion(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, D3DFORMAT s, D3DFORMAT d)
{
    (void)t;
    return a ? D3DERR_INVALIDCALL : ID3DAdapter9_CheckDeviceFormatConversion(adapter, k, s, d);
}
static HRESULT WINAPI D_GetDeviceCaps(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, D3DCAPS9 *c)
{
    (void)t;
    return a ? D3DERR_INVALIDCALL : ID3DAdapter9_GetDeviceCaps(adapter, k, c);
}
static HMONITOR WINAPI D_GetAdapterMonitor(IDirect3D9Ex *t, UINT a)
{
    POINT z = { 0, 0 };
    (void)t;
    return a ? NULL : p_mon ? p_mon(z, 1) : (HMONITOR)1;
}

static GROUP *new_group(HWND focus)
{
    GROUP *g = get(sizeof(*g));
    if (g) { g->v = &group_vtbl; g->refs = 1; g->focus = focus; }
    return g;
}

static HRESULT WINAPI D_CreateDevice(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, HWND w, DWORD f, D3DPRESENT_PARAMETERS *pp,
                                     IDirect3DDevice9 **o)
{
    GROUP *g;
    HRESULT h;
    *o = NULL;
    if (a) return D3DERR_INVALIDCALL;
    g = new_group(w);
    if (!g) return E_OUTOFMEMORY;
    if (((D3D *)t)->ex)
        h = ID3DAdapter9_CreateDeviceEx(adapter, a, k, w, f, pp, NULL, t, (ID3DPresentGroup *)g, (IDirect3DDevice9Ex **)o);
    else
        h = ID3DAdapter9_CreateDevice(adapter, a, k, w, f, pp, (IDirect3D9 *)t, (ID3DPresentGroup *)g, o);
    if (FAILED(h)) G_Release((ID3DPresentGroup *)g);    /* else it is the device's */
    return h;
}

static UINT WINAPI D_GetAdapterModeCountEx(IDirect3D9Ex *t, UINT a, const D3DDISPLAYMODEFILTER *f)
{
    (void)t;
    return a ? 0 : mode_n(f->Format, ~0u, NULL);
}
static HRESULT WINAPI D_EnumAdapterModesEx(IDirect3D9Ex *t, UINT a, const D3DDISPLAYMODEFILTER *f, UINT n, D3DDISPLAYMODEEX *o)
{
    (void)t;
    return a || mode_n(f->Format, n, o) <= n ? D3DERR_INVALIDCALL : D3D_OK;
}
static HRESULT WINAPI D_GetAdapterDisplayModeEx(IDirect3D9Ex *t, UINT a, D3DDISPLAYMODEEX *o, D3DDISPLAYROTATION *r)
{
    (void)t;
    if (a) return D3DERR_INVALIDCALL;
    mode_now(o);
    if (r) *r = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}
static HRESULT WINAPI D_CreateDeviceEx(IDirect3D9Ex *t, UINT a, D3DDEVTYPE k, HWND w, DWORD f, D3DPRESENT_PARAMETERS *pp,
                                       D3DDISPLAYMODEEX *m, IDirect3DDevice9Ex **o)
{
    GROUP *g;
    HRESULT h;
    *o = NULL;
    if (a) return D3DERR_INVALIDCALL;
    g = new_group(w);
    if (!g) return E_OUTOFMEMORY;
    h = ID3DAdapter9_CreateDeviceEx(adapter, a, k, w, f, pp, m, t, (ID3DPresentGroup *)g, o);
    if (FAILED(h)) G_Release((ID3DPresentGroup *)g);
    return h;
}
static HRESULT WINAPI D_GetAdapterLUID(IDirect3D9Ex *t, UINT a, LUID *l)
{
    (void)t;
    if (a) return D3DERR_INVALIDCALL;
    l->LowPart = 1;
    l->HighPart = 0;
    return D3D_OK;
}

static IDirect3D9ExVtbl d3d_vtbl = {
    D_QueryInterface, D_AddRef, D_Release, D_RegisterSoftwareDevice, D_GetAdapterCount, D_GetAdapterIdentifier,
    D_GetAdapterModeCount, D_EnumAdapterModes, D_GetAdapterDisplayMode, D_CheckDeviceType, D_CheckDeviceFormat,
    D_CheckDeviceMultiSampleType, D_CheckDepthStencilMatch, D_CheckDeviceFormatConversion, D_GetDeviceCaps, D_GetAdapterMonitor,
    D_CreateDevice, D_GetAdapterModeCountEx, D_EnumAdapterModesEx, D_GetAdapterDisplayModeEx, D_CreateDeviceEx, D_GetAdapterLUID
};

static D3D *create(int ex)
{
    D3D *d;
    if (!start()) return NULL;
    d = get(sizeof(*d));
    if (d) { d->v = &d3d_vtbl; d->refs = 1; d->ex = ex; }
    return d;
}

/* no driver of nine's (a processor without SSE2): Wine's Direct3D 9 on OpenGL
   (../WINED3D), which any OpenGL and processor will do for */
static void *other(const char *name)
{
    static HMODULE m;
    if (!m) m = beside("GWD3D9W.DLL", 0);
    return m ? (void *)GetProcAddress(m, name) : NULL;
}

IDirect3D9 *WINAPI Direct3DCreate9(UINT v)
{
    IDirect3D9 *o = (IDirect3D9 *)create(0), *(WINAPI *f)(UINT);
    if (!o && (f = other("Direct3DCreate9")) != NULL) o = f(v);
    return o;
}

HRESULT WINAPI Direct3DCreate9Ex(UINT v, IDirect3D9Ex **o)
{
    HRESULT (WINAPI *f)(UINT, IDirect3D9Ex **);
    *o = (IDirect3D9Ex *)create(1);
    if (*o) return D3D_OK;
    f = other("Direct3DCreate9Ex");
    return f ? f(v, o) : D3DERR_NOTAVAILABLE;
}

int WINAPI D3DPERF_BeginEvent(D3DCOLOR c, LPCWSTR n) { (void)c; (void)n; return 0; }
int WINAPI D3DPERF_EndEvent(void) { return 0; }
DWORD WINAPI D3DPERF_GetStatus(void) { return 0; }
BOOL WINAPI D3DPERF_QueryRepeatFrame(void) { return FALSE; }
void WINAPI D3DPERF_SetMarker(D3DCOLOR c, LPCWSTR n) { (void)c; (void)n; }
void WINAPI D3DPERF_SetOptions(DWORD o) { (void)o; }
void WINAPI D3DPERF_SetRegion(D3DCOLOR c, LPCWSTR n) { (void)c; (void)n; }
void WINAPI DebugSetMute(void) { }
int WINAPI DebugSetLevel(void) { return 0; }

/* what D3DX and old programs ask the validator for: every shader is valid (nine checks it when it is made) */
static HRESULT WINAPI V_QueryInterface(void *t, REFIID r, void **o) { (void)r; *o = t; return S_OK; }
static ULONG WINAPI V_Ref(void *t) { (void)t; return 2; }
static HRESULT WINAPI V_Begin(void *t, void *cb, void *p, DWORD x) { (void)t; (void)cb; (void)p; (void)x; return S_OK; }
static HRESULT WINAPI V_Instruction(void *t, const char *f, UINT l, const DWORD *c, UINT n)
{
    (void)t; (void)f; (void)l; (void)c; (void)n;
    return S_OK;
}
static HRESULT WINAPI V_End(void *t) { (void)t; return S_OK; }
void *WINAPI Direct3DShaderValidatorCreate9(void)
{
    static void *const vtbl[6] = { V_QueryInterface, V_Ref, V_Ref, V_Begin, V_Instruction, V_End };
    static const void *obj = vtbl;
    return &obj;
}

BOOL WINAPI GwD3D9Entry(HINSTANCE h, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        self = h;
        InitializeCriticalSection(&lk);
    }
    return TRUE;
}

/* pacing as in the OpenGL and Vulkan drivers */
#include "GWPACE.C"
