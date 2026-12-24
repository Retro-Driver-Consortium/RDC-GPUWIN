/* GWSIMD.H - can programs use SSE2 and AVX on this computer?
 *
 * That the processor has them is not enough: Windows must switch them on and
 * must keep the registers of every thread when it goes to another one.
 *
 *   SSE   98 Second Edition, ME, 2000 and later do both. NT 3.1 to 4.0, 95
 *         and the first 98 do neither.
 *   AVX   Windows 7 with Service Pack 1 and later.
 *
 * WINSIMD (https://github.com/ages2001/WINSIMD) does it for the others, from
 * version 1.3 on. Older ones are not used here: 1.0 and 1.1 switch the
 * registers on but do not keep them (wrong pictures as soon as two threads
 * calculate), 1.2 can stop NT 3.1 on a processor with AVX.
 *
 * One source file of a program or DLL includes this. No C runtime; KERNEL32
 * only (ADVAPI32 is loaded when it is needed). NT 3.1 and later, 95, x64.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 */
#ifndef GWSIMD_H
#define GWSIMD_H
#include <windows.h>

#define GW_SIMD_CPU     1       /* the processor has SSE2 */
#define GW_SIMD_SSE2    2       /* ... and programs can use it */
#define GW_SIMD_AVX     4       /* ... and AVX */
#define GW_SIMD_NEED    8       /* this Windows needs WINSIMD for SSE2 */
#define GW_SIMD_WINSIMD 16      /* WINSIMD 1.3 or later runs and keeps the registers */
#define GW_SIMD_OLD     32      /* a WINSIMD before 1.3 runs */

#define GW_SIMD_WANTED  0x0103  /* the version: 1.3 */

static int gwsimd_cpuid(unsigned leaf, unsigned *r)
{
#ifndef _WIN64
    unsigned a, b;
    /* no CPUID instruction before some 486: the ID flag cannot be changed */
    __asm__ volatile ("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %0\n\tpushl %0\n\tpopfl\n\t"
                      "pushfl\n\tpopl %0\n\tpushl %1\n\tpopfl" : "=&r" (a), "=&r" (b) : : "cc");
    if (!((a ^ b) & 0x200000)) return 0;
#endif
    __asm__ volatile ("cpuid" : "=a" (r[0]), "=b" (r[1]), "=c" (r[2]), "=d" (r[3]) : "a" (0), "c" (0));
    if (r[0] < leaf) return 0;
    __asm__ volatile ("cpuid" : "=a" (r[0]), "=b" (r[1]), "=c" (r[2]), "=d" (r[3]) : "a" (leaf), "c" (0));
    return 1;
}

#ifndef _WIN64
/* gwsimd_probe(): 1 if SSE2 instructions run, 0 if they raise an exception
   (Windows has not switched them on). Its own exception frame at FS:[0]; the
   handler goes on at gwsimd_resume with EAX = 0. */
extern int gwsimd_probe(void);
extern char gwsimd_resume[];
EXCEPTION_DISPOSITION __cdecl gwsimd_handler(EXCEPTION_RECORD *er, void *frame, CONTEXT *ctx, void *dc);

EXCEPTION_DISPOSITION __cdecl gwsimd_handler(EXCEPTION_RECORD *er, void *frame, CONTEXT *ctx, void *dc)
{
    (void)frame; (void)dc;
    if (er->ExceptionFlags & 6) return ExceptionContinueSearch;         /* unwinding */
    ctx->Eax = 0;
    ctx->Eip = (DWORD)gwsimd_resume;
    return ExceptionContinueExecution;
}

__asm__(".text\n"
        ".globl _gwsimd_probe\n"
        "_gwsimd_probe:\n"
        "    pushl $_gwsimd_handler\n"
        "    pushl %fs:0\n"
        "    movl %esp, %fs:0\n"
        "    movl $1, %eax\n"
        "    pxor %xmm0, %xmm0\n"
        "    addsd %xmm0, %xmm0\n"
        ".globl _gwsimd_resume\n"
        "_gwsimd_resume:\n"
        "    popl %fs:0\n"
        "    addl $4, %esp\n"
        "    ret\n");
#else
static int gwsimd_probe(void) { return 1; }
#endif

/* the version of the WINSIMD that runs (0: none) and what it keeps: 1 at work,
   2 the SSE registers, 4 the upper halves of the AVX ones */
static DWORD gwsimd_winsimd(DWORD *flags)
{
    DWORD v = GetVersion(), ver = 0, n = 0;

    *flags = 0;
    if (v & 0x80000000UL) {
        struct { DWORD size, magic, version, flags, more[11]; } s;
        HANDLE h;
        if ((v & 0xFF) < 4) return 0;                   /* Win32s */
        h = CreateFileA("\\\\.\\WINSIMD", 0, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) return 0;
        s.magic = 0;
        if (DeviceIoControl(h, 2, NULL, 0, &s, sizeof(s), &n, NULL) && s.magic == 0x44475357UL) {
            ver = s.version;
            *flags = s.flags;
        }
        CloseHandle(h);
    } else {
        typedef LONG (WINAPI *OPEN)(HKEY, LPCSTR, DWORD, REGSAM, HKEY *);
        typedef LONG (WINAPI *GET)(HKEY, LPCSTR, DWORD *, DWORD *, BYTE *, DWORD *);
        typedef LONG (WINAPI *CLOSE)(HKEY);
        HMODULE m = LoadLibraryA("ADVAPI32.DLL");
        OPEN o = m ? (OPEN)(void *)GetProcAddress(m, "RegOpenKeyExA") : NULL;
        GET g = m ? (GET)(void *)GetProcAddress(m, "RegQueryValueExA") : NULL;
        CLOSE c = m ? (CLOSE)(void *)GetProcAddress(m, "RegCloseKey") : NULL;
        HKEY k;
        if (o && g && c &&
            !o(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\winsimd\\Runtime", 0, KEY_QUERY_VALUE, &k)) {
            n = sizeof(ver);
            if (g(k, "Version", NULL, NULL, (BYTE *)&ver, &n)) ver = 1;         /* 1.2 and older do not tell */
            n = sizeof(*flags);
            if (g(k, "GuardFlags", NULL, NULL, (BYTE *)flags, &n)) *flags = 0;
            c(k);
        }
        if (m) FreeLibrary(m);
    }
    return ver;
}

static unsigned gw_simd(void)
{
    static unsigned known;
    unsigned r[4], c1, w = 0x80000000U;
    DWORD v = GetVersion(), major = v & 0xFF, minor = v >> 8 & 0xFF, build = v >> 16, flags, ver;
    int sse, avx;

    if (known) return known & 0x7FFFFFFF;
    if (gwsimd_cpuid(1, r) && (r[3] & 0x07000000) == 0x07000000) {      /* FXSR, SSE, SSE2 */
        c1 = r[2];
        w |= GW_SIMD_CPU;
        if (v & 0x80000000UL) {
            OSVERSIONINFOA o;
            BOOL (WINAPI *get)(OSVERSIONINFOA *) = (BOOL (WINAPI *)(OSVERSIONINFOA *))(void *)
                GetProcAddress(GetModuleHandleA("KERNEL32.DLL"), "GetVersionExA");
            o.dwOSVersionInfoSize = sizeof(o);
            build = get && get(&o) ? o.dwBuildNumber & 0xFFFF : 0;
            sse = major == 4 && (minor > 10 || (minor == 10 && build >= 2222));
            avx = 0;
        } else {
            sse = major >= 5;
            avx = major > 6 || (major == 6 && (minor > 1 || (minor == 1 && build >= 7601)));
        }
        ver = gwsimd_winsimd(&flags);
        if (ver && ver < GW_SIMD_WANTED) { w |= GW_SIMD_OLD; flags = 0; }
        if (flags & 1) w |= GW_SIMD_WINSIMD;
        if (!sse) w |= GW_SIMD_NEED;
        if ((sse || (flags & 3) == 3) && gwsimd_probe()) {
            w |= GW_SIMD_SSE2;
            if ((avx || (flags & 5) == 5) && (c1 & 0x18000000) == 0x18000000) {         /* OSXSAVE, AVX */
                __asm__ volatile (".byte 0x0F, 0x01, 0xD0" : "=a" (r[0]), "=d" (r[3]) : "c" (0));       /* XGETBV */
                if ((r[0] & 6) == 6) w |= GW_SIMD_AVX;
            }
        }
    }
    known = w;
    return w & 0x7FFFFFFF;
}

#endif
