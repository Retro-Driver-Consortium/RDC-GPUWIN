/*
 * GWINST - installs GPUWIN on Windows 1.0x, 2.x and 3.x from MS-DOS.
 *
 *   GWINST                          a list of the Windows found, Install or Remove
 *   GWINST C:\WINDOWS [/W:1280 /H:1024 /D:16 /R:85]     without questions
 *   GWINST C:\WINDOWS /U            Windows' own display driver again
 *
 * It lies in the DOS folder of a GPUWIN package, next to GWDOS.COM and the
 * GPU drivers (<name>.BIN or <name>1.BIN...), with WIN1X, WIN2X, WIN3X and FIRMWARE beside that
 * folder. Without /W and /H the driver takes the monitor's native mode.
 *
 * Windows 1.x and 2.x: GWDOS.COM and the GPU drivers go to \GPUWIN on the
 * drive of Windows, a line for GWDOS into AUTOEXEC.BAT, and the display driver
 * into WIN100.BIN or WIN200.BIN (no Windows disks needed). Windows 3.x: the
 * drivers go to its SYSTEM directory and into SYSTEM.INI. The old files are
 * kept and put back with Remove.
 *
 * From WINVBE's INSTALL. By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dos.h>
#include <direct.h>
#include <io.h>
#include <conio.h>
#include <process.h>
#include <stdarg.h>

static char windir[128], sysdir[128], pkgdir[128];      /* pkgdir: the DOS folder of the package, with \ */
static char base[12];                   /* GWAMD, GWINTEL, GWNV, GWVIRT */
static char *ini;                       /* SYSTEM.INI (WIN.INI for 1.x/2.x) */
static long inilen;
static int kind;                        /* 1, 2: Windows 1.x, 2.x; 30, 31: 3.0, 3.1x */
static char *inifile, *inibak;
static int quiet;                       /* no screen, plain lines */

/* ---------------- the screen ---------------- */
static unsigned char far *vram;
static int band = 0x1F;                 /* the vendor's colour */

static void put(int x, int y, int attr, char *s)
{
    unsigned char far *p = vram + (y * 80 + x) * 2;
    while (*s && x++ < 80) { *p++ = *s++; *p++ = (unsigned char)attr; }
}

static void box(int x, int y, int w, int h, int attr)
{
    int i, k;
    for (i = 0; i < h; i++)
        for (k = 0; k < w; k++) {
            unsigned char far *p = vram + ((y + i) * 80 + x + k) * 2;
            p[0] = ' '; p[1] = (unsigned char)attr;
        }
}

static int logy;
static void say(char *f, ...)           /* a line of the log */
{
    static char s[200];
    va_list a;
    va_start(a, f);
    vsprintf(s, f, a);
    va_end(a);
    if (quiet) { printf("%s\n", s); return; }
    if (logy > 21) {
        unsigned char far *p = vram + (6 * 80) * 2;
        _fmemmove(p, p + 160, 15 * 160);
        logy = 21;
        box(2, 21, 76, 1, 0x70);
    }
    s[74] = 0;
    put(3, logy++, 0x70, s);
}

static void frame(char *foot)
{
    box(0, 0, 80, 25, 0x70);
    box(0, 0, 80, 3, band);
    put(3, 1, band | 0x0F, "GPUWIN Setup for MS-DOS");
    put(57, 1, band | 0x0F, "GPU drivers of Linux");
    put(3, 4, 0x70, "                                                                       ");
    box(0, 24, 80, 1, band);
    put(3, 24, band | 0x0F, foot);
    logy = 6;
}

static void cursor(int on)
{
    union REGS r;
    r.h.ah = 1; r.x.cx = on ? 0x0607 : 0x2000;
    int86(0x10, &r, &r);
}

static int key(void)
{
    int c = getch();
    return c ? c : 256 + getch();
}

/* ---------------- files ---------------- */
static int exists(char *path) { return access(path, 0) == 0; }

static int copy_file(char *src, char *dst)
{
    FILE *i = fopen(src, "rb"), *o;
    static char buf[16384];
    size_t n;
    int ok = 1;
    if (!i) return 0;
    o = fopen(dst, "wb");
    if (!o) { fclose(i); return 0; }
    while ((n = fread(buf, 1, sizeof(buf), i)) > 0)
        if (fwrite(buf, 1, n, o) != n) { ok = 0; break; }
    fclose(i);
    if (fclose(o)) ok = 0;
    if (!ok) remove(dst);
    return ok;
}

static int put_file(char *src, char *dst)
{
    if (!exists(src)) { say("%s is not in this package.", src); return 0; }
    if (!copy_file(src, dst)) { say("Cannot copy %s to %s (disk full?)", src, dst); return 0; }
    say("%s", dst);
    return 1;
}

static int load_ini(void)
{
    char p[160];
    FILE *f;
    sprintf(p, "%s\\%s", windir, inifile);
    f = fopen(p, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); inilen = ftell(f); fseek(f, 0, SEEK_SET);
    if (inilen > 60000L) { fclose(f); return 0; }
    ini = malloc((size_t)inilen + 4096);
    if (!ini) { fclose(f); return 0; }
    fread(ini, 1, (size_t)inilen, f);
    ini[inilen] = 0;
    fclose(f);
    return 1;
}

static int save_ini(void)
{
    char p[160], b[160];
    FILE *f;
    sprintf(p, "%s\\%s", windir, inifile);
    sprintf(b, "%s\\%s", windir, inibak);
    if (!exists(b)) copy_file(p, b);            /* the first one is kept */
    f = fopen(p, "wb");
    if (!f) return 0;
    fwrite(ini, 1, strlen(ini), f);
    fclose(f);
    return 1;
}

/* ---------------- INI files ---------------- */
/* find start of line i.e. after '\n' */
static char *find_section(char *sec)
{
    char *p = ini;
    size_t n = strlen(sec);
    while (*p) {
        char *q = p;
        while (*q == ' ' || *q == '\t') q++;
        if (*q == '[' && !strnicmp(q + 1, sec, n) && q[1 + n] == ']') {
            char *e = strchr(q, '\n');
            return e ? e + 1 : q + strlen(q);
        }
        p = strchr(p, '\n');
        if (!p) break;
        p++;
    }
    return NULL;
}

static void insert_text(char *at, char *txt)
{
    size_t l = strlen(txt);
    memmove(at + l, at, strlen(at) + 1);
    memcpy(at, txt, l);
}

static void delete_text(char *at, size_t l)
{
    memmove(at, at + l, strlen(at + l) + 1);
}

static void ini_set(char *sec, char *key, char *val)
{
    char line[200];
    char *s = find_section(sec), *p;
    size_t kl = strlen(key);
    sprintf(line, "%s=%s\r\n", key, val);
    if (!s) {
        size_t l = strlen(ini);
        if (l && ini[l - 1] != '\n') strcat(ini, "\r\n");
        strcat(ini, "[");
        strcat(ini, sec);
        strcat(ini, "]\r\n");
        strcat(ini, line);
        return;
    }
    p = s;
    while (*p && *p != '[') {
        char *q = p, *e = strchr(p, '\n');
        while (*q == ' ' || *q == '\t') q++;
        if (!strnicmp(q, key, kl)) {
            char *r = q + kl;
            while (*r == ' ' || *r == '\t') r++;
            if (*r == '=') {
                size_t ll = e ? (size_t)(e + 1 - p) : strlen(p);
                delete_text(p, ll);
                insert_text(p, line);
                return;
            }
        }
        if (!e) { p += strlen(p); break; }
        p = e + 1;
    }
    /* insert at end of section (before trailing blank lines) */
    while (p > s && (p[-1] == '\n' || p[-1] == '\r')) {
        char *b = p - 1;
        while (b > s && (b[-1] == '\r')) b--;
        if (b > s && b[-1] == '\n') p = b; else break;
    }
    insert_text(p, line);
}

/* line "key=val" (case-insensitive) in the section: pointer to it, or NULL */
static char *ini_line(char *sec, char *key, char *val)
{
    char *s = find_section(sec), *p;
    size_t kl = strlen(key), vl = strlen(val);
    if (!s) return NULL;
    for (p = s; *p && *p != '[';) {
        char *q = p, *e = strchr(p, '\n');
        while (*q == ' ' || *q == '\t') q++;
        if (!strnicmp(q, key, kl)) {
            char *r = q + kl;
            while (*r == ' ' || *r == '\t') r++;
            if (*r == '=') {
                r++;
                while (*r == ' ' || *r == '\t') r++;
                if (!strnicmp(r, val, vl) && (r[vl] == '\r' || r[vl] == '\n' || r[vl] == ' ' || !r[vl]))
                    return p;
            }
        }
        if (!e) break;
        p = e + 1;
    }
    return NULL;
}

/* add "key=val" to the section (for keys that may repeat, like device=) */
static void ini_add(char *sec, char *key, char *val)
{
    char line[200], *s;
    if (ini_line(sec, key, val)) return;
    s = find_section(sec);
    sprintf(line, "%s=%s\r\n", key, val);
    if (!s) { ini_set(sec, key, val); return; }
    insert_text(s, line);
}

static void ini_remove(char *sec, char *key, char *val)
{
    char *p = ini_line(sec, key, val);
    if (p) {
        char *e = strchr(p, '\n');
        delete_text(p, e ? (size_t)(e + 1 - p) : strlen(p));
    }
}

static void ini_get(char *sec, char *key, char *out, int n)
{
    char *s = find_section(sec), *p;
    size_t kl = strlen(key);
    out[0] = 0;
    if (!s) return;
    for (p = s; *p && *p != '[';) {
        char *q = p, *e = strchr(p, '\n');
        while (*q == ' ' || *q == '\t') q++;
        if (!strnicmp(q, key, kl)) {
            char *r = q + kl;
            while (*r == ' ' || *r == '\t') r++;
            if (*r == '=') {
                int i = 0;
                r++;
                while (*r == ' ') r++;
                while (*r && *r != '\r' && *r != '\n' && i < n - 1) out[i++] = *r++;
                out[i] = 0;
                return;
            }
        }
        if (!e) break;
        p = e + 1;
    }
}

/* the GPU drivers: <base>.BIN or <base>1.BIN, <base>2.BIN, ... from sdir to ddir */
static int put_drivers(char *sdir, char *ddir)
{
    static char s[160], d[160];
    int i, n = 0;
    for (i = 0; i < 10; i++) {
        if (i) sprintf(s, "%s%s%d.BIN", sdir, base, i); else sprintf(s, "%s%s.BIN", sdir, base);
        if (!exists(s)) { if (i) break; else continue; }
        sprintf(d, "%s%s", ddir, s + strlen(sdir));
        if (!put_file(s, d)) return 0;
        n++;
    }
    if (!n) say("The GPU drivers (%s.BIN or %s1.BIN) are not in %s", base, base, sdir);
    return n;
}

/* ---------------- Windows 1.x/2.x: WIN100/WIN200.BIN ----------------
 * Windows 1.x/2.x Setup links the core modules (KERNEL ... DISPLAY ... USER)
 * into WIN100.BIN / WIN200.BIN and WIN100.OVL / WIN200.OVL:
 *  - .BIN: KERNEL's DOS header, then per module the NE header with its tables
 *    (without the non-resident names), the PRELOAD segments (with their
 *    relocation records) and the PRELOAD resources, each on a paragraph
 *    boundary; NE+08h holds the paragraph of the next module (0 = end),
 *  - .OVL: per module the non-resident names (NE+2Ch = paragraph in the
 *    .OVL), the segments that are not preloaded and a copy of every resource
 *    and of every preloaded discardable segment (to reload them),
 *  - segment/resource offsets are paragraphs in the .BIN for preloaded
 *    objects and in the .OVL otherwise; for preloaded discardable segments
 *    the minimum allocation field and for preloaded resources the reserved
 *    handle field hold the paragraph of the .OVL copy.
 * GWINST replaces the DISPLAY module with GPUWIN's driver: its .OVL part is
 * appended to the .OVL, the modules after it move in the .BIN.  The
 * original files are kept as WIN?00.BAK / WIN?00.OBK; they are the source
 * of every later installation and are put back with GWINST /U. */
#define NE_PRELOAD 0x0040
#define NE_DISCARD 0x1000
#define NE_RELOCS  0x0100
#define MAXSEG     16
#define MAXRES     64

static unsigned char nehdr[0x800];
static char cbuf[4096];

static unsigned rdw(unsigned char *p) { return p[0] | (p[1] << 8); }
static void wrw(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }

static unsigned fgetw(FILE *f, long pos)
{
    unsigned char b[2] = { 0, 0 };
    fseek(f, pos, SEEK_SET);
    fread(b, 1, 2, f);
    return rdw(b);
}

static int fcopy(FILE *o, FILE *i, long pos, long n)
{
    fseek(i, pos, SEEK_SET);
    while (n > 0) {
        size_t k = n > (long)sizeof(cbuf) ? sizeof(cbuf) : (size_t)n;
        if (fread(cbuf, 1, k, i) != k || fwrite(cbuf, 1, k, o) != k) return 0;
        n -= k;
    }
    return 1;
}

static long fpad(FILE *o)
{
    long p = ftell(o);
    while (p & 15) { fputc(0, o); p++; }
    return p;
}

static long pad16(long n) { return (n + 15) & ~15L; }

static int copy_named(char *dir, char *a, char *b)
{
    char s[160], t[160];
    sprintf(s, "%s\\%s", dir, a);
    sprintf(t, "%s\\%s", dir, b);
    return copy_file(s, t);
}

/* position of the DISPLAY module in the .BIN and of the next module */
static int find_display(FILE *b, long *start, long *end)
{
    long ne = 0x400;
    int n;
    for (n = 0; n < 64; n++) {
        unsigned char h[0x40], name[16];
        unsigned nxt, rn;
        fseek(b, ne, SEEK_SET);
        if (fread(h, 1, 0x40, b) != 0x40 || h[0] != 'N' || h[1] != 'E') return 0;
        nxt = rdw(h + 8);
        rn = rdw(h + 0x26);
        fseek(b, ne + rn, SEEK_SET);
        fread(name, 1, 8, b);
        if (name[0] == 7 && !memcmp(name + 1, "DISPLAY", 7)) {
            *start = ne;
            *end = (long)nxt << 4;
            return nxt != 0;
        }
        if (!nxt) return 0;
        ne = (long)nxt << 4;
    }
    return 0;
}

/* is the DISPLAY module of these files GPUWIN's (description in the .OVL)? */
static int display_is_ours(char *binp, char *ovlp)
{
    FILE *b = fopen(binp, "rb"), *o = fopen(ovlp, "rb");
    long s, e;
    int r = 0;
    if (b && o && find_display(b, &s, &e)) {
        unsigned np = fgetw(b, s + 0x2C), i;
        unsigned char t[80];
        fseek(o, (long)np << 4, SEEK_SET);
        memset(t, 0, sizeof(t));
        fread(t, 1, sizeof(t) - 1, o);
        for (i = 0; i + 6 < sizeof(t); i++)
            if (!memcmp(t + i, "GPUWIN", 6)) r = 1;
    }
    if (b) fclose(b);
    if (o) fclose(o);
    return r;
}

/* add delta paragraphs to the .BIN offsets of the modules from ne on */
static int shift_modules(FILE *f, long ne, int delta)
{
    int n;
    for (n = 0; n < 64 && ne; n++) {
        unsigned char h[0x40];
        unsigned nxt, segtab, restab, resnam, nseg, i;
        fseek(f, ne, SEEK_SET);
        if (fread(h, 1, 0x40, f) != 0x40) return 0;
        if (h[0] != 'N' || h[1] != 'E') return 1;      /* end block (zeros) */
        nxt = rdw(h + 8);
        if (nxt) wrw(h + 8, nxt + delta);
        fseek(f, ne, SEEK_SET);
        fwrite(h, 1, 0x40, f);
        segtab = rdw(h + 0x22); restab = rdw(h + 0x24); resnam = rdw(h + 0x26);
        nseg = rdw(h + 0x1C);
        if (nseg * 8U > sizeof(cbuf)) return 0;
        fseek(f, ne + segtab, SEEK_SET);
        fread(cbuf, 1, nseg * 8, f);
        for (i = 0; i < nseg; i++) {
            unsigned char *e = (unsigned char *)cbuf + i * 8;
            if (rdw(e) && (rdw(e + 4) & NE_PRELOAD)) wrw(e, rdw(e) + delta);
        }
        fseek(f, ne + segtab, SEEK_SET);
        fwrite(cbuf, 1, nseg * 8, f);
        if (resnam > restab + 2) {
            unsigned len = resnam - restab, q = 2;
            if (len > sizeof(cbuf)) return 0;
            fseek(f, ne + restab, SEEK_SET);
            fread(cbuf, 1, len, f);
            while (q + 8 <= len && rdw((unsigned char *)cbuf + q)) {
                unsigned cnt = rdw((unsigned char *)cbuf + q + 2), j;
                q += 8;
                for (j = 0; j < cnt && q + 12 <= len; j++, q += 12) {
                    unsigned char *e = (unsigned char *)cbuf + q;
                    if (rdw(e + 4) & NE_PRELOAD) wrw(e, rdw(e) + delta);
                }
            }
            fseek(f, ne + restab, SEEK_SET);
            fwrite(cbuf, 1, len, f);
        }
        ne = nxt ? ((long)(nxt + delta) << 4) : 0;
    }
    return 1;
}

/* build <windir>\WIN?00.BIN/.OVL from the backups with drv as DISPLAY */
static int failline;
#define FAIL { failline = __LINE__; goto out; }

static int link_display(char *drv, char *bak, char *obk, char *binp, char *ovlp)
{
    FILE *d = 0, *b = 0, *o = 0, *nb = 0, *no = 0;
    static char tb[160], to[160];
    long ne, nonres, start, end, cur, opos, ovlend, binlen;
    static long segpos[MAXSEG], segsz[MAXSEG], respos[MAXRES], ressz[MAXRES];
    unsigned hl, nseg, segtab, restab, resnam, i, nres = 0, q, rs = 4, nonreslen, ok = 0;
    sprintf(tb, "%s\\GPUWIN.$B$", windir);
    sprintf(to, "%s\\GPUWIN.$O$", windir);
    d = fopen(drv, "rb"); b = fopen(bak, "rb"); o = fopen(obk, "rb");
    if (!d || !b || !o) FAIL;
    if (fgetw(d, 0) != 0x5A4D) FAIL;
    ne = fgetw(d, 0x3C) | ((long)fgetw(d, 0x3E) << 16);
    fseek(d, ne, SEEK_SET);
    if (fread(nehdr, 1, 0x40, d) != 0x40 || nehdr[0] != 'N' || nehdr[1] != 'E') FAIL;
    nonres = rdw(nehdr + 0x2C) | ((long)rdw(nehdr + 0x2E) << 16);
    if (nonres <= ne || nonres - ne > (long)sizeof(nehdr)) FAIL;
    hl = (unsigned)(nonres - ne);
    fseek(d, ne, SEEK_SET);
    fread(nehdr, 1, hl, d);
    nonreslen = rdw(nehdr + 0x20);
    nseg = rdw(nehdr + 0x1C); segtab = rdw(nehdr + 0x22);
    restab = rdw(nehdr + 0x24); resnam = rdw(nehdr + 0x26);
    if (nseg > MAXSEG || rdw(nehdr + 0x32) != 4) FAIL;
    if (!find_display(b, &start, &end)) FAIL;
    fseek(b, 0, SEEK_END); binlen = ftell(b);
    fseek(o, 0, SEEK_END); ovlend = pad16(ftell(o));
    /* layout */
    cur = start + pad16(hl);
    opos = ovlend;
    wrw(nehdr + 0x2C, (unsigned)(opos >> 4)); wrw(nehdr + 0x2E, 0);
    opos += pad16(nonreslen);
    for (i = 0; i < nseg; i++) {
        unsigned char *e = nehdr + segtab + i * 8;
        unsigned fl = rdw(e + 4);
        segpos[i] = (long)rdw(e) << 4;
        segsz[i] = 0;
        if (!segpos[i]) continue;
        segsz[i] = rdw(e + 2) ? rdw(e + 2) : 0x10000L;
        if (fl & NE_RELOCS) segsz[i] += 2 + 8L * fgetw(d, segpos[i] + segsz[i]);
        if (fl & NE_PRELOAD) {
            wrw(e, (unsigned)(cur >> 4)); cur += pad16(segsz[i]);
            if (fl & NE_DISCARD) { wrw(e + 6, (unsigned)(opos >> 4)); opos += pad16(segsz[i]); }
        } else {
            wrw(e, (unsigned)(opos >> 4)); opos += pad16(segsz[i]);
        }
    }
    if (resnam > restab + 2) {
        rs = rdw(nehdr + restab);
        if (rs != 4) FAIL;
        q = restab + 2;
        while (q + 8 <= resnam && rdw(nehdr + q)) {
            unsigned cnt = rdw(nehdr + q + 2), j;
            q += 8;
            for (j = 0; j < cnt; j++, q += 12) {
                unsigned char *e = nehdr + q;
                if (nres >= MAXRES) FAIL;
                respos[nres] = (long)rdw(e) << 4;
                ressz[nres] = (long)rdw(e + 2) << 4;
                if (rdw(e + 4) & NE_PRELOAD) {
                    wrw(e, (unsigned)(cur >> 4)); cur += ressz[nres];
                    wrw(e + 8, (unsigned)(opos >> 4));
                } else {
                    wrw(e, (unsigned)(opos >> 4));
                    wrw(e + 8, 0);
                }
                opos += ressz[nres];
                nres++;
            }
        }
    }
    wrw(nehdr + 8, (unsigned)(cur >> 4));                 /* next module */
    nehdr[0x0A] = nehdr[0x0B] = 0;
    /* new .BIN */
    nb = fopen(tb, "w+b"); no = fopen(to, "wb");
    if (!nb || !no) FAIL;
    if (!fcopy(nb, b, 0, start)) FAIL;
    fwrite(nehdr, 1, hl, nb); fpad(nb);
    for (i = 0; i < nseg; i++)
        if (segpos[i] && (rdw(nehdr + segtab + i * 8 + 4) & NE_PRELOAD)) {
            if (!fcopy(nb, d, segpos[i], segsz[i])) FAIL;
            fpad(nb);
        }
    q = restab + 2; nres = 0;
    if (resnam > restab + 2)
        while (q + 8 <= resnam && rdw(nehdr + q)) {
            unsigned cnt = rdw(nehdr + q + 2), j;
            q += 8;
            for (j = 0; j < cnt; j++, q += 12, nres++)
                if (rdw(nehdr + q + 4) & NE_PRELOAD) {
                    if (!fcopy(nb, d, respos[nres], ressz[nres])) FAIL;
                    fpad(nb);
                }
        }
    if (ftell(nb) != cur) FAIL;
    if (!fcopy(nb, b, end, binlen - end)) FAIL;
    binlen = ftell(nb);
    if (!shift_modules(nb, cur, (int)((cur - end) >> 4))) FAIL;
    {   /* KERNEL's DOS header describes the whole file */
        unsigned char m[4];
        wrw(m, (unsigned)(binlen % 512)); wrw(m + 2, (unsigned)((binlen + 511) / 512));
        fseek(nb, 2, SEEK_SET); fwrite(m, 1, 4, nb);
    }
    /* new .OVL: the old one + DISPLAY's part */
    fseek(o, 0, SEEK_END);
    if (!fcopy(no, o, 0, ftell(o))) FAIL;
    fpad(no);
    if (!fcopy(no, d, nonres, nonreslen)) FAIL;
    fpad(no);
    for (i = 0; i < nseg; i++) {
        unsigned fl = rdw(nehdr + segtab + i * 8 + 4);
        if (segpos[i] && (!(fl & NE_PRELOAD) || (fl & NE_DISCARD))) {
            if (!fcopy(no, d, segpos[i], segsz[i])) FAIL;
            fpad(no);
        }
    }
    for (i = 0; i < nres; i++)
        if (!fcopy(no, d, respos[i], ressz[i])) FAIL;
    if (ftell(no) != opos) FAIL;
    ok = 1;
out:
    if (d) fclose(d);
    if (b) fclose(b);
    if (o) fclose(o);
    if (nb && fclose(nb)) ok = 0;
    if (no && fclose(no)) ok = 0;
    if (ok) {
        remove(binp); remove(ovlp);
        ok = !rename(tb, binp) && !rename(to, ovlp);
    } else {
        remove(tb); remove(to);
    }
    return ok;
}


/* ---------------- which Windows ---------------- */

/* the version of Windows 3.x: the expected version in USER.EXE's NE header is
   3.0 or 3.10 */
static int win3_version(char *dir)
{
    char p[160];
    FILE *f;
    long ne;
    int v = 30;
    sprintf(p, "%s\\SYSTEM\\GDI.EXE", dir);
    f = fopen(p, "rb");
    if (!f) return 0;
    ne = fgetw(f, 0x3C);
    if (fgetw(f, ne + 0x3E) >= 0x30A) v = 31;
    fclose(f);
    return v;
}

static int win_kind(char *d)
{
    char p[160];
    sprintf(p, "%s\\SYSTEM32\\NTOSKRNL.EXE", d);
    if (exists(p)) return 0;
    sprintf(p, "%s\\WIN200.BIN", d);
    if (exists(p)) return 2;
    sprintf(p, "%s\\WIN100.BIN", d);
    if (exists(p)) return 1;
    sprintf(p, "%s\\SYSTEM\\VMM32.VXD", d);     /* Windows 95 and later: Device Manager */
    if (exists(p)) return 0;
    sprintf(p, "%s\\SYSTEM.INI", d);
    return exists(p) ? win3_version(d) : 0;
}

static char *kind_name(int k)
{
    return k == 1 ? "Windows 1.0x" : k == 2 ? "Windows 2.x" : k == 30 ? "Windows 3.0" : "Windows 3.1x";
}

#define MAXFOUND 14
static char found_dir[MAXFOUND][80];
static int found_kind[MAXFOUND], nfound;

static int hard_disk(int d)
{
    union REGS r;
    r.x.ax = 0x4409; r.h.bl = (unsigned char)d;
    intdos(&r, &r);
    return !(r.x.cflag || (r.x.dx & 0x1000));
}

static void scan(char *dir, int depth)
{
    struct find_t f;
    char pat[90], sub[90];
    unsigned rc;
    int k;
    sprintf(pat, "%s\\*.*", dir);
    for (rc = _dos_findfirst(pat, _A_SUBDIR | _A_HIDDEN | _A_SYSTEM, &f); !rc && nfound < MAXFOUND; rc = _dos_findnext(&f)) {
        if (!(f.attrib & _A_SUBDIR) || f.name[0] == '.' || strlen(dir) + strlen(f.name) > 76) continue;
        sprintf(sub, "%s\\%s", dir, f.name);
        k = win_kind(sub);
        if (k) { strcpy(found_dir[nfound], sub); found_kind[nfound++] = k; }
        else if (depth) scan(sub, depth - 1);
    }
}

/* ---------------- AUTOEXEC.BAT ---------------- */
static int boot_drive(void)
{
    union REGS r;
    r.x.ax = 0x3305;
    intdos(&r, &r);
    return r.h.dl >= 1 && r.h.dl <= 26 ? r.h.dl : 3;
}

static int has_gwdos(char *l, int n)
{
    int i;
    for (i = 0; i + 5 <= n; i++) if (!strnicmp(l + i, "GWDOS", 5)) return 1;
    return 0;
}

/* line NULL: takes ours out; else ours after a first "@ECHO OFF" */
static int autoexec(char *add)
{
    char path[20], bak[20];
    FILE *f;
    char *in, *out, *p, *q;
    long n = 0;
    unsigned k = 0;
    int placed = !add;
    sprintf(path, "%c:\\AUTOEXEC.BAT", 'A' + boot_drive() - 1);
    sprintf(bak, "%c:\\AUTOEXEC.GPU", 'A' + boot_drive() - 1);
    f = fopen(path, "rb");
    if (f) { fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET); }
    if (n > 30000L) { if (f) fclose(f); return 0; }
    in = malloc((size_t)n + 1);
    out = malloc((size_t)n + 256);
    if (!in || !out) { if (f) fclose(f); return 0; }
    if (f) { fread(in, 1, (size_t)n, f); fclose(f); }
    in[n] = 0;
    for (p = in; *p; p = q) {
        for (q = p; *q && *q != '\n'; q++) ;
        if (*q) q++;
        if (!placed && strnicmp(p, "@ECHO OFF", 9)) { k += sprintf(out + k, "%s\r\n", add); placed = 1; }
        if (has_gwdos(p, (int)(q - p))) continue;
        memcpy(out + k, p, (size_t)(q - p)); k += (unsigned)(q - p);
        if (k && out[k - 1] != '\n') { out[k++] = '\r'; out[k++] = '\n'; }
    }
    if (!placed) k += sprintf(out + k, "%s\r\n", add);
    if (n && !exists(bak)) copy_file(path, bak);
    f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(out, 1, k, f);
    fclose(f);
    free(in); free(out);
    if (add) say("%s: %s", path, add);
    return 1;
}

/* ---------------- Windows 1.x and 2.x ---------------- */
static int old_paths(char *binp, char *ovlp, char *bak, char *obk)
{
    int v = kind == 1 ? 100 : 200;
    sprintf(binp, "%s\\WIN%d.BIN", windir, v); sprintf(ovlp, "%s\\WIN%d.OVL", windir, v);
    sprintf(bak, "%s\\WIN%d.GPB", windir, v); sprintf(obk, "%s\\WIN%d.GPO", windir, v);
    return exists(ovlp);
}

static int v86_now(void);
#pragma aux v86_now = ".286p" "smsw ax" "and ax,1" value [ax];

static int install_old(void)
{
    static char binp[160], ovlp[160], bak[160], obk[160], src[160], dst[160], dir[8], line[60];
    union REGS r;
    sprintf(src, "%s..\\WIN%dX\\%s.DRV", pkgdir, kind, base);
    if (!exists(src)) { say("%s not found.", src); return 0; }
    if (!old_paths(binp, ovlp, bak, obk)) { say("%s not found.", ovlp); return 0; }
    if (!load_ini()) { say("Cannot read %s\\%s", windir, inifile); return 0; }
    /* the GPU drivers */
    sprintf(dir, "%c:", windir[0]);
    sprintf(dst, "%s\\GPUWIN", dir);
    mkdir(dst);
    sprintf(line, "%sGWDOS.COM", pkgdir); sprintf(dst, "%s\\GPUWIN\\GWDOS.COM", dir);
    if (!put_file(line, dst)) return 0;
    sprintf(dst, "%s\\GPUWIN\\", dir);
    if (!put_drivers(pkgdir, dst)) return 0;
    sprintf(line, "%s..\\FIRMWARE\\%s.FW", pkgdir, base); sprintf(dst, "%s\\GPUWIN\\%s.FW", dir, base);
    if (exists(line) && !put_file(line, dst)) return 0;
    /* the backups are the files of the last Windows Setup */
    if (!exists(bak) || !exists(obk) || !display_is_ours(binp, ovlp)) {
        if (!copy_file(binp, bak) || !copy_file(ovlp, obk)) { say("Cannot write %s", bak); return 0; }
        say("%s, %s: the old files", bak, obk);
    }
    if (!link_display(src, bak, obk, binp, ovlp)) {
        say("The driver does not fit into %s (disk full or unknown, %d).", binp, failline);
        return 0;
    }
    say("%s: with GPUWIN's display driver", binp);
    sprintf(src, "%s..\\WIN%dX\\GWPANEL.EXE", pkgdir, kind); sprintf(dst, "%s\\GWPANEL.EXE", windir);
    if (exists(src)) put_file(src, dst);
    sprintf(line, "%s\\GPUWIN\\GWDOS.COM", dir);
    autoexec(line);
    if (v86_now()) say("NOTE: EMM386 or another memory manager runs. Take it out of CONFIG.SYS, or");
    if (v86_now()) say("      Windows uses the video BIOS instead of the GPU driver.");
    r.x.ax = 0x4300; int86(0x2F, &r, &r);
    if (r.h.al != 0x80) say("NOTE: HIMEM.SYS is missing in CONFIG.SYS; GWDOS needs it.");
    if (_osmajor >= 5) say("NOTE: on MS-DOS 5 and later Windows %d.x needs SETVER WIN%d00.BIN 3.30", kind, kind);
    return 1;
}

static int remove_old(void)
{
    static char binp[160], ovlp[160], bak[160], obk[160];
    old_paths(binp, ovlp, bak, obk);
    if (!exists(bak) || !exists(obk)) { say("No old files here (%s).", bak); return 0; }
    if (!copy_file(bak, binp) || !copy_file(obk, ovlp)) { say("Cannot write %s", binp); return 0; }
    say("%s: Windows' own display driver", binp);
    autoexec(NULL);
    say("GWDOS is out of AUTOEXEC.BAT. The folder \\GPUWIN can be deleted.");
    return 1;
}

/* ---------------- Windows 3.x ---------------- */
static int install_3x(void)
{
    static char src[160], dst[160];
    char name[20];
    static char *ext[2] = { "DRV", "386" };
    int i;
    if (!load_ini()) { say("Cannot read %s\\SYSTEM.INI", windir); return 0; }
    for (i = 0; i < 2; i++) {
        sprintf(src, "%s..\\WIN3X\\WIN%d\\%s.%s", pkgdir, kind, base, ext[i]);
        sprintf(dst, "%s\\%s.%s", sysdir, base, ext[i]);
        if (!put_file(src, dst)) return 0;
    }
    sprintf(dst, "%s\\", sysdir);        /* the same files as for MS-DOS */
    if (!put_drivers(pkgdir, dst)) return 0;
    sprintf(src, "%s..\\FIRMWARE\\%s.FW", pkgdir, base); sprintf(dst, "%s\\%s.FW", sysdir, base);
    if (exists(src) && !put_file(src, dst)) return 0;
    sprintf(src, "%s..\\WIN3X\\WIN%d\\GWPANEL.EXE", pkgdir, kind); sprintf(dst, "%s\\GWPANEL.EXE", windir);
    if (exists(src)) put_file(src, dst);
    ini_get("boot", "display.drv", name, sizeof(name));
    if (strnicmp(name, "GW", 2)) ini_set("GPUWIN", "OldDisplay", name[0] ? name : "vga.drv");
    sprintf(name, "%s.DRV", base); ini_set("boot", "display.drv", name);
    sprintf(name, "%s.386", base); ini_add("386Enh", "device", name);
    ini_set("boot.description", "display.drv", "RDC-GPUWIN");
    return 1;
}

static int remove_3x(void)
{
    char name[40], l[20];
    static char *all[5] = { "GWAMD.386", "GWINTEL.386", "GWNV.386", "GWVIRT.386", "GWOTHER.386" };
    int i;
    if (!load_ini()) { say("Cannot read %s\\SYSTEM.INI", windir); return 0; }
    ini_get("GPUWIN", "OldDisplay", name, sizeof(name));
    if (!name[0]) strcpy(name, "vga.drv");
    ini_set("boot", "display.drv", name);
    ini_set("boot.description", "display.drv", name);
    for (i = 0; i < 5; i++) { strcpy(l, all[i]); ini_remove("386Enh", "device", l); }
    if (!save_ini()) return 0;
    say("SYSTEM.INI: display.drv=%s", name);
    return 1;
}

/* ---------------- */
static int mode_w = -1, mode_h, mode_d, mode_r;

static void set_num(char *k, int v)
{
    char b[12];
    sprintf(b, "%d", v);
    ini_set("GPUWIN", k, b);
}

static int run(int uninst)
{
    int ok;
    kind = win_kind(windir);
    if (!kind) { say("%s holds no Windows 1.x, 2.x or 3.x.", windir); return 0; }
    sprintf(sysdir, "%s\\SYSTEM", windir);
    inifile = kind < 10 ? "WIN.INI" : "SYSTEM.INI";
    inibak = kind < 10 ? "WIN.GPU" : "SYSTEM.GPU";
    say("%s in %s", kind_name(kind), windir);
    if (uninst) return kind < 10 ? remove_old() : remove_3x();
    ok = kind < 10 ? install_old() : install_3x();
    if (!ok) return 0;
    if (mode_w >= 0) {
        set_num("Width", mode_w); set_num("Height", mode_h); set_num("Depth", mode_d); set_num("Refresh", mode_r);
    } else {
        char b[12];
        ini_get("GPUWIN", "Width", b, sizeof(b));
        if (!b[0]) { set_num("Width", 0); set_num("Height", 0); set_num("Depth", 0); set_num("Refresh", 0); }
    }
    if (!save_ini()) { say("Cannot write %s", inifile); return 0; }
    say("%s: [GPUWIN], %s", inifile, mode_w > 0 ? "the mode asked for" : "the monitor's native mode");
    say("");
    say("Done. %s", kind < 10 ? "Restart the computer, then start Windows with WIN." : "Start Windows with WIN.");
    say("GWPANEL in Windows changes the resolution, colors and refresh rate.");
    return 1;
}

static int choose(void)
{
    int i, k, sel = 0, act = 0;
    char s[90];

    for (i = 3; i <= 26 && nfound < MAXFOUND; i++)
        if (hard_disk(i)) { sprintf(s, "%c:", 'A' + i - 1); scan(s, 1); }
    frame("Up/Down: Windows    Left/Right: Install or Remove    Enter: go    Esc: leave");
    put(3, 4, 0x70, "Windows on this computer:");
    if (!nfound) {
        put(3, 6, 0x74, "No Windows 1.x, 2.x or 3.x found. GWINST C:\\FOLDER takes any other place.");
        key();
        return 0;
    }
    for (;;) {
        for (i = 0; i < nfound; i++) {
            sprintf(s, "  %-14s %-56s", kind_name(found_kind[i]), found_dir[i]);
            put(3, 6 + i, i == sel ? (band | 0x0F) : 0x70, s);
        }
        put(3, 22, act == 0 ? (band | 0x0F) : 0x70, "  Install GPUWIN  ");
        put(24, 22, act == 1 ? (band | 0x0F) : 0x70, "  Remove GPUWIN  ");
        k = key();
        if (k == 27) return 0;
        if (k == 256 + 72 && sel) sel--;
        if (k == 256 + 80 && sel < nfound - 1) sel++;
        if (k == 256 + 75 || k == 256 + 77 || k == 9) act ^= 1;
        if (k == 13) break;
    }
    strcpy(windir, found_dir[sel]);
    frame("");
    run(act);
    put(3, 24, band | 0x0F, "A key ends GWINST.");
    key();
    return 1;
}

int main(int argc, char **argv)
{
    static struct { char *n; int band; } v[6] = { { "GWAMD", 0x40 }, { "GWINTEL", 0x10 }, { "GWNV", 0x20 },
                                                  { "GWVIRT", 0x30 }, { "GWOTHER", 0x50 }, { "GPUWIN", 0x30 } };
    char *s, p[160];
    int i, uninst = 0, ok;

    strcpy(pkgdir, argv[0]);
    s = strrchr(pkgdir, '\\');
    if (s) s[1] = 0; else pkgdir[0] = 0;
    for (i = 0; i < 6; i++) {
        sprintf(p, "%s%s.BIN", pkgdir, v[i].n);
        if (!exists(p)) sprintf(p, "%s%s1.BIN", pkgdir, v[i].n);
        if (exists(p)) { strcpy(base, v[i].n); band = v[i].band; break; }
    }
    if (!base[0]) { printf("The GPU drivers (GWAMD1.BIN, GWINTEL1.BIN, GWNV1.BIN, GWVIRT.BIN or GWOTHER.BIN) must lie next to GWINST.\n"); return 1; }
    for (i = 1; i < argc; i++) {
        char *a = argv[i];
        if (*a != '/' && *a != '-') { strcpy(windir, a); continue; }
        a++;
        if (!stricmp(a, "U")) uninst = 1;
        else if (!strnicmp(a, "W:", 2)) mode_w = atoi(a + 2);
        else if (!strnicmp(a, "H:", 2)) mode_h = atoi(a + 2);
        else if (!strnicmp(a, "D:", 2)) mode_d = atoi(a + 2);
        else if (!strnicmp(a, "R:", 2)) mode_r = atoi(a + 2);
        else {
            printf("GWINST [folder of Windows] [/U] [/W:width /H:height /D:bits /R:hertz]\n"
                   "  /U  Windows' own display driver again\n"
                   "Without a folder: a list to choose from. Without /W: the monitor's native mode.\n");
            return 0;
        }
    }
    if (windir[0]) {
        quiet = 1;
        i = strlen(windir);
        if (i > 3 && windir[i - 1] == '\\') windir[i - 1] = 0;
        strupr(windir);
        printf("GWINST - GPUWIN Setup for MS-DOS\n");
        return run(uninst) ? 0 : 1;
    }
    vram = (unsigned char far *)MK_FP(*(unsigned char far *)MK_FP(0x40, 0x49) == 7 ? 0xB000 : 0xB800, 0);
    cursor(0);
    ok = choose();
    box(0, 0, 80, 25, 0x07);
    cursor(1);
    {
        union REGS r;
        r.h.ah = 2; r.h.bh = 0; r.x.dx = 0;
        int86(0x10, &r, &r);
    }
    return ok ? 0 : 1;
}
