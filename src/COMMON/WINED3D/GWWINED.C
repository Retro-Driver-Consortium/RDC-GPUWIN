/*
 * GWWINED.C - what Wine's ddraw, wined3d and d3dcompiler ask of Wine itself or
 * of newer Windows versions, for DDRAW.DLL and D3DCOMPILER_47.DLL (see
 * BUILD.PY): messages for developers, a few functions of NTDLL and MSVCRT, and
 * OpenGL, which is loaded when it is needed. Without OpenGL DirectDraw stays,
 * Direct3D is not there.
 *
 * Set the environment variable GWDDRAW_LOG to a file name to get the messages.
 *
 * By ages2001, part of GPUWIN.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------ messages for developers */

static HANDLE gwd_log(void)
{
    static HANDLE h;
    char name[MAX_PATH];
    DWORD n;

    if (!h) {
        n = GetEnvironmentVariableA("GWDDRAW_LOG", name, sizeof(name));
        h = n && n < sizeof(name) ? CreateFileA(name, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL)
                                  : INVALID_HANDLE_VALUE;
    }
    return h;
}

unsigned char __cdecl __wine_dbg_get_channel_flags(void *channel) { return 7; }

int __cdecl __wine_dbg_output(const char *str)
{
    HANDLE h = gwd_log();
    DWORD n;

    if (h != INVALID_HANDLE_VALUE)
        WriteFile(h, str, (DWORD)strlen(str), &n, NULL);
    return 0;
}

int __cdecl __wine_dbg_header(int cls, void *channel, const char *function)
{
    if (gwd_log() == INVALID_HANDLE_VALUE)
        return -1;
    __wine_dbg_output(function);
    __wine_dbg_output(": ");
    return 0;
}

const char *__cdecl __wine_dbg_strdup(const char *str)
{
    static char ring[8][256];
    static LONG next;
    char *p = ring[InterlockedIncrement(&next) & 7];

    lstrcpynA(p, str, 256);
    return p;
}

int WINAPI __wine_dbg_write(const char *str, unsigned int len)
{
    HANDLE h = gwd_log();
    DWORD n;

    if (h != INVALID_HANDLE_VALUE)
        WriteFile(h, str, len, &n, NULL);
    return (int)len;
}

const char *const vkd3d_dbg_env_name = "VKD3D_SHADER_DEBUG";
void vkd3d_set_log_callback(void *callback) { }

/* --------------------------------------------------- functions of newer DLLs */

LONG WINAPI NtDelayExecution(BOOLEAN alertable, const LARGE_INTEGER *t)
{
    Sleep(t && t->QuadPart < 0 ? (DWORD)(-t->QuadPart / 10000) : 0);
    return 0;
}

HRESULT WINAPI SetThreadDescription(HANDLE thread, const WCHAR *name) { return S_OK; }

void *__cdecl _recalloc(void *p, size_t n, size_t size)
{
    size_t old = p ? _msize(p) : 0, all = n * size;
    char *q;

    if (size && n > (size_t)-1 / size)
        return NULL;
    if ((q = realloc(p, all)) && all > old)
        memset(q + old, 0, all - old);
    return q;
}

#ifndef InterlockedExchangeAddSizeT
SIZE_T WINAPI InterlockedExchangeAddSizeT(SIZE_T volatile *p, SIZE_T v) { return __sync_fetch_and_add(p, v); }
#endif

/* ----------------------------------------------------------------- OpenGL */

HMODULE gw_opengl(void)
{
    static HMODULE h;

    if (!h)
        h = LoadLibraryA("OPENGL32.DLL");
    return h;
}

#ifdef _WIN64
#define GWD_IMP(name, bytes) "__imp_" #name
#else
#define GWD_IMP(name, bytes) "__imp__" #name "@" #bytes
#endif
#define GWD_GL(ret, name, bytes, decl, args)                                    \
    static ret WINAPI gwd_##name decl                                           \
    {                                                                           \
        static ret (WINAPI *p) decl;                                            \
        if (!p && !(p = (void *)GetProcAddress(gw_opengl(), #name)))            \
            return (ret)0;                                                      \
        return p args;                                                          \
    }                                                                           \
    void *gwd_imp_##name __asm__(GWD_IMP(name, bytes)) = (void *)gwd_##name;

GWD_GL(HGLRC, wglCreateContext, 4, (HDC dc), (dc))
GWD_GL(BOOL, wglDeleteContext, 4, (HGLRC rc), (rc))
GWD_GL(HGLRC, wglGetCurrentContext, 0, (void), ())
GWD_GL(HDC, wglGetCurrentDC, 0, (void), ())
GWD_GL(PROC, wglGetProcAddress, 4, (LPCSTR name), (name))
GWD_GL(BOOL, wglMakeCurrent, 8, (HDC dc, HGLRC rc), (dc, rc))
GWD_GL(BOOL, wglShareLists, 8, (HGLRC a, HGLRC b), (a, b))

#define GWD_VOID(name)                                                          \
    void WINAPI name(UINT cap)                                                  \
    {                                                                           \
        static void (WINAPI *p)(UINT);                                          \
        if (p || (p = (void *)GetProcAddress(gw_opengl(), #name)))              \
            p(cap);                                                             \
    }
GWD_VOID(glEnable)
GWD_VOID(glDisable)

/* ------------------------ D3D10.DLL, D3D10_1.DLL: DXVK's D3D10CORE.DLL makes
 * the device. NT 3.1 keeps it as D3D10COR.DLL: 8 letters on its disks */

#ifdef GW_D3D10
HRESULT WINAPI D3D10CoreCreateDevice(void *factory, void *adapter, UINT flags, int level, void **device)
{
    static HRESULT (WINAPI *p)(void *, void *, UINT, int, void **);
    HMODULE h;

    if (!p) {
        if (!(h = LoadLibraryA("D3D10CORE.DLL")) && !(h = LoadLibraryA("D3D10COR.DLL")))
            return E_FAIL;
        p = (void *)GetProcAddress(h, "D3D10CoreCreateDevice");
    }
    return p ? p(factory, adapter, flags, level, device) : E_FAIL;
}
#endif
