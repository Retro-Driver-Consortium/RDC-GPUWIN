/*
 * GW3D.C - GW3D.EXE (WVB3D.EXE in WINVBE), the 3D test: the same scene
 * through OpenGL 1, OpenGL with GLSL, OpenGL 4 with tessellation, Vulkan and
 * Direct3D 7 to 12, in a window or full screen, with the pictures a
 * second, the version and the device each interface has.
 *
 *   GW3D            the window
 *   GW3D /P<n>      with page n (0: OpenGL 1 ... 17: Report)
 *   GW3D /AUTO[:n]  runs every page for n seconds (3), writes the report to
 *                   GW3D.LOG beside the program (else in the temporary
 *                   folder) and to COM1, and ends
 *   GW3D /SIMD      for the installation of the driver: installs the WINSIMD
 *                   beside the program where this Windows needs it, and ends
 *
 * Every interface is looked up at run time, so the program starts on every
 * Windows from NT 3.1 and 95 on and says what is missing. No C runtime.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include "GW3D.H"
#include "GWSIMD.H"
#include "GWWINVER.H"
#define UI_TITLE APP_TITLE
#define UI_SHADOWNOTE ""
#ifdef GW3D_WINVBE
#include "wvbui.h"
#else
#define UI_THEMED
#include "../PANEL/GWUI.H"
#include "../PANEL/GWTHEME.H"
#endif

enum { PG_GL1, PG_GL2, PG_GL4, PG_ES, PG_VK, PG_CL, PG_DD, PG_D3D3, PG_D3D5, PG_D3D6, PG_D3D7, PG_D3D8, PG_D3D9, PG_D3D10, PG_D3D11,
       PG_D3D12, PG_AL, PG_REPORT, NPAGES };
static UIPAGE pages[NPAGES] = {
    { "OpenGL &1", "OpenGL 1: lights, texture, display lists", UIC_3D, 0 },
    { "OpenGL &GLSL", "OpenGL with GLSL shaders", UIC_3D, 0 },
    { "OpenGL &4", "OpenGL 4: tessellation and geometry shaders", UIC_3D, 0 },
    { "OpenGL &ES", "OpenGL ES: EGL and shaders of the ES language", UIC_3D, 0 },
    { "&Vulkan", "Vulkan", UIC_3D, 0 },
    { "Open&CL", "OpenCL: a kernel follows a ray for each pixel", UIC_3D, 0 },
    { "&DirectDraw", "DirectDraw: colour fills and stretched copies", UIC_3D, 0 },
    { "Direct3D &3", "Direct3D 3: execute buffers", UIC_3D, 0 },
    { "Direct3D &5", "Direct3D 5: DrawIndexedPrimitive", UIC_3D, 0 },
    { "Direct3D &6", "Direct3D 6: vertex buffers, texture stages", UIC_3D, 0 },
    { "Direct3D &7", "Direct3D 7", UIC_3D, 0 },
    { "Direct3D &8", "Direct3D 8", UIC_3D, 0 },
    { "Direct3D &9", "Direct3D 9: vertex and pixel shaders", UIC_3D, 0 },
    { "Direct3D 1&0", "Direct3D 10: shader model 4", UIC_3D, 0 },
    { "Direct3D 11", "Direct3D 11", UIC_3D, 0 },
    { "Direct3D 12", "Direct3D 12", UIC_3D, 0 },
    { "OpenA&L", "OpenAL: a sound goes around the listener", UIC_3D, 0 },
    { "&Report", "Report", UIC_INFO, 0 }
};
static const UICTL ctls[] = { { IDC_LOG, IDC_LOG, PG_REPORT }, { IDC_SAVE, IDC_SAVE, PG_REPORT } };
static const SCENE *const scenes[PG_REPORT] = { &s_gl1, &s_gl2, &s_gl4, &s_gles, &s_vk, &s_opencl, &s_ddraw, &s_d3d3, &s_d3d5, &s_d3d6,
                                                &s_d3d7, &s_d3d8, &s_d3d9, &s_d3d10, &s_d3d11, &s_d3d12, &s_openal };
static const char *const names[PG_REPORT] = { "OpenGL 1", "OpenGL GLSL", "OpenGL 4", "OpenGL ES", "Vulkan", "OpenCL", "DirectDraw", "Direct3D 3",
                                              "Direct3D 5", "Direct3D 6", "Direct3D 7", "Direct3D 8", "Direct3D 9", "Direct3D 10", "Direct3D 11",
                                              "Direct3D 12", "OpenAL" };

static HINSTANCE hinst;
static HWND dlg, full;
static int running = -1, start_page, quit;
static LARGE_INTEGER hz, t_start, t_rate;
static int frames, rate10;              /* pictures since t_rate; a second, times 10 */
static int first;                       /* the next picture is the first: it compiles the shaders, no rate */
static HANDLE com = INVALID_HANDLE_VALUE;
HWND view;
int vw, vh, vsync = 1;
char l_api[256], l_dev[256], l_note[256];

VTX cube[NCUBE], ring[NRING];
WORD cubei[NCUBEI], ringi[NRINGI];
DWORD tex[TEXN * TEXN];

/* ---------------- no C runtime ---------------- */

void *memset(void *d, int c, size_t n) { BYTE *p = d; while (n--) *p++ = (BYTE)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { BYTE *p = d; const BYTE *q = s; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n)
{
    const BYTE *p = a, *q = b;
    for (; n; n--, p++, q++) if (*p != *q) return *p < *q ? -1 : 1;
    return 0;
}
int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
const char *sfind(const char *s, const char *w)
{
    for (; *s; s++) {
        const char *a = s, *b = w;
        while (*b && *a == *b) a++, b++;
        if (!*b) return s;
    }
    return NULL;
}
int num(const char **s) { int n = 0; while (**s >= '0' && **s <= '9') n = n * 10 + *(*s)++ - '0'; return n; }

/* ---------------- the report ---------------- */

static char report[16384];
static int nreport;
static int one;                         /* this process draws one page of an automatic run and adds it to the report */

/* lstrcpynA, which NT 3.1 does not have */
static void copy_text(char *d, const char *s, int n)
{
    while (--n > 0 && *s) *d++ = *s++;
    *d = 0;
}

void say(char *line, const char *fmt, ...)
{
    char b[1100];
    va_list ap;
    va_start(ap, fmt);
    wvsprintfA(b, fmt, ap);             /* at most 1024 characters */
    va_end(ap);
    copy_text(line, b, 256);
}

void note(const char *fmt, ...)
{
    char b[1100];
    DWORD n;
    int i;
    va_list ap;
    va_start(ap, fmt);
    wvsprintfA(b, fmt, ap);
    va_end(ap);
    lstrcatA(b, "\r\n");
    if (com != INVALID_HANDLE_VALUE) WriteFile(com, b, slen(b), &n, NULL);
    OutputDebugStringA(b);
    for (i = 0; b[i] && nreport < (int)sizeof(report) - 1; i++) report[nreport++] = b[i];
    report[nreport] = 0;
}

/* ---------------- numbers ---------------- */

float m_sin(float x)
{
    double q = x * 0.15915494309189535, y;
    int n = (int)q;
    if (q < n) n--;
    y = (q - n) * 6.283185307179586;            /* 0 .. 2 pi */
    if (y > 4.71238898038469) y -= 6.283185307179586;
    else if (y > 1.5707963267948966) y = 3.141592653589793 - y;
    x = (float)(y * y);
    return (float)(y * (1 + x * (-1.0 / 6 + x * (1.0 / 120 + x * (-1.0 / 5040 + x * (1.0 / 362880))))));
}

float m_cos(float x) { return m_sin(x + 1.5707963267948966f); }

void m_mul(float *o, const float *a, const float *b)
{
    int c, r;
    for (c = 0; c < 4; c++)
        for (r = 0; r < 4; r++)
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

/* a camera at the origin that looks along -z; z01: depths from 0 to 1 */
void m_persp(float *o, float aspect, int z01, int flipy)
{
    const float f = 2.1f, zn = 1.0f, zf = 20.0f;
    int i;
    for (i = 0; i < 16; i++) o[i] = 0;
    o[0] = aspect > 1 ? f / aspect : f;
    o[5] = aspect > 1 ? f : f * aspect;
    if (flipy) o[5] = -o[5];
    o[10] = z01 ? zf / (zn - zf) : (zf + zn) / (zn - zf);
    o[14] = z01 ? zf * zn / (zn - zf) : 2 * zf * zn / (zn - zf);
    o[11] = -1;
}

void m_model(float *o, float t, int which)
{
    float a = which ? 0.9f + t * 0.5f : t * 0.9f, b = which ? t * 0.35f : t * 0.63f;
    float sa = m_sin(a), ca = m_cos(a), sb = m_sin(b), cb = m_cos(b);
    float ry[16] = { cb, 0, -sb, 0, 0, 1, 0, 0, sb, 0, cb, 0, 0, 0, 0, 1 };
    float rx[16] = { 1, 0, 0, 0, 0, ca, sa, 0, 0, -sa, ca, 0, 0, 0, 0, 1 };
    m_mul(o, rx, ry);
    o[14] = -5.2f;
}

static void make_scene(void)
{
    static const signed char face[6][9] = {     /* normal, right, up */
        { 0, 0, 1, 1, 0, 0, 0, 1, 0 }, { 0, 0, -1, -1, 0, 0, 0, 1, 0 }, { 1, 0, 0, 0, 0, -1, 0, 1, 0 },
        { -1, 0, 0, 0, 0, 1, 0, 1, 0 }, { 0, 1, 0, 1, 0, 0, 0, 0, -1 }, { 0, -1, 0, 1, 0, 0, 0, 0, 1 } };
    int i, j, k = 0, x, y;

    for (i = 0; i < 6; i++) {
        const signed char *f = face[i];
        for (j = 0; j < 4; j++) {
            VTX *v = &cube[i * 4 + j];
            float s = j == 1 || j == 2 ? 0.75f : -0.75f, u = j >= 2 ? 0.75f : -0.75f;
            v->nx = f[0]; v->ny = f[1]; v->nz = f[2];
            v->x = f[0] * 0.75f + f[3] * s + f[6] * u;
            v->y = f[1] * 0.75f + f[4] * s + f[7] * u;
            v->z = f[2] * 0.75f + f[5] * s + f[8] * u;
            v->u = s > 0; v->v = u < 0;
        }
        for (j = 0; j < 6; j++) cubei[k++] = (WORD)(i * 4 + "\0\1\2\0\2\3"[j]);
    }
    for (i = k = 0; i <= RINGN; i++)
        for (j = 0; j <= RINGM; j++) {
            VTX *v = &ring[k++];
            float a = 6.2831853f * i / RINGN, b = 6.2831853f * j / RINGM, c = m_cos(b);
            v->nx = c * m_cos(a); v->ny = c * m_sin(a); v->nz = m_sin(b);
            v->x = m_cos(a) * 1.85f + v->nx * 0.24f;
            v->y = m_sin(a) * 1.85f + v->ny * 0.24f;
            v->z = v->nz * 0.24f;
            v->u = 10.0f * i / RINGN; v->v = (float)j / RINGM;
        }
    for (i = k = 0; i < RINGN; i++)
        for (j = 0; j < RINGM; j++) {
            int a = i * (RINGM + 1) + j, b = a + RINGM + 1;
            ringi[k++] = (WORD)a; ringi[k++] = (WORD)b; ringi[k++] = (WORD)(a + 1);
            ringi[k++] = (WORD)(a + 1); ringi[k++] = (WORD)b; ringi[k++] = (WORD)(b + 1);
        }
    /* the texture: a circuit board with a chip */
    for (y = 0; y < TEXN; y++)
        for (x = 0; x < TEXN; x++) {
            int cx = x - 32, cy = y - 32, ax = cx < 0 ? -cx - 1 : cx, ay = cy < 0 ? -cy - 1 : cy, m = ax > ay ? ax : ay;
            DWORD c = ((x >> 3) + (y >> 3)) & 1 ? 0xFF1E5AA8 : 0xFF184A8C;
            if (m > 29) c = 0xFFE8ECF4;
            else if (m < 14) c = m > 11 ? 0xFF9AA4B4 : ax < 7 && ay < 2 ? 0xFFF4F4F4 : 0xFF20242E;
            else if (m < 19 && ((ax > ay ? y : x) & 3) < 2) c = 0xFFFFC840;
            tex[y * TEXN + x] = c;
        }
}

/* ---------------- the window of a scene ---------------- */

static LRESULT CALLBACK view_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(w, NULL); return 0;
    case WM_KEYDOWN:
    case WM_LBUTTONDOWN:
        if (w == full) PostMessageA(dlg, WM_COMMAND, IDC_FULL, 0);
        return 0;
    case WM_SETCURSOR:
        if (w == full) { SetCursor(NULL); return TRUE; }
        break;
    }
    return DefWindowProcA(w, m, wp, lp);
}

static void scene_stop(void)
{
    if (running >= 0) scenes[running]->stop();
    running = -1;
    if (view) DestroyWindow(view);
    view = NULL;
}

/* a new window each time: an OpenGL pixel format can be set only once */
static int scene_start(int p, int fullscreen)
{
    RECT r;
    HWND was = full;

    scene_stop();
    full = NULL;
    l_api[0] = l_dev[0] = l_note[0] = 0;
    frames = rate10 = 0;
    first = 1;
    if (fullscreen) {
        vw = GetSystemMetrics(SM_CXSCREEN);
        vh = GetSystemMetrics(SM_CYSCREEN);
        view = full = CreateWindowExA(WS_EX_TOPMOST, APP_NAME "VIEW", APP_TITLE, WS_POPUP | WS_VISIBLE, 0, 0, vw, vh, dlg,
                                      NULL, hinst, NULL);
        if (full) SetFocus(full);
    } else {
        GetWindowRect(GetDlgItem(dlg, IDC_VIEW), &r);
        MapWindowPoints(NULL, dlg, (POINT *)&r, 2);
        vw = r.right - r.left;
        vh = r.bottom - r.top;
        view = CreateWindowExA(0, APP_NAME "VIEW", "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, r.left, r.top, vw, vh, dlg,
                               NULL, hinst, NULL);
        if (was) SetFocus(dlg);
    }
    if (!view) return 0;
    UpdateWindow(view);
    QueryPerformanceCounter(&t_start);
    t_rate = t_start;
    if (scenes[p]->start()) {
        running = p;
        QueryPerformanceCounter(&t_start);
        t_rate = t_start;
        return 1;
    }
    scenes[p]->stop();
    DestroyWindow(view);
    view = full = NULL;
    return 0;
}

static float seconds(LARGE_INTEGER a, LARGE_INTEGER b) { return (float)((double)(b.QuadPart - a.QuadPart) / hz.QuadPart); }

/* "Wait for the monitor" where the interface did not wait by itself (DirectDraw without a
 * driver, the sound page): the rest of the monitor's period, slept in steps of 1 ms */
static void pace(void)
{
    static LARGE_INTEGER last;
    static UINT (WINAPI *begin)(UINT), (WINAPI *end)(UINT);
    static int asked;
    LARGE_INTEGER n;
    HMODULE m;
    HDC dc;
    float period;
    int rate;

    if (!asked) {
        asked = 1;
        m = LoadLibraryA("WINMM.DLL");
        if (m) {
            begin = (UINT (WINAPI *)(UINT))(void (*)(void))GetProcAddress(m, "timeBeginPeriod");
            end = (UINT (WINAPI *)(UINT))(void (*)(void))GetProcAddress(m, "timeEndPeriod");
        }
    }
    dc = GetDC(NULL);
    rate = GetDeviceCaps(dc, 116);      /* VREFRESH; 0 and 1 before Windows 98: not known */
    ReleaseDC(NULL, dc);
    period = 1.0f / (rate >= 40 && rate <= 1000 ? rate : 60);
    QueryPerformanceCounter(&n);
    if (seconds(last, n) < period * 0.8f) {
        if (begin && end) begin(1);
        while (seconds(last, n) < period) {
            Sleep(seconds(last, n) < period - 0.0015f ? 1 : 0);
            QueryPerformanceCounter(&n);
        }
        if (begin && end) end(1);
    }
    last = n;
}

/* one picture; 1: a new rate was measured */
static int scene_frame(void)
{
    LARGE_INTEGER n;
    float d;

    QueryPerformanceCounter(&n);
    if (!scenes[running]->frame(seconds(t_start, n))) {
        if (!l_note[0]) say(l_note, "The driver stopped drawing.");
        scene_stop();
        return 1;
    }
    if (vsync) pace();
    QueryPerformanceCounter(&n);
    if (first) {
        first = 0;
        t_rate = n;
        return 0;
    }
    frames++;
    d = seconds(t_rate, n);
    if (d < 1.0f) return 0;
    rate10 = (int)(frames * 10 / d + 0.5f);
    frames = 0;
    t_rate = n;
    return 1;
}

/* ---------------- the dialog ---------------- */

static void text_area(RECT *r)
{
    r->left = UX(UI_PX); r->top = UY(210); r->right = UX(UI_PX + UI_PAGEW); r->bottom = UY(236);
}

static void paint_page(HDC dc)
{
    HFONT f;
    char b[300];

    ui_frame(dlg, dc);
    f = UI_FONT(dlg);
    if (f) f = SelectObject(dc, f);
    if (ui_page < PG_REPORT) {
        if (running < 0) ui_fill(dc, UX(UI_PX), UY(50), UX(UI_PAGEW), UY(160), RGB(14, 18, 34));
        ui_textfit(dc, UX(UI_PX), UY(211), UX(UI_PAGEW), l_api[0] ? l_api : pages[ui_page].title, PB_TEXT);
        ui_textfit(dc, UX(UI_PX), UY(219), UX(UI_PAGEW), l_dev, PB_TEXT);
        if (running >= 0 && rate10)
            wsprintfA(b, "%d.%d pictures a second, %d x %d%s", rate10 / 10, rate10 % 10, vw, vh,
                      (LPSTR)(vsync ? ", with the monitor" : ""));
        else
            copy_text(b, l_note, sizeof(b));
        ui_textfit(dc, UX(UI_PX), UY(227), UX(UI_PAGEW), b, PB_GREY);
    }
    if (f) SelectObject(dc, f);
}

static void refresh_text(void)
{
    RECT r;
    text_area(&r);
    InvalidateRect(dlg, &r, TRUE);
    UpdateWindow(dlg);
}

static void show_page(int p, int fullscreen)
{
    HCURSOR c = SetCursor(LoadCursorA(NULL, (LPCSTR)IDC_WAIT));
    scene_stop();
    if (full) { DestroyWindow(full); full = NULL; }
    if (p != ui_page) ui_show(dlg, p);
    EnableWindow(GetDlgItem(dlg, IDC_FULL), p < PG_REPORT);
    EnableWindow(GetDlgItem(dlg, IDC_VSYNC), p < PG_REPORT);
    l_api[0] = l_dev[0] = l_note[0] = 0;
    if (p < PG_REPORT) {
        say(l_note, "Starting...");
        InvalidateRect(dlg, NULL, TRUE);
        UpdateWindow(dlg);
        scene_start(p, fullscreen);
        InvalidateRect(dlg, NULL, TRUE);
    } else
        SetDlgItemTextA(dlg, IDC_LOG, nreport ? report : "\"Run all\" draws the scene through every interface and "
                                                         "lists the results here.");
    SetCursor(c);
}

static void pump(void)
{
    MSG m;
    while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
        if (!IsDialogMessageA(dlg, &m)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
}

/* what is on the screen where the scene is: 1 the scene on its background,
   0 the background alone, -1 something else */
static int drawn(void)
{
    HDC dc = GetDC(view);
    int x, y, n = 0, back = 0;
    COLORREF c;
    for (y = 1; y < 24; y++)
        for (x = 1; x < 32; x++) {
            c = GetPixel(dc, vw * x / 32, vh * y / 24);
            if (c == CLR_INVALID) continue;
            if (GetRValue(c) > 50 || GetGValue(c) > 50 || GetBValue(c) > 70) n++;
            else if (GetBValue(c) > 16 && GetRValue(c) < 34) back++;
        }
    ReleaseDC(view, dc);
    return back < 150 ? -1 : n >= (running == PG_REPORT - 1 ? 8 : 25);        /* the last page, OpenAL, has little on it */
}

const char *simd_why(void)
{
    unsigned s = gw_simd();
    if (s & GW_SIMD_SSE2) return NULL;
    if (!(s & GW_SIMD_CPU)) return "this processor has none";
    if (s & GW_SIMD_OLD) return "the WINSIMD here is too old, install 1.3 or later";
    if (s & GW_SIMD_NEED) return "install WINSIMD 1.3 or later";
    return "it is off";
}

static void windows_line(void)
{
    char win[100];
    MEMORYSTATUS m;
    HDC dc = GetDC(NULL);
    SYSTEM_INFO si;
    m.dwLength = sizeof(m);
    GlobalMemoryStatus(&m);
    GetSystemInfo(&si);
    gw_winver(win);
    note("%s %s: %s, %d processor(s), %d MB", (LPSTR)APP_TITLE, (LPSTR)(sizeof(void *) == 8 ? "(64 bit)" : "(32 bit)"),
         (LPSTR)win, (int)si.dwNumberOfProcessors, (int)((m.dwTotalPhys + 1048575) >> 20));
    if (gw_simd() & GW_SIMD_SSE2)
        note("Processor: SSE2%s%s", (LPSTR)(gw_simd() & GW_SIMD_AVX ? " and AVX" : ""),
             (LPSTR)(gw_simd() & GW_SIMD_WINSIMD ? ", the registers kept by WINSIMD" : ""));
    else
        note("Processor: SSE2 cannot be used: %s", (LPSTR)simd_why());
    note("Desktop: %d x %d, %d bits a pixel, %d Hz", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
         GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES), GetDeviceCaps(dc, 116));
    ReleaseDC(NULL, dc);
}

/* every page for a few seconds; the number of those that failed */
static void save_default(HWND ask);

static int run_all(int secs)
{
    int p, ok = 0, bad = 0, k, best;
    LARGE_INTEGER a, b;

    nreport = 0;
    SetWindowPos(dlg, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);       /* its pictures are read from the screen */
    if (!one) windows_line();
    for (p = start_page < PG_REPORT ? start_page : 0; p < (one ? start_page + 1 : PG_REPORT) && !quit; p++) {
        save_default(NULL);                     /* what is known so far, should the next page end the program */
        note("%s: starting", names[p]);
        nreport -= slen(names[p]) + 12;         /* only for the serial line: where it stopped */
        report[nreport] = 0;
        show_page(p, 0);
        note("%s: %s", names[p], (LPSTR)(l_api[0] ? l_api : l_note[0] ? l_note : "not there"));
        if (l_dev[0]) note("    %s", (LPSTR)l_dev);
        if (running < 0) {
            if (l_api[0] && l_note[0]) note("    %s", (LPSTR)l_note);
            if (l_api[0]) bad++;
            continue;
        }
        for (k = 0; k < 4 && running >= 0; k++) /* the time begins after the first pictures, for which code is made */
            if (scene_frame()) refresh_text();
        frames = rate10 = 0;
        QueryPerformanceCounter(&t_rate);
        QueryPerformanceCounter(&a);
        best = 0;
        while (running >= 0) {
            if (scene_frame()) {
                refresh_text();
                if (rate10 > best) best = rate10;       /* the best second: Windows writes to the disk in another */
            }
            pump();
            QueryPerformanceCounter(&b);
            /* a slow processor: at least two pictures after the first */
            if (quit || (seconds(a, b) >= secs && (rate10 || frames > 1)) || seconds(a, b) > secs + 90) break;
        }
        if (quit) break;
        if (running >= 0) {
            rate10 = best ? best : (int)(frames * 10 / (seconds(a, b) + 0.001f) + 0.5f);
            /* DXVK makes the machine code beside the drawing: the first pictures may have the background only */
            while (!(k = drawn()) && running >= 0 && seconds(a, b) < secs + 90) {
                scene_frame();
                pump();
                QueryPerformanceCounter(&b);
            }
            note("    %d.%d pictures a second at %d x %d, %s", rate10 / 10, rate10 % 10, vw, vh,
                 (LPSTR)(k > 0 ? "the scene is there" : k ? "BUT SOMETHING ELSE IS THERE" : "BUT THE SCENE IS NOT THERE"));
            if (k > 0) ok++; else bad++;
        } else {
            note("    %s", (LPSTR)l_note);
            bad++;
        }
        scene_stop();
    }
    if (one) return bad ? 1 : ok ? 0 : 2;
    note("RESULT pass=%d fail=%d", ok, bad);
    SetWindowPos(dlg, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    return bad;
}

static void save_report(const char *path)
{
    static DWORD from = INVALID_FILE_SIZE;
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, one ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD n;
    if (h == INVALID_HANDLE_VALUE) return;
    if (one) {                          /* behind what the pages before wrote */
        if (from == INVALID_FILE_SIZE) from = GetFileSize(h, NULL);
        SetFilePointer(h, from, NULL, FILE_BEGIN);
    }
    WriteFile(h, report, nreport, &n, NULL);
    SetEndOfFile(h);
    CloseHandle(h);
}

static void add_report(void)            /* the parent of the pages: its line behind theirs */
{
    char p[MAX_PATH + 16], *q;
    HANDLE h;
    DWORD n;
    int i;
    for (i = 0; i < 2; i++) {
        if (i) GetTempPathA(MAX_PATH, p); else GetModuleFileNameA(NULL, p, MAX_PATH);
        for (q = p + slen(p); q > p && q[-1] != '\\'; q--) ;
        lstrcpyA(q, APP_NAME ".LOG");
        h = CreateFileA(p, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        SetFilePointer(h, 0, NULL, FILE_END);
        WriteFile(h, report, nreport, &n, NULL);
        CloseHandle(h);
        break;
    }
}

/* a driver that crashes: where, into the report */
static LONG WINAPI crash(EXCEPTION_POINTERS *e)
{
    MEMORY_BASIC_INFORMATION m;
    char name[MAX_PATH], *q;
    BYTE *at = e->ExceptionRecord->ExceptionAddress;
#ifdef _WIN64
    ULONG_PTR *sp = (ULONG_PTR *)e->ContextRecord->Rsp;
#else
    ULONG_PTR *sp = (ULONG_PTR *)e->ContextRecord->Esp;
#endif
    int i, n = 0;

    for (i = -1; i < 600 && n < 24; i++) {      /* the address, then what looks like return addresses */
        BYTE *a = i < 0 ? at : IsBadReadPtr(sp + i, sizeof(*sp)) ? NULL : (BYTE *)sp[i];
        if (i < 0 && (!a || !VirtualQuery(a, &m, sizeof(m)) || m.State != MEM_COMMIT)) {
            note("STOPPED: exception %08lX at %08lX, where nothing is", e->ExceptionRecord->ExceptionCode, (DWORD)(ULONG_PTR)a);
            continue;
        }
        if (!a || !VirtualQuery(a, &m, sizeof(m)) || m.State != MEM_COMMIT || !(m.Protect & 0xF0 || GetVersion() & 0x80000000)) continue;      /* 9x tells no execute rights */
        name[0] = 0;
        GetModuleFileNameA((HMODULE)m.AllocationBase, name, sizeof(name));
        if (!name[0] && i >= 0) continue;
        for (q = name + slen(name); q > name && q[-1] != '\\'; q--) ;
        if (i < 0) note("STOPPED: exception %08lX at %s+%lX", e->ExceptionRecord->ExceptionCode, (LPSTR)(name[0] ? q : "?"),
                        (DWORD)(a - (BYTE *)m.AllocationBase));
        else note("    %s+%lX", (LPSTR)q, (DWORD)(a - (BYTE *)m.AllocationBase));
        n++;
    }
    if (!n) note("STOPPED: exception %08lX at %08lX", e->ExceptionRecord->ExceptionCode, (DWORD)(ULONG_PTR)at);
    save_default(NULL);
    return one ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;       /* an automatic run goes on without a message box */
}

static void save_default(HWND ask)
{
    char p[MAX_PATH + 16], *q;
    int i;
    for (i = 0; i < 2; i++) {
        if (i) GetTempPathA(MAX_PATH, p); else GetModuleFileNameA(NULL, p, MAX_PATH);
        for (q = p + slen(p); q > p && q[-1] != '\\'; q--) ;
        lstrcpyA(q, APP_NAME ".LOG");
        save_report(p);
        if (GetFileAttributesA(p) != 0xFFFFFFFF) break;
    }
    if (ask) MessageBoxA(ask, i < 2 ? p : "The report could not be written.", APP_TITLE, MB_OK | MB_ICONINFORMATION);
}

static void draw_item(HWND d, DRAWITEMSTRUCT *di)
{
    HDC dc = di->hDC;
    HFONT f = UI_FONT(d);
    int id = (int)di->CtlID;
    char b[40];

    if (f) f = SelectObject(dc, f);
    if (id >= UI_NAVID && id < UI_NAVID + NPAGES)
        ui_navitem(dc, &di->rcItem, id - UI_NAVID, di->itemState & ODS_SELECTED, di->itemState & ODS_FOCUS);
    else {
        b[0] = 0;
        GetWindowTextA(di->hwndItem, b, sizeof(b));
        ui_button(dc, &di->rcItem, id, b, id == IDC_ALL, di->itemState & ODS_SELECTED, di->itemState & ODS_FOCUS,
                  di->itemState & ODS_DISABLED);
    }
    if (f) SelectObject(dc, f);
}

static INT_PTR CALLBACK main_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    int id;
    switch (msg) {
    case WM_INITDIALOG:
        dlg = d;
        SendMessageA(d, WM_SETICON, 1, (LPARAM)LoadIconA(hinst, MAKEINTRESOURCEA(IDI_APP)));
        lstrcpyA(ui_sub, "One scene through every 3D interface");
        ui_init(d, pages, NPAGES, ctls, sizeof(ctls) / sizeof(ctls[0]));
        ui_arrange(d);
        CheckDlgButton(d, IDC_VSYNC, vsync);
        ui_page = -1;
        return TRUE;
    case WM_ERASEBKGND:
        if (ui_page >= 0) paint_page((HDC)wp);
        return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wp, PB_WHITE);
        SetTextColor((HDC)wp, ui_ink(PB_TEXT));
        return (INT_PTR)GetStockObject(WHITE_BRUSH);
    case WM_DRAWITEM:
        draw_item(d, (DRAWITEMSTRUCT *)lp);
        return TRUE;
    case DM_GETDEFID:                       /* Enter: the button that has the focus, else "Run all" */
        id = GetFocus() ? GetDlgCtrlID(GetFocus()) : 0;
        if (id != IDC_FULL && id != IDC_SAVE && id != IDCANCEL) id = ui_page < PG_REPORT ? IDC_ALL : IDCANCEL;
        SetWindowLongPtrA(d, DWLP_MSGRESULT, MAKELONG(id, DC_HASDEFID));
        return TRUE;
    case WM_COMMAND:
        id = LOWORD(wp);
        if (id >= UI_NAVID && id < UI_NAVID + NPAGES) {
            show_page(id - UI_NAVID, 0);
            return TRUE;
        }
        switch (id) {
        case IDC_FULL:
            show_page(ui_page, !full);
            return TRUE;
        case IDC_VSYNC:
            vsync = IsDlgButtonChecked(d, IDC_VSYNC) == BST_CHECKED;
            if (ui_page < PG_REPORT) show_page(ui_page, 0);
            return TRUE;
        case IDC_ALL:
            run_all(3);
            if (!quit) show_page(PG_REPORT, 0);
            return TRUE;
        case IDC_SAVE:
            save_default(d);
            return TRUE;
        case IDCANCEL:
            quit = 1;
            return TRUE;
        }
        break;
    case WM_CLOSE:
        quit = 1;
        return TRUE;
    }
    return FALSE;
}

/* /SIMD: once after the driver was installed on Windows 95 or 98. Where
   Windows does not keep the SSE registers of each thread, and no WINSIMD of
   version 1.3 or later does it either, the one beside this program is
   installed. */
static void simd_setup(void)
{
    char p[MAX_PATH + 24], *q;
    unsigned s = gw_simd();
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD rc = 1;

    if (!(s & GW_SIMD_CPU) || !(s & GW_SIMD_NEED) || s & GW_SIMD_WINSIMD) return;
    GetModuleFileNameA(NULL, p, MAX_PATH);
    for (q = p + slen(p); q > p && q[-1] != '\\'; q--) ;
    lstrcpyA(q, "WINSIMD.EXE");
    if (GetFileAttributesA(p) == 0xFFFFFFFF) return;
    lstrcatA(p, " /silent");
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;          /* a console program */
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessA(NULL, p, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return;
    WaitForSingleObject(pi.hProcess, 60000);
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (!rc && MessageBoxA(NULL, "WINSIMD was installed. OpenGL 4.6, Vulkan and Direct3D 9 can use the processor's "
                           "SSE2 registers after the next restart of Windows.\n\nRestart Windows now?",
                           APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES)
        ExitWindowsEx(EWX_REBOOT, 0);
}

/* /AUTO: each page in a process of its own. The renderers keep hundreds of megabytes, too much
   together for an old Windows, and one that crashes does not end the run */
static int every_page(int secs)
{
    char self[MAX_PATH], c[MAX_PATH + 40];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD rc;
    int p, ok = 0, bad = 0;

    windows_line();
    save_default(NULL);
    GetModuleFileNameA(NULL, self, sizeof(self));
    for (p = start_page < PG_REPORT ? start_page : 0; p < PG_REPORT; p++) {
        wsprintfA(c, APP_NAME " /o%d:%d", p, secs);      /* the program's path apart: NT 3.1 knows no quotation marks */
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        rc = 3;
        if (CreateProcessA(self, c, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, INFINITE);
            GetExitCodeProcess(pi.hProcess, &rc);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (!rc) ok++; else if (rc != 2) bad++;
        if (rc > 2) {                   /* it said nothing itself */
            nreport = 0;
            note("%s: ended by itself, code %08X", names[p], (unsigned)rc);
            add_report();
        }
    }
    nreport = 0;
    note("RESULT pass=%d fail=%d", ok, bad);
    add_report();
    return bad;
}

void __stdcall gw3d_start(void)
{
    const char *c = GetCommandLineA();
    int automatic = 0, theme = -1, ret = 0;
    WNDCLASSA wc;
    MSG m;

    hinst = GetModuleHandleA(NULL);
    {   /* XP and later paint an empty copy over a window that is busy for five seconds, as with the first
           picture of a slow processor */
        void (WINAPI *real)(void) = (void (WINAPI *)(void))(void *)GetProcAddress(GetModuleHandleA("USER32.DLL"), "DisableProcessWindowsGhosting");
        if (real) real();
    }
    if (*c == '"') { for (c++; *c && *c != '"'; c++) ; }       /* the program's own name */
    else while (*c && *c != ' ') c++;
    for (; *c; c++)
        if (*c == '/' || *c == '-') {
            int k = c[1] | 32;
            const char *q = c + 2;
            if (k == 's' && (*q | 32) == 'i') { simd_setup(); ExitProcess(0); }
            if (k == 'p' && *q >= '0' && *q <= '9') { start_page = num(&q); if (start_page >= NPAGES) start_page = 0; }
            else if (k == 'v' && *q >= '0' && *q <= '5') theme = *q - '0';
            else if (k == 'n') vsync = 0;
            else if (k == 'o') {
                one = 1;
                start_page = num(&q);
                automatic = *q == ':' ? q++, num(&q) : 3;
                if (start_page >= PG_REPORT) ExitProcess(2);
            } else if (k == 'a') {
                automatic = 3;
                while (*q && *q != ':' && *q != ' ') q++;
                if (*q++ == ':' && *q >= '0' && *q <= '9') automatic = num(&q);
            }
        }
#ifndef GW3D_WINVBE
    ui_th = &themes[theme >= 0 ? theme : GW_PANEL_VENDOR];
#else
    (void)theme;
#endif
    if (automatic && !one) ExitProcess(every_page(automatic));
    SetUnhandledExceptionFilter(crash);
    QueryPerformanceFrequency(&hz);
    if (!hz.QuadPart) hz.QuadPart = 1;
    make_scene();
    memset(&wc, 0, sizeof(wc));
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = view_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.lpszClassName = APP_NAME "VIEW";
    RegisterClassA(&wc);
    if (CreateDialogParamA(hinst, MAKEINTRESOURCEA(IDD_MAIN), NULL, main_proc, 0)) {
        if (automatic) {
            com = CreateFileA("COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            vsync = 0;
            ShowWindow(dlg, SW_SHOWNORMAL);
            ret = run_all(automatic);
            save_default(NULL);
            quit = 1;
        } else {
            ShowWindow(dlg, SW_SHOWNORMAL);
            show_page(start_page, 0);
            SetFocus(GetDlgItem(dlg, UI_NAVID + start_page));
        }
        while (!quit) {
            pump();
            if (running >= 0 && !IsIconic(dlg)) {
                if (scene_frame()) refresh_text();
            } else if (!quit)
                WaitMessage();
        }
        scene_stop();
        ui_done();
        DestroyWindow(dlg);
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) ;
    }
    ExitProcess(ret);
}
