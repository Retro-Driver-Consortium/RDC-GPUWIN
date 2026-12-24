/*
 * GWGL32.C - GWGL32.DLL: the OpenGL driver (ICD) of every GPUWIN package. The
 * registry (OpenGLDrivers\\GPUWIN) names it to OPENGL32.DLL, the display
 * driver answers "GPUWIN" (OPENGL_GETINFO). On the first call it loads the
 * renderer:
 *
 *   GWHW3D.DLL  Mesa's drivers for the package's graphics chips (radeonsi, r600,
 *               r300, iris, crocus, nouveau) on GPUWIN's DRM driver. It counts
 *               only when it finds a chip it can use: a pixel format is the proof.
 *   GWSW3D.DLL  Mesa's llvmpipe: OpenGL 4.6 with GLSL 4.60 on the processor
 *               (SSE2 and later), every processor of the computer at work.
 *   GWGL21S.DLL Mesa's classic rasterizer (../GL21): OpenGL 2.1 with GLSL 1.20,
 *               for less than 120 MB of memory;
 *   GWGL21.DLL  the same for processors without SSE2, from the Pentium on.
 *
 * [GPUWIN] OpenGL= of SYSTEM.INI (GWPANEL, page 3D): 1 or nothing: as above;
 * 2: OpenGL 4.6 on the processor without looking at the memory; 3: OpenGL 2.1;
 * 0: Microsoft's (Windows 9x: the display driver then names no driver). The
 * environment variable GWGL=0 to 3 does the same for one program.
 *
 * SSE2 (MESA/GWSIMD.H) needs the processor and a Windows that keeps the
 * registers of every thread: 98 Second Edition, ME, 2000 and later do; on 95,
 * the first 98 and NT 3.1 to 4.0 WINSIMD does, version 1.3 or later.
 *
 * What DrvGetProcAddress and DrvSetContext return comes from the renderer:
 * OpenGL calls do not pass through this DLL. No C runtime; imports from
 * KERNEL32 only.
 *
 * Windows NT 3.5x and 4.0 have GDI32's SwapBuffers go to the display driver
 * in the kernel, not to the ICD (as 2000 and later do): there SwapBuffers of
 * this process's GDI32 comes here first (hook_swap).
 *
 * By ages2001, from the loader of WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <windows.h>
#include "../MESA/GWSIMD.H"

static CRITICAL_SECTION lk;
static HINSTANCE self;
static volatile LONG state;             /* 0 not tried, 1 loaded, -1 failed */
static HMODULE impl;

static int auto_gpu;                    /* nobody chose the processor */

/* 0: none, 2: OpenGL 4.6, 3: OpenGL 2.1 */
static int wanted(void)
{
    char v[8];
    int want = (int)GetPrivateProfileIntA("GPUWIN", "OpenGL", 1, "SYSTEM.INI");
    MEMORYSTATUS m;
    if (GetEnvironmentVariableA("GWGL", v, sizeof(v)) && v[0] >= '0' && v[0] <= '3') want = v[0] - '0';
    auto_gpu = want == 1;
    if (!want) return GetVersion() & 0x80000000 || (GetVersion() & 0xFF) <= 4 ? 3 : 0;    /* 9x and NT to 4.0: OPENGL32 is ours, or asked although the driver named none */
#ifndef _WIN64
    if (!(gw_simd() & GW_SIMD_SSE2)) return 3;
    if (want == 1) {
        m.dwLength = sizeof(m);
        GlobalMemoryStatus(&m);
        /* NT 3.1 finds no more than 64 MB, however much the computer has */
        want = m.dwTotalPhys >= ((GetVersion() & 0x8000FFFF) == 0x0A03 ? 60UL : 120UL) << 20 ? 2 : 3;
    }
    return want;
#else
    (void)m;
    return 2;
#endif
}

/* ---- loading -------------------------------------------------------------- */

static HMODULE load_beside(const char *name)
{
    char path[MAX_PATH + 16];
    DWORD n = GetModuleFileNameA(self, path, MAX_PATH), i;
    while (n > 0 && path[n - 1] != '\\' && path[n - 1] != '/' && path[n - 1] != ':')
        n--;
    for (i = 0; name[i]; i++)
        path[n + i] = name[i];
    path[n + i] = 0;
    {
        /* no message box when a DLL it needs is not on this Windows */
        UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
        HMODULE m = LoadLibraryA(path);
        SetErrorMode(mode);
        return m;
    }
}

#define ENTRIES(X) \
    X(DrvCopyContext, 3) X(DrvCreateContext, 1) X(DrvCreateLayerContext, 2) X(DrvDeleteContext, 1) \
    X(DrvDescribeLayerPlane, 5) X(DrvDescribePixelFormat, 4) X(DrvGetLayerPaletteEntries, 5) \
    X(DrvGetProcAddress, 1) X(DrvRealizeLayerPalette, 3) X(DrvReleaseContext, 1) \
    X(DrvSetCallbackProcs, 2) X(DrvSetContext, 3) X(DrvSetLayerPaletteEntries, 5) \
    X(DrvSetPixelFormat, 2) X(DrvShareLists, 2) X(DrvSwapBuffers, 1) X(DrvSwapLayerBuffers, 2) \
    X(DrvValidateVersion, 1)

#define PTR(n, a) static FARPROC p_##n;
ENTRIES(PTR)

#ifndef _WIN64
static int hook_swap(void);
#endif

/* the renderer of the graphics chip: loaded, and with a chip it knows */
static HMODULE load_gpu(void)
{
    HMODULE m = load_beside("GWHW3D.DLL"), u = GetModuleHandleA("USER32.DLL");
    int (APIENTRY *describe)(HDC, int, UINT, void *);
    HDC (WINAPI *get)(HWND) = u ? (HDC (WINAPI *)(HWND)) GetProcAddress(u, "GetDC") : NULL;
    int (WINAPI *release)(HWND, HDC) = u ? (int (WINAPI *)(HWND, HDC)) GetProcAddress(u, "ReleaseDC") : NULL;
    HDC dc;
    int n = 0;

    if (!m) return NULL;
    describe = (int (APIENTRY *)(HDC, int, UINT, void *)) GetProcAddress(m, "DrvDescribePixelFormat");
    dc = get ? get(NULL) : NULL;
    if (describe && dc) n = describe(dc, 1, 0, NULL);
    if (dc && release) release(NULL, dc);
    return n > 0 ? m : NULL;            /* not freed: its threads may have started */
}

static int load(void)
{
    if (state)
        return state > 0;
    EnterCriticalSection(&lk);
    if (!state) {
        int want = wanted();
        HMODULE m = want && auto_gpu ? load_gpu() : NULL;

        if (!m && want == 2) m = load_beside("GWSW3D.DLL");

        if (!m && want == 2) m = load_beside("WVBGLM.DLL");        /* WINVBE's name for it */
#ifndef _WIN64
        if (!m && want && gw_simd() & GW_SIMD_SSE2) m = load_beside("GWGL21S.DLL");
        if (!m && want) m = load_beside("GWGL21.DLL");
#endif
#ifndef _WIN64
        if (m && GetVersion() < 0x80000000 && (GetVersion() & 0xFF) <= 4) {
            p_DrvSwapBuffers = GetProcAddress(m, "DrvSwapBuffers");
            if (!p_DrvSwapBuffers || !hook_swap()) m = NULL;
        }
#endif
        if (m) {
#define GET(n, a) p_##n = GetProcAddress(m, #n);
            ENTRIES(GET)
            impl = m;
        }
        state = m && p_DrvValidateVersion && p_DrvSetContext ? 1 : -1;
    }
    LeaveCriticalSection(&lk);
    return state > 0;
}

#ifndef _WIN64
/* ---- SwapBuffers of Windows NT 3.5x and 4.0 -------------------------------- */

static BYTE *swap_orig;                 /* GDI32's first instructions, then a jump to the rest */

static BOOL WINAPI swap_here(HDC dc)
{
    if (((BOOL (APIENTRY *)(HDC)) p_DrvSwapBuffers)(dc)) return TRUE;
    return ((BOOL (WINAPI *)(HDC)) swap_orig)(dc);
}

/* the bytes of an instruction's operand: ModR/M, SIB, displacement */
static int rm_len(const BYTE *p)
{
    int mod = p[0] >> 6, r = p[0] & 7;
    if (mod == 3) return 1;
    if (mod == 0) return r == 5 ? 5 : r == 4 ? 2 : 1;
    return 1 + (r == 4) + (mod == 1 ? 1 : 4);
}

/* the length of an instruction functions begin with; 0: another one */
static int len_of(const BYTE *p)
{
    if ((p[0] & 0xF8) == 0xB8 || p[0] == 0x68 || p[0] == 0xA1) return 5;        /* mov r, imm; push imm; mov eax, [m] */
    if ((p[0] & 0xF0) == 0x50) return 1;                                        /* push, pop */
    if (p[0] == 0x6A) return 2;                                                 /* push imm8 */
    if (p[0] == 0x64 && p[1] == 0xA1) return 6;                                 /* mov eax, fs:[m] */
    if (p[0] == 0x83) return 2 + rm_len(p + 1);                                 /* cmp, sub, ... with imm8 */
    if (p[0] == 0x81) return 5 + rm_len(p + 1);
    if (p[0] == 0x8B || p[0] == 0x89 || p[0] == 0x8D || p[0] == 0x33 || p[0] == 0x2B || p[0] == 0x3B ||
        p[0] == 0x39 || p[0] == 0x85 || p[0] == 0xFF) return 1 + rm_len(p + 1);
    return 0;
}

static int hook_swap(void)
{
    HMODULE gdi = GetModuleHandleA("GDI32.DLL");
    BYTE *f = (BYTE *) GetProcAddress(gdi, "SwapBuffers");
    MEMORY_BASIC_INFORMATION mbi;
    DWORD old;
    int n = 0, k;

    if (!f) return 1;                   /* NT 3.1: the program has it from OPENGL32 */
    /* NT 3.1 after GL31SYS: GDI32 only hands on to GPUWIN's OPENGL32, which calls DrvSwapBuffers */
    if (VirtualQuery(f, &mbi, sizeof(mbi)) && mbi.AllocationBase != (PVOID) gdi) return 1;
    if (swap_orig) return 1;
    while (n < 5) {
        k = len_of(f + n);
        if (!k) return 0;
        n += k;
    }
    swap_orig = VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!swap_orig) return 0;
    for (k = 0; k < n; k++) swap_orig[k] = f[k];
    swap_orig[n] = 0xE9;
    *(DWORD *) (swap_orig + n + 1) = (DWORD) (f + n) - (DWORD) (swap_orig + n + 5);
    if (!VirtualProtect(f, 5, PAGE_EXECUTE_READWRITE, &old)) return 0;
    *(DWORD *) (f + 1) = (DWORD) swap_here - (DWORD) (f + 5);
    f[0] = 0xE9;
    VirtualProtect(f, 5, old, &old);
    return 1;
}
#endif

/* entry points by argument count: every argument is as wide as a pointer */
typedef ULONG_PTR ARG;
#define A1 ARG a
#define A2 ARG a, ARG b
#define A3 ARG a, ARG b, ARG c
#define A4 ARG a, ARG b, ARG c, ARG d
#define A5 ARG a, ARG b, ARG c, ARG d, ARG e
#define V1 a
#define V2 a, b
#define V3 a, b, c
#define V4 a, b, c, d
#define V5 a, b, c, d, e
#define STUB(n, k) \
    ARG APIENTRY n(A##k) \
    { \
        if (!load() || !p_##n) return 0; \
        return ((ARG (APIENTRY *)(A##k)) p_##n)(V##k); \
    }
ENTRIES(STUB)

BOOL WINAPI GwGlEntry(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void) reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        /* DisableThreadLibraryCalls is not on NT 3.1's KERNEL32: resolve it at
           run time so the DLL still loads there (it is only an optimisation). */
        HMODULE k = GetModuleHandleA("KERNEL32.DLL");
        BOOL (WINAPI *dtlc)(HMODULE) = k ? (BOOL (WINAPI *)(HMODULE))
            GetProcAddress(k, "DisableThreadLibraryCalls") : NULL;
        self = hinst;
        if (dtlc)
            dtlc(hinst);
        InitializeCriticalSection(&lk);
    }
    /* the renderer DLL stays loaded until the process ends (no FreeLibrary
       in DllMain) */
    return TRUE;
}
