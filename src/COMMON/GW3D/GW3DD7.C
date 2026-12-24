/*
 * GW3DD7.C - the Direct3D 7 scene of the 3D test: DirectDraw 7 surfaces, a
 * Z buffer, transformed and lit by Direct3D, a texture; the best device of
 * the driver (T&L HAL, HAL, else Microsoft's RGB rasterizer).
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#define DIRECT3D_VERSION 0x0700
#define INITGUID
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>
#include "GW3D.H"

typedef HRESULT (WINAPI *CREATE)(GUID *, LPVOID *, REFIID, IUnknown *);
static HMODULE lib;
static IDirectDraw7 *dd;
static IDirect3D7 *d3d;
static IDirect3DDevice7 *dev;
static IDirectDrawSurface7 *front, *back, *zbuf, *texs;
static IDirectDrawClipper *clip;

static int bad(HRESULT h, const char *what)
{
    if (SUCCEEDED(h)) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %08X", (LPSTR)what, (unsigned)h);
    return 1;
}

static HRESULT CALLBACK pick_z(DDPIXELFORMAT *f, void *ctx)
{
    DDPIXELFORMAT *best = ctx;
    if (!(f->dwFlags & DDPF_ZBUFFER)) return D3DENUMRET_OK;
    if (!best->dwSize || (f->dwZBufferBitDepth > best->dwZBufferBitDepth && f->dwZBufferBitDepth <= 24)) *best = *f;
    return D3DENUMRET_OK;
}

/* a texture format with 5 bits a color or more */
static HRESULT CALLBACK pick_tex(DDPIXELFORMAT *f, void *ctx)
{
    DDPIXELFORMAT *best = ctx;
    if (!(f->dwFlags & DDPF_RGB) || (f->dwFlags & (DDPF_FOURCC | DDPF_PALETTEINDEXED8 | DDPF_PALETTEINDEXED4))) return D3DENUMRET_OK;
    if (f->dwRGBBitCount < 16) return D3DENUMRET_OK;
    if (!best->dwSize || f->dwRGBBitCount > best->dwRGBBitCount) *best = *f;
    return D3DENUMRET_OK;
}

static DWORD fit(DWORD v, DWORD mask)   /* 8 bits into a mask */
{
    int s = 0, n = 0;
    if (!mask) return 0;
    while (!(mask >> s & 1)) s++;
    while (mask >> (s + n) & 1) n++;
    return (n >= 8 ? v << (n - 8) : v >> (8 - n)) << s;
}

static int texture(void)
{
    DDPIXELFORMAT f;
    DDSURFACEDESC2 d;
    int x, y;

    memset(&f, 0, sizeof(f));
    IDirect3DDevice7_EnumTextureFormats(dev, pick_tex, &f);
    if (!f.dwSize) { say(l_note, "No texture format."); return 0; }
    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = d.dwHeight = TEXN;
    d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
    d.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    d.ddpfPixelFormat = f;
    if (FAILED(IDirectDraw7_CreateSurface(dd, &d, &texs, NULL))) {
        d.ddsCaps.dwCaps2 = 0;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
        if (bad(IDirectDraw7_CreateSurface(dd, &d, &texs, NULL), "The texture")) return 0;
    }
    d.dwSize = sizeof(d);
    if (bad(IDirectDrawSurface7_Lock(texs, NULL, &d, DDLOCK_WAIT, NULL), "Locking the texture")) return 0;
    for (y = 0; y < TEXN; y++) {
        BYTE *p = (BYTE *)d.lpSurface + y * d.lPitch;
        for (x = 0; x < TEXN; x++, p += f.dwRGBBitCount / 8) {
            DWORD c = tex[y * TEXN + x], v = fit(c >> 16 & 255, f.dwRBitMask) | fit(c >> 8 & 255, f.dwGBitMask) |
                                             fit(c & 255, f.dwBBitMask) | f.dwRGBAlphaBitMask;
            if (f.dwRGBBitCount == 16) *(WORD *)p = (WORD)v;
            else if (f.dwRGBBitCount == 32) *(DWORD *)p = v;
            else { p[0] = (BYTE)v; p[1] = (BYTE)(v >> 8); p[2] = (BYTE)(v >> 16); }
        }
    }
    IDirectDrawSurface7_Unlock(texs, NULL);
    return 1;
}

static int d7_start(void)
{
    static const GUID *const kinds[3] = { &IID_IDirect3DTnLHalDevice, &IID_IDirect3DHALDevice, &IID_IDirect3DRGBDevice };
    static const char *const names[3] = { "T&L HAL", "HAL", "RGB rasterizer (processor)" };
    CREATE create;
    DDSURFACEDESC2 d;
    DDPIXELFORMAT z;
    DDDEVICEIDENTIFIER2 id;
    D3DVIEWPORT7 vp = { 0, 0, (DWORD)vw, (DWORD)vh, 0.0f, 1.0f };
    D3DLIGHT7 l;
    D3DMATRIX m;
    HRESULT h = E_FAIL;
    int i;

    if (!lib) lib = LoadLibraryA("DDRAW.DLL");
    create = lib ? (CREATE)(void *)GetProcAddress(lib, "DirectDrawCreateEx") : NULL;
    if (!create) {
        say(l_note, lib ? "DirectX 7 or later is not installed." : "DirectDraw is not on this computer.");
        return 0;
    }
    if (bad(create(NULL, (void **)&dd, &IID_IDirectDraw7, NULL), "DirectDrawCreateEx")) return 0;
    if (bad(IDirectDraw7_SetCooperativeLevel(dd, GetParent(view) ? GetParent(view) : view, DDSCL_NORMAL), "SetCooperativeLevel") ||
        bad(IDirectDraw7_QueryInterface(dd, &IID_IDirect3D7, (void **)&d3d), "Direct3D 7")) return 0;
    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if (bad(IDirectDraw7_CreateSurface(dd, &d, &front, NULL), "The primary surface") ||
        bad(IDirectDraw7_CreateClipper(dd, 0, &clip, NULL), "The clipper")) return 0;
    IDirectDrawClipper_SetHWnd(clip, 0, view);
    IDirectDrawSurface7_SetClipper(front, clip);
    for (i = 0; i < 3 && !dev; i++) {
        memset(&z, 0, sizeof(z));
        IDirect3D7_EnumZBufferFormats(d3d, kinds[i], pick_z, &z);
        if (!z.dwSize) continue;
        memset(&d, 0, sizeof(d));
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        d.dwWidth = vw;
        d.dwHeight = vh;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | (i < 2 ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
        h = IDirectDraw7_CreateSurface(dd, &d, &back, NULL);
        if (SUCCEEDED(h)) {
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | (i < 2 ? DDSCAPS_VIDEOMEMORY : DDSCAPS_SYSTEMMEMORY);
            d.ddpfPixelFormat = z;
            h = IDirectDraw7_CreateSurface(dd, &d, &zbuf, NULL);
        }
        if (SUCCEEDED(h)) h = IDirectDrawSurface7_AddAttachedSurface(back, zbuf);
        if (SUCCEEDED(h)) h = IDirect3D7_CreateDevice(d3d, kinds[i], back, &dev);
        if (SUCCEEDED(h) && dev) break;
        dev = NULL;
        if (zbuf) { IDirectDrawSurface7_Release(zbuf); zbuf = NULL; }
        if (back) { IDirectDrawSurface7_Release(back); back = NULL; }
    }
    if (!dev) {
        say(l_note, "No Direct3D 7 device: error %08X", (unsigned)h);
        return 0;
    }
    memset(&id, 0, sizeof(id));
    IDirectDraw7_GetDeviceIdentifier(dd, &id, 0);
    say(l_api, "Direct3D 7, device: %s", (LPSTR)names[i]);
    say(l_dev, "%s (%s %d.%d.%d.%d)", (LPSTR)id.szDescription, (LPSTR)id.szDriver, HIWORD(id.liDriverVersion.HighPart),
        LOWORD(id.liDriverVersion.HighPart), HIWORD(id.liDriverVersion.LowPart), LOWORD(id.liDriverVersion.LowPart));
    if (bad(IDirect3DDevice7_SetViewport(dev, &vp), "The viewport") || !texture()) return 0;
    m_persp((float *)&m, (float)vw / vh, 1, 0);
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_PROJECTION, &m);
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 1;
    IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_VIEW, &m);
    memset(&l, 0, sizeof(l));
    l.dltType = D3DLIGHT_DIRECTIONAL;
    l.dcvDiffuse.r = l.dcvDiffuse.g = l.dcvDiffuse.b = 1;
    l.dcvSpecular = l.dcvDiffuse;
    l.dvDirection.x = -LX; l.dvDirection.y = -LY; l.dvDirection.z = -LZ;
    IDirect3DDevice7_SetLight(dev, 0, &l);
    IDirect3DDevice7_LightEnable(dev, 0, TRUE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_LIGHTING, TRUE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_AMBIENT, 0xFFFFFFFF);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice7_SetRenderState(dev, D3DRENDERSTATE_SPECULARENABLE, TRUE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice7_SetTextureStageState(dev, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    return 1;
}

static int d7_frame(float t)
{
    D3DMATERIAL7 mat;
    D3DMATRIX m;
    RECT r;
    POINT o = { 0, 0 };
    int i;
    HRESULT h;

    if (bad(IDirect3DDevice7_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF0E1222, 1.0f, 0), "Clear") ||
        bad(IDirect3DDevice7_BeginScene(dev), "BeginScene")) return 0;
    for (i = 0; i < 2; i++) {
        memset(&mat, 0, sizeof(mat));
        mat.dcvDiffuse.r = 1; mat.dcvDiffuse.g = i ? 0.68f : 1; mat.dcvDiffuse.b = i ? 0.16f : 1;
        mat.dcvAmbient.r = mat.dcvAmbient.g = 0.18f; mat.dcvAmbient.b = 0.22f;
        mat.dcvSpecular.r = mat.dcvSpecular.g = mat.dcvSpecular.b = 0.4f;
        mat.dvPower = 30;
        IDirect3DDevice7_SetMaterial(dev, &mat);
        IDirect3DDevice7_SetTexture(dev, 0, i ? NULL : texs);
        m_model((float *)&m, t, i);
        IDirect3DDevice7_SetTransform(dev, D3DTRANSFORMSTATE_WORLD, &m);
        if (bad(IDirect3DDevice7_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1,
                i ? ring : cube, i ? NRING : NCUBE, i ? ringi : cubei, i ? NRINGI : NCUBEI, 0), "Drawing")) return 0;
    }
    IDirect3DDevice7_EndScene(dev);
    GetClientRect(view, &r);
    ClientToScreen(view, &o);
    OffsetRect(&r, o.x, o.y);
    if (vsync) IDirectDraw7_WaitForVerticalBlank(dd, DDWAITVB_BLOCKBEGIN, NULL);
    h = IDirectDrawSurface7_Blt(front, &r, back, NULL, DDBLT_WAIT, NULL);
    if (h == DDERR_SURFACELOST) {
        IDirectDraw7_RestoreAllSurfaces(dd);
        return 1;
    }
    return !bad(h, "Showing the picture");
}

static void d7_stop(void)
{
    if (texs) IDirectDrawSurface7_Release(texs);
    if (dev) IDirect3DDevice7_Release(dev);
    if (zbuf) IDirectDrawSurface7_Release(zbuf);
    if (back) IDirectDrawSurface7_Release(back);
    if (clip) IDirectDrawClipper_Release(clip);
    if (front) IDirectDrawSurface7_Release(front);
    if (d3d) IDirect3D7_Release(d3d);
    if (dd) IDirectDraw7_Release(dd);
    texs = zbuf = back = front = NULL;
    dev = NULL; clip = NULL; d3d = NULL; dd = NULL;
}

const SCENE s_d3d7 = { d7_start, d7_frame, d7_stop };
