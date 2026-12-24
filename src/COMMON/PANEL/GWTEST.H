/*
 * GWTEST.H - full-screen test pictures of GWPANEL (Win32 and 16-bit): color
 * bars, gradients, sharpness and geometry, a moving bar with its frame rate,
 * the number of mouse reports a second. Space shows the next one, Esc or a
 * click ends. Needs GWUI.H. (WINVBE's settings program has the same file.)
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWTEST_H
#define GPUWIN_GWTEST_H

#ifdef _WIN32
#define T_PROC LRESULT CALLBACK
#define T_LP LPARAM
#define T_WP WPARAM
#define T_SPRINTF wsprintf
#else
#define T_PROC long FAR PASCAL __export
#define T_LP LONG
#define T_WP WORD
#define T_SPRINTF sprintf
#endif
#define T_KINDS 5
#define T_CLASS "GpuwinTest"

static int t_kind, t_end;
static unsigned t_moves, t_rate, t_best;
static char t_fps[40];                  /* the result of the moving bar */
static char t_mps[40];                  /* ... and of the mouse */

static void t_note(HDC dc, int sh, const char *s)
{
    int h = 22;
    ui_fill(dc, 0, sh - h, 460, h, RGB(0, 0, 0));
    ui_text(dc, 8, sh - h + 3, s, RGB(255, 255, 255));
}

static const char *t_help(void)
{
    static char b[120];
    switch (t_kind) {
    case 3: T_SPRINTF(b, "Moving bar: %s   Space: next   Esc: close", (LPSTR)(t_fps[0] ? t_fps : "...")); break;
    case 4: T_SPRINTF(b, "Mouse: %u reports/s, most %u   Space: next   Esc: close", t_rate, t_best); break;
    default: T_SPRINTF(b, "Space: next picture   Esc: close"); break;
    }
    return b;
}

static void t_line(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    ui_fill(dc, x, y, w, h, c);
}

static void t_paint(HDC dc, int sw, int sh)
{
    static const COLORREF bars[8] = { RGB(255, 255, 255), RGB(255, 255, 0), RGB(0, 255, 255), RGB(0, 255, 0),
                                      RGB(255, 0, 255), RGB(255, 0, 0), RGB(0, 0, 255), RGB(0, 0, 0) };
    int i, k, x, y;
    switch (t_kind) {
    case 0:
        for (i = 0; i < 8; i++) {
            x = (int)((long)sw * i / 8);
            ui_fill(dc, x, 0, (int)((long)sw * (i + 1) / 8) - x, sh * 2 / 3, bars[i]);
        }
        for (i = 0; i < 16; i++) {
            x = (int)((long)sw * i / 16);
            ui_fill(dc, x, sh * 2 / 3, (int)((long)sw * (i + 1) / 16) - x, sh - sh * 2 / 3, RGB(i * 17, i * 17, i * 17));
        }
        break;
    case 1:
        for (i = 0; i < 256; i++) {
            x = (int)((long)sw * i / 256);
            k = (int)((long)sw * (i + 1) / 256) - x;
            ui_fill(dc, x, 0, k, sh / 4, RGB(i, 0, 0));
            ui_fill(dc, x, sh / 4, k, sh / 4, RGB(0, i, 0));
            ui_fill(dc, x, sh / 4 * 2, k, sh / 4, RGB(0, 0, i));
            ui_fill(dc, x, sh / 4 * 3, k, sh - sh / 4 * 3, RGB(i, i, i));
        }
        break;
    case 2: {
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255)), op;
        HBRUSH ob;
        int r = sh / 2 - 8, q = sh / 6;
        ui_fill(dc, 0, 0, sw, sh, RGB(40, 40, 48));
        for (i = 0; i <= 16; i++) t_line(dc, i == 16 ? sw - 1 : (int)((long)sw * i / 16), 0, 1, sh, RGB(120, 120, 132));
        for (i = 0; i <= 12; i++) t_line(dc, 0, i == 12 ? sh - 1 : (int)((long)sh * i / 12), sw, 1, RGB(120, 120, 132));
        op = SelectObject(dc, pen);
        ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, sw / 2 - r, sh / 2 - r, sw / 2 + r, sh / 2 + r);
        for (i = 0; i < 4; i++) {
            x = i & 1 ? sw - q - 6 : q + 6; y = i & 2 ? sh - q - 30 : q + 6;
            Ellipse(dc, x - q, y - q, x + q, y + q);
        }
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(pen);
        /* single and double lines: each must be as sharp as the other */
        for (k = 1; k < 4; k++) {
            x = sw / 2 - 110 + (k - 1) * 76;
            ui_fill(dc, x, sh / 2 - 34, 68, 68, RGB(0, 0, 0));
            for (i = 0; i < 34; i += k) {
                if (!((i / k) & 1)) {
                    ui_fill(dc, x + i, sh / 2 - 34, k, 34, RGB(255, 255, 255));
                    ui_fill(dc, x, sh / 2 + i, 34, k, RGB(255, 255, 255));
                }
                ui_fill(dc, x + 34 + i, sh / 2 + i, k, k, RGB(255, 255, 255));
            }
            ui_text(dc, x + 38, sh / 2 - 28, "Abc", RGB(255, 255, 255));
        }
        break;
    }
    default:
        ui_fill(dc, 0, 0, sw, sh, RGB(16, 16, 20));
        break;
    }
    t_note(dc, sh, t_help());
}

T_PROC TestProc(HWND w, UINT m, T_WP wp, T_LP lp)
{
    PAINTSTRUCT ps;
    RECT r;
    HDC dc;
    switch (m) {
    case WM_PAINT:
        BeginPaint(w, &ps);
        GetClientRect(w, &r);
        t_paint(ps.hdc, r.right, r.bottom);
        EndPaint(w, &ps);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_KEYDOWN:
        if (wp == VK_SPACE) {
            t_kind = (t_kind + 1) % T_KINDS;
            t_moves = t_rate = t_best = 0;
            InvalidateRect(w, NULL, TRUE);
        } else
            t_end = 1;
        return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
        t_end = 1;
        return 0;
    case WM_MOUSEMOVE:
        t_moves++;
        if (t_kind == 4) {
            dc = GetDC(w);
            ui_fill(dc, (int)(short)LOWORD(lp) - 2, (int)(short)HIWORD(lp) - 2, 4, 4, RGB(120, 170, 255));
            ReleaseDC(w, dc);
        }
        return 0;
    case WM_TIMER:
        t_rate = t_moves;
        t_moves = 0;
        if (t_rate > t_best) t_best = t_rate;
        if (t_kind == 4) {
            if (t_best) T_SPRINTF(t_mps, "%u reports a second", t_best);
            GetClientRect(w, &r);
            dc = GetDC(w);
            t_note(dc, r.bottom, t_help());
            ReleaseDC(w, dc);
        }
        return 0;
    }
    return DefWindowProc(w, m, wp, lp);
}

static void t_register(HINSTANCE hi)
{
    static WNDCLASS c;
    c.lpfnWndProc = (WNDPROC)TestProc;
    c.hInstance = hi;
    c.hCursor = LoadCursor(NULL, IDC_CROSS);
    c.hbrBackground = GetStockObject(BLACK_BRUSH);
    c.lpszClassName = T_CLASS;
    RegisterClass(&c);
}

static void t_run(HWND parent, HINSTANCE hi, int kind)
{
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN), x = 0, step = 8, bw = 48;
    HWND w;
    MSG msg;
    DWORD t0, n = 0;

    t_kind = kind;
    t_end = 0;
    t_moves = t_rate = t_best = 0;
    w = CreateWindow(T_CLASS, "", WS_POPUP, 0, 0, sw, sh, parent, NULL, hi, NULL);
    if (!w) return;
    ShowWindow(w, SW_SHOW);
    UpdateWindow(w);
    SetFocus(w);
    SetTimer(w, 1, 1000, NULL);
    t0 = GetTickCount();
    while (!t_end) {
        if (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            continue;
        }
        if (t_kind == 3) {
            HDC dc = GetDC(w);
            DWORD t = GetTickCount() - t0;
            if (!n) { x = 0; ui_fill(dc, 0, 0, bw, sh - 22, RGB(255, 255, 255)); }
            ui_fill(dc, x, 0, step, sh - 22, RGB(16, 16, 20));          /* what the bar leaves */
            ui_fill(dc, x + bw, 0, step, sh - 22, RGB(255, 255, 255));
            x += step;
            if (x + bw + step > sw) {
                ui_fill(dc, x, 0, bw, sh - 22, RGB(16, 16, 20));
                ui_fill(dc, 0, 0, bw, sh - 22, RGB(255, 255, 255));
                x = 0;
            }
            n++;
            if (t >= 1000) {
                T_SPRINTF(t_fps, "%lu steps a second", n * 1000 / t);
                t_note(dc, sh, t_help());
                n = 1;
                t0 = GetTickCount();
            }
            ReleaseDC(w, dc);
        } else {
            n = 0;
            t0 = GetTickCount();
            WaitMessage();
        }
    }
    KillTimer(w, 1);
    DestroyWindow(w);
    SetFocus(parent);
}

#endif /* GPUWIN_GWTEST_H */
