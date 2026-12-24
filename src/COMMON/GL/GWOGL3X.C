/*
 * GWOGL3X.C - OPENGL32.DLL for Windows NT 3.1, 3.5, 3.51 and the first Windows
 * 95 (full OpenGL for programs, on the GPUWIN ICD). From WINVBE's ogl3x.c, by
 * ages2001. SPDX-License-Identifier: GPL-2.0-or-later
 *
 * NT 3.5x's own OPENGL32.DLL is OpenGL 1.0, NT 3.1 and Windows 95 before OSR2
 * have none at all, so programs built for OpenGL 1.1 or later do not start
 * there. This one exports
 * the 336 functions of OpenGL 1.1 and the wgl* functions and sends them to
 * the ICD (GWGL32.DLL) directly: OpenGL 1.1 statically and, through
 * wglGetProcAddress, everything else the ICD has, up to
 * OpenGL 4.6 (exactly as on NT 4.0 / 2000 / XP, where opengl32.dll also exports only
 * 1.1 and the rest comes through wglGetProcAddress).
 *
 *  - gl*: jumps through a table filled on the first call with the ICD's
 *    functions (DrvGetProcAddress); those find the current context
 *    themselves (per thread), so the table is the same for every context;
 *  - pixel formats and buffer swaps: the ICD's functions
 *    (DrvDescribePixelFormat, DrvSetPixelFormat, DrvSwapBuffers), which show
 *    the picture with SetDIBitsToDevice. Programs call GDI32 for them; on NT
 *    3.5x and 95 GDI32's ChoosePixelFormat, DescribePixelFormat, GetPixelFormat,
 *    SetPixelFormat and SwapBuffers look for wglChoosePixelFormat and so on
 *    in OPENGL32.DLL. NT 3.1's GDI32 has none of the five: they are here
 *    under GDI32's names too, GL31SYS.EXE adds them to GDI32.DLL as
 *    forwarders, GL31PAT.EXE points one program's imports here.
 *  - wglUseFontBitmaps builds the display lists with GetGlyphOutline;
 *    wglUseFontOutlines is not offered.
 *
 * The gl* stubs come from BUILD.PY (from ICDTABLE.H).
 * No C runtime; imports KERNEL32 and GDI32 only (and only functions that NT
 * 3.1 already has: DisableThreadLibraryCalls is looked up at run time).
 */

#include <windows.h>
#include <GL/gl.h>

#define NENT 336

/* the stubs (BUILD.PY) jump through this */
FARPROC gwo_tab[NENT];
volatile LONG gwo_ready;

static const char *const gwo_names[NENT] = {
#define ICD_ENTRY(name) "gl" #name,
#include "ICDTABLE.H"
#undef ICD_ENTRY
};

typedef DWORD_PTR DHGLRC;
static HMODULE icd;
static DHGLRC (APIENTRY *pDrvCreateContext)(HDC);
static BOOL (APIENTRY *pDrvDeleteContext)(DHGLRC);
static PVOID (APIENTRY *pDrvSetContext)(HDC, DHGLRC, PVOID);
static BOOL (APIENTRY *pDrvReleaseContext)(DHGLRC);
static BOOL (APIENTRY *pDrvShareLists)(DHGLRC, DHGLRC);
static BOOL (APIENTRY *pDrvCopyContext)(DHGLRC, DHGLRC, UINT);
static PROC (APIENTRY *pDrvGetProcAddress)(LPCSTR);
static BOOL (APIENTRY *pDrvValidateVersion)(ULONG);
static VOID (APIENTRY *pDrvSetCallbackProcs)(int, PROC *);
/* pixel formats and swap (see the header) */
static LONG (APIENTRY *pDrvDescribePixelFormat)(HDC, LONG, ULONG, PIXELFORMATDESCRIPTOR *);
static BOOL (APIENTRY *pDrvSetPixelFormat)(HDC, LONG);
static BOOL (APIENTRY *pDrvSwapBuffers)(HDC);

static CRITICAL_SECTION lk;
static DWORD tls_rc = 0xFFFFFFFF, tls_dc = 0xFFFFFFFF, tls_drv = 0xFFFFFFFF;

/* the pixel format set on each DC (GetPixelFormat) */
#define PF_SLOTS 16
static struct { HDC dc; int pf; } pf_tab[PF_SLOTS];
static int pf_last;

static void pf_remember(HDC dc, int pf)
{
    int i, f = -1;
    EnterCriticalSection(&lk);
    for (i = 0; i < PF_SLOTS; i++) {
        if (pf_tab[i].dc == dc) { f = i; break; }
        if (f < 0 && !pf_tab[i].dc) f = i;
    }
    if (f < 0) f = 0;
    pf_tab[f].dc = dc;
    pf_tab[f].pf = pf;
    pf_last = pf;
    LeaveCriticalSection(&lk);
}

static int pf_lookup(HDC dc)
{
    int i, pf = 0;
    EnterCriticalSection(&lk);
    for (i = 0; i < PF_SLOTS; i++)
        if (pf_tab[i].dc == dc) { pf = pf_tab[i].pf; break; }
    if (!pf) pf = pf_last;
    LeaveCriticalSection(&lk);
    return pf;
}

/* a gl* function the ICD does not have: nothing (cdecl, so that any
   arguments stay balanced - only reached if the ICD is missing) */
static void gwo_none(void)
{
}

/* what an ICD asks OPENGL32 for: a value of its own for each thread, and its
   context behind a program's handle (the same here) */
static void APIENTRY cb_set(void *v) { TlsSetValue(tls_drv, v); }
static void *APIENTRY cb_get(void) { return TlsGetValue(tls_drv); }
static DHGLRC APIENTRY cb_dhglrc(HGLRC rc) { return (DHGLRC) rc; }

/* the first call of any function: load the ICD, fill the table */
void gwo_init(void)
{
    int i;
    EnterCriticalSection(&lk);
    if (!gwo_ready) {
        icd = LoadLibraryA("GWGL32.DLL");
        if (icd) {
            pDrvCreateContext = (void *) GetProcAddress(icd, "DrvCreateContext");
            pDrvDeleteContext = (void *) GetProcAddress(icd, "DrvDeleteContext");
            pDrvSetContext = (void *) GetProcAddress(icd, "DrvSetContext");
            pDrvReleaseContext = (void *) GetProcAddress(icd, "DrvReleaseContext");
            pDrvShareLists = (void *) GetProcAddress(icd, "DrvShareLists");
            pDrvCopyContext = (void *) GetProcAddress(icd, "DrvCopyContext");
            pDrvGetProcAddress = (void *) GetProcAddress(icd, "DrvGetProcAddress");
            pDrvValidateVersion = (void *) GetProcAddress(icd, "DrvValidateVersion");
            pDrvSetCallbackProcs = (void *) GetProcAddress(icd, "DrvSetCallbackProcs");
            pDrvDescribePixelFormat = (void *) GetProcAddress(icd, "DrvDescribePixelFormat");
            pDrvSetPixelFormat = (void *) GetProcAddress(icd, "DrvSetPixelFormat");
            pDrvSwapBuffers = (void *) GetProcAddress(icd, "DrvSwapBuffers");
            if (pDrvValidateVersion)
                pDrvValidateVersion(1);
            if (pDrvSetCallbackProcs) {
                PROC cb[3];
                cb[0] = (PROC) cb_set;
                cb[1] = (PROC) cb_get;
                cb[2] = (PROC) cb_dhglrc;
                pDrvSetCallbackProcs(3, cb);
            }
        }
        for (i = 0; i < NENT; i++) {
            FARPROC p = pDrvGetProcAddress ? (FARPROC) pDrvGetProcAddress(gwo_names[i]) : NULL;
            gwo_tab[i] = p ? p : (FARPROC) gwo_none;
        }
        InterlockedExchange((LONG *) &gwo_ready, 1);
    }
    LeaveCriticalSection(&lk);
}

#define INIT() do { if (!gwo_ready) gwo_init(); } while (0)
#define GLF(i, type) ((type) gwo_tab[i])

/* ---- contexts --------------------------------------------------------- */

HGLRC WINAPI wglCreateContext(HDC hdc)
{
    INIT();
    if (!pDrvCreateContext) { SetLastError(ERROR_PROC_NOT_FOUND); return NULL; }
    return (HGLRC) pDrvCreateContext(hdc);
}

HGLRC WINAPI wglCreateLayerContext(HDC hdc, int layer)
{
    if (layer != 0) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    return wglCreateContext(hdc);
}

HGLRC WINAPI wglGetCurrentContext(void)
{
    return (HGLRC) TlsGetValue(tls_rc);
}

HDC WINAPI wglGetCurrentDC(void)
{
    return (HDC) TlsGetValue(tls_dc);
}

BOOL WINAPI wglMakeCurrent(HDC hdc, HGLRC rc)
{
    HGLRC cur = (HGLRC) TlsGetValue(tls_rc);
    INIT();
    if (!pDrvSetContext) return FALSE;
    if (!rc) {
        if (cur && pDrvReleaseContext) pDrvReleaseContext((DHGLRC) cur);
        TlsSetValue(tls_rc, NULL);
        TlsSetValue(tls_dc, NULL);
        return TRUE;
    }
    if (!pDrvSetContext(hdc, (DHGLRC) rc, NULL)) return FALSE;
    TlsSetValue(tls_rc, rc);
    TlsSetValue(tls_dc, hdc);
    return TRUE;
}

BOOL WINAPI wglDeleteContext(HGLRC rc)
{
    INIT();
    if (!rc || !pDrvDeleteContext) return FALSE;
    if ((HGLRC) TlsGetValue(tls_rc) == rc) wglMakeCurrent(NULL, NULL);
    return pDrvDeleteContext((DHGLRC) rc);
}

BOOL WINAPI wglShareLists(HGLRC a, HGLRC b)
{
    INIT();
    return pDrvShareLists ? pDrvShareLists((DHGLRC) a, (DHGLRC) b) : FALSE;
}

BOOL WINAPI wglCopyContext(HGLRC a, HGLRC b, UINT mask)
{
    INIT();
    return pDrvCopyContext ? pDrvCopyContext((DHGLRC) a, (DHGLRC) b, mask) : FALSE;
}

PROC WINAPI wglGetProcAddress(LPCSTR name)
{
    INIT();
    return pDrvGetProcAddress && name ? pDrvGetProcAddress(name) : NULL;
}

/* ---- buffers and layers ------------------------------------------------ */

BOOL WINAPI wglSwapBuffers(HDC hdc)
{
    INIT();
    return pDrvSwapBuffers ? pDrvSwapBuffers(hdc) : FALSE;
}

BOOL WINAPI wglSwapLayerBuffers(HDC hdc, UINT planes)
{
    if (planes & WGL_SWAP_MAIN_PLANE) return wglSwapBuffers(hdc);
    return TRUE;
}

/* ---- pixel formats ------------------------------------------------------
 * Exported as wglChoosePixelFormat and so on (NT 3.5x's GDI32 calls them) and
 * under GDI32's own names (NT 3.1), see the header. */

int WINAPI gwg_DescribePixelFormat(HDC hdc, int pf, UINT n, LPPIXELFORMATDESCRIPTOR pfd)
{
    INIT();
    return pDrvDescribePixelFormat ? (int) pDrvDescribePixelFormat(hdc, pf, (ULONG) n, pfd) : 0;
}

int WINAPI gwg_GetPixelFormat(HDC hdc)
{
    INIT();
    return pf_lookup(hdc);
}

BOOL WINAPI gwg_SetPixelFormat(HDC hdc, int pf, CONST PIXELFORMATDESCRIPTOR *pfd)
{
    (void) pfd;
    INIT();
    if (!pDrvSetPixelFormat || !pDrvSetPixelFormat(hdc, pf))
        return FALSE;
    pf_remember(hdc, pf);
    return TRUE;
}

/* score a candidate format against what the program asked for */
static long pf_score(const PIXELFORMATDESCRIPTOR *w, const PIXELFORMATDESCRIPTOR *c)
{
    long s = 0;
    if ((w->dwFlags & PFD_DOUBLEBUFFER) && (c->dwFlags & PFD_DOUBLEBUFFER)) s += 1000;
    else if (!(w->dwFlags & PFD_DOUBLEBUFFER) && !(c->dwFlags & PFD_DOUBLEBUFFER)) s += 800;
    if (c->cColorBits >= w->cColorBits) s += 100;
    else s -= (long) (w->cColorBits - c->cColorBits);
    if (w->cDepthBits) { if (c->cDepthBits >= w->cDepthBits) s += 100; else s -= 60; }
    else s += c->cDepthBits ? 5 : 0;
    if (w->cAlphaBits && c->cAlphaBits >= w->cAlphaBits) s += 50;
    if (w->cStencilBits && c->cStencilBits >= w->cStencilBits) s += 20;
    if (w->cAccumBits && c->cAccumBits >= w->cAccumBits) s += 10;
    return s;
}

int WINAPI gwg_ChoosePixelFormat(HDC hdc, CONST PIXELFORMATDESCRIPTOR *want)
{
    PIXELFORMATDESCRIPTOR d;
    int i, n, best = 0;
    long bestscore = -0x7fffffffL;
    INIT();
    if (!pDrvDescribePixelFormat || !want)
        return 0;
    n = (int) pDrvDescribePixelFormat(hdc, 1, sizeof(d), NULL);
    for (i = 1; i <= n; i++) {
        long sc;
        if (!pDrvDescribePixelFormat(hdc, i, sizeof(d), &d))
            continue;
        sc = pf_score(want, &d);
        if (sc > bestscore) { bestscore = sc; best = i; }
    }
    return best;
}

BOOL WINAPI gwg_SwapBuffers(HDC hdc)
{
    return wglSwapBuffers(hdc);
}

BOOL WINAPI wglDescribeLayerPlane(HDC hdc, int pf, int layer, UINT n, LPLAYERPLANEDESCRIPTOR p)
{
    (void) hdc; (void) pf; (void) layer; (void) n; (void) p;
    return FALSE;
}

int WINAPI wglSetLayerPaletteEntries(HDC hdc, int layer, int start, int n, CONST COLORREF *c)
{
    (void) hdc; (void) layer; (void) start; (void) n; (void) c;
    return 0;
}

int WINAPI wglGetLayerPaletteEntries(HDC hdc, int layer, int start, int n, COLORREF *c)
{
    (void) hdc; (void) layer; (void) start; (void) n; (void) c;
    return 0;
}

BOOL WINAPI wglRealizeLayerPalette(HDC hdc, int layer, BOOL on)
{
    (void) hdc; (void) layer; (void) on;
    return FALSE;
}

/* ---- fonts ---------------------------------------------------------------- */

/* glNewList, glEndList, glBitmap, glPixelStorei, glGetIntegerv by index */
#define I_NEWLIST    0
#define I_ENDLIST    1
#define I_BITMAP     8
#define I_PIXELSTOREI 250
#define I_GETINTEGERV 263

static BOOL use_font_bitmaps(HDC hdc, DWORD first, DWORD count, DWORD base, BOOL wide)
{
    static const MAT2 m = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    GLint align = 4;
    DWORD i;
    BOOL ok = TRUE;
    INIT();
    if (!wglGetCurrentContext()) return FALSE;
    GLF(I_GETINTEGERV, void (APIENTRY *)(GLenum, GLint *))(GL_UNPACK_ALIGNMENT, &align);
    GLF(I_PIXELSTOREI, void (APIENTRY *)(GLenum, GLint))(GL_UNPACK_ALIGNMENT, 4);
    for (i = 0; i < count; i++) {
        GLYPHMETRICS gm;
        DWORD sz, pitch, r;
        BYTE *bits = NULL, *flip = NULL;
        UINT c = first + i;
        sz = wide ? GetGlyphOutlineW(hdc, c, GGO_BITMAP, &gm, 0, NULL, &m)
                  : GetGlyphOutlineA(hdc, c, GGO_BITMAP, &gm, 0, NULL, &m);
        if (sz == GDI_ERROR) { ok = FALSE; continue; }
        if (sz) {
            bits = (BYTE *) LocalAlloc(LMEM_FIXED, sz * 2);
            if (!bits) { ok = FALSE; continue; }
            flip = bits + sz;
            if ((wide ? GetGlyphOutlineW(hdc, c, GGO_BITMAP, &gm, sz, bits, &m)
                      : GetGlyphOutlineA(hdc, c, GGO_BITMAP, &gm, sz, bits, &m)) == GDI_ERROR) {
                LocalFree(bits);
                ok = FALSE;
                continue;
            }
            /* GDI: top row first, DWORD-aligned rows; glBitmap: bottom row first */
            pitch = ((gm.gmBlackBoxX + 31) / 32) * 4;
            for (r = 0; r < gm.gmBlackBoxY && (r + 1) * pitch <= sz; r++) {
                BYTE *d = flip + r * pitch, *s = bits + (gm.gmBlackBoxY - 1 - r) * pitch;
                DWORD k;
                for (k = 0; k < pitch; k++) d[k] = s[k];
            }
        }
        GLF(I_NEWLIST, void (APIENTRY *)(GLuint, GLenum))(base + i, GL_COMPILE);
        GLF(I_BITMAP, void (APIENTRY *)(GLsizei, GLsizei, GLfloat, GLfloat, GLfloat, GLfloat, const GLubyte *))(
            sz ? (GLsizei) gm.gmBlackBoxX : 0, sz ? (GLsizei) gm.gmBlackBoxY : 0,
            (GLfloat) -gm.gmptGlyphOrigin.x, (GLfloat) ((LONG) gm.gmBlackBoxY - gm.gmptGlyphOrigin.y),
            (GLfloat) gm.gmCellIncX, (GLfloat) gm.gmCellIncY, flip);
        GLF(I_ENDLIST, void (APIENTRY *)(void))();
        if (bits) LocalFree(bits);
    }
    GLF(I_PIXELSTOREI, void (APIENTRY *)(GLenum, GLint))(GL_UNPACK_ALIGNMENT, align);
    return ok;
}

BOOL WINAPI wglUseFontBitmapsA(HDC hdc, DWORD first, DWORD count, DWORD base)
{
    return use_font_bitmaps(hdc, first, count, base, FALSE);
}

BOOL WINAPI wglUseFontBitmapsW(HDC hdc, DWORD first, DWORD count, DWORD base)
{
    return use_font_bitmaps(hdc, first, count, base, TRUE);
}

BOOL WINAPI wglUseFontOutlinesA(HDC hdc, DWORD first, DWORD count, DWORD base, FLOAT dev, FLOAT ext, int fmt,
                                LPGLYPHMETRICSFLOAT gmf)
{
    (void) hdc; (void) first; (void) count; (void) base; (void) dev; (void) ext; (void) fmt; (void) gmf;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI wglUseFontOutlinesW(HDC hdc, DWORD first, DWORD count, DWORD base, FLOAT dev, FLOAT ext, int fmt,
                                LPGLYPHMETRICSFLOAT gmf)
{
    return wglUseFontOutlinesA(hdc, first, count, base, dev, ext, fmt, gmf);
}

BOOL WINAPI GwOglEntry(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void) reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        /* DisableThreadLibraryCalls is not on NT 3.1's KERNEL32 (optimisation
           only): resolve it at run time so the DLL loads there too. */
        HMODULE k = GetModuleHandleA("KERNEL32.DLL");
        BOOL (WINAPI *dtlc)(HMODULE) = k ? (BOOL (WINAPI *)(HMODULE))
            GetProcAddress(k, "DisableThreadLibraryCalls") : NULL;
        if (dtlc)
            dtlc(h);
        InitializeCriticalSection(&lk);
        tls_rc = TlsAlloc();
        tls_dc = TlsAlloc();
        tls_drv = TlsAlloc();
        if (tls_rc == 0xFFFFFFFF || tls_dc == 0xFFFFFFFF || tls_drv == 0xFFFFFFFF) return FALSE;
    }
    return TRUE;
}
