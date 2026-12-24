/*
 * GWWINVER.H - the Windows that runs, by the name people know, and behind it
 * in parentheses the version's number and the service pack:
 *
 *   Windows 3.1 (386 enhanced mode, DOS 6.22)
 *   Windows 98 SE (4.10.2222 A)
 *   Windows NT 4.0 (4.0.1381, Service Pack 1)
 *   Windows XP x64 (5.2.3790, Service Pack 2)
 *   Windows 7 x86 (6.1.7601, Service Pack 1)
 *
 * gw_winver(out) writes up to 99 characters and the final 0. Win32 (NT 3.1,
 * 95 and later) and x64 without a C runtime; 16-bit programs for Windows 1.x
 * to 3.x, which on Windows 95 to ME call gw_winver9x() with three values of
 * the registry (Software\Microsoft\Windows\CurrentVersion).
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GWWINVER_H
#define GWWINVER_H

#ifdef _WIN32

/* a text of HKEY_LOCAL_MACHINE; ADVAPI32 is loaded for it (no import) */
static DWORD gwv_reg(const char *key, const char *name, char *buf, DWORD size)
{
    typedef LONG (WINAPI *OPEN)(HKEY, LPCSTR, DWORD, REGSAM, HKEY *);
    typedef LONG (WINAPI *GET)(HKEY, LPCSTR, DWORD *, DWORD *, BYTE *, DWORD *);
    typedef LONG (WINAPI *CLOSE)(HKEY);
    HMODULE m = LoadLibraryA("ADVAPI32.DLL");
    OPEN o = m ? (OPEN)(void *)GetProcAddress(m, "RegOpenKeyExA") : NULL;
    GET g = m ? (GET)(void *)GetProcAddress(m, "RegQueryValueExA") : NULL;
    CLOSE c = m ? (CLOSE)(void *)GetProcAddress(m, "RegCloseKey") : NULL;
    DWORD type = 0, n = size - 1;
    HKEY k;

    buf[0] = 0;
    if (o && g && c && !o(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE, &k)) {
        if (g(k, name, NULL, &type, (BYTE *)buf, &n)) type = n = 0;
        buf[n] = 0;
        c(k);
    }
    if (m) FreeLibrary(m);
    return type;
}

static void gw_winver(char *out)
{
    struct { DWORD size, major, minor, build, platform; WCHAR csd[128]; WORD spmaj, spmin, suite; BYTE product, more; } r;
    OSVERSIONINFOA a;
    HMODULE k = GetModuleHandleA("KERNEL32.DLL"), n = GetModuleHandleA("NTDLL.DLL");
    BOOL (WINAPI *get)(OSVERSIONINFOA *) = (BOOL (WINAPI *)(OSVERSIONINFOA *))(void *)GetProcAddress(k, "GetVersionExA");
    LONG (WINAPI *rtl)(void *) = n ? (LONG (WINAPI *)(void *))(void *)GetProcAddress(n, "RtlGetVersion") : NULL;
    BOOL (WINAPI *wow)(HANDLE, BOOL *) = (BOOL (WINAPI *)(HANDLE, BOOL *))(void *)GetProcAddress(k, "IsWow64Process");
    DWORD v = GetVersion();
    int maj = (int)(v & 0xFF), min = (int)(v >> 8 & 0xFF), build = v & 0x80000000UL ? 0 : (int)(v >> 16), server = 0, i, w;
    BOOL x64 = sizeof(void *) == 8;
    char csd[64], *q = csd;
    const char *name, *s;

    csd[0] = 0;
    r.size = 276;                               /* RTL_OSVERSIONINFOW */
    r.csd[0] = 0;                               /* 2000 without a service pack leaves it as it is */
    if (!(v & 0x80000000UL) && maj >= 5 && rtl && !rtl(&r)) {
        maj = (int)r.major; min = (int)r.minor; build = (int)(r.build & 0xFFFF);
        for (i = 0; i < 63 && r.csd[i]; i++) csd[i] = r.csd[i] < 127 ? (char)r.csd[i] : '?';
        csd[i] = 0;
        r.size = 284;                           /* RTL_OSVERSIONINFOEXW: 2000 SP6, XP and later */
        if (!rtl(&r)) server = r.product > 1;
    } else if (get) {
        a.dwOSVersionInfoSize = sizeof(a);
        if (get(&a)) {
            build = (int)(a.dwBuildNumber & 0xFFFF);
            for (i = 0; i < 63 && a.szCSDVersion[i]; i++) csd[i] = a.szCSDVersion[i];
            csd[i] = 0;
        }
    } else {                                    /* NT 3.1 */
        if (gwv_reg("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "CSDVersion", csd, sizeof(csd)) != REG_SZ) csd[0] = 0;
        if (!csd[0] && gwv_reg("SYSTEM\\CurrentControlSet\\Control\\Windows", "CSDVersion", csd, sizeof(csd)) == REG_DWORD) {
            i = (int)(*(DWORD *)csd >> 8 & 0xFF);
            csd[0] = 0;
            if (i) wsprintfA(csd, "Service Pack %d", i);
        } else if (csd[0] < 'A') csd[0] = 0;
    }
    if (!x64 && wow && !wow(GetCurrentProcess(), &x64)) x64 = FALSE;
    while (*q == ' ') q++;                      /* " A " of 98 Second Edition */
    for (i = lstrlenA(q); i > 0 && q[i - 1] == ' '; i--) q[i - 1] = 0;

    if (v & 0x80000000UL) {
        if (maj < 4) { wsprintfA(out, "Windows %d.%d (Win32s)", maj, min == 10 ? 1 : min); return; }
        name = min == 0 ? build >= 1111 ? "95 OSR2" : "95" : min == 10 ? build >= 2222 ? "98 SE" : "98" : min == 90 ? "ME" : "9x";
        wsprintfA(out, "Windows %s (%d.%02d.%d%s%s)", (LPSTR)name, maj, min, build, (LPSTR)(*q ? " " : ""), (LPSTR)q);
        return;
    }
    w = maj * 100 + min;
    if (maj < 5) {
        name = w == 310 ? "NT 3.1" : w == 350 ? "NT 3.5" : w == 351 ? "NT 3.51" : "NT 4.0";
        s = "";
    } else {
        name = w == 500 ? "2000" : w == 501 ? "XP" : w == 502 ? !server && x64 ? "XP" : "Server 2003" :
               w == 600 ? server ? "Server 2008" : "Vista" : w == 601 ? server ? "Server 2008 R2" : "7" :
               w == 602 ? server ? "Server 2012" : "8" : w == 603 ? server ? "Server 2012 R2" : "8.1" :
               server ? "Server" : build >= 22000 ? "11" : "10";
        s = w == 500 ? "" : x64 ? " x64" : " x86";
    }
    wsprintfA(out, "Windows %s%s (%d.%d.%d%s%s)", (LPSTR)name, (LPSTR)s, maj, min, build, (LPSTR)(*q ? ", " : ""), (LPSTR)q);
}

#else   /* ---- 16 bit ---- */

extern unsigned gwv_dos(void);          /* AL, AH: DOS version */
#pragma aux gwv_dos = \
    "mov ax, 3000h" \
    "int 21h" \
    value [ax] modify [bx cx dx];
extern unsigned gwv_dostrue(void);      /* the same past SETVER, DOS 5 and later */
#pragma aux gwv_dostrue = \
    "mov ax, 3306h" \
    "xor bx, bx" \
    "int 21h" \
    value [bx] modify [ax cx dx];
extern unsigned gwv_id(void);           /* Windows 3.1 and later: 030Ah, 030Bh; else 0 */
#pragma aux gwv_id = \
    "mov ax, 160Ah" \
    "xor bx, bx" \
    "int 2Fh" \
    value [bx] modify [ax cx dx si di];
extern unsigned gwv_386(void);          /* AL: 1 or FFh for Windows/386 2.x */
#pragma aux gwv_386 = \
    "mov ax, 1600h" \
    "int 2Fh" \
    value [ax] modify [bx cx dx si di];

static void gw_winver(char *out)
{
    unsigned v = LOWORD(GetVersion()), maj = v & 0xFF, min = v >> 8, d = gwv_dos();
    char dos[20];

    if ((d & 0xFF) >= 5 && gwv_dostrue()) d = gwv_dostrue();
    sprintf(dos, "DOS %u.%02u", d & 0xFF, d >> 8);
    if (maj < 2) sprintf(out, "Windows 1.0x (%u.%02u, %s)", maj, min, (LPSTR)dos);
    else if (maj == 2) {
        d = gwv_386() & 0xFF;
        sprintf(out, d == 1 || d == 0xFF ? "Windows/386 %u.%02u (%s)" : "Windows %u.%02u (%s)", maj, min, (LPSTR)dos);
    }
#ifndef OLDWIN
    else {
        DWORD f = GetWinFlags();
        WORD (FAR PASCAL *caps)(WORD) = (WORD (FAR PASCAL *)(WORD))GetProcAddress(GetModuleHandle("USER"), "WNETGETCAPS");
        int wfw = min >= 10 && caps && (caps(0xFFFF) & 0x8004) == 0x8004;
        /* GetVersion says 3.10 on 3.11 too */
        if (min >= 10 && gwv_id() == 0x030B) min = 11;
        sprintf(out, "Windows %s%s (%s, %s)", (LPSTR)(wfw ? "for Workgroups " : ""),
                (LPSTR)(min < 10 ? "3.0" : min > 10 ? "3.11" : "3.1"),
                (LPSTR)(f & 0x20 ? "386 enhanced mode" : f & 0x10 ? "standard mode" : "real mode"), (LPSTR)dos);
    }
#else
    else sprintf(out, "Windows %u.%02u (%s)", maj, min, (LPSTR)dos);
#endif
}

#ifdef GWWINVER_9X
/* "Microsoft Windows 98", "4.10.2222" and " A " */
static void gw_winver9x(char *out, char *product, char *number, char *letter)
{
    char *p = number, *name = product;
    unsigned min, build = 0, i;

    while (*p && *p != '.') p++;
    min = *p ? (unsigned)atoi(p + 1) : 1000;
    if (*p) p++;
    while (*p && *p != '.') p++;
    if (*p) build = (unsigned)atoi(p + 1);
    while (*letter == ' ') letter++;
    for (i = strlen(letter); i && letter[i - 1] == ' '; i--) letter[i - 1] = 0;
    if (min == 0) name = build >= 1111 ? "Windows 95 OSR2" : "Windows 95";
    else if (min == 10) name = build >= 2222 ? "Windows 98 SE" : "Windows 98";
    else if (min == 90) name = "Windows ME";
    else if (!name[0]) name = "Windows 95/98/ME";
    if (number[0]) sprintf(out, letter[0] ? "%s (%s %s)" : "%s (%s)", (LPSTR)name, (LPSTR)number, (LPSTR)letter);
    else strcpy(out, name);
}
#endif
#endif
#endif
