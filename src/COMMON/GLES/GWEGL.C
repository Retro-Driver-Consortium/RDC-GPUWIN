/*
 * GWEGL.C - LIBEGL.DLL: EGL 1.5 on wgl. Displays are the screen; the
 * configurations are the pixel formats with OpenGL; a window's surface is its
 * device context, a pbuffer a window nobody sees. Contexts are OpenGL ES ones
 * where the driver makes them (WGL_EXT_create_context_es2_profile), else
 * OpenGL's with GWGLES.C in between, and OpenGL ones after eglBindAPI.
 *
 * No C runtime; imports of Windows NT 3.1.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef EGLAPI
#define KHRONOS_STATIC 1
#include <EGL/egl.h>
#include <EGL/eglext.h>

#define MAXCFG 64
typedef struct { int pf; BYTE r, g, b, a, depth, stencil, bits, dbl, accel; HWND wnd; HDC dc; } CFG;
typedef struct SURF { DWORD magic; CFG *c; HWND wnd; HDC dc; int own, w, h, ival; LONG refs; int tex; struct SURF *next; } SURF;
typedef struct CTX { DWORD magic; CFG *c; HGLRC rc; EGLenum api; int major, minor, es; LONG refs; struct CTX *next; } CTX;
typedef struct { EGLint err; EGLenum api; SURF *draw, *read; CTX *ctx[2]; } TLS;
#define M_SURF 0x46525553
#define M_CTX 0x20585443

static HINSTANCE self;
static CRITICAL_SECTION lk;
static DWORD tls;
static CFG cfg[MAXCFG];
static int ncfg, up;
static SURF *surfs;
static CTX *ctxs;
static int native = -1;                 /* the context is one of OpenGL ES */
static HMODULE ogl;

void *memset(void *d, int c, size_t n) { BYTE *p = d; while (n--) *p++ = (BYTE)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { BYTE *p = d; const BYTE *q = s; while (n--) *p++ = *q++; return d; }

#define P(n) static __typeof__(&n) p_##n
P(DescribePixelFormat); P(SetPixelFormat); P(GetPixelFormat); P(SwapBuffers);
P(wglCreateContext); P(wglMakeCurrent); P(wglDeleteContext); P(wglGetProcAddress); P(wglShareLists);
static HGLRC (WINAPI *p_attribs)(HDC, HGLRC, const int *);
static BOOL (WINAPI *p_interval)(int);
static const char *(WINAPI *p_exts)(HDC);

static void *get(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void put(void *p) { HeapFree(GetProcessHeap(), 0, p); }

static TLS *me(void)
{
    TLS *t = TlsGetValue(tls);
    if (!t) {
        t = get(sizeof(*t));
        if (!t) ExitProcess(1);
        t->err = EGL_SUCCESS;
        t->api = EGL_OPENGL_ES_API;
        TlsSetValue(tls, t);
    }
    return t;
}
static EGLBoolean ok(void) { me()->err = EGL_SUCCESS; return EGL_TRUE; }
static int fail(EGLint e) { me()->err = e; return 0; }

static int has(const char *list, const char *w)
{
    int n = lstrlenA(w), i;
    for (; list && *list; list++) {
        for (i = 0; i < n && list[i] == w[i]; i++) ;
        if (i == n && (!list[n] || list[n] == ' ')) return 1;
        while (*list && *list != ' ') list++;
        if (!*list) break;
    }
    return 0;
}

static HWND hidden(int w, int h)
{
    static int reg;
    if (!reg) {
        WNDCLASSA c;
        memset(&c, 0, sizeof(c));
        c.style = CS_OWNDC;
        c.lpfnWndProc = DefWindowProcA;
        c.hInstance = self;
        c.lpszClassName = "GwEglWnd";
        RegisterClassA(&c);
        reg = 1;
    }
    return CreateWindowExA(0, "GwEglWnd", "", WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, w, h, NULL, NULL, self, NULL);
}

static int functions(void)
{
    HMODULE g = GetModuleHandleA("GDI32.DLL");
    if (ogl) return 1;
    ogl = LoadLibraryA("OPENGL32.DLL");
    if (!ogl) return 0;
#define F(n) p_##n = (void *)GetProcAddress(ogl, #n);
    F(wglCreateContext) F(wglMakeCurrent) F(wglDeleteContext) F(wglGetProcAddress) F(wglShareLists)
#undef F
    /* NT 3.1 and the first 95 have these in OPENGL32.DLL only */
#define F(n) p_##n = (void *)GetProcAddress(g, #n); if (!p_##n) p_##n = (void *)GetProcAddress(ogl, "wgl" #n);
    F(DescribePixelFormat) F(SetPixelFormat) F(GetPixelFormat) F(SwapBuffers)
#undef F
    if (p_wglCreateContext && p_wglMakeCurrent && p_wglDeleteContext && p_DescribePixelFormat && p_SetPixelFormat && p_SwapBuffers) return 1;
    FreeLibrary(ogl);
    ogl = NULL;
    return 0;
}

/* the hidden window of a configuration: contexts are made on it */
static HDC cfg_dc(CFG *c)
{
    PIXELFORMATDESCRIPTOR f;
    if (c->dc) return c->dc;
    c->wnd = hidden(16, 16);
    c->dc = c->wnd ? GetDC(c->wnd) : NULL;
    if (c->dc) {
        p_DescribePixelFormat(c->dc, c->pf, sizeof(f), &f);
        if (!p_SetPixelFormat(c->dc, c->pf, &f)) {
            ReleaseDC(c->wnd, c->dc);
            DestroyWindow(c->wnd);
            c->dc = NULL;
            c->wnd = NULL;
        }
    }
    return c->dc;
}

static int start(void)
{
    PIXELFORMATDESCRIPTOR f;
    HWND w;
    HDC dc;
    HGLRC rc;
    int i, k, n;

    if (up) return 1;
    if (!functions()) return 0;
    w = hidden(16, 16);
    dc = w ? GetDC(w) : NULL;
    if (!dc) return 0;
    n = p_DescribePixelFormat(dc, 1, sizeof(f), &f);
    for (i = 1; i <= n && ncfg < MAXCFG; i++) {
        CFG *c = &cfg[ncfg];
        memset(&f, 0, sizeof(f));
        if (!p_DescribePixelFormat(dc, i, sizeof(f), &f)) continue;
        if (!(f.dwFlags & PFD_SUPPORT_OPENGL) || !(f.dwFlags & PFD_DRAW_TO_WINDOW) || f.iPixelType != PFD_TYPE_RGBA || f.cAccumBits > 64) continue;
        if ((f.dwFlags & PFD_GENERIC_FORMAT) && !(f.dwFlags & PFD_GENERIC_ACCELERATED) && ncfg && cfg[0].accel) continue;
        c->pf = i;
        c->r = f.cRedBits; c->g = f.cGreenBits; c->b = f.cBlueBits; c->a = f.cAlphaBits;
        c->bits = (BYTE)(c->r + c->g + c->b + c->a);
        c->depth = f.cDepthBits; c->stencil = f.cStencilBits;
        c->dbl = (f.dwFlags & PFD_DOUBLEBUFFER) != 0;
        c->accel = !(f.dwFlags & PFD_GENERIC_FORMAT) || (f.dwFlags & PFD_GENERIC_ACCELERATED) != 0;
        for (k = 0; k < ncfg; k++)      /* the same with other extras: once */
            if (cfg[k].r == c->r && cfg[k].g == c->g && cfg[k].b == c->b && cfg[k].a == c->a && cfg[k].depth == c->depth &&
                cfg[k].stencil == c->stencil && cfg[k].dbl == c->dbl) break;
        if (k == ncfg) ncfg++; else memset(c, 0, sizeof(*c));
    }
    ReleaseDC(w, dc);
    DestroyWindow(w);
    if (!ncfg || !cfg_dc(&cfg[0])) return 0;
    rc = p_wglCreateContext(cfg[0].dc);
    if (!rc || !p_wglMakeCurrent(cfg[0].dc, rc)) return 0;
    if (p_wglGetProcAddress) {
        const char *e;
        p_exts = (void *)p_wglGetProcAddress("wglGetExtensionsStringARB");
        p_interval = (void *)p_wglGetProcAddress("wglSwapIntervalEXT");
        p_attribs = (void *)p_wglGetProcAddress("wglCreateContextAttribsARB");
        e = p_exts ? p_exts(cfg[0].dc) : NULL;
        native = p_attribs && has(e, "WGL_EXT_create_context_es2_profile");
    }
    if (native < 0) native = 0;
    p_wglMakeCurrent(NULL, NULL);
    p_wglDeleteContext(rc);
    up = 1;
    return 1;
}

__declspec(dllexport) int WINAPI GwEglNative(void)
{
    TLS *t = me();
    return native > 0 && t->ctx[0] && t->ctx[0]->es;
}

/* ---- handles ---- */

#define DPY ((EGLDisplay)1)
#define ENTER(d, no) if ((d) != DPY) { fail(EGL_BAD_DISPLAY); return no; } if (!up) { fail(EGL_NOT_INITIALIZED); return no; }

static CFG *cfg_of(EGLConfig c)
{
    int i = (int)(INT_PTR)c;
    return i >= 1 && i <= ncfg ? &cfg[i - 1] : NULL;
}
static SURF *surf_of(EGLSurface s)
{
    SURF *p;
    for (p = surfs; p && p != (SURF *)s; p = p->next) ;
    return p;
}
static CTX *ctx_of(EGLContext c)
{
    CTX *p;
    for (p = ctxs; p && p != (CTX *)c; p = p->next) ;
    return p;
}

static void surf_drop(SURF *s)
{
    if (!s || InterlockedDecrement(&s->refs) > 0) return;
    if (s->refs > 0) return;            /* NT 3.x: the function only tells the sign */
    if (IsWindow(s->wnd)) ReleaseDC(s->wnd, s->dc);
    if (s->own) DestroyWindow(s->wnd);
    put(s);
}
static void ctx_drop(CTX *c)
{
    if (!c) return;
    InterlockedDecrement(&c->refs);
    if (c->refs > 0) return;
    p_wglDeleteContext(c->rc);
    put(c);
}

/* ---- displays ---- */

EGLint EGLAPIENTRY eglGetError(void) { TLS *t = me(); EGLint e = t->err; t->err = EGL_SUCCESS; return e; }
EGLDisplay EGLAPIENTRY eglGetDisplay(EGLNativeDisplayType d) { (void)d; ok(); return DPY; }
EGLDisplay EGLAPIENTRY eglGetPlatformDisplay(EGLenum p, void *d, const EGLAttrib *a) { (void)p; (void)d; (void)a; ok(); return DPY; }

EGLBoolean EGLAPIENTRY eglInitialize(EGLDisplay d, EGLint *major, EGLint *minor)
{
    int r;
    if (d != DPY) return fail(EGL_BAD_DISPLAY);
    EnterCriticalSection(&lk);
    r = start();
    LeaveCriticalSection(&lk);
    if (!r) return fail(EGL_NOT_INITIALIZED);
    if (major) *major = 1;
    if (minor) *minor = 5;
    return ok();
}

EGLBoolean EGLAPIENTRY eglTerminate(EGLDisplay d)
{
    if (d != DPY) return fail(EGL_BAD_DISPLAY);
    EnterCriticalSection(&lk);
    while (surfs) { SURF *s = surfs; surfs = s->next; surf_drop(s); }
    while (ctxs) { CTX *c = ctxs; ctxs = c->next; ctx_drop(c); }
    LeaveCriticalSection(&lk);
    return ok();
}

const char *EGLAPIENTRY eglQueryString(EGLDisplay d, EGLint n)
{
    if (d == EGL_NO_DISPLAY && n == EGL_EXTENSIONS) return "EGL_EXT_client_extensions EGL_EXT_platform_base EGL_KHR_client_get_all_proc_addresses";
    ENTER(d, NULL)
    ok();
    switch (n) {
    case EGL_VENDOR: return "Retro-Driver-Consortium";
    case EGL_VERSION: return "1.5 GPUWIN";
    case EGL_CLIENT_APIS: return "OpenGL_ES OpenGL";
    case EGL_EXTENSIONS: return "EGL_KHR_create_context EGL_KHR_fence_sync EGL_KHR_get_all_proc_addresses EGL_KHR_surfaceless_context EGL_KHR_wait_sync";
    }
    fail(EGL_BAD_PARAMETER);
    return NULL;
}

/* ---- configurations ---- */

static EGLint value(CFG *c, EGLint a)
{
    int es = EGL_OPENGL_BIT | EGL_OPENGL_ES_BIT | EGL_OPENGL_ES2_BIT | (native > 0 ? EGL_OPENGL_ES3_BIT : 0);
    switch (a) {
    case EGL_BUFFER_SIZE: return c->bits;
    case EGL_RED_SIZE: return c->r;
    case EGL_GREEN_SIZE: return c->g;
    case EGL_BLUE_SIZE: return c->b;
    case EGL_ALPHA_SIZE: return c->a;
    case EGL_DEPTH_SIZE: return c->depth;
    case EGL_STENCIL_SIZE: return c->stencil;
    case EGL_CONFIG_ID: return (EGLint)(c - cfg) + 1;
    case EGL_CONFIG_CAVEAT: return c->accel ? EGL_NONE : EGL_SLOW_CONFIG;
    case EGL_COLOR_BUFFER_TYPE: return EGL_RGB_BUFFER;
    case EGL_RENDERABLE_TYPE: case EGL_CONFORMANT: return es;
    case EGL_SURFACE_TYPE: return EGL_WINDOW_BIT | EGL_PBUFFER_BIT;
    case EGL_NATIVE_RENDERABLE: return EGL_FALSE;
    case EGL_NATIVE_VISUAL_ID: return c->pf;
    case EGL_MAX_PBUFFER_WIDTH: case EGL_MAX_PBUFFER_HEIGHT: return 4096;
    case EGL_MAX_PBUFFER_PIXELS: return 4096 * 4096;
    case EGL_MAX_SWAP_INTERVAL: return p_interval ? 4 : 1;
    case EGL_BIND_TO_TEXTURE_RGB: case EGL_BIND_TO_TEXTURE_RGBA: return EGL_TRUE;
    case EGL_TRANSPARENT_TYPE: return EGL_NONE;
    }
    return 0;           /* level, samples, minimal interval, luminance, transparent colours */
}

EGLBoolean EGLAPIENTRY eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint a, EGLint *v)
{
    CFG *p;
    ENTER(d, EGL_FALSE)
    p = cfg_of(c);
    if (!p) return fail(EGL_BAD_CONFIG);
    if (!v) return fail(EGL_BAD_PARAMETER);
    *v = value(p, a);
    return ok();
}

EGLBoolean EGLAPIENTRY eglGetConfigs(EGLDisplay d, EGLConfig *o, EGLint size, EGLint *n)
{
    int i;
    ENTER(d, EGL_FALSE)
    if (!n) return fail(EGL_BAD_PARAMETER);
    for (i = 0; o && i < ncfg && i < size; i++) o[i] = (EGLConfig)(INT_PTR)(i + 1);
    *n = o ? i : ncfg;
    return ok();
}

EGLBoolean EGLAPIENTRY eglChooseConfig(EGLDisplay d, const EGLint *a, EGLConfig *o, EGLint size, EGLint *n)
{
    int i, k, fit[MAXCFG], score[MAXCFG], m = 0, rgb = 0;
    const EGLint *p;
    ENTER(d, EGL_FALSE)
    if (!n) return fail(EGL_BAD_PARAMETER);
    for (i = 0; i < ncfg; i++) {
        int good = 1, surface = EGL_WINDOW_BIT, render = EGL_OPENGL_ES_BIT;
        for (p = a; p && *p != EGL_NONE; p += 2) {
            EGLint v = value(&cfg[i], p[0]), w = p[1];
            if (p[0] == EGL_SURFACE_TYPE) { surface = w; continue; }
            if (p[0] == EGL_RENDERABLE_TYPE) { render = w; continue; }
            if (w == EGL_DONT_CARE || p[0] == EGL_MATCH_NATIVE_PIXMAP || p[0] == EGL_MAX_PBUFFER_WIDTH || p[0] == EGL_MAX_PBUFFER_HEIGHT ||
                p[0] == EGL_MAX_PBUFFER_PIXELS || p[0] == EGL_NATIVE_VISUAL_ID) continue;
            switch (p[0]) {
            case EGL_RED_SIZE: case EGL_GREEN_SIZE: case EGL_BLUE_SIZE: case EGL_ALPHA_SIZE: if (w > 0) rgb = 1;    /* fall through */
            case EGL_BUFFER_SIZE: case EGL_DEPTH_SIZE: case EGL_STENCIL_SIZE: case EGL_SAMPLES: case EGL_SAMPLE_BUFFERS:
                good &= v >= w; break;
            case EGL_CONFORMANT: good &= (v & w) == w; break;
            case EGL_BIND_TO_TEXTURE_RGB: case EGL_BIND_TO_TEXTURE_RGBA: case EGL_MIN_SWAP_INTERVAL: case EGL_MAX_SWAP_INTERVAL: break;
            default: good &= v == w;
            }
        }
        if (surface != EGL_DONT_CARE) good &= (value(&cfg[i], EGL_SURFACE_TYPE) & surface & ~(EGL_SWAP_BEHAVIOR_PRESERVED_BIT)) == (surface & ~EGL_SWAP_BEHAVIOR_PRESERVED_BIT);
        if (render != EGL_DONT_CARE) good &= (value(&cfg[i], EGL_RENDERABLE_TYPE) & render) == render;
        if (good) fit[m++] = i;
    }
    for (i = 0; i < m; i++) {           /* the order EGL gives: quick ones, colours, then the smallest of the rest */
        CFG *c = &cfg[fit[i]];
        score[i] = (c->accel ? 0 : 1 << 28) + (c->dbl ? 0 : 1 << 27) + ((rgb ? 255 - c->bits : c->bits) << 16) + (c->depth << 8) + c->stencil;
    }
    for (i = 1; i < m; i++)
        for (k = i; k > 0 && score[k] < score[k - 1]; k--) {
            int t = score[k]; score[k] = score[k - 1]; score[k - 1] = t;
            t = fit[k]; fit[k] = fit[k - 1]; fit[k - 1] = t;
        }
    for (i = 0; o && i < m && i < size; i++) o[i] = (EGLConfig)(INT_PTR)(fit[i] + 1);
    *n = o ? i : m;
    return ok();
}

/* ---- surfaces ---- */

static EGLSurface surf_new(CFG *c, HWND w, int own, int cx, int cy)
{
    PIXELFORMATDESCRIPTOR f;
    SURF *s = get(sizeof(*s));
    int now;
    if (!s) { fail(EGL_BAD_ALLOC); return EGL_NO_SURFACE; }
    s->dc = GetDC(w);
    now = p_GetPixelFormat ? p_GetPixelFormat(s->dc) : 0;
    p_DescribePixelFormat(s->dc, c->pf, sizeof(f), &f);
    if (!s->dc || (now != c->pf && !p_SetPixelFormat(s->dc, c->pf, &f))) {
        if (s->dc) ReleaseDC(w, s->dc);
        put(s);
        fail(now ? EGL_BAD_MATCH : EGL_BAD_NATIVE_WINDOW);
        return EGL_NO_SURFACE;
    }
    s->magic = M_SURF;
    s->c = c; s->wnd = w; s->own = own; s->w = cx; s->h = cy; s->ival = 1; s->refs = 1;
    EnterCriticalSection(&lk);
    s->next = surfs;
    surfs = s;
    LeaveCriticalSection(&lk);
    ok();
    return s;
}

EGLSurface EGLAPIENTRY eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *a)
{
    CFG *p;
    (void)a;
    ENTER(d, EGL_NO_SURFACE)
    p = cfg_of(c);
    if (!p) { fail(EGL_BAD_CONFIG); return EGL_NO_SURFACE; }
    if (!IsWindow(w)) { fail(EGL_BAD_NATIVE_WINDOW); return EGL_NO_SURFACE; }
    return surf_new(p, w, 0, 0, 0);
}
EGLSurface EGLAPIENTRY eglCreatePlatformWindowSurface(EGLDisplay d, EGLConfig c, void *w, const EGLAttrib *a)
{ (void)a; return eglCreateWindowSurface(d, c, (HWND)w, NULL); }

EGLSurface EGLAPIENTRY eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint *a)
{
    CFG *p;
    HWND w;
    int cx = 0, cy = 0;
    EGLSurface s;
    ENTER(d, EGL_NO_SURFACE)
    p = cfg_of(c);
    if (!p) { fail(EGL_BAD_CONFIG); return EGL_NO_SURFACE; }
    for (; a && *a != EGL_NONE; a += 2) {
        if (a[0] == EGL_WIDTH) cx = a[1];
        if (a[0] == EGL_HEIGHT) cy = a[1];
    }
    if (cx < 0 || cy < 0) { fail(EGL_BAD_PARAMETER); return EGL_NO_SURFACE; }
    w = hidden(cx ? cx : 1, cy ? cy : 1);
    if (!w) { fail(EGL_BAD_ALLOC); return EGL_NO_SURFACE; }
    s = surf_new(p, w, 1, cx, cy);
    if (!s) DestroyWindow(w);
    return s;
}

EGLSurface EGLAPIENTRY eglCreatePixmapSurface(EGLDisplay d, EGLConfig c, EGLNativePixmapType b, const EGLint *a)
{ (void)c; (void)b; (void)a; ENTER(d, EGL_NO_SURFACE) fail(EGL_BAD_MATCH); return EGL_NO_SURFACE; }
EGLSurface EGLAPIENTRY eglCreatePlatformPixmapSurface(EGLDisplay d, EGLConfig c, void *b, const EGLAttrib *a)
{ (void)a; return eglCreatePixmapSurface(d, c, (HBITMAP)b, NULL); }
EGLSurface EGLAPIENTRY eglCreatePbufferFromClientBuffer(EGLDisplay d, EGLenum t, EGLClientBuffer b, EGLConfig c, const EGLint *a)
{ (void)t; (void)b; (void)c; (void)a; ENTER(d, EGL_NO_SURFACE) fail(EGL_BAD_PARAMETER); return EGL_NO_SURFACE; }

EGLBoolean EGLAPIENTRY eglDestroySurface(EGLDisplay d, EGLSurface s)
{
    SURF **p, *q = NULL;
    ENTER(d, EGL_FALSE)
    EnterCriticalSection(&lk);
    for (p = &surfs; *p; p = &(*p)->next)
        if (*p == (SURF *)s) { q = *p; *p = q->next; break; }
    LeaveCriticalSection(&lk);
    if (!q) return fail(EGL_BAD_SURFACE);
    surf_drop(q);
    return ok();
}

EGLBoolean EGLAPIENTRY eglQuerySurface(EGLDisplay d, EGLSurface h, EGLint a, EGLint *v)
{
    SURF *s;
    RECT r;
    ENTER(d, EGL_FALSE)
    s = surf_of(h);
    if (!s) return fail(EGL_BAD_SURFACE);
    GetClientRect(s->wnd, &r);
    switch (a) {
    case EGL_WIDTH: *v = s->own ? s->w : r.right; break;
    case EGL_HEIGHT: *v = s->own ? s->h : r.bottom; break;
    case EGL_CONFIG_ID: *v = (EGLint)(s->c - cfg) + 1; break;
    case EGL_RENDER_BUFFER: *v = EGL_BACK_BUFFER; break;
    case EGL_SWAP_BEHAVIOR: *v = EGL_BUFFER_DESTROYED; break;
    case EGL_MULTISAMPLE_RESOLVE: *v = EGL_MULTISAMPLE_RESOLVE_DEFAULT; break;
    case EGL_HORIZONTAL_RESOLUTION: case EGL_VERTICAL_RESOLUTION: case EGL_PIXEL_ASPECT_RATIO: *v = EGL_UNKNOWN; break;
    case EGL_TEXTURE_FORMAT: *v = s->own ? EGL_TEXTURE_RGBA : EGL_NO_TEXTURE; break;
    case EGL_TEXTURE_TARGET: *v = s->own ? EGL_TEXTURE_2D : EGL_NO_TEXTURE; break;
    case EGL_LARGEST_PBUFFER: case EGL_MIPMAP_TEXTURE: case EGL_MIPMAP_LEVEL: *v = 0; break;
    default: return fail(EGL_BAD_ATTRIBUTE);
    }
    return ok();
}
EGLBoolean EGLAPIENTRY eglSurfaceAttrib(EGLDisplay d, EGLSurface s, EGLint a, EGLint v)
{ (void)a; (void)v; ENTER(d, EGL_FALSE) return surf_of(s) ? ok() : (EGLBoolean)fail(EGL_BAD_SURFACE); }

/* a pbuffer's picture as the texture that is bound: a copy, made with the pbuffer read */
EGLBoolean EGLAPIENTRY eglBindTexImage(EGLDisplay d, EGLSurface h, EGLint buffer)
{
    static void (WINAPI *copy)(UINT, int, UINT, int, int, int, int, int);
    BOOL (WINAPI *two)(HDC, HDC, HGLRC);
    TLS *t = me();
    SURF *s;
    (void)buffer;
    ENTER(d, EGL_FALSE)
    s = surf_of(h);
    if (!s) return fail(EGL_BAD_SURFACE);
    if (!s->own) return fail(EGL_BAD_MATCH);
    if (!t->ctx[0]) return ok();
    if (!copy) copy = (void *)GetProcAddress(ogl, "glCopyTexImage2D");
    two = p_wglGetProcAddress ? (void *)p_wglGetProcAddress("wglMakeContextCurrentARB") : NULL;
    if (!copy || !two || !two(t->draw ? t->draw->dc : t->ctx[0]->c->dc, s->dc, t->ctx[0]->rc)) return fail(EGL_BAD_MATCH);
    copy(0x0DE1, 0, 0x1908, 0, 0, s->w, s->h, 0);
    two(t->draw ? t->draw->dc : t->ctx[0]->c->dc, t->read ? t->read->dc : t->ctx[0]->c->dc, t->ctx[0]->rc);
    s->tex = 1;
    return ok();
}
EGLBoolean EGLAPIENTRY eglReleaseTexImage(EGLDisplay d, EGLSurface h, EGLint b)
{
    SURF *s;
    (void)b;
    ENTER(d, EGL_FALSE)
    s = surf_of(h);
    if (!s) return fail(EGL_BAD_SURFACE);
    s->tex = 0;
    return ok();
}

EGLBoolean EGLAPIENTRY eglSwapBuffers(EGLDisplay d, EGLSurface h)
{
    SURF *s;
    ENTER(d, EGL_FALSE)
    s = surf_of(h);
    if (!s) return fail(EGL_BAD_SURFACE);
    if (s->own) return ok();            /* pbuffers have nothing to show */
    if (!IsWindow(s->wnd)) return fail(EGL_BAD_NATIVE_WINDOW);
    return p_SwapBuffers(s->dc) ? ok() : (EGLBoolean)fail(EGL_CONTEXT_LOST);
}

EGLBoolean EGLAPIENTRY eglSwapInterval(EGLDisplay d, EGLint n)
{
    TLS *t = me();
    ENTER(d, EGL_FALSE)
    if (!t->ctx[0] && !t->ctx[1]) return fail(EGL_BAD_CONTEXT);
    if (!t->draw) return fail(EGL_BAD_SURFACE);
    if (p_interval) p_interval(n < 0 ? 0 : n > 4 ? 4 : n);
    return ok();
}

/* the picture of a surface into a bitmap of the program */
EGLBoolean EGLAPIENTRY eglCopyBuffers(EGLDisplay d, EGLSurface h, EGLNativePixmapType b)
{
    SURF *s;
    HDC m;
    HGDIOBJ old;
    RECT r;
    ENTER(d, EGL_FALSE)
    s = surf_of(h);
    if (!s) return fail(EGL_BAD_SURFACE);
    m = CreateCompatibleDC(s->dc);
    old = m ? SelectObject(m, b) : NULL;
    if (!old) { if (m) DeleteDC(m); return fail(EGL_BAD_NATIVE_PIXMAP); }
    p_SwapBuffers(s->dc);
    GetClientRect(s->wnd, &r);
    BitBlt(m, 0, 0, r.right, r.bottom, s->dc, 0, 0, SRCCOPY);
    SelectObject(m, old);
    DeleteDC(m);
    return ok();
}

/* ---- contexts ---- */

EGLBoolean EGLAPIENTRY eglBindAPI(EGLenum a)
{
    if (a != EGL_OPENGL_ES_API && a != EGL_OPENGL_API) return fail(EGL_BAD_PARAMETER);
    me()->api = a;
    return ok();
}
EGLenum EGLAPIENTRY eglQueryAPI(void) { return me()->api; }

EGLContext EGLAPIENTRY eglCreateContext(EGLDisplay d, EGLConfig cf, EGLContext share, const EGLint *a)
{
    TLS *t = me();
    CFG *c;
    CTX *x, *sh = NULL;
    int major = 1, minor = 0, flags = 0, core = 1, at[12], n = 0;
    HDC dc;

    ENTER(d, EGL_NO_CONTEXT)
    c = cfg_of(cf);
    if (!c) { fail(EGL_BAD_CONFIG); return EGL_NO_CONTEXT; }
    if (share && !(sh = ctx_of(share))) { fail(EGL_BAD_CONTEXT); return EGL_NO_CONTEXT; }
    for (; a && *a != EGL_NONE; a += 2)
        switch (a[0]) {
        case EGL_CONTEXT_MAJOR_VERSION: major = a[1]; break;    /* EGL_CONTEXT_CLIENT_VERSION is the same number */
        case EGL_CONTEXT_MINOR_VERSION: minor = a[1]; break;
        case EGL_CONTEXT_FLAGS_KHR: flags = a[1]; break;
        case EGL_CONTEXT_OPENGL_PROFILE_MASK: core = a[1] & 1; break;
        case EGL_CONTEXT_OPENGL_DEBUG: if (a[1]) flags |= 1; break;
        case EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE: if (a[1]) flags |= 2; break;
        case EGL_CONTEXT_OPENGL_ROBUST_ACCESS: case EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY: break;
        default: fail(EGL_BAD_ATTRIBUTE); return EGL_NO_CONTEXT;
        }
    if (t->api == EGL_OPENGL_ES_API && (major > 3 || (major > 2 && native <= 0))) { fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; }
    dc = cfg_dc(c);
    x = dc ? get(sizeof(*x)) : NULL;
    if (!x) { fail(EGL_BAD_ALLOC); return EGL_NO_CONTEXT; }
    if (t->api == EGL_OPENGL_ES_API ? native > 0 : p_attribs && major >= 3) {
        at[n++] = 0x2091; at[n++] = major;
        at[n++] = 0x2092; at[n++] = minor;
        if (flags) { at[n++] = 0x2094; at[n++] = flags & 3; }
        if (t->api == EGL_OPENGL_ES_API) { at[n++] = 0x9126; at[n++] = 4; }     /* WGL_CONTEXT_ES_PROFILE_BIT_EXT */
        else if (major > 3 || minor >= 2) { at[n++] = 0x9126; at[n++] = core ? 1 : 2; }
        at[n] = 0;
        x->rc = p_attribs(dc, sh ? sh->rc : NULL, at);
        x->es = x->rc && t->api == EGL_OPENGL_ES_API;
    } else {
        x->rc = p_wglCreateContext(dc);
        if (x->rc && sh && p_wglShareLists) p_wglShareLists(sh->rc, x->rc);
    }
    if (!x->rc) { put(x); fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; }
    x->magic = M_CTX;
    x->c = c; x->api = t->api; x->major = major; x->minor = minor; x->refs = 1;
    EnterCriticalSection(&lk);
    x->next = ctxs;
    ctxs = x;
    LeaveCriticalSection(&lk);
    ok();
    return x;
}

EGLBoolean EGLAPIENTRY eglDestroyContext(EGLDisplay d, EGLContext h)
{
    CTX **p, *q = NULL;
    ENTER(d, EGL_FALSE)
    EnterCriticalSection(&lk);
    for (p = &ctxs; *p; p = &(*p)->next)
        if (*p == (CTX *)h) { q = *p; *p = q->next; break; }
    LeaveCriticalSection(&lk);
    if (!q) return fail(EGL_BAD_CONTEXT);
    ctx_drop(q);
    return ok();
}

/* gl_PointCoord and gl_PointSize are always there in OpenGL ES 2: on in OpenGL 2.1 */
static void points(void)
{
    void (WINAPI *on)(UINT) = (void *)GetProcAddress(ogl, "glEnable");
    if (on) { on(0x8861); on(0x8642); }
}

EGLBoolean EGLAPIENTRY eglMakeCurrent(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext h)
{
    static BOOL (WINAPI *two)(HDC, HDC, HGLRC);
    TLS *t = me();
    SURF *s = NULL, *r = NULL, *os = t->draw, *or = t->read;
    CTX *c = NULL, *oc = t->ctx[0];
    BOOL done;

    if (d != DPY) return fail(EGL_BAD_DISPLAY);
    if (!h) {
        if (dr || rd) return fail(EGL_BAD_MATCH);
        if (ogl) p_wglMakeCurrent(NULL, NULL);
        done = TRUE;
    } else {
        if (!up) return fail(EGL_NOT_INITIALIZED);
        c = ctx_of(h);
        if (!c) return fail(EGL_BAD_CONTEXT);
        if (dr && !(s = surf_of(dr))) return fail(EGL_BAD_SURFACE);
        if (rd && !(r = surf_of(rd))) return fail(EGL_BAD_SURFACE);
        if (!dr != !rd) return fail(EGL_BAD_MATCH);
        if (s && s->c->pf != c->c->pf) return fail(EGL_BAD_MATCH);
        if (s && !IsWindow(s->wnd)) return fail(EGL_BAD_NATIVE_WINDOW);
        done = FALSE;
        if (s != r && s && r) {
            if (!two && p_wglGetProcAddress && t->ctx[0]) two = (void *)p_wglGetProcAddress("wglMakeContextCurrentARB");
            if (!two) { p_wglMakeCurrent(s->dc, c->rc); two = p_wglGetProcAddress ? (void *)p_wglGetProcAddress("wglMakeContextCurrentARB") : NULL; }
            done = two && two(s->dc, r->dc, c->rc);
        } else {
            done = p_wglMakeCurrent(s ? s->dc : cfg_dc(c->c), c->rc);
        }
        if (!done) return fail(EGL_BAD_ACCESS);
        if (!c->es && c->api == EGL_OPENGL_ES_API && c->major == 2) points();
    }
    if (c) InterlockedIncrement(&c->refs);
    if (s) InterlockedIncrement(&s->refs);
    if (r) InterlockedIncrement(&r->refs);
    t->ctx[0] = c; t->draw = s; t->read = r;
    surf_drop(os);
    surf_drop(or);
    ctx_drop(oc);
    return ok();
}

EGLContext EGLAPIENTRY eglGetCurrentContext(void) { ok(); return me()->ctx[0]; }
EGLSurface EGLAPIENTRY eglGetCurrentSurface(EGLint w) { TLS *t = me(); ok(); return w == EGL_READ ? t->read : t->draw; }
EGLDisplay EGLAPIENTRY eglGetCurrentDisplay(void) { ok(); return me()->ctx[0] ? DPY : EGL_NO_DISPLAY; }

EGLBoolean EGLAPIENTRY eglQueryContext(EGLDisplay d, EGLContext h, EGLint a, EGLint *v)
{
    CTX *c;
    ENTER(d, EGL_FALSE)
    c = ctx_of(h);
    if (!c) return fail(EGL_BAD_CONTEXT);
    switch (a) {
    case EGL_CONFIG_ID: *v = (EGLint)(c->c - cfg) + 1; break;
    case EGL_CONTEXT_CLIENT_TYPE: *v = c->api; break;
    case EGL_CONTEXT_CLIENT_VERSION: *v = c->major; break;
    case EGL_RENDER_BUFFER: *v = EGL_BACK_BUFFER; break;
    default: return fail(EGL_BAD_ATTRIBUTE);
    }
    return ok();
}

EGLBoolean EGLAPIENTRY eglReleaseThread(void)
{
    TLS *t = TlsGetValue(tls);
    if (t) {
        if (t->ctx[0]) eglMakeCurrent(DPY, NULL, NULL, NULL);
        TlsSetValue(tls, NULL);
        put(t);
    }
    return EGL_TRUE;
}

/* ---- waiting: what was asked for before is done when glFinish returns ---- */

static void finish(void)
{
    static void (WINAPI *f)(void);
    if (!f && ogl) f = (void *)GetProcAddress(ogl, "glFinish");
    if (f && me()->ctx[0]) f();
}
EGLBoolean EGLAPIENTRY eglWaitGL(void) { finish(); return ok(); }
EGLBoolean EGLAPIENTRY eglWaitClient(void) { finish(); return ok(); }
EGLBoolean EGLAPIENTRY eglWaitNative(EGLint e) { (void)e; GdiFlush(); return ok(); }

typedef struct { DWORD magic; EGLenum type; } SYNC;
EGLSync EGLAPIENTRY eglCreateSync(EGLDisplay d, EGLenum type, const EGLAttrib *a)
{
    SYNC *s;
    (void)a;
    ENTER(d, EGL_NO_SYNC)
    if (type != EGL_SYNC_FENCE) { fail(EGL_BAD_ATTRIBUTE); return EGL_NO_SYNC; }
    s = get(sizeof(*s));
    if (!s) { fail(EGL_BAD_ALLOC); return EGL_NO_SYNC; }
    finish();
    s->magic = 0x434E5953;
    s->type = type;
    ok();
    return s;
}
static SYNC *sync_of(EGLSync h) { SYNC *s = h; return s && !IsBadReadPtr(s, sizeof(*s)) && s->magic == 0x434E5953 ? s : NULL; }
EGLBoolean EGLAPIENTRY eglDestroySync(EGLDisplay d, EGLSync h)
{
    SYNC *s = sync_of(h);
    ENTER(d, EGL_FALSE)
    if (!s) return fail(EGL_BAD_PARAMETER);
    s->magic = 0;
    put(s);
    return ok();
}
EGLint EGLAPIENTRY eglClientWaitSync(EGLDisplay d, EGLSync h, EGLint f, EGLTime t)
{
    (void)f; (void)t;
    ENTER(d, EGL_FALSE)
    if (!sync_of(h)) return fail(EGL_BAD_PARAMETER);
    ok();
    return EGL_CONDITION_SATISFIED;
}
EGLBoolean EGLAPIENTRY eglWaitSync(EGLDisplay d, EGLSync h, EGLint f)
{ (void)f; ENTER(d, EGL_FALSE) return sync_of(h) ? ok() : (EGLBoolean)fail(EGL_BAD_PARAMETER); }
EGLBoolean EGLAPIENTRY eglGetSyncAttrib(EGLDisplay d, EGLSync h, EGLint a, EGLAttrib *v)
{
    ENTER(d, EGL_FALSE)
    if (!sync_of(h)) return fail(EGL_BAD_PARAMETER);
    switch (a) {
    case EGL_SYNC_TYPE: *v = EGL_SYNC_FENCE; break;
    case EGL_SYNC_STATUS: *v = EGL_SIGNALED; break;
    case EGL_SYNC_CONDITION: *v = EGL_SYNC_PRIOR_COMMANDS_COMPLETE; break;
    default: return fail(EGL_BAD_ATTRIBUTE);
    }
    return ok();
}

/* images shared between interfaces are for drivers that share memory */
EGLImage EGLAPIENTRY eglCreateImage(EGLDisplay d, EGLContext c, EGLenum t, EGLClientBuffer b, const EGLAttrib *a)
{ (void)c; (void)t; (void)b; (void)a; ENTER(d, EGL_NO_IMAGE) fail(EGL_BAD_PARAMETER); return EGL_NO_IMAGE; }
EGLBoolean EGLAPIENTRY eglDestroyImage(EGLDisplay d, EGLImage i) { (void)i; ENTER(d, EGL_FALSE) return fail(EGL_BAD_PARAMETER); }

/* ---- functions by name ---- */

__eglMustCastToProperFunctionPointerType EGLAPIENTRY eglGetProcAddress(const char *n)
{
    static HMODULE gles[2];
    TLS *t = me();
    FARPROC f = NULL;
    char b[64];
    int l, one = t->ctx[0] && t->ctx[0]->major == 1;

    ok();
    if (!n) return NULL;
    l = lstrlenA(n);
    if (n[0] == 'e' && n[1] == 'g' && n[2] == 'l') {
        f = GetProcAddress(self, n);
        if (!f && l > 3 && l < 60) {    /* the names of the extensions these came from */
            lstrcpyA(b, n);
            if (b[l - 3] == 'K' || b[l - 3] == 'E') b[l - 3] = 0;
            f = GetProcAddress(self, b);
        }
        return (void *)f;
    }
    if (t->ctx[0] && t->ctx[0]->api == EGL_OPENGL_ES_API) {
        if (!gles[one]) {
            gles[one] = LoadLibraryA(one ? "libGLESv1_CM.dll" : "libGLESv2.dll");
            if (!gles[one]) gles[one] = LoadLibraryA(one ? "LIBGLES1.DLL" : "LIBGLES2.DLL");
        }
        if (gles[one]) f = GetProcAddress(gles[one], n);
    }
    if (!f && ogl) f = GetProcAddress(ogl, n);
    if (!f && p_wglGetProcAddress) f = (FARPROC)p_wglGetProcAddress(n);
    return (UINT_PTR)f <= 3 ? NULL : (void *)f;
}

BOOL WINAPI GwEntry(HINSTANCE h, DWORD why, LPVOID res)
{
    (void)res;
    if (why == DLL_PROCESS_ATTACH) {
        self = h;
        InitializeCriticalSection(&lk);
        tls = TlsAlloc();
    } else if (why == DLL_THREAD_DETACH) {
        TLS *t = TlsGetValue(tls);
        if (t) put(t);
        TlsSetValue(tls, NULL);
    }
    return TRUE;
}
