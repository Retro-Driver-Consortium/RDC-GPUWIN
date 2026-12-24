/*
 * GPUWIN Control Panel - the page Monitors: the same picture on every monitor,
 * one desktop over all of them, or only one (included by GWPANEL.C)
 *
 * A desktop over several monitors is a mode as wide or as high as all of them;
 * Windows sets it like any other, so this works from Windows 95 and NT 3.1 on.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

static GWNT_DISPLAYS mon;
static int n_choice0;                   /* what the page began with */

static int mon_ask(void)
{
    HDC dc = GetDC(NULL);
    unsigned i;
    memset(&mon, 0, sizeof(mon));
    if (dc && pExtEscape && have_info && !bios9x) {
        if (is9x) {
            GWESCCALL r;
            for (i = 0; i < 8; i++) {
                if (!ask_gpu(dc, GWV_DISPLAYS, i, &mon.d[i], sizeof(GWV_DISPLAY_T), &r)) break;
                mon.n = i + 1;
                mon.layout.layout = r.si & 0xFF;
                mon.layout.which = r.si >> 8;
            }
        } else if (pExtEscape(dc, GWESC_GET_DISPLAYS, 0, NULL, sizeof(mon), (LPSTR)&mon) <= 0)
            mon.n = 0;
    }
    if (dc) ReleaseDC(NULL, dc);
    if (mon.n > 8) mon.n = 8;
    return mon.n > 1;
}

static int mon_tell(unsigned layout, unsigned which, int later)
{
    HDC dc = GetDC(NULL);
    GWNT_LAYOUT l;
    int r = 0;
    l.layout = layout; l.which = which | (later ? GWNT_WHICH_LATER : 0);
    if (dc && pExtEscape) {
        if (is9x) r = ask_gpu(dc, GWV_LAYOUT, layout | l.which << 8, NULL, 0, NULL);
        else r = pExtEscape(dc, GWESC_SET_LAYOUT, sizeof(l), (LPCSTR)&l, 0, NULL) > 0;
    }
    if (dc) ReleaseDC(NULL, dc);
    if (r) {
        l.which = which;
        mon.layout = l;
        if (is9x) cfg_set("Monitors", (int)(layout | which << 8));
    }
    return r;
}

/* "Dell U2412M (HDMI-A-1)" */
static void mon_title(int i, char *b, int max)
{
    const BYTE *e = mon.d[i].edid;
    char t[16];
    int k, j;
    t[0] = 0;
    if (mon.d[i].edid_len >= 128)
        for (k = 54; k <= 108; k += 18)
            if (!e[k] && !e[k + 1] && e[k + 3] == 0xFC) {
                for (j = 0; j < 13 && e[k + 5 + j] != 0x0A; j++) t[j] = (char)e[k + 5 + j];
                t[j] = 0;
            }
    clean_text(t);
    scpy(b, t[0] ? t : "monitor", max);
    if (mon.d[i].connector[0]) {
        scat(b, " (", max);
        scat(b, mon.d[i].connector, max);
        scat(b, ")", max);
    }
}

static int mon_choice(HWND d) { return (int)SendDlgItemMessageA(d, IDC_NLAYOUT, CB_GETCURSEL, 0, 0); }

static int mon_choice_now(void)
{
    return mon.layout.layout == GWNT_LAYOUT_ONLY ? 3 + (int)mon.layout.which : cur_w && mon.n > 1 && mon.d[1].on ?
           (mon.d[1].x ? 1 : mon.d[1].y ? 2 : 0) : (int)mon.layout.layout;
}

static void mon_note(HWND d)
{
    static const char *t[4] = {
        "Every monitor shows the whole desktop, in a size all of them can show.",
        "The desktop goes over all monitors from left to right. Windows sees one wide screen: a maximized window covers all.",
        "The desktop goes over all monitors from top to bottom. Windows sees one high screen.",
        "The other monitors are off." };
    int c = mon_choice(d);
    SetDlgItemTextA(d, IDC_NNOTE, mon.n < 2 ? "A second monitor is used from the next start of Windows on when it is connected and on by then." :
                    t[c < 0 ? 0 : c > 3 ? 3 : c]);
    InvalidateRect(GetDlgItem(d, IDC_NPICTURE), NULL, FALSE);
}

static void mon_init(HWND d)
{
    char b[400], t[60];
    unsigned i;
    int many = mon_ask();
    SendDlgItemMessageA(d, IDC_NLAYOUT, CB_RESETCONTENT, 0, 0);
    if (many) {
        SendDlgItemMessageA(d, IDC_NLAYOUT, CB_ADDSTRING, 0, (LPARAM)"The same on every monitor");
        SendDlgItemMessageA(d, IDC_NLAYOUT, CB_ADDSTRING, 0, (LPARAM)"One desktop, side by side");
        SendDlgItemMessageA(d, IDC_NLAYOUT, CB_ADDSTRING, 0, (LPARAM)"One desktop, below each other");
        for (i = 0; i < mon.n; i++) {
            mon_title(i, t, sizeof(t));
            wsprintfA(b, "Only monitor %d: %s", i + 1, (LPSTR)t);
            SendDlgItemMessageA(d, IDC_NLAYOUT, CB_ADDSTRING, 0, (LPARAM)b);
        }
        SendDlgItemMessageA(d, IDC_NLAYOUT, CB_SETCURSEL, mon_choice_now(), 0);
    } else {
        SendDlgItemMessageA(d, IDC_NLAYOUT, CB_ADDSTRING, 0, (LPARAM)"One monitor");
        SendDlgItemMessageA(d, IDC_NLAYOUT, CB_SETCURSEL, 0, 0);
    }
    EnableWindow(GetDlgItem(d, IDC_NLAYOUT), many);
    b[0] = 0;
    for (i = 0; i < mon.n && i < 4; i++) {
        char l[120];
        mon_title(i, t, sizeof(t));
        if (mon.d[i].on)
            wsprintfA(l, "%d: %s, %d x %d, %d Hz\r\n", i + 1, (LPSTR)t, mon.d[i].w, mon.d[i].h, (mon.d[i].hz_x100 + 50) / 100);
        else
            wsprintfA(l, "%d: %s, off\r\n", i + 1, (LPSTR)t);
        scat(b, l, sizeof(b));
    }
    SetDlgItemTextA(d, IDC_NTEXT, b[0] ? b : "The display driver tells nothing about its monitors.");
    n_choice0 = mon_choice(d);
    mon_note(d);
}

/* the monitors as they will stand; the numbers are those of the list */
static void mon_draw(HDC dc, RECT *r, int c)
{
    int n = mon.n > 4 ? 4 : mon.n ? (int)mon.n : 1, i, w = r->right - r->left, h = r->bottom - r->top;
    int down = c == 2, mh, mw, x, y, gap = UX(4);
    mh = down ? (h - UY(4) * (n + 1)) / n : h - UY(18);
    mw = mh * 3 / 2;
    if (!down && mw * n + gap * (n - 1) > w - UX(8)) {
        mw = (w - UX(8) - gap * (n - 1)) / n;
        mh = mw * 2 / 3;
    }
    x = r->left + (w - (down ? mw : mw * n + gap * (n - 1))) / 2;
    y = r->top + UY(4);
    for (i = 0; i < n; i++) {
        int on = c < 3 || c - 3 == i || mon.n < 2, joined = (c == 1 || c == 2) && mon.n > 1;
        char t[4];
        SIZE s;
        ui_fill(dc, x, y, mw, mh, RGB(52, 60, 84));
        if (on) ui_grad(dc, x + UX(1), y + UY(1), mw - 2 * UX(1), mh - 2 * UY(1),
                        joined ? ui_mix(PB_BRIGHT, PB_MAIN, i, n) : PB_BRIGHT, joined ? ui_mix(PB_BRIGHT, PB_MAIN, i + 1, n) : PB_MAIN, c == 1);
        else ui_fill(dc, x + UX(1), y + UY(1), mw - 2 * UX(1), mh - 2 * UY(1), RGB(28, 32, 44));
        t[0] = (char)('1' + i); t[1] = 0;
        s.cx = s.cy = 0;
        GetTextExtentPointA(dc, t, 1, &s);
        ui_text(dc, x + (mw - s.cx) / 2, y + (mh - s.cy) / 2, t, on ? PB_WHITE : PB_GREY);
        if (!down) {
            ui_fill(dc, x + mw / 2 - UX(2), y + mh, UX(4), UY(3), RGB(120, 128, 148));
            ui_fill(dc, x + mw / 2 - UX(8), y + mh + UY(3), UX(16), UY(2), RGB(120, 128, 148));
            x += mw + gap;
        } else
            y += mh + UY(4);
    }
}

static void mon_paint(HWND d, HDC dc, RECT *r)
{
    RECT q = *r;
    ui_fill(dc, q.left, q.top, q.right - q.left, q.bottom - q.top, PB_PALE);
    mon_draw(dc, &q, mon_choice(d));
}

/* the mode of a layout: nx monitors side by side, ny below each other, each as
   large as now or as the largest one that Windows lists */
static int mon_mode(int nx, int ny, int mw, int mh, int *w, int *h)
{
    int i, best = 0;
    *w = *h = 0;
    /* Windows hides what is larger than one monitor: the driver's own list, at once
     * (EnumDisplaySettings asks the driver again for every single mode) */
    if (!is9x && nx * ny > 1) {
        static struct { DWORD n; GWNT_MODE m[MAXMODES]; } x;
        HDC dc = GetDC(NULL);
        DWORD k, n = pExtEscape && pExtEscape(dc, GWESC_GET_MODES, 0, NULL, sizeof(x), (LPSTR)&x) > 0 ? x.n : 0;
        ReleaseDC(NULL, dc);
        for (k = 0; k < n && k < MAXMODES; k++) {
            int a = x.m[k].w / nx, b = x.m[k].h / ny;
            if (x.m[k].w % nx || x.m[k].h % ny || a < 640 || b < 480 || (int)x.m[k].bpp != cur_bpp) continue;
            if (a <= mw && b <= mh && a * b > best) { best = a * b; *w = x.m[k].w; *h = x.m[k].h; }
        }
        if (best) return 1;
    }
    for (i = 0; i < nmd; i++) {
        int a = md[i].w / nx, b = md[i].h / ny;
        if (md[i].w % nx || md[i].h % ny || a < 640 || b < 480 || (md[i].bpp != cur_bpp && md[i].bpp != 16)) continue;
        if (a == mw && b == mh) { *w = md[i].w; *h = md[i].h; return 1; }
        if (a <= mw && b <= mh && a * b > best) { best = a * b; *w = md[i].w; *h = md[i].h; }
    }
    return best != 0;
}

/* 0: not possible or taken back, 1: done, 2: with the next start of Windows */
/* 2000 and later refuse modes the monitor's EDID does not know while "Hide modes that
 * this monitor cannot display" is on.  A desktop over several monitors is always larger
 * than one of them, so the setting goes off for it (per hardware profile, as Windows' own
 * dialog keeps it). */
static void mon_prune_off(void)
{
    char b[300];
    const char *p = devkey;
    HKEY k;
    DWORD v = 0;
    DEVMODEA dm;

    if (is9x || !devkey[0]) return;
    while (*p && !sipre(p, "\\Control\\Video\\")) p++;
    if (!*p) return;
    scpy(b, "System\\CurrentControlSet", sizeof(b));
    scat(b, p, sizeof(b));
    if (RegCreateKeyA(HKEY_CURRENT_CONFIG, b, &k) == ERROR_SUCCESS) {
        RegSetValueExA(k, "PruningMode", 0, REG_DWORD, (BYTE *)&v, sizeof(v));
        RegCloseKey(k);
    }
    memset(&dm, 0, sizeof(dm));
    dm.dmSize = sizeof(dm);
    if (pEnumDS) pEnumDS(NULL, 0, &dm);         /* Windows makes its list again */
}

/* the refresh rate for a desktop of this size: the one of now, else the next lower one,
 * else the lowest there is; 0: Windows' choice */
static int mon_hz(int w, int h)
{
    static struct { DWORD n; GWNT_MODE m[MAXMODES]; } x;
    HDC dc;
    DWORD k, n;
    int best = 0, low = 0;

    if (is9x) return 0;
    dc = GetDC(NULL);
    n = pExtEscape && pExtEscape(dc, GWESC_GET_MODES, 0, NULL, sizeof(x), (LPSTR)&x) > 0 ? x.n : 0;
    ReleaseDC(NULL, dc);
    for (k = 0; k < n && k < MAXMODES; k++) {
        int hz = x.m[k].hz;
        if (x.m[k].w != w || x.m[k].h != h || (int)x.m[k].bpp != cur_bpp) continue;
        if (hz <= cur_hz && hz > best) best = hz;
        if (!low || hz < low) low = hz;
    }
    return best ? best : low;
}

static int mon_apply(HWND d, int c)
{
    int i, w, h, mw = cur_w, mh = cur_h, r;
    GWNT_LAYOUT was = mon.layout;
    DEVMODEA dm, old;

    if (c == n_choice0 || mon.n < 2) return 1;
    for (i = 0; i < (int)mon.n; i++)
        if (mon.d[i].on && mon.d[i].w) { mw = mon.d[i].w; mh = mon.d[i].h; break; }
    if (!mon_mode(c == 1 ? mon.n : 1, c == 2 ? mon.n : 1, mw, mh, &w, &h)) {
        MessageBoxA(d, "Windows lists no desktop of this size. Start Windows again with every monitor on, then try once more.",
                    "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
        return 0;
    }
    memset(&old, 0, sizeof(old));
    old.dmSize = sizeof(old);
    old.dmSpecVersion = DM_SPECVERSION;         /* (NT 4.0: "bad parameter" without) */
    old.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (!is9x && cur_hz > 1 ? DM_DISPLAYFREQUENCY : 0);
    old.dmDisplayFrequency = is9x || cur_hz < 2 ? 0 : cur_hz;
    old.dmPelsWidth = cur_w; old.dmPelsHeight = cur_h; old.dmBitsPerPel = cur_bpp;
    dm = old;
    dm.dmPelsWidth = w; dm.dmPelsHeight = h;
    dm.dmDisplayFrequency = mon_hz(w, h);
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (dm.dmDisplayFrequency ? DM_DISPLAYFREQUENCY : 0);
    if (!mon_tell(c >= 3 ? GWNT_LAYOUT_ONLY : c, c >= 3 ? c - 3 : 0, !pChangeDS || w != cur_w || h != cur_h)) {
        MessageBoxA(d, "The display driver did not take this choice.", "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
        return 0;
    }
    if (c == 1 || c == 2) mon_prune_off();
    if (!pChangeDS) {
        cfg_set("DefaultSettings.XResolution", w);
        cfg_set("DefaultSettings.YResolution", h);
        i = mon_hz(w, h);
        if (i) cfg_set("DefaultSettings.VRefresh", i);
        return 2;
    }
    want_mode(w, h, cur_bpp, 0);
    r = w == cur_w && h == cur_h ? DISP_CHANGE_SUCCESSFUL : pChangeDS(&dm, CDS_TRY);
    if (r == DISP_CHANGE_RESTART) {
        pChangeDS(&dm, CDS_UPDATEREGISTRY);
        return 2;
    }
    InvalidateRect(NULL, NULL, TRUE);
    if (r == DISP_CHANGE_SUCCESSFUL && DialogBoxParamA(hinst, MAKEINTRESOURCEA(IDD_KEEP), d, keep_proc, 0) == 1) {
        if (w != cur_w || h != cur_h) pChangeDS(&dm, CDS_UPDATEREGISTRY);
        return 1;
    }
    mon_tell(was.layout, was.which, r == DISP_CHANGE_SUCCESSFUL && (w != cur_w || h != cur_h));
    if (w != cur_w || h != cur_h) pChangeDS(&old, CDS_TRY);
    InvalidateRect(NULL, NULL, TRUE);
    if (r != DISP_CHANGE_SUCCESSFUL) {
        char b[80];
        wsprintfA(b, "Windows did not set this desktop (error %d).", r);
        MessageBoxA(d, b, "GPUWIN", MB_OK | MB_ICONEXCLAMATION);
    }
    return 0;
}
/* ---- the small window with the choices (GWPANEL /SWITCH, Ctrl+Alt+P) --------------------- */

#define QW_TITLE "GPUWIN Monitors"
#define QW_NEXT  1000
static void restart(HWND d);
static int qw_sel, qw_n;

static void qw_rect(int i, RECT *r)
{
    r->left = UX(8 + i * 60);
    r->right = r->left + UX(56);
    r->top = UY(10);
    r->bottom = r->top + UY(56);
}

static void qw_paint(HWND d, HDC dc)
{
    static const char *t[3] = { "Duplicate", "Side by side", "Below" };
    RECT r, q;
    HFONT of = (HFONT)SelectObject(dc, UI_FONT(d));
    int i;
    GetClientRect(d, &r);
    ui_fill(dc, 0, 0, r.right, r.bottom, PB_WHITE);
    ui_grad(dc, 0, 0, r.right, UY(4), PB_BRIGHT, PB_MAIN, 1);
    for (i = 0; i < qw_n; i++) {
        char b[24];
        SIZE s;
        int on = i == qw_sel;
        qw_rect(i, &r);
        ui_fill(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, on ? PB_LIGHT : PB_PALE);
        if (on) {
            ui_box(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, PB_BRIGHT);
            ui_box(dc, r.left + 1, r.top + 1, r.right - r.left - 2, r.bottom - r.top - 2, PB_BRIGHT);
        }
        q = r;
        q.left += UX(3); q.right -= UX(3); q.top += UY(3); q.bottom -= UY(14);
        mon_draw(dc, &q, i);
        if (i < 3) scpy(b, t[i], sizeof(b));
        else wsprintfA(b, "Only %d", i - 2);
        s.cx = s.cy = 0;
        GetTextExtentPointA(dc, b, slen(b), &s);
        ui_text(dc, r.left + (r.right - r.left - s.cx) / 2, r.bottom - UY(3) - s.cy, b, on ? PB_DARK : PB_TEXT);
    }
    SelectObject(dc, of);
}

static void qw_pick(HWND d)
{
    int c = qw_sel, r;
    ShowWindow(d, SW_HIDE);
    if (c != n_choice0) {
        r = mon_apply(d, c);
        if (r == 2) restart(NULL);
    }
    DestroyWindow(d);
}

static INT_PTR CALLBACK qw_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    PAINTSTRUCT ps;
    RECT r, w, m;
    int i;
    switch (msg) {
    case WM_INITDIALOG:
        ui_init(d, NULL, 0, NULL, 0);
        current_mode(d);
        load_modes();
        mon_ask();
        qw_n = mon.n < 2 ? 0 : 3 + (mon.n > 4 ? 4 : (int)mon.n);
        qw_sel = n_choice0 = mon_choice_now();
        GetClientRect(d, &r);
        GetWindowRect(d, &w);
        i = UX(12 + (qw_n ? qw_n : 1) * 60) + (w.right - w.left) - r.right;
        /* on the first monitor, whatever the desktop goes over */
        m.right = mon.n && mon.d[0].w && mon.d[0].on && mon_choice_now() < 3 ? mon.d[0].w : cur_w;
        m.bottom = mon.n && mon.d[0].h && mon.d[0].on && mon_choice_now() < 3 ? mon.d[0].h : cur_h;
        SetWindowPos(d, HWND_TOPMOST, (m.right - i) / 2, (m.bottom - (w.bottom - w.top)) / 2, i, w.bottom - w.top, SWP_SHOWWINDOW);
        SetForegroundWindow(d);
        SetFocus(d);
        return FALSE;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        HDC dc = BeginPaint(d, &ps);
        qw_paint(d, dc);
        EndPaint(d, &ps);
        return TRUE;
    }
    case WM_LBUTTONDOWN: {
        POINT p;
        p.x = (short)LOWORD(lp); p.y = (short)HIWORD(lp);
        for (i = 0; i < qw_n; i++) {
            qw_rect(i, &r);
            if (PtInRect(&r, p)) { qw_sel = i; InvalidateRect(d, NULL, FALSE); UpdateWindow(d); qw_pick(d); break; }
        }
        return TRUE;
    }
    case WM_KEYDOWN:
    case WM_COMMAND:
        i = msg == WM_COMMAND ? (LOWORD(wp) == QW_NEXT ? VK_RIGHT : 0) : (int)wp;
        if (i == VK_RIGHT || i == VK_DOWN || i == VK_TAB || i == 'P') qw_sel = (qw_sel + 1) % qw_n;
        else if (i == VK_LEFT || i == VK_UP) qw_sel = (qw_sel + qw_n - 1) % qw_n;
        else if (i >= '1' && i < '1' + qw_n) qw_sel = i - '1';
        else if (i == VK_RETURN) { qw_pick(d); return TRUE; }
        else if (i == VK_ESCAPE) { DestroyWindow(d); return TRUE; }
        else return FALSE;
        InvalidateRect(d, NULL, FALSE);
        return TRUE;
    case WM_CLOSE:
        DestroyWindow(d);
        return TRUE;
    case WM_DESTROY:
        ui_done();
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

static void qw_run(void)
{
    HWND d = FindWindowA(NULL, QW_TITLE);
    MSG m;
    if (d) {                            /* the keys once more: the next choice */
        PostMessageA(d, WM_COMMAND, QW_NEXT, 0);
        SetForegroundWindow(d);
        return;
    }
    if (!mon_ask()) {
        MessageBoxA(NULL, "Only one monitor is connected.\r\nA second one is used when it is connected and on.", QW_TITLE,
                    MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        return;
    }
    d = CreateDialogParamA(hinst, MAKEINTRESOURCEA(IDD_SWITCH), NULL, qw_proc, 0);
    if (!d) return;
    while (GetMessageA(&m, NULL, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
}
