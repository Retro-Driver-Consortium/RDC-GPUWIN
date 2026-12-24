/*
 * GW3DAL.C - the OpenAL scene of the 3D test: a sound that goes around the
 * listener. It is played on the sound card; the same mix goes to a loopback
 * device (ALC_SOFT_loopback), whose samples are drawn: the wave of both ears,
 * and how loud each is.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "GW3D.H"

#define RATE 22050
#define LEN 11025                       /* half a second, over and over */
#define NWAVE 2048
typedef void DEV;
typedef void CTX;
#define FNS(X) \
    X(DEV *, alcOpenDevice, (const char *)) X(char, alcCloseDevice, (DEV *)) X(CTX *, alcCreateContext, (DEV *, const int *)) \
    X(void, alcDestroyContext, (CTX *)) X(char, alcMakeContextCurrent, (CTX *)) X(const char *, alcGetString, (DEV *, int)) \
    X(void *, alcGetProcAddress, (DEV *, const char *)) X(char, alcIsExtensionPresent, (DEV *, const char *)) \
    X(void, alcGetIntegerv, (DEV *, int, int, int *)) \
    X(const char *, alGetString, (int)) X(int, alGetError, (void)) X(void, alGenBuffers, (int, unsigned *)) \
    X(void, alBufferData, (unsigned, int, const void *, int, int)) X(void, alGenSources, (int, unsigned *)) \
    X(void, alSourcei, (unsigned, int, int)) X(void, alSourcef, (unsigned, int, float)) X(void, alSource3f, (unsigned, int, float, float, float)) \
    X(void, alSourcePlay, (unsigned)) X(void, alSourceStop, (unsigned)) X(void, alDeleteSources, (int, const unsigned *)) \
    X(void, alDeleteBuffers, (int, const unsigned *))
#define FN(r, n, a) static r (__cdecl *p_##n) a;
FNS(FN)
#undef FN

static HMODULE lib;
static DEV *dev[2];                     /* the sound card, the loopback device */
static CTX *ctx[2];
static unsigned src[2], buf[2];
static void (__cdecl *p_render)(DEV *, void *, int);
static short wave[NWAVE * 2];
static int level[2];
static HDC mem;
static HBITMAP bmp;
static HGDIOBJ old;
static float last;

static int functions(void)
{
    int miss = 0;
    if (lib) return 1;
    lib = LoadLibraryA("OPENAL32.DLL");
    if (!lib) {
        say(l_note, "OpenAL (OPENAL32.DLL) is not installed.");
        return 0;
    }
#define FN(r, n, a) if (!(p_##n = (void *)GetProcAddress(lib, #n))) miss++;
    FNS(FN)
#undef FN
    if (!miss) return 1;
    say(l_note, "OPENAL32.DLL has not every function (%d missing).", miss);
    FreeLibrary(lib);
    lib = NULL;
    return 0;
}

static int play(int i)
{
    static short pcm[LEN];
    int k;

    if (!pcm[1])                        /* two plucked notes */
        for (k = 0; k < LEN; k++) {
            int n = k % (LEN / 2);
            float f = k < LEN / 2 ? 440.0f : 660.0f, w = 6.2831853f * f / RATE * n, v = 1 - (float)n / (LEN / 2);
            v *= v;
            if (n < 60) v *= n / 60.0f;
            pcm[k] = (short)(v * 15000 * (m_sin(w) + 0.35f * m_sin(w * 2) + 0.15f * m_sin(w * 3)));
        }
    if (!p_alcMakeContextCurrent(ctx[i])) return 0;
    p_alGenBuffers(1, &buf[i]);
    p_alBufferData(buf[i], 0x1101, pcm, sizeof(pcm), RATE);             /* AL_FORMAT_MONO16 */
    p_alGenSources(1, &src[i]);
    p_alSourcei(src[i], 0x1009, (int)buf[i]);                           /* AL_BUFFER */
    p_alSourcei(src[i], 0x1007, 1);                                     /* AL_LOOPING */
    p_alSource3f(src[i], 0x1004, 0, 0, -2);
    p_alSourcePlay(src[i]);
    return !p_alGetError();
}

static int al_start(void)
{
    static const int attr[] = { 0x1990, 0x1501, 0x1991, 0x1402, 0x1007, RATE, 0 };      /* shorts, stereo, the rate */
    DEV *(__cdecl *loop)(const char *);
    const char *name = NULL;
    HDC dc;
    int hrtf = 0;

    if (!functions()) return 0;
    dev[0] = p_alcOpenDevice(NULL);
    if (dev[0]) ctx[0] = p_alcCreateContext(dev[0], NULL);
    if (ctx[0] && !play(0)) { say(l_note, "The sound does not play."); return 0; }
    loop = p_alcIsExtensionPresent(NULL, "ALC_SOFT_loopback") ? p_alcGetProcAddress(NULL, "alcLoopbackOpenDeviceSOFT") : NULL;
    p_render = loop ? p_alcGetProcAddress(NULL, "alcRenderSamplesSOFT") : NULL;
    dev[1] = p_render ? loop(NULL) : NULL;
    if (dev[1]) ctx[1] = p_alcCreateContext(dev[1], attr);
    if (ctx[1] && !play(1)) { say(l_note, "The loopback device does not play."); return 0; }
    if (!ctx[0] && !ctx[1]) { say(l_note, "OpenAL found no sound device."); return 0; }
    if (dev[0]) name = p_alcGetString(dev[0], p_alcIsExtensionPresent(dev[0], "ALC_ENUMERATE_ALL_EXT") ? 0x1013 : 0x1005);
    if (dev[0]) p_alcGetIntegerv(dev[0], 0x1992, 1, &hrtf);
    say(l_api, "OpenAL %s, %s", (LPSTR)p_alGetString(0xB002), (LPSTR)p_alGetString(0xB003));
    say(l_dev, "%s%s%s", (LPSTR)(name ? name : "No sound device: only calculated"),
        (LPSTR)(p_alcIsExtensionPresent(dev[0] ? dev[0] : dev[1], "ALC_EXT_EFX") ? ", effects (EFX)" : ""), (LPSTR)(hrtf ? ", HRTF" : ""));
    dc = GetDC(view);
    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, vw, vh);
    ReleaseDC(view, dc);
    old = SelectObject(mem, bmp);
    last = -1;
    return 1;
}

static void disc(int x, int y, int r, COLORREF c)
{
    HGDIOBJ b = SelectObject(mem, CreateSolidBrush(c)), p = SelectObject(mem, GetStockObject(NULL_PEN));
    Ellipse(mem, x - r, y - r, x + r + 1, y + r + 1);
    SelectObject(mem, p);
    DeleteObject(SelectObject(mem, b));
}

static void bar(int x, int y, int w, int h, COLORREF c)
{
    RECT r;
    HBRUSH b = CreateSolidBrush(c);
    SetRect(&r, x, y, x + w, y + h);
    FillRect(mem, &r, b);
    DeleteObject(b);
}

static int al_frame(float t)
{
    float a = t * 1.4f, x = m_sin(a), z = -m_cos(a);
    int i, k, n, m = vh * 3 / 4, cx = vw / 2, cy = m / 2 + 2, r = m * 2 / 5, err = 0;
    HDC dc;
    HGDIOBJ pen;

    for (i = 0; i < 2; i++) {
        if (!ctx[i]) continue;
        p_alcMakeContextCurrent(ctx[i]);
        p_alSource3f(src[i], 0x1004, x * 2, 0, z * 2);
        err |= p_alGetError();
    }
    if (err) { say(l_note, "OpenAL error %04X", err); return 0; }
    if (ctx[1]) {                       /* the sound of the time since the last picture */
        n = last < 0 ? NWAVE : (int)((t - last) * RATE);
        for (; n > NWAVE; n -= NWAVE) p_render(dev[1], wave, NWAVE);
        if (n > 0) {
            for (i = 0; i < (NWAVE - n) * 2; i++) wave[i] = wave[i + n * 2];
            p_render(dev[1], wave + (NWAVE - n) * 2, n);
        }
        level[0] = level[1] = 0;
        for (i = 0; i < NWAVE * 2; i++) {
            k = wave[i] < 0 ? -wave[i] : wave[i];
            if (k > level[i & 1]) level[i & 1] = k;
        }
    } else {
        level[0] = (int)((1 - x) * 9000);
        level[1] = (int)((1 + x) * 9000);
    }
    last = t;

    bar(0, 0, vw, vh, RGB(14, 18, 34));
    for (i = 0; i < 48; i++) {          /* the way of the sound */
        float b = i * 0.1308997f;
        disc(cx + (int)(m_sin(b) * r), cy - (int)(m_cos(b) * r), 2, RGB(66, 92, 150));
    }
    disc(cx - r / 5, cy, r / 14, RGB(255, 206, 150));                   /* the listener from above: ears, head, nose */
    disc(cx + r / 5, cy, r / 14, RGB(255, 206, 150));
    disc(cx, cy - r / 5, r / 16, RGB(255, 206, 150));
    disc(cx, cy, r / 5, RGB(236, 184, 124));
    for (i = 3; i > 0; i--)             /* the sound */
        disc(cx + (int)(x * r), cy + (int)(z * r), r / 12 + (i - 1) * r / 20, i == 1 ? RGB(255, 174, 41) : i == 2 ? RGB(180, 96, 34) : RGB(84, 48, 36));
    for (i = 0; i < 2; i++) {           /* the ears */
        int h = (int)((float)level[i] * (m - 16) / 24000), w = vw / 24;
        if (h > m - 16) h = m - 16;
        bar(i ? vw - w - 12 : 12, 8, w, m - 16, RGB(30, 40, 70));
        bar(i ? vw - w - 12 : 12, m - 8 - h, w, h, h > (m - 16) * 4 / 5 ? RGB(236, 84, 60) : RGB(84, 204, 120));
    }
    for (k = 0; k < 2; k++) {           /* the wave */
        pen = SelectObject(mem, CreatePen(PS_SOLID, 1, k ? RGB(255, 190, 80) : RGB(110, 190, 255)));
        for (i = 0; i < vw; i++) {
            int y = m + (vh - m) * (k ? 3 : 1) / 4 - wave[(i * NWAVE / vw) * 2 + k] * (vh - m) / 100000;
            if (i) LineTo(mem, i, y); else MoveToEx(mem, i, y, NULL);
        }
        DeleteObject(SelectObject(mem, pen));
    }
    dc = GetDC(view);
    BitBlt(dc, 0, 0, vw, vh, mem, 0, 0, SRCCOPY);
    ReleaseDC(view, dc);
    return 1;
}

static void al_stop(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        if (ctx[i]) {
            p_alcMakeContextCurrent(ctx[i]);
            if (src[i]) { p_alSourceStop(src[i]); p_alDeleteSources(1, &src[i]); }
            if (buf[i]) p_alDeleteBuffers(1, &buf[i]);
            p_alcMakeContextCurrent(NULL);
            p_alcDestroyContext(ctx[i]);
        }
        if (dev[i]) p_alcCloseDevice(dev[i]);
        src[i] = buf[i] = 0;
        ctx[i] = NULL;
        dev[i] = NULL;
    }
    if (mem) {
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        mem = NULL;
    }
}

const SCENE s_openal = { al_start, al_frame, al_stop };
