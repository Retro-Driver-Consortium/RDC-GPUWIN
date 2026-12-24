/*
 * GWUI.H - the look of GPUWIN's programs: a header band with the chip glyph,
 * a list of pages with coloured icons on the left, the page on the right,
 * flat buttons below, in the colours of the GPU's maker (UITHEME). Shared by
 * GWPANEL for Win32, for Windows 3.x and for Windows 1.x/2.x (OLDWIN), and
 * by GWSETUP; WINVBE's settings program has the same file (wvbui.h).
 *
 * The window is a dialog box with the controls of every page in one
 * template; ui_show() shows those of one page (UICTL: ranges of control
 * IDs). Every position is in dialog units, so the window grows with the
 * font (96 and 120 dpi). Only functions Windows 1.01 and NT 3.1 have.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWUI_H
#define GPUWIN_GWUI_H

#ifdef _WIN32
#define UI_CONST const
#define UI_RESULT INT_PTR
#else
#define UI_CONST
#define UI_RESULT BOOL
#endif

/* the colours. WINVBE's are fixed: parliament blue and what goes with it. A
   program that defines UI_THEMED chooses a UITHEME at run time (ui_th, set
   before ui_init): GWPANEL of GPUWIN, in the colours of the GPU's maker. */
typedef struct {
    const char *name;                   /* the letters on the chip glyph */
    COLORREF main_, dark, bright, light, pale, gold;
    COLORREF low;                       /* 16-colour screens: one of the 16 */
} UITHEME;
#ifdef UI_THEMED
static const UITHEME *ui_th;
#define PB_MAIN   (ui_th->main_)
#define PB_DARK   (ui_th->dark)
#define PB_BRIGHT (ui_th->bright)
#define PB_LIGHT  (ui_th->light)
#define PB_PALE   (ui_th->pale)
#define PB_GOLD   (ui_th->gold)
#define PB_LOW    (ui_th->low)
#define UI_LETTERS (ui_th->name)
#else
#define PB_MAIN   RGB(16, 44, 132)
#define PB_DARK   RGB(6, 17, 64)
#define PB_BRIGHT RGB(56, 104, 226)
#define PB_LIGHT  RGB(222, 230, 250)
#define PB_PALE   RGB(243, 246, 254)
#define PB_GOLD   RGB(250, 188, 48)
#define PB_LOW    RGB(0, 0, 128)
#define UI_LETTERS "VBE"
#endif
#ifndef UI_TITLE
#define UI_TITLE "WINVBE"
#endif
#ifndef UI_SHADOWNOTE
#define UI_SHADOWNOTE "WINVBE then draws through its shadow buffer, and DirectDraw works without the display hardware."
#endif
#define PB_TEXT   RGB(28, 32, 50)
#define PB_GREY   RGB(98, 106, 130)
#define PB_WHITE  RGB(255, 255, 255)

/* dialog units of the frame; Windows 1.x and 2.x have only the wide system
   font in dialog boxes: a narrower layout that fits 640 pixels */
#define UI_HEAD   27                    /* header band */
#define UI_PY     33                    /* the page */
#ifdef OLDWIN
#define UI_NAVW   64                    /* page list */
#define UI_PX     72
#define UI_PAGEW  240
#else
#define UI_NAVW   78
#define UI_PX     88
#define UI_PAGEW  278
#endif

/* icons */
enum { UIC_DISPLAY, UIC_COLOR, UIC_SCREEN, UIC_MOUSE, UIC_3D, UIC_INFO, UIC_TESTS, UIC_ABOUT, UIC_DRIVER, UIC_MONITORS };

typedef struct { const char *name; const char *title; BYTE icon; BYTE hidden; } UIPAGE;
typedef struct { WORD first, last; BYTE page; } UICTL;      /* control IDs of a page */

#define UI_NAVID 400                    /* control IDs of the page list: UI_NAVID + page */

static UIPAGE *ui_pages;
static const UICTL *ui_ctls;
static int ui_npages, ui_nctls, ui_page;
static int ui_w4, ui_h4;                /* 400 dialog units in pixels */
static HFONT ui_fbig, ui_fmid;
static char ui_sub[100];                /* the line below the title: the adapter */
static int ui_low;                      /* 16 colours or less: plain colours, no gradients */
static COLORREF ui_lowc;                /* ... the header band and the buttons then: white text on it */

/* the font of the dialog box */
#ifdef _WIN32
static HFONT ui_own;                        /* the dialog's font of our own (Windows NT 3.x), see ui_units */
#define UI_FONT(dlg) (ui_own ? ui_own : (HFONT)SendMessage(dlg, WM_GETFONT, 0, 0))
#else
#define UI_FONT(dlg) ((HFONT)(WORD)SendMessage(dlg, WM_GETFONT, 0, 0L))
#endif

#ifdef OLDWIN
#define UI_SHOWN SW_SHOW                /* Windows 1.x knows no SW_SHOWNA */
#else
#define UI_SHOWN SW_SHOWNA
#endif

#define UX(n) ((int)((long)(n) * ui_w4 / 400))
#define UY(n) ((int)((long)(n) * ui_h4 / 400))

#ifndef OLDWIN
/* 256-colour screens: the program's own colours in the palette */
static HPALETTE ui_pal;
#define UI_C(c) (ui_pal ? (c) | 0x02000000UL : (c))
#else
#define UI_C(c) (c)
#endif

static COLORREF ui_mix(COLORREF a, COLORREF b, int t, int n)
{
    return RGB((int)(((long)GetRValue(a) * (n - t) + (long)GetRValue(b) * t) / n),
               (int)(((long)GetGValue(a) * (n - t) + (long)GetGValue(b) * t) / n),
               (int)(((long)GetBValue(a) * (n - t) + (long)GetBValue(b) * t) / n));
}

static int ui_len(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static void ui_fill(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    HBRUSH b, o;
    if (w <= 0 || h <= 0) return;
    if (ui_low) c = GetNearestColor(dc, c);
    b = CreateSolidBrush(UI_C(c));
    o = SelectObject(dc, b);
    PatBlt(dc, x, y, w, h, PATCOPY);
    SelectObject(dc, o);
    DeleteObject(b);
}

/* from c1 to c2, downwards or to the right */
static void ui_grad(HDC dc, int x, int y, int w, int h, COLORREF c1, COLORREF c2, int right)
{
    int len = right ? w : h, n = len < 24 ? len : 24, i, a, b;
    if (ui_low) { ui_fill(dc, x, y, w, h, c1 == PB_MAIN || c1 == PB_BRIGHT || c1 == PB_DARK ? ui_lowc : c1); return; }
    if (n < 2) { ui_fill(dc, x, y, w, h, c1); return; }
    for (i = 0; i < n; i++) {
        a = (int)((long)len * i / n);
        b = (int)((long)len * (i + 1) / n);
        if (right) ui_fill(dc, x + a, y, b - a, h, ui_mix(c1, c2, i, n - 1));
        else ui_fill(dc, x, y + a, w, b - a, ui_mix(c1, c2, i, n - 1));
    }
}

/* 16 colours: grey and blue shades must not become one with the paper */
static COLORREF ui_ink(COLORREF c)
{
    if (!ui_low) return UI_C(c);
    return c == PB_GREY || c == PB_TEXT ? RGB(0, 0, 0) : c == PB_MAIN || c == PB_BRIGHT || c == PB_DARK ? ui_lowc : c;
}

/* a label for DrawText; Windows 1.x prints the & of a shortcut letter: out */
static int ui_label(char *out, const char *s, int max)
{
    int n = 0;
#ifdef OLDWIN
    int old = (BYTE)GetVersion() < 2;
#endif
    for (; *s && n < max - 1; s++) {
#ifdef OLDWIN
        if (old && *s == '&') continue;
#endif
        out[n++] = *s;
    }
    out[n] = 0;
    return n;
}

static void ui_text(HDC dc, int x, int y, const char *s, COLORREF c)
{
    SetTextColor(dc, ui_ink(c));
    SetBkMode(dc, TRANSPARENT);
    TextOut(dc, x, y, (LPSTR)s, ui_len(s));
}

static void ui_box(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    ui_fill(dc, x, y, w, 1, c);
    ui_fill(dc, x, y + h - 1, w, 1, c);
    ui_fill(dc, x, y + 1, 1, h - 2, c);
    ui_fill(dc, x + w - 1, y + 1, 1, h - 2, c);
}

static void ui_poly(HDC dc, int x0, int y0, int s, const signed char *p, int n, COLORREF fillc, COLORREF line)
{
    POINT pt[8];
    HBRUSH b = CreateSolidBrush(ui_low ? GetNearestColor(dc, fillc) : UI_C(fillc)), ob;
    HPEN pen = CreatePen(PS_SOLID, 1, UI_C(line)), op;
    int i;
    for (i = 0; i < n; i++) {
        pt[i].x = x0 + p[2 * i] * s / 16;
        pt[i].y = y0 + p[2 * i + 1] * s / 16;
    }
    ob = SelectObject(dc, b);
    op = SelectObject(dc, pen);
    Polygon(dc, pt, n);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(b);
}

/* the icons, on a grid of 16 x 16 */
static void ui_icon(HDC dc, int x0, int y0, int s, int icon)
{
#define F(x, y, w, h, c) ui_fill(dc, x0 + (x) * s / 16, y0 + (y) * s / 16, ((x) + (w)) * s / 16 - (x) * s / 16, \
                                 ((y) + (h)) * s / 16 - (y) * s / 16, c)
    static const signed char arrow[14] = { 4,1, 4,13, 7,10, 9,15, 11,14, 9,9, 13,9 };
    static const signed char top[8] = { 8,1, 14,4, 8,7, 2,4 }, left[8] = { 2,4, 8,7, 8,15, 2,12 },
                             right[8] = { 8,7, 14,4, 14,12, 8,15 };
    static const COLORREF bar[6] = { RGB(240, 60, 60), RGB(250, 170, 40), RGB(240, 230, 60), RGB(70, 200, 90),
                                     RGB(60, 150, 250), RGB(170, 90, 230) };
    int i;
    switch (icon) {
    case UIC_DISPLAY:
        F(1, 2, 14, 10, RGB(52, 60, 84));
        F(2, 3, 12, 8, RGB(60, 140, 250));
        F(2, 3, 12, 3, RGB(130, 192, 255));
        F(7, 12, 2, 2, RGB(120, 128, 148));
        F(4, 14, 8, 1, RGB(120, 128, 148));
        break;
    case UIC_MONITORS:
        F(0, 2, 9, 7, RGB(52, 60, 84));
        F(1, 3, 7, 5, RGB(96, 180, 255));
        F(3, 9, 3, 2, RGB(120, 128, 148));
        F(6, 6, 10, 7, RGB(52, 60, 84));
        F(7, 7, 8, 5, RGB(250, 170, 60));
        F(9, 13, 4, 2, RGB(120, 128, 148));
        break;
    case UIC_COLOR:
        F(1, 1, 7, 7, RGB(236, 64, 64));
        F(8, 1, 7, 7, RGB(66, 190, 86));
        F(1, 8, 7, 7, RGB(62, 126, 240));
        F(8, 8, 7, 7, RGB(250, 196, 48));
        break;
    case UIC_SCREEN:
        F(1, 1, 8, 13, RGB(52, 60, 84));
        F(2, 2, 6, 11, RGB(96, 206, 160));
        F(6, 7, 9, 8, RGB(52, 60, 84));
        F(7, 8, 7, 6, RGB(250, 150, 60));
        break;
    case UIC_MOUSE:
        ui_poly(dc, x0, y0, s, arrow, 7, PB_WHITE, RGB(30, 36, 60));
        break;
    case UIC_3D:
        ui_poly(dc, x0, y0, s, top, 4, RGB(150, 226, 255), RGB(24, 60, 120));
        ui_poly(dc, x0, y0, s, left, 4, RGB(60, 150, 240), RGB(24, 60, 120));
        ui_poly(dc, x0, y0, s, right, 4, RGB(110, 80, 210), RGB(24, 60, 120));
        break;
    case UIC_INFO:
        F(4, 1, 8, 14, RGB(40, 130, 240));
        F(2, 3, 12, 10, RGB(40, 130, 240));
        F(1, 4, 14, 8, RGB(40, 130, 240));
        F(7, 3, 2, 2, PB_WHITE);
        F(7, 6, 2, 7, PB_WHITE);
        break;
    case UIC_TESTS:
        for (i = 0; i < 6; i++) F(2 + i * 2, 2, 2, 12, bar[i]);
        break;
    case UIC_DRIVER:                    /* three sliders */
        for (i = 0; i < 3; i++) {
            F(2, 3 + i * 5, 12, 1, RGB(120, 128, 148));
            F(i == 0 ? 9 : i == 1 ? 4 : 7, 1 + i * 5, 3, 5, i == 0 ? RGB(66, 190, 86) : i == 1 ? RGB(60, 140, 250) :
                                                              RGB(250, 150, 60));
        }
        break;
    default:                            /* the chip */
        for (i = 0; i < 3; i++) {
            F(4 + i * 3, 1, 2, 14, RGB(178, 186, 206));
            F(1, 4 + i * 3, 14, 2, RGB(178, 186, 206));
        }
        F(3, 3, 10, 10, PB_BRIGHT);
        F(5, 5, 6, 6, PB_GOLD);
        break;
    }
#undef F
}

/* the glyph: a chip, its legs, a few letters; returns its width (s, or more
   for longer letters) */
static int ui_glyph(HDC dc, int x, int y, int s)
{
    int i, n, leg = s / 9, t = s / 11, w = s, k = ui_len(UI_LETTERS);
    HFONT of = (HFONT)NULL;
    RECT r;
    if (t < 1) t = 1;
    if (ui_fmid) of = SelectObject(dc, s >= UY(30) && ui_fbig ? ui_fbig : ui_fmid);
#ifdef _WIN32
    { SIZE z; GetTextExtentPoint(dc, UI_LETTERS, k, &z); i = z.cx; }
#else
    i = LOWORD(GetTextExtent(dc, (LPSTR)UI_LETTERS, k));
#endif
    if (i + s / 4 > w) w = i + s / 4;
    for (n = 5, i = 0; i < n; i++) {
        int o = s / 8 + i * (s - s / 4 - t) / (n - 1);
        ui_fill(dc, x - leg, y + o, w + 2 * leg, t, RGB(196, 206, 230));
    }
    for (n = 5 * w / s, i = 0; i < n; i++) {
        int o = s / 8 + (int)((long)i * (w - s / 4 - t) / (n - 1));
        ui_fill(dc, x + o, y - leg, t, s + 2 * leg, RGB(196, 206, 230));
    }
    ui_fill(dc, x, y, w, s, PB_WHITE);
    ui_grad(dc, x + 1, y + 1, w - 2, s - 2, PB_BRIGHT, PB_MAIN, 0);
    ui_fill(dc, x + s / 6, y + s - s / 5, w - s / 3, t, PB_GOLD);
    r.left = x; r.right = x + w; r.top = y; r.bottom = y + s - s / 8;
    SetTextColor(dc, UI_C(PB_WHITE));
    SetBkMode(dc, TRANSPARENT);
    DrawText(dc, (LPSTR)UI_LETTERS, k, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (of) SelectObject(dc, of);
    return w;
}

static int ui_textfit(HDC dc, int x, int y, int w, const char *s, COLORREF c);

/* the light waves of the header, to the right of its lines of text */
static void ui_waves(HDC dc, int x0, int w, int head)
{
    HPEN pen, op;
    int k, x, y0;

    if (ui_low || x0 > w - w / 6) return;
    for (k = 0; k < 5; k++) {
        pen = CreatePen(PS_SOLID, 1, UI_C(ui_mix(PB_MAIN, PB_BRIGHT, 2 + k, 7)));
        op = SelectObject(dc, pen);
        for (x = 0; x <= 12; x++) {
            /* a parabola from the lower middle to the upper right */
            int xx = x0 + (int)((long)(w - x0) * x / 12);
            y0 = head - 2 - (int)((long)(head - 4) * x * x * (6 + k) / (144L * 10)) - k * head / 40;
#ifdef _WIN32
            if (!x) MoveToEx(dc, xx, y0, NULL);
#else
            if (!x) MoveTo(dc, xx, y0);
#endif
            else LineTo(dc, xx, y0);
        }
        SelectObject(dc, op);
        DeleteObject(pen);
    }
}

/* the frame: called for WM_ERASEBKGND of the dialog (WS_CLIPCHILDREN) */
static void ui_frame(HWND dlg, HDC dc)
{
    RECT r;
    int w, h, i, head = UY(UI_HEAD), nav = UX(UI_NAVW), px = UX(UI_PX), pw = UX(UI_PAGEW), gs, tx0;
    HFONT of;
#ifndef OLDWIN
    HPALETTE opal = NULL;
    if (ui_pal) { opal = SelectPalette(dc, ui_pal, FALSE); RealizePalette(dc); }
#endif
    GetClientRect(dlg, &r);
    w = r.right; h = r.bottom;
    /* header: parliament blue, light waves on the right, a golden line below */
    if (ui_low) ui_fill(dc, 0, 0, w, head, ui_lowc);
    else ui_grad(dc, 0, 0, w, head, ui_mix(PB_MAIN, PB_BRIGHT, 1, 4), PB_DARK, 0);
    i = UY(1) > 1 ? UY(1) : 1;
    ui_grad(dc, 0, head, w, i, PB_GOLD, ui_mix(PB_GOLD, PB_BRIGHT, 3, 4), 1);
    head += i;
    gs = UY(17);
    tx0 = UX(9) + ui_glyph(dc, UX(9), UY(5), gs) + gs / 5 + UX(3);
    of = ui_fbig ? SelectObject(dc, ui_fbig) : (HFONT)NULL;
    ui_text(dc, tx0, UY(3), UI_TITLE, PB_WHITE);
    if (of) SelectObject(dc, of);
#ifndef OLDWIN
    of = UI_FONT(dlg);
    if (of) of = SelectObject(dc, of);
#endif
    gs = tx0 + UX(1) + ui_textfit(dc, tx0 + UX(1), UY(16), w - tx0 - UX(6), ui_sub, ui_mix(PB_LIGHT, PB_WHITE, 1, 2)) + UX(5);
    ui_waves(dc, gs > w / 2 ? gs : w / 2, w, head - i);
    /* the page list */
    ui_fill(dc, 0, head, nav, h - head, PB_PALE);
    ui_fill(dc, nav, head, 1, h - head, ui_mix(PB_LIGHT, PB_MAIN, 1, 6));
    /* the page */
    ui_fill(dc, nav + 1, head, w - nav - 1, h - head, PB_WHITE);
#ifndef OLDWIN
    if (of) SelectObject(dc, of);
#endif
    of = ui_fmid ? SelectObject(dc, ui_fmid) : (HFONT)NULL;
    ui_text(dc, px, UY(UI_PY), ui_pages[ui_page].title, PB_MAIN);
    if (of) SelectObject(dc, of);
    ui_grad(dc, px, UY(UI_PY + 11), pw, i, PB_BRIGHT, PB_LIGHT, 1);
#ifndef OLDWIN
    if (opal) SelectPalette(dc, opal, FALSE);
#endif
}

/* an entry of the page list */
static void ui_navitem(HDC dc, RECT FAR *rp, int p, int down, int focus)
{
    RECT r = *rp;
    int w = r.right - r.left, h = r.bottom - r.top, s = h * 11 / 16;
    char b[40];
    int k = ui_label(b, ui_pages[p].name, sizeof(b));
    if (p == ui_page) {
        ui_grad(dc, r.left, r.top, w, h, PB_BRIGHT, PB_MAIN, 0);
        ui_fill(dc, r.left, r.top, UX(2) > 2 ? UX(2) : 2, h, PB_GOLD);
    } else
        ui_fill(dc, r.left, r.top, w, h, down ? ui_mix(PB_LIGHT, PB_BRIGHT, 1, 4) : focus ? PB_LIGHT : PB_PALE);
    if (focus) ui_box(dc, r.left, r.top, w, h, p == ui_page ? PB_GOLD : PB_BRIGHT);
    ui_icon(dc, r.left + UX(5), r.top + (h - s) / 2, s, ui_pages[p].icon);
    r.left += UX(9) + s;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ui_ink(p == ui_page ? PB_WHITE : PB_TEXT));
    DrawText(dc, b, k, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

/* a push button; main: filled with blue */
static void ui_push(HDC dc, RECT FAR *rp, const char *txt, int main_, int down, int focus, int off)
{
    RECT r = *rp;
    int w = r.right - r.left, h = r.bottom - r.top;
    char b[60];
    int k = ui_label(b, txt, sizeof(b));
    COLORREF c1, c2, edge, tc;
    if (off) { c1 = RGB(246, 247, 250); c2 = RGB(232, 234, 240); edge = RGB(200, 204, 216); tc = RGB(150, 156, 172); }
    else if (main_) { c1 = PB_BRIGHT; c2 = PB_MAIN; edge = PB_DARK; tc = PB_WHITE; }
    else { c1 = PB_WHITE; c2 = PB_LIGHT; edge = ui_mix(PB_MAIN, PB_LIGHT, 1, 3); tc = PB_MAIN; }
    if (down) { COLORREF t = c1; c1 = c2; c2 = t; }
    ui_fill(dc, r.left, r.top, w, h, PB_WHITE);
    ui_grad(dc, r.left + 1, r.top + 1, w - 2, h - 2, c1, c2, 0);
    /* the frame without its corners looks round */
    ui_fill(dc, r.left + 1, r.top, w - 2, 1, edge);
    ui_fill(dc, r.left + 1, r.top + h - 1, w - 2, 1, edge);
    ui_fill(dc, r.left, r.top + 1, 1, h - 2, edge);
    ui_fill(dc, r.left + w - 1, r.top + 1, 1, h - 2, edge);
    if (focus) ui_box(dc, r.left + 2, r.top + 2, w - 4, h - 4, main_ ? PB_GOLD : PB_BRIGHT);
    if (down) { r.left++; r.top++; }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ui_ink(tc));
    DrawText(dc, b, k, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

/* the control ID of a window (GetDlgCtrlID is not in Windows 1.x/2.x) */
static int ui_id(HWND w)
{
#ifdef _WIN32
    return GetDlgCtrlID(w);
#else
    return (int)GetWindowWord(w, GWW_ID);
#endif
}

/* draws a button of the frame or the page: kind 0 plain, 1 main */
static void ui_button(HDC dc, RECT FAR *r, int id, const char *txt, int main_, int down, int focus, int off)
{
#ifndef OLDWIN
    HPALETTE opal = NULL;
    if (ui_pal) { opal = SelectPalette(dc, ui_pal, FALSE); RealizePalette(dc); }
#endif
    if (id >= UI_NAVID && id < UI_NAVID + ui_npages) ui_navitem(dc, r, id - UI_NAVID, down, focus);
    else ui_push(dc, r, txt, main_, down, focus, off);
#ifndef OLDWIN
    if (opal) SelectPalette(dc, opal, FALSE);
#endif
}

/* the controls of page p, and only those */
static void ui_show(HWND dlg, int p)
{
    HWND c;
    RECT r;
    int i, old = ui_page, k;
    ui_page = p;
    for (k = 0; k < 2; k++)                 /* first away with the old, then the new */
        for (i = 0; i < ui_nctls; i++) {
            WORD id;
            if ((ui_ctls[i].page == p) != k) continue;
            for (id = ui_ctls[i].first; id <= ui_ctls[i].last; id++) {
                c = GetDlgItem(dlg, id);
                if (c) ShowWindow(c, k ? UI_SHOWN : SW_HIDE);
            }
        }
    GetClientRect(dlg, &r);
    r.left = UX(UI_NAVW) + 1;
    r.top = UY(UI_HEAD) + UY(1);
    InvalidateRect(dlg, &r, TRUE);
    c = GetDlgItem(dlg, UI_NAVID + old);
    if (c) InvalidateRect(c, NULL, TRUE);
    c = GetDlgItem(dlg, UI_NAVID + p);
    if (c) InvalidateRect(c, NULL, TRUE);
}

/* the entries of the pages that are there, one below the other; the window in
   the middle of the screen */
static void ui_arrange(HWND dlg)
{
    RECT r;
    int i, y = 34, w, h, step = 19, n = 0;
    GetClientRect(dlg, &r);
    for (i = 0; i < ui_npages; i++) n += !ui_pages[i].hidden;
    while (step > 12 && UY(34 + n * step) > r.bottom) step--;           /* many pages: closer together */
    for (i = 0; i < ui_npages; i++) {
        HWND c = GetDlgItem(dlg, UI_NAVID + i);
        if (ui_pages[i].hidden) { ShowWindow(c, SW_HIDE); continue; }
        MoveWindow(c, UX(3), UY(y), UX(UI_NAVW - 6), UY(step - 2), FALSE);
        y += step;
    }
    GetWindowRect(dlg, &r);
    w = r.right - r.left; h = r.bottom - r.top;
    r.left = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    r.top = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    if (r.left < 0) r.left = 0;
    if (r.top < 0) r.top = 0;
    MoveWindow(dlg, r.left, r.top, w, h, FALSE);
}

/* the size of dialog units, fonts, palette; before the first ui_show */
#ifdef _WIN32
/* A program marked for Windows 3.10 (NT 3.1 runs no other) gets its dialogs in
   the bold font of old, on every Windows: 7 units to the character instead of
   6, wider than 640 pixels. The same dialog in normal weight then, every
   control moved. */
static int ui_oldx, ui_oldy, ui_newx, ui_newy;
static HFONT ui_fnorm;

static BOOL CALLBACK ui_rescale(HWND c, LPARAM l)
{
    RECT r;
    char cls[16];
    HWND dlg = (HWND)l;
    if (GetParent(c) != dlg) return TRUE;
    GetWindowRect(c, &r);
    GetClassName(c, cls, sizeof(cls));
    if (!lstrcmpi(cls, "ComboBox")) SendMessage(c, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&r);
    ScreenToClient(dlg, (POINT *)&r.left);
    ScreenToClient(dlg, (POINT *)&r.right);
    SendMessage(c, WM_SETFONT, (WPARAM)ui_fnorm, 0);
    MoveWindow(c, MulDiv(r.left, ui_newx, ui_oldx), MulDiv(r.top, ui_newy, ui_oldy),
               MulDiv(r.right - r.left, ui_newx, ui_oldx), MulDiv(r.bottom - r.top, ui_newy, ui_oldy), FALSE);
    return TRUE;
}

static void ui_units(HWND dlg)
{
    HDC dc = GetDC(dlg);
    TEXTMETRIC tm;
    SIZE sz;
    RECT r, w;
    HGDIOBJ of;
    r.left = r.top = 0; r.right = r.bottom = 400;
    MapDialogRect(dlg, &r);
    ui_w4 = r.right; ui_h4 = r.bottom;
    ui_oldx = MulDiv(ui_w4, 4, 400); ui_oldy = MulDiv(ui_h4, 8, 400);
    ui_fnorm = CreateFont(-MulDiv(8, GetDeviceCaps(dc, LOGPIXELSY), 72), 0, 0, 0, 400, 0, 0, 0, 0, 0, 0, 0,
                          FF_SWISS | VARIABLE_PITCH, "MS Sans Serif");
    of = SelectObject(dc, ui_fnorm);
    GetTextMetrics(dc, &tm);
    GetTextExtentPoint(dc, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", 52, &sz);
    SelectObject(dc, of);
    ReleaseDC(dlg, dc);
    ui_newx = (sz.cx / 26 + 1) / 2; ui_newy = tm.tmHeight;
    if (ui_newx < 4 || ui_newx >= ui_oldx) return;
    GetClientRect(dlg, &r);
    GetWindowRect(dlg, &w);
    EnumChildWindows(dlg, ui_rescale, (LPARAM)dlg);
    SetWindowPos(dlg, NULL, 0, 0, MulDiv(r.right, ui_newx, ui_oldx) + (w.right - w.left) - r.right,
                 MulDiv(r.bottom, ui_newy, ui_oldy) + (w.bottom - w.top) - r.bottom,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ui_own = ui_fnorm;
    ui_w4 = MulDiv(400, ui_newx, 4); ui_h4 = MulDiv(400, ui_newy, 8);
}
#endif

static void ui_init(HWND dlg, UIPAGE *pages, int np, const UICTL *ctls, int nc)
{
#ifndef _WIN32
    RECT r;
#endif
    HDC dc;
#ifndef OLDWIN
    int i;
#endif
    ui_pages = pages; ui_npages = np; ui_ctls = ctls; ui_nctls = nc;
    ui_page = 0;
#ifdef _WIN32
    ui_units(dlg);
#else
    r.left = r.top = 0;
    r.right = r.bottom = 400;
    MapDialogRect(dlg, &r);
    ui_w4 = r.right; ui_h4 = r.bottom;
#endif
    ui_fbig = CreateFont(UY(12), 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, FF_SWISS | VARIABLE_PITCH, "Helv");
    ui_fmid = CreateFont(UY(9), 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 0, FF_SWISS | VARIABLE_PITCH, "Helv");
    dc = GetDC(dlg);
    ui_low = GetDeviceCaps(dc, BITSPIXEL) * GetDeviceCaps(dc, PLANES) <= 4;
    /* drivers with 8 colours (Windows 1.x and 2.x) have only light green and cyan: black instead */
    ui_lowc = GetNearestColor(dc, PB_LOW);
    if (GetRValue(ui_lowc) * 3 + GetGValue(ui_lowc) * 6 + GetBValue(ui_lowc) > 1300) ui_lowc = RGB(0, 0, 0);
#ifndef OLDWIN
    if (GetDeviceCaps(dc, RASTERCAPS) & RC_PALETTE) {
        static struct { WORD ver, n; PALETTEENTRY e[72]; } lp;
        static COLORREF one[22] = { 0, 0, 0, 0, 0, 0, PB_TEXT, PB_GREY,
            RGB(52, 60, 84), RGB(60, 140, 250), RGB(130, 192, 255), RGB(120, 128, 148), RGB(236, 64, 64),
            RGB(66, 190, 86), RGB(62, 126, 240), RGB(250, 196, 48), RGB(96, 206, 160), RGB(250, 150, 60),
            RGB(150, 226, 255), RGB(110, 80, 210), RGB(40, 130, 240), RGB(196, 206, 230) };
        int n = 0, k;
        one[0] = PB_MAIN; one[1] = PB_DARK; one[2] = PB_BRIGHT; one[3] = PB_LIGHT; one[4] = PB_PALE; one[5] = PB_GOLD;
        for (i = 0; i < (int)(sizeof(one) / sizeof(one[0])); i++) {
            lp.e[n].peRed = GetRValue(one[i]); lp.e[n].peGreen = GetGValue(one[i]);
            lp.e[n].peBlue = GetBValue(one[i]); lp.e[n].peFlags = 0; n++;
        }
        for (k = 0; k < 48; k++) {          /* the gradients */
            COLORREF c = k < 24 ? ui_mix(PB_BRIGHT, PB_DARK, k, 23) : k < 36 ? ui_mix(PB_WHITE, PB_LIGHT, k - 24, 11)
                                                                            : ui_mix(PB_BRIGHT, PB_LIGHT, k - 36, 11);
            lp.e[n].peRed = GetRValue(c); lp.e[n].peGreen = GetGValue(c); lp.e[n].peBlue = GetBValue(c);
            lp.e[n].peFlags = 0; n++;
        }
        lp.ver = 0x300; lp.n = n;
        ui_pal = CreatePalette((LOGPALETTE *)&lp);
    }
#endif
    ReleaseDC(dlg, dc);
}

static void ui_done(void)
{
    if (ui_fbig) DeleteObject(ui_fbig);
    if (ui_fmid) DeleteObject(ui_fmid);
    ui_fbig = ui_fmid = (HFONT)NULL;
#ifndef OLDWIN
    if (ui_pal) DeleteObject(ui_pal);
    ui_pal = NULL;
#endif
}

#ifndef OLDWIN
/* a list box got its height while it still had the system font: whole lines of
   the dialog's font now (dialog units, as in the template) */
static void ui_list(HWND dlg, int id, int x, int y, int w, int h)
{
    HWND c = GetDlgItem(dlg, id);
    if (c) MoveWindow(c, UX(x), UY(y), UX(w), UY(h), FALSE);
}
#endif

/* a line of at most w pixels: what does not fit ends in "..."; returns its width */
static int ui_textfit(HDC dc, int x, int y, int w, const char *s, COLORREF c)
{
    char b[132];
    int n = ui_len(s), k = n > 127 ? 127 : n, i, cut = k < n, tw;
    for (;;) {
        for (i = 0; i < k; i++) b[i] = s[i];
        if (cut) { while (i > 0 && b[i - 1] == ' ') i--; b[i++] = '.'; b[i++] = '.'; b[i++] = '.'; }
        b[i] = 0;
#ifdef _WIN32
        { SIZE z; GetTextExtentPoint(dc, b, i, &z); tw = z.cx; }
#else
        tw = LOWORD(GetTextExtent(dc, (LPSTR)b, i));
#endif
        if (tw <= w || k < 2) break;
        cut = 1;
        k--;
    }
    ui_text(dc, x, y, b, c);
    return tw;
}

/* a paragraph, broken into lines of the width w; returns its height */
static int ui_para(HDC dc, int x, int y, int w, const char *t, COLORREF c)
{
    int h;
#ifdef OLDWIN                           /* DrawText of Windows 1.x tells no height */
    int n, k, lh = HIWORD(GetTextExtent(dc, "X", 1));
    SetTextColor(dc, ui_ink(c));
    SetBkMode(dc, TRANSPARENT);
    for (h = 0; *t; h += lh) {
        for (n = k = 0; t[k]; ) {
            do k++; while (t[k] && t[k] != ' ');
            if (n && (int)LOWORD(GetTextExtent(dc, (LPSTR)t, k)) > w) break;
            n = k;
        }
        TextOut(dc, x, y + h, (LPSTR)t, n);
        t += n;
        while (*t == ' ') t++;
    }
    return h;
#else
    RECT r;
    r.left = x; r.top = y; r.right = x + w; r.bottom = y + 1000;
    SetTextColor(dc, ui_ink(c));
    SetBkMode(dc, TRANSPARENT);
    h = DrawText(dc, (LPSTR)t, ui_len(t), &r, DT_LEFT | DT_WORDBREAK);
    return h > 0 ? h : UY(9);
#endif
}

#if !defined(OLDWIN) || defined(UI_CURVES)
/* a grid with the curve of the colour settings and the grey and colour bars
   (curve: value 0 .. 255 -> 0 .. 255) */
static void ui_curve(HDC dc, int x, int y, int w, int h, int (*curve)(int))
{
    int i, py = 0;
    ui_fill(dc, x, y, w, h, PB_WHITE);
    ui_box(dc, x, y, w, h, ui_mix(PB_MAIN, PB_LIGHT, 1, 2));
    for (i = 1; i < 4; i++) {
        ui_fill(dc, x + (int)((long)w * i / 4), y + 1, 1, h - 2, PB_LIGHT);
        ui_fill(dc, x + 1, y + (int)((long)h * i / 4), w - 2, 1, PB_LIGHT);
    }
    for (i = 0; i < w - 2; i++) {
        int v = y + h - 2 - (int)((long)(h - 3) * curve((int)(255L * i / (w - 3))) / 255), a = v, n = 2;
        if (i && v < py) n = py - v + 1;
        else if (i && v > py + 1) { a = py + 1; n = v - py + 1; }
        ui_fill(dc, x + 1 + i, a, 1, n, ui_mix(PB_BRIGHT, PB_MAIN, i, w));
        py = v;
    }
}

static void ui_ramps(HDC dc, int x, int y, int w, int h, int (*curve)(int))
{
    static const BYTE on[7] = { 7, 1, 2, 4, 3, 6, 5 };          /* grey, red, green, blue, yellow, cyan, magenta */
    int i, k, n = 24;
    for (k = 0; k < 7; k++) {
        int y0 = y + (k ? h * (k + 2) / 9 : 0), y1 = y + h * (k + 3) / 9;
        for (i = 0; i < n; i++) {
            int v = curve(255 * i / (n - 1)), x0 = x + (int)((long)w * i / n), x1 = x + (int)((long)w * (i + 1) / n);
            ui_fill(dc, x0, y0, x1 - x0, y1 - y0, RGB(on[k] & 1 ? v : 0, on[k] & 2 ? v : 0, on[k] & 4 ? v : 0));
        }
    }
}

#endif

#ifndef OLDWIN
/* how the desktop will stand: the monitor and an arrow to the upper edge
   (rot: quarter turns clockwise; scale: 0 off, 1 aspect kept, 2 full) */
static void ui_monitor(HDC dc, RECT FAR *r, int rot, int scale)
{
    int w = r->right - r->left, h = r->bottom - r->top;
    int mh = h - UY(10), mw = mh * 4 / 3, x = r->left + UX(4), y = r->top + UY(1), cx, cy, a;
    static const char *t1[4] = { "The desktop stands as usual.", "Turn the monitor counter-clockwise: its right side is up.",
                                 "The monitor hangs upside down.", "Turn the monitor clockwise: its left side is up." };
    static const char *t2[3] = { "Small resolutions: the monitor scales them itself.",
                                 "Small resolutions are scaled to the panel, black bars at the sides.",
                                 "Small resolutions fill the whole panel." };
    static const signed char up[4][14] = {
        { 0,-8, 6,-1, 2,-1, 2,8, -2,8, -2,-1, -6,-1 }, { 8,0, 1,6, 1,2, -8,2, -8,-2, 1,-2, 1,-6 },
        { 0,8, -6,1, -2,1, -2,-8, 2,-8, 2,1, 6,1 }, { -8,0, -1,-6, -1,-2, 8,-2, 8,2, -1,2, -1,6 } };
    rot &= 3;
    if (scale < 0 || scale > 2) scale = 0;
    ui_fill(dc, r->left, r->top, w, h, PB_PALE);
    ui_fill(dc, x, y, mw, mh, RGB(52, 60, 84));
    ui_grad(dc, x + UX(2), y + UY(2), mw - 2 * UX(2), mh - 2 * UY(2), PB_BRIGHT, PB_MAIN, rot & 1);
    ui_fill(dc, x + mw / 2 - UX(3), y + mh, UX(6), UY(4), RGB(120, 128, 148));
    ui_fill(dc, x + mw / 2 - UX(12), y + mh + UY(4), UX(24), UY(2), RGB(120, 128, 148));
    if (scale == 1) {                       /* bars at the sides */
        ui_fill(dc, x + UX(2), y + UY(2), UX(6), mh - 2 * UY(2), RGB(0, 0, 0));
        ui_fill(dc, x + mw - UX(8), y + UY(2), UX(6), mh - 2 * UY(2), RGB(0, 0, 0));
    }
    cx = x + mw / 2; cy = y + mh / 2; a = mh / 4;
    ui_poly(dc, cx, cy, a * 2, up[rot], 7, PB_GOLD, PB_WHITE);
    x += mw + UX(8);
    w = r->right - x - UX(3);
    y = r->top + UY(5);
    y += ui_para(dc, x, y, w, t1[rot], PB_MAIN) + UY(4);
    y += ui_para(dc, x, y, w, t2[scale], PB_TEXT) + UY(4);
    if (rot || scale)
        ui_para(dc, x, y, w, UI_SHADOWNOTE, PB_GREY);
}
#endif

#endif /* GPUWIN_GWUI_H */
