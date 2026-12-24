/*
 * GW3DDD.C - the scenes of DirectX 1 to 6 in the 3D test, each through the
 * interfaces programs of its time used:
 *   DirectDraw   (DirectX 1) surfaces, colour fills, stretched and colour
 *                keyed copies, a clipped picture in a window
 *   Direct3D 3   (DirectX 2 and 3) execute buffers, matrix, material and
 *                texture handles, lights of a viewport
 *   Direct3D 5   (DirectX 5) DrawIndexedPrimitive of Direct3DDevice2
 *   Direct3D 6   (DirectX 6) vertex formats, vertex buffers and texture stages
 *                of Direct3DDevice3
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#define DIRECT3D_VERSION 0x0700
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include "GW3D.H"

typedef HRESULT (WINAPI *CREATE)(GUID *, LPDIRECTDRAW *, IUnknown *);
#define CLEAR_COLOR 0x0E1222u

static HMODULE lib;
static IDirectDraw *dd;
static IDirectDrawSurface *front, *back, *zbuf, *texs;
static IDirectDrawClipper *clip;
/* Direct3D: of three generations only one is in use */
static IDirect3D *d3d1;
static IDirect3D2 *d3d2;
static IDirect3D3 *d3d3;
static IDirect3DDevice *dev1;
static IDirect3DDevice2 *dev2;
static IDirect3DDevice3 *dev3;
static IDirect3DViewport *vp1;
static IDirect3DViewport2 *vp2;
static IDirect3DViewport3 *vp3;
static IDirect3DMaterial *mat1[3];
static IDirect3DMaterial2 *mat2[3];
static IDirect3DMaterial3 *mat3[3];
static IDirect3DLight *light;
static IDirect3DTexture2 *tex2;
static IDirect3DExecuteBuffer *eb;
static IDirect3DVertexBuffer *vbuf[2];
static IDirectDrawSurface4 *back4, *tex4;
static D3DMATERIALHANDLE mh[3];         /* cube, ring, background */
static D3DMATRIXHANDLE mxw, mxv, mxp;
static D3DTEXTUREHANDLE th;
static DWORD eb_v, eb_i[2];             /* the vertices and the instructions of both parts */
static DWORD eb_n[2];

static int bad(HRESULT h, const char *what)
{
    if (SUCCEEDED(h)) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %08X", (LPSTR)what, (unsigned)h);
    return 1;
}

static DWORD fit(DWORD v, DWORD mask)   /* 8 bits into a mask */
{
    int s = 0, n = 0;
    if (!mask) return 0;
    while (!(mask >> s & 1)) s++;
    while (mask >> (s + n) & 1) n++;
    return (n >= 8 ? v << (n - 8) : v >> (8 - n)) << s;
}

static DWORD color(const DDPIXELFORMAT *f, DWORD c)
{
    if (f->dwRGBBitCount <= 8) {        /* the nearest of the system palette */
        HDC dc = GetDC(NULL);
        PALETTEENTRY e[256];
        int i, k = 0, best = 0x7FFFFFFF, n = GetSystemPaletteEntries(dc, 0, 256, e);
        ReleaseDC(NULL, dc);
        for (i = 0; i < n; i++) {
            int r = e[i].peRed - (int)(c >> 16 & 255), g = e[i].peGreen - (int)(c >> 8 & 255), b = e[i].peBlue - (int)(c & 255);
            r = r * r * 3 + g * g * 4 + b * b * 2;
            if (r < best) { best = r; k = i; }
        }
        return k;
    }
    return fit(c >> 16 & 255, f->dwRBitMask) | fit(c >> 8 & 255, f->dwGBitMask) | fit(c & 255, f->dwBBitMask) | f->dwRGBAlphaBitMask;
}

/* the texture's picture into a surface */
static int fill(IDirectDrawSurface *s, int key)
{
    DDSURFACEDESC d;
    int x, y;

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    if (bad(IDirectDrawSurface_Lock(s, NULL, &d, DDLOCK_WAIT, NULL), "Locking a surface")) return 0;
    for (y = 0; y < TEXN; y++) {
        BYTE *p = (BYTE *)d.lpSurface + y * d.lPitch;
        for (x = 0; x < TEXN; x++, p += (d.ddpfPixelFormat.dwRGBBitCount + 7) / 8) {
            int out = key && (x - 32) * (x - 32) + (y - 32) * (y - 32) > 32 * 32;       /* round, black around it */
            DWORD v = out ? 0 : color(&d.ddpfPixelFormat, tex[y * TEXN + x] | 0x080808);
            switch (d.ddpfPixelFormat.dwRGBBitCount) {
            case 8: *p = (BYTE)v; break;
            case 16: *(WORD *)p = (WORD)v; break;
            case 32: *(DWORD *)p = v; break;
            default: p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16);
            }
        }
    }
    IDirectDrawSurface_Unlock(s, NULL);
    return 1;
}

/* DirectDraw, the screen's surface and its clipper */
static int base(void)
{
    CREATE create;
    DDSURFACEDESC d;

    if (!lib) lib = LoadLibraryA("DDRAW.DLL");
    create = lib ? (CREATE)(void *)GetProcAddress(lib, "DirectDrawCreate") : NULL;
    if (!create) {
        say(l_note, "DirectDraw is not on this computer.");
        return 0;
    }
    if (bad(create(NULL, &dd, NULL), "DirectDrawCreate") ||
        bad(IDirectDraw_SetCooperativeLevel(dd, GetParent(view) ? GetParent(view) : view, DDSCL_NORMAL), "SetCooperativeLevel")) return 0;
    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if (bad(IDirectDraw_CreateSurface(dd, &d, &front, NULL), "The primary surface") ||
        bad(IDirectDraw_CreateClipper(dd, 0, &clip, NULL), "The clipper")) return 0;
    IDirectDrawClipper_SetHWnd(clip, 0, view);
    IDirectDrawSurface_SetClipper(front, clip);
    return 1;
}

static int surface(IDirectDrawSurface **s, int w, int h, DWORD caps, DWORD zbits)
{
    DDSURFACEDESC d;
    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.dwWidth = w;
    d.dwHeight = h;
    d.ddsCaps.dwCaps = caps;
    if (zbits) {
        d.dwFlags |= DDSD_ZBUFFERBITDEPTH;
        d.dwZBufferBitDepth = zbits;
    }
    return SUCCEEDED(IDirectDraw_CreateSurface(dd, &d, s, NULL)) ? 1 : (*s = NULL, 0);
}

static int show(void)
{
    RECT r;
    POINT o = { 0, 0 };
    HRESULT h;

    GetClientRect(view, &r);
    ClientToScreen(view, &o);
    OffsetRect(&r, o.x, o.y);
    if (vsync) IDirectDraw_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
    h = IDirectDrawSurface_Blt(front, &r, back, NULL, DDBLT_WAIT, NULL);
    if (h == DDERR_SURFACELOST) {
        IDirectDrawSurface_Restore(front);
        IDirectDrawSurface_Restore(back);
        if (zbuf) IDirectDrawSurface_Restore(zbuf);
        return 1;
    }
    return !bad(h, "Showing the picture");
}

static void drop(void *p)
{
    IUnknown **u = p;
    if (*u) IUnknown_Release(*u);
    *u = NULL;
}

static void stop(void)
{
    int i;
    for (i = 0; i < 2; i++) drop(&vbuf[i]);
    drop(&eb);
    drop(&tex2);
    drop(&tex4);
    drop(&texs);
    if (light) {
        if (vp1) IDirect3DViewport_DeleteLight(vp1, light);
        if (vp2) IDirect3DViewport2_DeleteLight(vp2, light);
        if (vp3) IDirect3DViewport3_DeleteLight(vp3, light);
    }
    drop(&light);
    for (i = 0; i < 3; i++) { drop(&mat1[i]); drop(&mat2[i]); drop(&mat3[i]); }
    if (vp1 && dev1) IDirect3DDevice_DeleteViewport(dev1, vp1);
    if (vp2 && dev2) IDirect3DDevice2_DeleteViewport(dev2, vp2);
    if (vp3 && dev3) IDirect3DDevice3_DeleteViewport(dev3, vp3);
    drop(&vp1); drop(&vp2); drop(&vp3);
    if (dev1) {
        if (mxw) IDirect3DDevice_DeleteMatrix(dev1, mxw);
        if (mxv) IDirect3DDevice_DeleteMatrix(dev1, mxv);
        if (mxp) IDirect3DDevice_DeleteMatrix(dev1, mxp);
    }
    mxw = mxv = mxp = 0;
    drop(&dev1); drop(&dev2); drop(&dev3);
    drop(&back4);
    drop(&zbuf);
    drop(&back);
    drop(&clip);
    drop(&front);
    drop(&d3d1); drop(&d3d2); drop(&d3d3);
    drop(&dd);
}

/* ---- DirectDraw ---- */

static int dd_start(void)
{
    DDCAPS c;
    DDCOLORKEY k = { 0, 0 };
    if (!base()) return 0;
    if (!surface(&back, vw, vh, DDSCAPS_OFFSCREENPLAIN, 0) && !surface(&back, vw, vh, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0)) {
        say(l_note, "No surface of %d x %d.", vw, vh);
        return 0;
    }
    if (!surface(&texs, TEXN, TEXN, DDSCAPS_OFFSCREENPLAIN, 0) && !surface(&texs, TEXN, TEXN, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, 0)) {
        say(l_note, "No surface for the picture.");
        return 0;
    }
    if (!fill(texs, 1) || bad(IDirectDrawSurface_SetColorKey(texs, DDCKEY_SRCBLT, &k), "The colour key")) return 0;
    memset(&c, 0, sizeof(c));
    c.dwSize = sizeof(c);
    IDirectDraw_GetCaps(dd, &c, NULL);
    say(l_api, "DirectDraw: colour fills, stretched and colour keyed copies");
    say(l_dev, "%s, %d MB of video memory", (LPSTR)(c.dwCaps & DDCAPS_BLT ? "Copies by the driver" : "Copies by the processor"),
        (int)(c.dwVidMemTotal >> 20));
    return 1;
}

static int dd_frame(float t)
{
    DDPIXELFORMAT f;
    DDBLTFX fx;
    RECT r;
    int i, s, m = vw < vh ? vw : vh;

    memset(&f, 0, sizeof(f));
    f.dwSize = sizeof(f);
    IDirectDrawSurface_GetPixelFormat(back, &f);
    memset(&fx, 0, sizeof(fx));
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = color(&f, CLEAR_COLOR);
    if (bad(IDirectDrawSurface_Blt(back, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx), "The colour fill")) return 0;
    for (i = 0; i <= 10; i++) {
        float a = t * 0.8f + i * 0.6283185f;
        s = i == 10 ? (int)(m * (0.42f + 0.06f * m_sin(t * 2))) : m / 6;        /* the middle one breathes */
        r.left = vw / 2 - s / 2 + (i == 10 ? 0 : (int)(m_cos(a) * m * 0.38f * (vw > vh ? 1.3f : 1)));
        r.top = vh / 2 - s / 2 + (i == 10 ? 0 : (int)(m_sin(a) * m * 0.38f));
        r.right = r.left + s;
        r.bottom = r.top + s;
        if (bad(IDirectDrawSurface_Blt(back, &r, texs, NULL, DDBLT_KEYSRC | DDBLT_WAIT, NULL), "A stretched copy")) return 0;
    }
    return show();
}

/* ---- Direct3D: what the three generations share ---- */

static void colors(D3DMATERIAL *m, int i)
{
    memset(m, 0, sizeof(*m));
    m->dwSize = sizeof(*m);
    if (i == 2) {                       /* the background */
        m->diffuse.r = CLEAR_R; m->diffuse.g = CLEAR_G; m->diffuse.b = CLEAR_B;
        m->ambient = m->diffuse;
        m->dwRampSize = 1;
        return;
    }
    m->diffuse.r = 1; m->diffuse.g = i ? 0.68f : 1; m->diffuse.b = i ? 0.16f : 1; m->diffuse.a = 1;
    m->ambient.r = m->ambient.g = 0.18f; m->ambient.b = 0.22f;
    m->specular.r = m->specular.g = m->specular.b = 0.4f;
    m->power = 30;
    m->dwRampSize = 16;
    m->hTexture = i ? 0 : th;
}

static void lamp(D3DLIGHT2 *l)
{
    memset(l, 0, sizeof(*l));
    l->dltType = D3DLIGHT_DIRECTIONAL;
    l->dcvColor.r = l->dcvColor.g = l->dcvColor.b = 1;
    l->dvDirection.x = -LX; l->dvDirection.y = -LY; l->dvDirection.z = -LZ;
    l->dwFlags = D3DLIGHT_ACTIVE;
}

static HRESULT CALLBACK pick_tex(DDPIXELFORMAT *f, void *ctx)
{
    DDPIXELFORMAT *best = ctx;
    if (!(f->dwFlags & DDPF_RGB) || (f->dwFlags & (DDPF_FOURCC | DDPF_PALETTEINDEXED8 | DDPF_PALETTEINDEXED4))) return D3DENUMRET_OK;
    if (f->dwRGBBitCount < 16) return D3DENUMRET_OK;
    if (!best->dwSize || f->dwRGBBitCount > best->dwRGBBitCount) *best = *f;
    return D3DENUMRET_OK;
}

static HRESULT CALLBACK pick_tex_old(DDSURFACEDESC *d, void *ctx)
{
    return pick_tex(&d->ddpfPixelFormat, ctx);
}

static int texture(const DDPIXELFORMAT *f)
{
    DDSURFACEDESC d;
    int i;
    if (!f->dwSize) { say(l_note, "No texture format."); return 0; }
    for (i = 0; i < 2 && !texs; i++) {
        memset(&d, 0, sizeof(d));
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.dwWidth = d.dwHeight = TEXN;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | (i ? DDSCAPS_SYSTEMMEMORY : 0);
        d.ddpfPixelFormat = *f;
        if (FAILED(IDirectDraw_CreateSurface(dd, &d, &texs, NULL))) texs = NULL;
    }
    if (!texs) { say(l_note, "The texture could not be made."); return 0; }
    return fill(texs, 0) && !bad(IDirectDrawSurface_QueryInterface(texs, &IID_IDirect3DTexture2, (void **)&tex2), "The texture");
}

/* the picture and its Z buffer, a device on it: with the driver, else with the processor */
static int device(int gen)
{
    static const GUID *const kinds[3] = { &IID_IDirect3DHALDevice, &IID_IDirect3DRGBDevice, &IID_IDirect3DRampDevice };
    static const char *const names[3] = { "HAL", "RGB rasterizer (processor)", "Ramp rasterizer (processor)" };
    static const char *const how[3] = { "3, execute buffers", "5, DrawIndexedPrimitive", "6, vertex buffers and texture stages" };
    static const BYTE zb[4] = { 16, 24, 32, 0 };
    HRESULT h = E_FAIL;
    int i, k;

    for (i = 0; i < 3; i++) {
        DWORD mem = i ? DDSCAPS_SYSTEMMEMORY : DDSCAPS_VIDEOMEMORY;
        if (!surface(&back, vw, vh, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | mem, 0)) continue;
        for (k = 0; zb[k] && !zbuf; k++) surface(&zbuf, vw, vh, DDSCAPS_ZBUFFER | mem, zb[k]);
        if (zbuf) IDirectDrawSurface_AddAttachedSurface(back, zbuf);
        if (gen == 0) h = IDirectDrawSurface_QueryInterface(back, kinds[i], (void **)&dev1);
        else if (gen == 1) h = IDirect3D2_CreateDevice(d3d2, kinds[i], back, &dev2);
        else {
            h = IDirectDrawSurface_QueryInterface(back, &IID_IDirectDrawSurface4, (void **)&back4);
            if (SUCCEEDED(h)) h = IDirect3D3_CreateDevice(d3d3, kinds[i], back4, &dev3, NULL);
        }
        if (SUCCEEDED(h)) {
            say(l_api, "Direct3D %s; device: %s", (LPSTR)how[gen], (LPSTR)names[i]);
            return 1;
        }
        drop(&back4);
        drop(&zbuf);
        drop(&back);
    }
    say(l_note, "No Direct3D %s device: error %08X", (LPSTR)(gen == 0 ? "3" : gen == 1 ? "5" : "6"), (unsigned)h);
    return 0;
}

static void eye(D3DMATRIX *v, D3DMATRIX *p)
{
    memset(v, 0, sizeof(*v));
    v->_11 = v->_22 = v->_33 = v->_44 = 1;
    m_persp((float *)p, (float)vw / vh, 1, 0);
}

static D3DRECT whole(void)
{
    D3DRECT r;
    r.x1 = r.y1 = 0;
    r.x2 = vw;
    r.y2 = vh;
    return r;
}

/* ---- Direct3D 3: execute buffers ---- */

static BYTE *op(BYTE *p, BYTE code, BYTE size, WORD n)
{
    D3DINSTRUCTION *i = (D3DINSTRUCTION *)p;
    i->bOpcode = code;
    i->bSize = size;
    i->wCount = n;
    return p + sizeof(*i);
}

static BYTE *state(BYTE *p, DWORD type, DWORD v)
{
    D3DSTATE *s = (D3DSTATE *)p;
    s->dtstTransformStateType = type;
    s->dwArg[0] = v;
    return p + sizeof(*s);
}

static int d3_start(void)
{
    D3DEXECUTEBUFFERDESC d;
    D3DVIEWPORT v;
    D3DMATERIAL m;
    D3DMATRIX mv, mp;
    D3DLIGHT2 l;
    DDPIXELFORMAT f;
    IDirect3DTexture *tex1;
    BYTE *b, *p;
    int i, k;

    if (!base() || bad(IDirectDraw_QueryInterface(dd, &IID_IDirect3D, (void **)&d3d1), "Direct3D") || !device(0)) return 0;
    say(l_dev, "IDirect3D, IDirect3DDevice, IDirect3DExecuteBuffer");
    memset(&f, 0, sizeof(f));
    IDirect3DDevice_EnumTextureFormats(dev1, pick_tex_old, &f);
    /* the first texture interface: Microsoft's second one wants a device of the second kind */
    if (!texture(&f) || bad(IDirectDrawSurface_QueryInterface(texs, &IID_IDirect3DTexture, (void **)&tex1), "The texture")) return 0;
    i = bad(IDirect3DTexture_GetHandle(tex1, dev1, &th), "The texture's handle");
    IDirect3DTexture_Release(tex1);
    if (i) return 0;
    if (bad(IDirect3D_CreateViewport(d3d1, &vp1, NULL), "The viewport") || bad(IDirect3DDevice_AddViewport(dev1, vp1), "The viewport")) return 0;
    memset(&v, 0, sizeof(v));
    v.dwSize = sizeof(v);
    v.dwWidth = vw; v.dwHeight = vh;
    v.dvScaleX = vw / 2.0f; v.dvScaleY = vh / 2.0f;
    v.dvMaxX = v.dvMaxY = 1;
    v.dvMaxZ = 1;
    if (bad(IDirect3DViewport_SetViewport(vp1, &v), "The viewport")) return 0;
    for (i = 0; i < 3; i++) {
        colors(&m, i);
        if (bad(IDirect3D_CreateMaterial(d3d1, &mat1[i], NULL), "A material") || bad(IDirect3DMaterial_SetMaterial(mat1[i], &m), "A material") ||
            bad(IDirect3DMaterial_GetHandle(mat1[i], dev1, &mh[i]), "A material")) return 0;
    }
    IDirect3DViewport_SetBackground(vp1, mh[2]);
    lamp(&l);
    l.dwSize = sizeof(D3DLIGHT);
    if (bad(IDirect3D_CreateLight(d3d1, &light, NULL), "The light") || bad(IDirect3DLight_SetLight(light, (D3DLIGHT *)&l), "The light") ||
        bad(IDirect3DViewport_AddLight(vp1, light), "The light")) return 0;
    eye(&mv, &mp);
    if (bad(IDirect3DDevice_CreateMatrix(dev1, &mxw), "A matrix") || bad(IDirect3DDevice_CreateMatrix(dev1, &mxv), "A matrix") ||
        bad(IDirect3DDevice_CreateMatrix(dev1, &mxp), "A matrix")) return 0;
    IDirect3DDevice_SetMatrix(dev1, mxv, &mv);
    IDirect3DDevice_SetMatrix(dev1, mxp, &mp);

    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = D3DDEB_BUFSIZE;
    d.dwBufferSize = sizeof(cube) + sizeof(ring) + (NCUBEI + NRINGI) / 3 * sizeof(D3DTRIANGLE) + 1024;
    if (bad(IDirect3DDevice_CreateExecuteBuffer(dev1, &d, &eb, NULL), "An execute buffer") || bad(IDirect3DExecuteBuffer_Lock(eb, &d), "An execute buffer")) return 0;
    b = d.lpData;
    memcpy(b, cube, sizeof(cube));                      /* laid out as D3DVERTEX */
    memcpy(b + sizeof(cube), ring, sizeof(ring));
    p = b + sizeof(cube) + sizeof(ring);
    eb_v = (DWORD)(p - b);
    for (k = 0; k < 2; k++) {
        const WORD *x = k ? ringi : cubei;
        int n = (k ? NRINGI : NCUBEI) / 3;
        D3DPROCESSVERTICES *pv;
        eb_i[k] = (DWORD)(p - b);
        p = op(p, D3DOP_STATETRANSFORM, sizeof(D3DSTATE), 3);
        p = state(p, D3DTRANSFORMSTATE_WORLD, mxw);
        p = state(p, D3DTRANSFORMSTATE_VIEW, mxv);
        p = state(p, D3DTRANSFORMSTATE_PROJECTION, mxp);
        p = op(p, D3DOP_STATELIGHT, sizeof(D3DSTATE), 2);
        p = state(p, D3DLIGHTSTATE_MATERIAL, mh[k]);
        p = state(p, D3DLIGHTSTATE_AMBIENT, 0xFFFFFFFF);
        p = op(p, D3DOP_STATERENDER, sizeof(D3DSTATE), 9);
        p = state(p, D3DRENDERSTATE_ZENABLE, TRUE);
        p = state(p, D3DRENDERSTATE_ZWRITEENABLE, TRUE);
        p = state(p, D3DRENDERSTATE_ZFUNC, D3DCMP_LESSEQUAL);
        p = state(p, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        p = state(p, D3DRENDERSTATE_SPECULARENABLE, TRUE);
        p = state(p, D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
        p = state(p, D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_LINEAR);
        p = state(p, D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_LINEAR);
        p = state(p, D3DRENDERSTATE_TEXTUREHANDLE, k ? 0 : th);
        p = op(p, D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
        pv = (D3DPROCESSVERTICES *)p;
        memset(pv, 0, sizeof(*pv));
        pv->dwFlags = D3DPROCESSVERTICES_TRANSFORMLIGHT;
        pv->wStart = pv->wDest = (WORD)(k ? NCUBE : 0);
        pv->dwCount = k ? NRING : NCUBE;
        p += sizeof(*pv);
        if ((ULONG_PTR)p & 4) p = op(p, D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 0);        /* triangles on 8 bytes */
        p = op(p, D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), (WORD)n);
        for (i = 0; i < n; i++, p += sizeof(D3DTRIANGLE)) {
            D3DTRIANGLE *q = (D3DTRIANGLE *)p;
            q->v1 = (WORD)(x[i * 3] + (k ? NCUBE : 0));
            q->v2 = (WORD)(x[i * 3 + 1] + (k ? NCUBE : 0));
            q->v3 = (WORD)(x[i * 3 + 2] + (k ? NCUBE : 0));
            q->wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
        }
        p = op(p, D3DOP_EXIT, 0, 0);
        eb_n[k] = (DWORD)(p - b) - eb_i[k];
    }
    IDirect3DExecuteBuffer_Unlock(eb);
    return 1;
}

static int d3_frame(float t)
{
    D3DEXECUTEDATA x;
    D3DMATRIX m;
    D3DRECT r = whole();
    int k;

    if (bad(IDirect3DViewport_Clear(vp1, 1, &r, D3DCLEAR_TARGET | (zbuf ? D3DCLEAR_ZBUFFER : 0)), "Clear")) return 0;
    for (k = 0; k < 2; k++) {
        m_model((float *)&m, t, k);
        IDirect3DDevice_SetMatrix(dev1, mxw, &m);
        memset(&x, 0, sizeof(x));
        x.dwSize = sizeof(x);
        x.dwVertexCount = NCUBE + NRING;
        x.dwInstructionOffset = eb_i[k];
        x.dwInstructionLength = eb_n[k];
        if (bad(IDirect3DExecuteBuffer_SetExecuteData(eb, &x), "SetExecuteData") || bad(IDirect3DDevice_BeginScene(dev1), "BeginScene") ||
            bad(IDirect3DDevice_Execute(dev1, eb, vp1, D3DEXECUTE_CLIPPED), "Execute")) return 0;
        IDirect3DDevice_EndScene(dev1);
    }
    return show();
}

/* ---- Direct3D 5 ---- */

static void view2(D3DVIEWPORT2 *v)
{
    memset(v, 0, sizeof(*v));
    v->dwSize = sizeof(*v);
    v->dwWidth = vw; v->dwHeight = vh;
    v->dvClipX = -1; v->dvClipY = 1;
    v->dvClipWidth = 2; v->dvClipHeight = 2;
    v->dvMaxZ = 1;
}

static int d5_start(void)
{
    D3DVIEWPORT2 v;
    D3DMATERIAL m;
    D3DMATRIX mv, mp;
    D3DLIGHT2 l;
    DDPIXELFORMAT f;
    int i;

    if (!base() || bad(IDirectDraw_QueryInterface(dd, &IID_IDirect3D2, (void **)&d3d2), "Direct3D 5") || !device(1)) return 0;
    say(l_dev, "IDirect3D2, IDirect3DDevice2");
    memset(&f, 0, sizeof(f));
    IDirect3DDevice2_EnumTextureFormats(dev2, pick_tex_old, &f);
    if (!texture(&f) || bad(IDirect3DTexture2_GetHandle(tex2, dev2, &th), "The texture's handle")) return 0;
    view2(&v);
    if (bad(IDirect3D2_CreateViewport(d3d2, &vp2, NULL), "The viewport") || bad(IDirect3DDevice2_AddViewport(dev2, vp2), "The viewport") ||
        bad(IDirect3DViewport2_SetViewport2(vp2, &v), "The viewport") || bad(IDirect3DDevice2_SetCurrentViewport(dev2, vp2), "The viewport")) return 0;
    for (i = 0; i < 3; i++) {
        colors(&m, i);
        if (bad(IDirect3D2_CreateMaterial(d3d2, &mat2[i], NULL), "A material") || bad(IDirect3DMaterial2_SetMaterial(mat2[i], &m), "A material") ||
            bad(IDirect3DMaterial2_GetHandle(mat2[i], dev2, &mh[i]), "A material")) return 0;
    }
    IDirect3DViewport2_SetBackground(vp2, mh[2]);
    lamp(&l);
    l.dwSize = sizeof(l);
    if (bad(IDirect3D2_CreateLight(d3d2, &light, NULL), "The light") || bad(IDirect3DLight_SetLight(light, (D3DLIGHT *)&l), "The light") ||
        bad(IDirect3DViewport2_AddLight(vp2, light), "The light")) return 0;
    eye(&mv, &mp);
    IDirect3DDevice2_SetTransform(dev2, D3DTRANSFORMSTATE_VIEW, &mv);
    IDirect3DDevice2_SetTransform(dev2, D3DTRANSFORMSTATE_PROJECTION, &mp);
    IDirect3DDevice2_SetLightState(dev2, D3DLIGHTSTATE_AMBIENT, 0xFFFFFFFF);
    IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_ZENABLE, zbuf != NULL);
    IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_SPECULARENABLE, TRUE);
    IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
    IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_TEXTUREMAG, D3DFILTER_LINEAR);
    IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_TEXTUREMIN, D3DFILTER_LINEAR);
    return 1;
}

static int d5_frame(float t)
{
    D3DMATRIX m;
    D3DRECT r = whole();
    int i;

    if (bad(IDirect3DViewport2_Clear(vp2, 1, &r, D3DCLEAR_TARGET | (zbuf ? D3DCLEAR_ZBUFFER : 0)), "Clear") ||
        bad(IDirect3DDevice2_BeginScene(dev2), "BeginScene")) return 0;
    for (i = 0; i < 2; i++) {
        m_model((float *)&m, t, i);
        IDirect3DDevice2_SetTransform(dev2, D3DTRANSFORMSTATE_WORLD, &m);
        IDirect3DDevice2_SetLightState(dev2, D3DLIGHTSTATE_MATERIAL, mh[i]);
        IDirect3DDevice2_SetRenderState(dev2, D3DRENDERSTATE_TEXTUREHANDLE, i ? 0 : th);
        if (bad(IDirect3DDevice2_DrawIndexedPrimitive(dev2, D3DPT_TRIANGLELIST, D3DVT_VERTEX, i ? ring : cube, i ? NRING : NCUBE,
                                                      i ? ringi : cubei, i ? NRINGI : NCUBEI, 0), "Drawing")) return 0;
    }
    IDirect3DDevice2_EndScene(dev2);
    return show();
}

/* ---- Direct3D 6 ---- */

static int d6_start(void)
{
    D3DVERTEXBUFFERDESC b;
    D3DVIEWPORT2 v;
    D3DMATERIAL m;
    D3DMATRIX mv, mp;
    D3DLIGHT2 l;
    DDPIXELFORMAT f;
    void *p;
    int i;

    if (!base()) return 0;
    if (FAILED(IDirectDraw_QueryInterface(dd, &IID_IDirect3D3, (void **)&d3d3))) {
        d3d3 = NULL;
        say(l_note, "DirectX 6 or later is not installed.");
        return 0;
    }
    if (!device(2)) return 0;
    say(l_dev, "IDirect3D3, IDirect3DDevice3, IDirect3DVertexBuffer");
    memset(&f, 0, sizeof(f));
    IDirect3DDevice3_EnumTextureFormats(dev3, pick_tex, &f);
    if (!texture(&f)) return 0;
    view2(&v);
    if (bad(IDirect3D3_CreateViewport(d3d3, &vp3, NULL), "The viewport") || bad(IDirect3DDevice3_AddViewport(dev3, vp3), "The viewport") ||
        bad(IDirect3DViewport3_SetViewport2(vp3, &v), "The viewport") || bad(IDirect3DDevice3_SetCurrentViewport(dev3, vp3), "The viewport")) return 0;
    for (i = 0; i < 3; i++) {
        colors(&m, i);
        m.hTexture = 0;
        if (bad(IDirect3D3_CreateMaterial(d3d3, &mat3[i], NULL), "A material") || bad(IDirect3DMaterial3_SetMaterial(mat3[i], &m), "A material") ||
            bad(IDirect3DMaterial3_GetHandle(mat3[i], dev3, &mh[i]), "A material")) return 0;
    }
    lamp(&l);
    l.dwSize = sizeof(l);
    if (bad(IDirect3D3_CreateLight(d3d3, &light, NULL), "The light") || bad(IDirect3DLight_SetLight(light, (D3DLIGHT *)&l), "The light") ||
        bad(IDirect3DViewport3_AddLight(vp3, light), "The light")) return 0;
    for (i = 0; i < 2; i++) {
        memset(&b, 0, sizeof(b));
        b.dwSize = sizeof(b);
        b.dwCaps = D3DVBCAPS_WRITEONLY | D3DVBCAPS_SYSTEMMEMORY;
        b.dwFVF = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;
        b.dwNumVertices = i ? NRING : NCUBE;
        if (bad(IDirect3D3_CreateVertexBuffer(d3d3, &b, &vbuf[i], 0, NULL), "A vertex buffer") ||
            bad(IDirect3DVertexBuffer_Lock(vbuf[i], DDLOCK_WAIT | DDLOCK_WRITEONLY, &p, NULL), "A vertex buffer")) return 0;
        memcpy(p, i ? ring : cube, i ? sizeof(ring) : sizeof(cube));
        IDirect3DVertexBuffer_Unlock(vbuf[i]);
    }
    eye(&mv, &mp);
    IDirect3DDevice3_SetTransform(dev3, D3DTRANSFORMSTATE_VIEW, &mv);
    IDirect3DDevice3_SetTransform(dev3, D3DTRANSFORMSTATE_PROJECTION, &mp);
    IDirect3DDevice3_SetLightState(dev3, D3DLIGHTSTATE_AMBIENT, 0xFFFFFFFF);
    IDirect3DDevice3_SetRenderState(dev3, D3DRENDERSTATE_ZENABLE, zbuf != NULL);
    IDirect3DDevice3_SetRenderState(dev3, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice3_SetRenderState(dev3, D3DRENDERSTATE_SPECULARENABLE, TRUE);
    IDirect3DDevice3_SetTextureStageState(dev3, 0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    IDirect3DDevice3_SetTextureStageState(dev3, 0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    IDirect3DDevice3_SetTextureStageState(dev3, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice3_SetTextureStageState(dev3, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice3_SetTextureStageState(dev3, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    return 1;
}

static int d6_frame(float t)
{
    D3DMATRIX m;
    D3DRECT r = whole();
    int i;

    if (bad(IDirect3DViewport3_Clear2(vp3, 1, &r, D3DCLEAR_TARGET | (zbuf ? D3DCLEAR_ZBUFFER : 0), 0xFF000000 | CLEAR_COLOR, 1, 0), "Clear") ||
        bad(IDirect3DDevice3_BeginScene(dev3), "BeginScene")) return 0;
    for (i = 0; i < 2; i++) {
        m_model((float *)&m, t, i);
        IDirect3DDevice3_SetTransform(dev3, D3DTRANSFORMSTATE_WORLD, &m);
        IDirect3DDevice3_SetLightState(dev3, D3DLIGHTSTATE_MATERIAL, mh[i]);
        IDirect3DDevice3_SetTexture(dev3, 0, i ? NULL : tex2);
        if (bad(IDirect3DDevice3_DrawIndexedPrimitiveVB(dev3, D3DPT_TRIANGLELIST, vbuf[i], i ? ringi : cubei, i ? NRINGI : NCUBEI, 0), "Drawing")) return 0;
    }
    IDirect3DDevice3_EndScene(dev3);
    return show();
}

static void dd_stop(void)
{
    if (dev3) IDirect3DDevice3_SetTexture(dev3, 0, NULL);
    stop();
}

const SCENE s_ddraw = { dd_start, dd_frame, dd_stop };
const SCENE s_d3d3 = { d3_start, d3_frame, dd_stop };
const SCENE s_d3d5 = { d5_start, d5_frame, dd_stop };
const SCENE s_d3d6 = { d6_start, d6_frame, dd_stop };
