/*
 * GPUWIN.DRV - the GPU drivers through GPUWIN.386 (Windows 3.x 386 enhanced
 * mode, Windows 95/98/ME): mode list and mode setting at every refresh
 * rate, the palette, solid fills, screen-to-screen copies and the hardware
 * pointer. The VxD's protected-mode API is described in
 * src/COMMON/W9X/GWVXDAPI.H. Without GPUWIN.386 (standard and real mode, or no
 * GPU it has a driver for) the driver works through the video BIOS (VBE)
 * as WINVBE does.
 *
 * In real mode (Windows 1.x and 2.x, WIN /R of 3.0) the same functions come
 * from GWDOS.COM (src/COMMON/DOS), loaded before Windows; it also moves the
 * pixels, as the frame buffer lies beyond what real mode reaches.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "DRV.H"
#include "../../W9X/GWVXDAPI.H"
#include "../GWESC16.H"

#ifndef OLDWIN
extern WORD __far __pascal GlobalAlloc(WORD flags, DWORD size);
extern LPVOID __far __pascal GlobalLock(WORD h);
extern WORD __far __pascal GlobalPageLock(WORD sel);
extern int  __far __pascal _lopen(LPSTR path, int mode);
extern int  __far __pascal _lcreat(LPSTR path, int attr);
extern WORD __far __pascal _lwrite(int f, LPVOID buf, WORD n);
extern int  __far __pascal _lclose(int f);
extern WORD __far __pascal _lread(int f, LPVOID buf, WORD n);
extern long __far __pascal _llseek(int f, long ofs, int how);
extern WORD __far __pascal GetSystemDirectory(LPSTR buf, WORD n);
extern int  __far __pascal GetModuleFileName(WORD inst, LPSTR buf, int n);
extern DWORD __far __pascal GlobalDosAlloc(DWORD);
#endif

#define GW_MBSIZE 0x8000        /* the VxD's mailbox */
#define GW_RMSIZE 1536          /* real mode: the largest use is a 64x64 pointer (1 KB) */

BYTE gw_dos;
static WORD gw_mbsize;

static DWORD gw_entry;          /* far address of the VxD's API */
static WORD gw_mbsel;           /* the mailbox (fixed, page locked) */
static LPBYTE gw_mb;
static WORD gw_rbx, gw_rcx, gw_rdx, gw_rsi;
static DWORD gw_fbphys, gw_fbsize, gw_caps;
BYTE gw_sysmem;                 /* the frame buffer is the kernel's memory (gw_fbphys: its linear address):
                                   the GPU driver shows what gw_flush names (GWV_CAP_FLUSH) */
static WORD gw_curw, gw_curh;
static WORD gw_hz;              /* refresh rate of the selected mode */
static BYTE gw_curdef, gw_curon;
static WORD gw_hx, gw_hy;
static SHORT gw_cx = -32768, gw_cy = -32768;

static DWORD gw_get_entry(WORD id);
#pragma aux gw_get_entry = \
    "push es" \
    "push di" \
    "xor di,di" \
    "mov es,di" \
    "mov ax,1684h" \
    "int 2Fh" \
    "mov dx,es" \
    "mov ax,di" \
    "pop di" \
    "pop es" \
    parm [bx] value [dx ax];

/* AX = function, BX, CX, DX; ES:DI = the mailbox. Returns AX, keeps BX,
   DX, SI of the answer */
static WORD gw_call(WORD fn, WORD bx, WORD cx, WORD dx);
#pragma aux gw_call = \
    ".386" \
    "push es" \
    "push di" \
    "push si" \
    "mov es,gw_mbsel" \
    "xor di,di" \
    "call dword ptr gw_entry" \
    "mov gw_rbx,bx" \
    "mov gw_rcx,cx" \
    "mov gw_rdx,dx" \
    "mov gw_rsi,si" \
    "pop si" \
    "pop di" \
    "pop es" \
    parm [ax] [bx] [cx] [dx] value [ax] modify [bx cx dx];

/* the same from the mouse interrupt: nothing of the interrupted call's is
   touched (the mailbox, its answer in gw_rbx...) */
static WORD gw_rect(WORD fn, WORD x, WORD y, WORD w, WORD h);
#pragma aux gw_rect = \
    "call dword ptr gw_entry" \
    parm [ax] [bx] [cx] [dx] [si] value [ax] modify [bx cx dx si];

/* GWDOS.COM: its far entry, 0 when not loaded */
static DWORD gw_dos_entry(WORD mux, WORD magic);
#pragma aux gw_dos_entry = \
    "push es" \
    "push di" \
    "int 2Fh" \
    "cmp ax,4757h" \
    "mov ax,0" \
    "mov dx,0" \
    "jne no" \
    "mov dx,es" \
    "mov ax,di" \
    "no:" \
    "pop di" \
    "pop es" \
    parm [ax] [bx] value [dx ax] modify [bx cx];

/* ES:DI = the bytes, CX of them, DX:BX = the offset on the screen */
static WORD gw_move(WORD fn, WORD ofslo, WORD ofshi, WORD len, void FAR *buf);
#pragma aux gw_move = \
    "call dword ptr gw_entry" \
    parm [ax] [bx] [dx] [cx] [es di] value [ax] modify [bx cx dx si];

int gw_put(DWORD off, const void FAR *buf, WORD len)
{
    return !gw_move(GWV_PUT, LOWORD(off), HIWORD(off), len, (void FAR *)buf);
}

int gw_get(DWORD off, void FAR *buf, WORD len)
{
    return !gw_move(GWV_GET, LOWORD(off), HIWORD(off), len, buf);
}

#ifndef OLDWIN
/* the VxD of this driver's package, by the driver's file name: GWNV.DRV
   works with GWNV.386, also while GWAMD.386 is loaded */
static WORD gw_vxd_id(void)
{
    char path[144];
    WORD k = (WORD)GetModuleFileName(g.hInst, (LPSTR)path, sizeof(path));

    while (k && path[k - 1] != '\\' && path[k - 1] != ':') k--;
    if ((path[k] | 0x20) == 'g' && (path[k + 1] | 0x20) == 'w')
        switch (path[k + 2] | 0x20) {
        case 'i': return GWV_ID_INTEL;
        case 'n': return GWV_ID_NV;
        case 'v': return GWV_ID_VIRT;
        case 'o': return GWV_ID_OTHER;
        }
    return GWV_DEVICE_ID;
}

/* Windows 3.x: GPUWIN.386 is a small loader and the GPU drivers are in
   a .BIN file in the Windows SYSTEM directory (tools/MKGWBIN.PY); hand it
   to the VxD through the mailbox: the image first, then its relocations */
/* does the driver file (open, its header read) have one of the adapters? Its
   PCI IDs come after the data; none: it is the only file of its vendor */
static BYTE gw_file_ids(int f, DWORD *hdr)
{
    DWORD id[4], n;
    DWORD FAR *p = (DWORD FAR *)gw_mb;
    WORD have, k, i, j;

    if (!hdr[6]) return 1;
    have = pci_display_ids(id, 4);
    if (_llseek(f, 32 + hdr[5] * 4 + hdr[4], 0) == -1) return 0;
    for (n = hdr[6]; n; n -= k) {
        k = n > GW_MBSIZE / 4 ? GW_MBSIZE / 4 : (WORD)n;
        if (_lread(f, (LPVOID)gw_mb, k * 4) != k * 4) return 0;
        for (i = 0; i < k; i++)
            for (j = 0; j < have; j++)
                if (p[i] == id[j]) return 1;
    }
    return 0;
}

/* the driver's own path without the extension; its length, 0: none */
static WORD gw_path(char *path, WORD size)
{
    static const char name[] = "GPUWIN";
    WORD len, k;

    len = (WORD)GetModuleFileName(g.hInst, (LPSTR)path, size - 5);
    for (k = len; k && path[k - 1] != '.' && path[k - 1] != '\\'; k--)
        ;
    if (len && k && path[k - 1] == '.') {
        len = k - 1;
    } else {
        len = GetSystemDirectory((LPSTR)path, size - sizeof(name) - 6);
        if (!len || len >= size - sizeof(name) - 6) return 0;
        if (path[len - 1] != '\\') path[len++] = '\\';
        for (k = 0; k < 6; k++) path[len++] = name[k];
    }
    return len;
}

static void gw_ext(char *p, const char *ext)
{
    while ((*p++ = *ext++) != 0)
        ;
}

static int gw_load(void)
{
    char path[144];
    DWORD hdr[8], n, ofs;
    DWORD FAR *mb = (DWORD FAR *)gw_mb;
    WORD len, k, part;
    int f, ok = 0;

    /* the drivers of this driver's package, next to it in the SYSTEM directory:
       for GWAMD.DRV the one of GWAMD1.BIN, GWAMD2.BIN, ... with the computer's
       adapter, or GWAMD.BIN when the package has one file */
    len = gw_path(path, sizeof(path));
    if (!len) return 0;
    for (part = 0; part < 10; part++) {
        k = len;
        if (part) path[k++] = (char)('0' + part);
        gw_ext(path + k, ".BIN");
        f = _lopen((LPSTR)path, 0);
        if (f == -1) {
            if (part) break;
            continue;
        }
        if (_lread(f, (LPVOID)hdr, 32) == 32 && hdr[0] == 0x4C425747UL && hdr[1] == 0x0031424FUL &&  /* "GWBLOB1" */
            gw_file_ids(f, hdr))
            goto found;
        _lclose(f);
    }
    DBG("GPUWIN.386: no driver file for this adapter (%S)\n", (LPSTR)path);
    return 0;
found:
    mb[0] = hdr[2];                     /* link address */
    mb[1] = hdr[3];                     /* size in memory */
    if (gw_call(GWV_LOAD, 0, 0, 0)) {
        DBG("GPUWIN.386: no memory for %lu KB\n", hdr[3] >> 10);
        goto out;
    }
    if (_llseek(f, 32 + hdr[5] * 4, 0) == -1) goto out;
    for (ofs = 0; ofs < hdr[4]; ofs += k) {
        n = hdr[4] - ofs;
        k = n > GW_MBSIZE - 8 ? GW_MBSIZE - 8 : (WORD)n;
        mb[0] = ofs;
        mb[1] = k;
        if (_lread(f, (LPVOID)(gw_mb + 8), k) != k || gw_call(GWV_LOAD, 0, 1, 0)) goto out;
    }
    if (_llseek(f, 32, 0) == -1) goto out;
    for (n = hdr[5]; n; n -= k) {
        k = n > GW_MBSIZE / 4 - 1 ? GW_MBSIZE / 4 - 1 : (WORD)n;
        mb[0] = k;
        if (_lread(f, (LPVOID)(gw_mb + 4), k * 4) != k * 4 || gw_call(GWV_LOAD, 0, 2, 0)) goto out;
    }
    ok = !gw_call(GWV_LOAD, 0, 3, 0);
out:
    _lclose(f);
    DBG("GPUWIN.386: %S %S (%lu KB, %lu relocations)\n", (LPSTR)path, (LPSTR)(ok ? "loaded" : "not loaded"),
        hdr[3] >> 10, hdr[5]);
    return ok;
}
#endif

#ifndef OLDWIN
/* the mode list of the last start (GWAMD.MOD in the SYSTEM directory), when
   card, monitor and driver are the same (the key); else a new one for the
   next start */
#define GW_MODMAGIC 0x4C4D5747UL        /* "GWML" */
static void gw_modes_file(void)
{
    char path[144];
    DWORD hdr[4], key;
    DWORD FAR *mb = (DWORD FAR *)gw_mb;
    WORD len, k, i, all, per = (GW_MBSIZE - 4) / GWV_MREC;
    int f;

    len = gw_path(path, sizeof(path));
    if (!len || gw_call(GWV_MODESGET, 0, 0xFFFF, 0)) return;
    key = mb[0];
    gw_ext(path + len, ".MOD");
    f = _lopen((LPSTR)path, 0);
    if (f != -1) {
        i = 0;
        all = 0xFFFF;
        if (_lread(f, (LPVOID)hdr, 16) == 16 && hdr[0] == GW_MODMAGIC && hdr[1] == key && hdr[3] == GWV_MREC) {
            all = (WORD)hdr[2];
            for (; i < all; i += k) {
                k = all - i > per ? per : all - i;
                mb[0] = all;
                if (_lread(f, (LPVOID)(gw_mb + 4), k * GWV_MREC) != k * GWV_MREC ||
                    gw_call(GWV_MODESPUT, 0, i, k)) break;
            }
        }
        _lclose(f);
        if (i && i == all) {
            DBG("GPUWIN.386: %u modes from %S\n", all, (LPSTR)path);
            return;
        }
    }
    if (gw_call(GWV_MODESGET, 0, 0, 0) || !gw_rsi) return;
    all = gw_rsi;
    f = _lcreat((LPSTR)path, 0);
    if (f == -1) return;
    hdr[0] = 0;                         /* valid when it is complete */
    hdr[1] = key;
    hdr[2] = all;
    hdr[3] = GWV_MREC;
    _lwrite(f, (LPVOID)hdr, 16);
    for (i = 0; i < all; i += k) {
        if (gw_call(GWV_MODESGET, 0, i, 0) || !gw_rdx) break;
        k = gw_rdx;
        if (_lwrite(f, (LPVOID)(gw_mb + 4), k * GWV_MREC) != k * GWV_MREC) break;
    }
    if (i >= all && _llseek(f, 0, 0) == 0) {
        hdr[0] = GW_MODMAGIC;
        _lwrite(f, (LPVOID)hdr, 16);
    }
    _lclose(f);
    DBG("GPUWIN.386: %u modes, kept in %S\n", all, (LPSTR)path);
}
#endif

/* real mode: GWDOS.COM and a mailbox that does not move */
static int gw_probe_dos(void)
{
    WORD seg;

    if (!gw_entry) {
        gw_entry = gw_dos_entry(GWD_MUX, GWD_MAGIC);
        if (!gw_entry) {
            DBG("GWDOS.COM not loaded: video BIOS only\n");
            return 0;
        }
    }
    if (!gw_mbsel) {
#ifdef OLDWIN
        static BYTE mbx[GW_RMSIZE + 16];
        LPBYTE p = (LPBYTE)mbx;

        seg = FP_SEG(p) + ((FP_OFF(p) + 15) >> 4);
#else
        seg = HIWORD(GlobalDosAlloc(GW_RMSIZE));
#endif
        if (!seg) return 0;
        gw_mbsel = seg;
        gw_mb = (LPBYTE)MK_FP(seg, 0);
        gw_mbsize = GW_RMSIZE;
    }
    if (gw_call(GWV_SETBUF, 0, gw_mbsize, 0)) {
        DBG("GWDOS.COM: the processor is not in real mode\n");
        return 0;
    }
    gw_dos = 1;
    return 1;
}

/* Windows' screen in a mode of the video BIOS comes or goes (GWV_SCREEN) */
void gw_screen(BYTE on)
{
#ifndef OLDWIN
    if (!G_PMODE || !g.cpu386 || !(G_ENH || G_WIN9X) || (g.gw_present && g.mi.mode == GW_MODE)) return;
    if (!gw_entry) gw_entry = gw_get_entry(gw_vxd_id());
    if (gw_entry) gw_rect(GWV_SCREEN, on, 0, 0, 0);
#else
    (void)on;
#endif
}

/* GPUWIN.386 present, a GPU it drives, the mailbox handed over */
int gw_probe(void)
{
    WORD n;
    GWV_INFO_T FAR *info;

    g.gw_present = 0;
    gw_dos = 0;
    if (!g.ini_gpuwin) return 0;
    if (!G_PMODE) {
        if (!gw_probe_dos()) return 0;
    } else {
#ifdef OLDWIN
    return 0;
#else
    WORD h;
    if (!g.cpu386 || !(G_ENH || G_WIN9X)) return 0;
    if (!gw_entry) {
        gw_entry = gw_get_entry(gw_vxd_id());
        if (!gw_entry) {
            DBG("GPUWIN.386 not loaded: video BIOS only\n");
            return 0;
        }
    }
    if (!gw_mbsel) {
        h = GlobalAlloc(0x0042, GW_MBSIZE);         /* GMEM_FIXED | GMEM_ZEROINIT */
        if (!h) return 0;
        gw_mb = (LPBYTE)GlobalLock(h);
        if (!gw_mb) return 0;
        gw_mbsel = FP_SEG(gw_mb);
        gw_mbsize = GW_MBSIZE;
        GlobalPageLock(gw_mbsel);
        if (gw_call(GWV_SETBUF, 0, GW_MBSIZE, 0)) {
            DBG("GPUWIN.386: no mailbox\n");
            gw_mbsel = 0;
            return 0;
        }
    }
    if (gw_call(GWV_GETVER, 0, 0, 0) == GWV_E_NOTLOADED && !gw_load()) return 0;
#endif
    }
    if (gw_call(GWV_GETVER, 0, 0, 0) || gw_rbx != GWV_VERSION) {
        DBG("GPUWIN.386: version %u, %u wanted\n", gw_rbx, GWV_VERSION);
        return 0;
    }
    if (gw_call(GWV_INIT, 0, 0, 0) || !gw_rbx) {
        DBG("GPUWIN.386: no GPU it has a driver for\n");
        return 0;
    }
    n = gw_rbx;
    if (!gw_dos && get_ini_int("Monitors", 0))      /* several monitors, as GWPANEL left them */
        gw_call(GWV_LAYOUT, 0, (WORD)get_ini_int("Monitors", 0), 0);
    if (gw_call(GWV_INFO, 0, 0, 0)) return 0;
    info = (GWV_INFO_T FAR *)gw_mb;
    gw_fbphys = info->fb_phys;
    if (!gw_dos) {
        gw_sysmem = !info->fb_phys && !info->fb_phys_hi && info->fb_virt && (info->caps & GWV_CAP_FLUSH);
        if (gw_sysmem)
            gw_fbphys = info->fb_virt;
        else if (info->fb_phys_hi || !info->fb_phys) {
            DBG("GPUWIN.386: frame buffer above 4 GB\n");
            return 0;
        }
    }
    gw_fbsize = info->fb_size;
    gw_caps = info->caps;
    gw_curw = info->cursor_w;
    gw_curh = info->cursor_h;
    DBG("GPUWIN.386: %u adapter(s); %S (%S) %x:%x, frame buffer %lx, %lu KB, caps %lx\n", n, (LPSTR)info->name,
        (LPSTR)info->driver, info->vendor, info->device, gw_fbphys, gw_fbsize >> 10, gw_caps);
    if (!g.totalmem64k) g.totalmem64k = (WORD)(gw_fbsize >> 16);
#ifndef OLDWIN
    if (!gw_dos) gw_modes_file();
#endif
    g.gw_present = 1;
    return 1;
}

/* walk the VxD's mode list (all refresh rates): best is the mode with
   w x h at bpp (24 bpp: 32 bpp will do) and the refresh rate nearest hz
   (0: 60 Hz, else the lowest) */
static int gw_find(WORD w, WORD h, WORD bpp, WORD hz, GWV_MODE_T *best)
{
    WORD first = 0, total, got, i;
    int found = 0;
    /* 0: the monitor's own rate in its native mode, else 60; 1: the highest */
    WORD want = hz == 1 ? 9999 : hz ? hz : g.have_edid && w == g.edid_w && h == g.edid_h && g.edid_hz ? g.edid_hz : 60;

    do {
        GWV_MODE_T FAR *m = (GWV_MODE_T FAR *)gw_mb;
        if (!first && !gw_call(GWV_MODESOF, 0, w, h)) got = total = gw_rdx;
        else {
            if (gw_call(GWV_MODES, 0, first, 0)) return 0;
            got = gw_rdx;
            total = gw_rsi;
        }
        for (i = 0; i < got; i++) {
            WORD d1, d2;
            if (m[i].w != w || m[i].h != h) continue;
            if (m[i].bpp != bpp && !(bpp == 24 && m[i].bpp == 32)) continue;
            if (found && best->bpp == bpp && m[i].bpp != bpp) continue;     /* the exact depth first */
            d1 = m[i].hz > want ? m[i].hz - want : want - m[i].hz;
            d2 = best->hz > want ? best->hz - want : want - best->hz;
            if (!found || (best->bpp != bpp && m[i].bpp == bpp) || d1 < d2) {
                *best = m[i];
                found = 1;
            }
        }
        first += got;
    } while (got && first < total);
    return found;
}

static void gw_fill_mi(MODEINFO *mi, const GWV_MODE_T *m)
{
    far_memset(mi, 0, sizeof(*mi));
    mi->mode = GW_MODE;
    mi->xres = m->w;
    mi->yres = m->h;
    mi->bpp = m->bpp;
    mi->Bpp = (BYTE)((m->bpp + 7) / 8);
    mi->pf = m->bpp == 8 ? PF_8 : m->bpp == 15 ? PF_555 : m->bpp == 16 ? PF_565 : m->bpp == 24 ? PF_24 : PF_32;
    mi->memmodel = m->bpp == 8 ? 4 : 6;
    mi->attr = 0x009B;                  /* supported, colour, graphics, linear frame buffer */
    /* the pitch is known after the mode set; this is the most it can be */
    mi->lpitch = (WORD)(((DWORD)m->w + 63) / 64 * 64 * mi->Bpp);
    mi->pitch = mi->lpitch;
    mi->physbase = gw_fbphys;
    switch (mi->pf) {
    case PF_555: mi->rsize = 5; mi->rpos = 10; mi->gsize = 5; mi->gpos = 5; mi->bsize = 5; break;
    case PF_565: mi->rsize = 5; mi->rpos = 11; mi->gsize = 6; mi->gpos = 5; mi->bsize = 5; break;
    case PF_24:
    case PF_32:  mi->rsize = 8; mi->rpos = 16; mi->gsize = 8; mi->gpos = 8; mi->bsize = 8; break;
    }
    mi->pages = 1;
}

int gw_select(MODEINFO *mi, WORD w, WORD h, WORD bpp, WORD hz)
{
    GWV_MODE_T m;

    if (!g.gw_present) return 0;
    if (!gw_find(w, h, bpp, hz, &m)) {
        DBG("GPUWIN: no mode %ux%ux%u\n", w, h, bpp);
        return 0;
    }
    gw_fill_mi(mi, &m);
    gw_hz = m.hz;
    DBG("select: GPUWIN %ux%ux%u at %u Hz\n", m.w, m.h, m.bpp, m.hz);
    return 1;
}

/* Windows 9x Display Properties: 0 yes, 2 not enough memory, 4 no */
WORD gw_mode_ok(WORD w, WORD h, WORD bpp)
{
    GWV_MODE_T m;

    if (bpp != 8 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32) return 4;
    if (gw_find(w, h, bpp, 0, &m)) return 0;
    if ((DWORD)w * h * ((bpp + 7) / 8) > gw_fbsize) return 2;
    return 4;
}

/* the mode of g.mi (gw_select), at its refresh rate */
int gw_set_mode(void)
{
    GWV_SETMODE_T FAR *r = (GWV_SETMODE_T FAR *)gw_mb;
    GWV_CUR_T FAR *c = (GWV_CUR_T FAR *)gw_mb;

    r->w = g.mi.xres;
    r->h = g.mi.yres;
    r->bpp = g.mi.bpp;
    r->hz = gw_hz;
    if (gw_call(GWV_SETMODE, 0, 0, 0)) {
        DBG("GPUWIN: mode set %ux%ux%u@%u failed\n", g.mi.xres, g.mi.yres, g.mi.bpp, gw_hz);
        return 0;
    }
    g.pitch = (WORD)c->pitch;
    g.fbofs = c->offset;
    g.dacbits = 8;                      /* GWCORE takes 8-bit palette values */
    g.refresh_set = 1;
    g.refresh_cur = c->mode.hz_x100;
    g.gw = 1;
    gw_curdef = 0;
    gw_curon = 0;
    gw_cx = gw_cy = -32768;
    /* what the GPU draws is known with the mode (i810fb and intelfb start their
       2D engine with it, others do without at some depths) */
    if (!gw_call(GWV_INFO, 0, 0, 0)) gw_caps = ((GWV_INFO_T FAR *)gw_mb)->caps;
    if (!g.ini_accel) gw_caps &= ~(DWORD)(GWV_CAP_FILL | GWV_CAP_COPY | GWV_CAP_MONO | GWV_CAP_MONO_TRANS);
    DBG("GPUWIN: %ux%ux%u pitch %u at %u.%02u Hz, caps %lx\n", g.mi.xres, g.mi.yres, g.mi.bpp, g.pitch,
        g.refresh_cur / 100, g.refresh_cur % 100, gw_caps);
    return 1;
}

#ifndef OLDWIN
/* a frame buffer in system memory: where it is now (a mode set may have
   moved it) */
DWORD gw_sysmem_base(void)
{
    GWV_INFO_T FAR *info = (GWV_INFO_T FAR *)gw_mb;

    if (!gw_call(GWV_INFO, 0, 0, 0) && info->fb_virt) gw_fbphys = info->fb_virt;
    return gw_fbphys;
}

/* ... and x, y, w, h of it drawn by the CPU: to the screen. In registers:
   the pointer is drawn from the mouse interrupt, which may come while the
   mailbox is in use */
void gw_flush(SHORT x, SHORT y, SHORT w, SHORT h)
{
    gw_rect(GWV_FLUSHR, (WORD)x, (WORD)y, (WORD)w, (WORD)h);
}
#endif

/* what was drawn is shown (adapters whose driver keeps a copy: GWV_CAP_FLUSH) */
void gw_show(void)
{
    if (gw_dos && g.gw && (gw_caps & GWV_CAP_FLUSH)) gw_call(GWV_SYNC, 0, 0, 0);
}

/* block n (0, 1) of the monitor's EDID as the GPU driver read it */
int gw_edid(WORD n, BYTE *blk)
{
    GWV_INFO_T FAR *info = (GWV_INFO_T FAR *)gw_mb;
    WORD i;

    if (!g.gw_present || n > 1 || gw_call(GWV_INFO, 0, 0, 0) || info->edid_len < (n + 1) * 128) return 0;
    for (i = 0; i < 128; i++) blk[i] = info->edid[n * 128 + i];
    return 1;
}

/* the VGA takes the screen again (full-screen MS-DOS, exit) */
void gw_off(void)
{
    if (!g.gw) return;
    gw_call(GWV_CURSHOW, 0, 0, 0);
    gw_call(GWV_RESTORE, 0, 0, 0);
    gw_curon = 0;
}

void gw_set_dac(WORD start, WORD count, const BYTE *rgbx)
{
    WORD i;

    if (count > 256) count = 256;
    for (i = 0; i < count; i++) {
        gw_mb[i * 3] = rgbx[i * 4];
        gw_mb[i * 3 + 1] = rgbx[i * 4 + 1];
        gw_mb[i * 3 + 2] = rgbx[i * 4 + 2];
    }
    gw_call(GWV_PALETTE, 0, start, count);
}

/* colour correction in high and true colour: the tables (surf.c) as the GPU's
   ramp; 0 = this driver has none */
int gw_gamma(void)
{
    static BYTE set;
    WORD i;

    if (!g.gw || g.Bpp < 2) return 0;
    if (!lut_on && !set) return 1;
    for (i = 0; i < 256; i++) {
        gw_mb[i * 3] = lutc[0][i];
        gw_mb[i * 3 + 1] = lutc[1][i];
        gw_mb[i * 3 + 2] = lutc[2][i];
    }
    if (gw_call(GWV_GAMMA, 0, 0, 0)) return 0;
    set = lut_on;
    return 1;
}

/* the current mode at another refresh rate (Escape GPUWIN_REFRESH) */
WORD gw_refresh(WORD hz)
{
    GWV_MODE_T m;

    if (!g.gw || !gw_find(g.mi.xres, g.mi.yres, g.mi.bpp, hz, &m)) return 0;
    gw_hz = m.hz;
    return gw_set_mode() ? gw_hz : 0;
}

/* Escape GPUWIN_GW: what programs may ask the GPU driver */
int gw_escape(LPVOID in, LPVOID out)
{
    GWESCCALL FAR *i = (GWESCCALL FAR *)in, FAR *o = (GWESCCALL FAR *)out;
    WORD n;

    if (!g.gw_present || !i || !o) return 0;
    switch (i->ax) {
    case GWV_GETVER: case GWV_INFO: case GWV_MODES: case GWV_BLANK: case GWV_DISPLAYS: case GWV_LAYOUT:
        break;
    default:
        return 0;
    }
    n = i->outlen;
    if (i->inlen > GWESC_MAX || n > GWESC_MAX) return 0;
    far_memcpy(gw_mb, i + 1, i->inlen);
    o->ax = gw_call(i->ax, i->bx, i->cx, i->dx);
    o->bx = gw_rbx; o->cx = gw_rcx; o->dx = gw_rdx; o->si = gw_rsi;
    /* the mailbox takes more modes than the caller has room for */
    if (i->ax == GWV_MODES && gw_rdx > n / sizeof(GWV_MODE_T)) o->dx = n / sizeof(GWV_MODE_T);
    o->outlen = n;
    far_memcpy(o + 1, gw_mb, n);
    return 1;
}

/* the GPU finishes before the call returns: the driver's own drawing
   comes next */
/* colour expansion on the GPU (text): gw_mono_bits gives room for
   stride x h bytes of bits in the mailbox (1 = foreground, rows from the
   top, bit 7 the leftmost pixel), gw_mono draws them at x, y */
LPBYTE gw_mono_bits(WORD stride, WORD h)
{
    if (!g.gw || g.in_background || !(gw_caps & GWV_CAP_MONO) || G_XF || G_SHADOW) return NULL;
    if ((DWORD)stride * h + sizeof(GWV_MONO_T) > gw_mbsize) return NULL;
    return gw_mb + sizeof(GWV_MONO_T);
}

/* transparent colour expansion (bg GWV_MONO_TRANSPARENT) on this GPU */
int gw_mono_trans_ok(void)
{
    return (gw_caps & GWV_CAP_MONO_TRANS) != 0;
}

int gw_mono(SHORT x, SHORT y, SHORT w, SHORT h, WORD stride, DWORD fg, DWORD bg)
{
    GWV_MONO_T FAR *m = (GWV_MONO_T FAR *)gw_mb;

    m->x = x;
    m->y = y;
    m->w = w;
    m->h = h;
    m->fg = fg;
    m->bg = bg;
    m->stride = stride;
    if (gw_call(GWV_MONO, 0, 0, 0)) return 0;
    {
        static BYTE said;
        if (!(said & (bg == GWV_MONO_TRANSPARENT ? 2 : 1))) {
            said |= bg == GWV_MONO_TRANSPARENT ? 2 : 1;
            DBG("GPUWIN: %S text through GPU colour expansion\n",
                (LPSTR)(bg == GWV_MONO_TRANSPARENT ? "transparent" : "opaque"));
        }
    }
    return 1;
}

int gw_fill(DWORD color, SHORT x, SHORT y, SHORT w, SHORT h)
{
    GWV_FILL_T FAR *f = (GWV_FILL_T FAR *)gw_mb;

    /* with a shadow copy the CPU draws into the copy and flushes it to the
       screen: a GPU fill on the screen alone would be painted over */
    if (!g.gw || g.in_background || !(gw_caps & GWV_CAP_FILL) || G_XF || G_SHADOW) return 0;
    f->x = x;
    f->y = y;
    f->w = w;
    f->h = h;
    f->color = color;
#ifdef GWFILLDBG
    {
        WORD r = gw_call(GWV_FILL, 0, 1, 0);
        static WORD n;
        if (n < 40) { n++; DBG("gw_fill %lx %d,%d %dx%d -> %x\n", color, x, y, w, h, r); }
        return r == 0;
    }
#endif
    return gw_call(GWV_FILL, 0, 1, 0) == 0;
}

int gw_copy(SHORT sx, SHORT sy, SHORT dx, SHORT dy, SHORT w, SHORT h)
{
    GWV_COPY_T FAR *c = (GWV_COPY_T FAR *)gw_mb;

    if (!g.gw || g.in_background || !(gw_caps & GWV_CAP_COPY) || G_XF || G_SHADOW) return 0;
    c->dx = dx;
    c->dy = dy;
    c->sx = sx;
    c->sy = sy;
    c->w = w;
    c->h = h;
    return gw_call(GWV_COPY, 0, 1, 0) == 0;
}

int gw_cursor_possible(void)
{
    return g.gw && (gw_caps & GWV_CAP_CURSOR) && g.ini_hwcursor && !G_XF;
}

int gw_cursor_defined(void)
{
    return gw_curdef;
}

/* px(x, y, &xor) gives a pixel: its AND bit, and the XOR colour; the GPU's
   pointer has black, white, transparent and inverted pixels only */
int gw_cursor_define(WORD hx, WORD hy, WORD w, WORD h, SVGA_CURPX px)
{
    GWV_CURSOR_T FAR *c = (GWV_CURSOR_T FAR *)gw_mb;
    LPBYTE am = (LPBYTE)(c + 1), xm;
    WORD bpr = (w + 7) / 8, x, y;

    if (!gw_cursor_possible() || g.in_background || w > gw_curw || h > gw_curh) return 0;
    xm = am + bpr * h;
    if (sizeof(*c) + 2 * bpr * h > gw_mbsize) return 0;
    c->w = w;
    c->h = h;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            DWORD xo;
            BYTE bit = (BYTE)(0x80 >> (x & 7));
            WORD o = y * bpr + x / 8;
            int a = px(x, y, &xo);
            if (!(x & 7)) { am[o] = 0; xm[o] = 0; }
            if (a) am[o] |= bit;
            if (xo) xm[o] |= bit;
            if (!a && xo && xo != 0xFFFFFFUL) return 0;     /* a coloured pointer: drawn by the driver */
        }
    if (gw_call(GWV_CURSOR, 0, 0, 0)) return 0;
    gw_hx = hx;
    gw_hy = hy;
    gw_curdef = 1;
    gw_cx = gw_cy = -32768;
    DBG("GPUWIN pointer %ux%u hot %u,%u\n", w, h, hx, hy);
    return 1;
}

/* the hot spot at (x, y), shown or not */
void gw_cursor_move(SHORT x, SHORT y, BYTE on)
{
    if (!g.gw || !gw_curdef) return;
    if (g.in_background) on = 0;
    if (on && (x != gw_cx || y != gw_cy)) {
        gw_rect(GWV_CURMOVE, 0, (WORD)(x - (SHORT)gw_hx), (WORD)(y - (SHORT)gw_hy), 0);
        gw_cx = x;
        gw_cy = y;
    }
    if (on != gw_curon) {
        gw_rect(GWV_CURSHOW, 0, on, 0, 0);
        gw_curon = on;
    }
}

/* [GPUWIN] Debug=1: the driver's log through the VxD (port E9h of GPUWIN.386) */
void gw_log(const char *s)
{
    WORD i;

    if (!gw_mbsel) return;
    for (i = 0; s[i] && i < 255; i++) gw_mb[i] = s[i];
    gw_mb[i] = 0;
    gw_call(GWV_LOG, 0, 0, 0);
}
