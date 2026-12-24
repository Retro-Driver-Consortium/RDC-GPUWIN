/*
 * GWGLU.C - the one function Microsoft's GLU32.DLL has and SGI's code has not:
 * the texts of errors in Unicode; and what its C++ part wants of a C++ runtime,
 * so that none of the compiler's (made for a Pentium Pro) comes in.
 *
 * By ages2001, part of GPUWIN and WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */

const unsigned char *WINAPI gluErrorString(unsigned e);

const wchar_t *WINAPI gluErrorUnicodeStringEXT(unsigned e)
{
    static wchar_t text[4][100];
    static LONG k;
    const char *s = (const char *)gluErrorString(e);
    wchar_t *d;
    int i;

    if (!s) return NULL;
    InterlockedIncrement(&k);
    d = text[k & 3];
    for (i = 0; s[i] && i < 99; i++) d[i] = (unsigned char)s[i];
    d[i] = 0;
    return d;
}

#ifdef _WIN64
#define NEW "_Znwy"
#define NEWA "_Znay"
#define DELS "_ZdlPvy"
#define DELAS "_ZdaPvy"
#else
#define NEW "__Znwj"
#define NEWA "__Znaj"
#define DELS "__ZdlPvj"
#define DELAS "__ZdaPvj"
#endif
#ifdef _WIN64
#define U ""
#else
#define U "_"
#endif
void *cxx_new(size_t n) __asm__(NEW);
void *cxx_newa(size_t n) __asm__(NEWA);
void cxx_del(void *p) __asm__(U "_ZdlPv");
void cxx_dela(void *p) __asm__(U "_ZdaPv");
void cxx_dels(void *p, size_t n) __asm__(DELS);
void cxx_delas(void *p, size_t n) __asm__(DELAS);
void *cxx_new(size_t n) { return malloc(n ? n : 1); }
void *cxx_newa(size_t n) { return malloc(n ? n : 1); }
void cxx_del(void *p) { free(p); }
void cxx_dela(void *p) { free(p); }
void cxx_dels(void *p, size_t n) { (void)n; free(p); }
void cxx_delas(void *p, size_t n) { (void)n; free(p); }
void __cxa_pure_virtual(void) { ExitProcess(3); }
