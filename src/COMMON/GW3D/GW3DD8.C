/*
 * GW3DD8.C - the Direct3D 8 scene of the 3D test: vertex and index buffers,
 * Direct3D's transformation and lights. By ages2001, part of GPUWIN and
 * WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d8.h>
#include "GW3D.H"

#define FVF (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)
static HMODULE lib;
static IDirect3D8 *d3d;
static IDirect3DDevice8 *dev;
static IDirect3DVertexBuffer8 *vb[2];
static IDirect3DIndexBuffer8 *ib[2];
static IDirect3DTexture8 *texs;

static int bad(HRESULT h, const char *what)
{
    if (SUCCEEDED(h)) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %08X", (LPSTR)what, (unsigned)h);
    return 1;
}

static int d8_start(void)
{
    IDirect3D8 *(WINAPI *create)(UINT);
    static D3DADAPTER_IDENTIFIER8 id;
    static const D3DFORMAT zf[] = { D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D32, D3DFMT_D16 };
    D3DPRESENT_PARAMETERS pp;
    D3DDISPLAYMODE dm;
    D3DCAPS8 caps;
    D3DLIGHT8 l;
    D3DMATRIX m;
    D3DLOCKED_RECT lr;
    HRESULT h = E_FAIL;
    BYTE *p;
    int i, k, soft;

    if (!lib) lib = LoadLibraryA("D3D8.DLL");
    create = lib ? (void *)GetProcAddress(lib, "Direct3DCreate8") : NULL;
    d3d = create ? create(D3D_SDK_VERSION) : NULL;
    if (!d3d) {
        say(l_note, lib ? "Direct3D 8 did not start." : "DirectX 8 or later is not installed.");
        return 0;
    }
    memset(&id, 0, sizeof(id));
    IDirect3D8_GetAdapterIdentifier(d3d, 0, D3DENUM_NO_WHQL_LEVEL, &id);
    if (bad(IDirect3D8_GetAdapterDisplayMode(d3d, 0, &dm), "The display mode")) return 0;
    if (bad(IDirect3D8_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps), "No Direct3D 8 driver; GetDeviceCaps")) return 0;
    soft = !(caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT);
    for (k = 0; k < 2 && !dev; k++)
        for (i = 0; i < 4 && !dev; i++) {
            memset(&pp, 0, sizeof(pp));
            pp.BackBufferWidth = vw;
            pp.BackBufferHeight = vh;
            pp.BackBufferFormat = dm.Format;
            pp.BackBufferCount = 1;
            pp.SwapEffect = vsync ? D3DSWAPEFFECT_COPY_VSYNC : D3DSWAPEFFECT_DISCARD;
            pp.hDeviceWindow = view;
            pp.Windowed = TRUE;
            pp.EnableAutoDepthStencil = TRUE;
            pp.AutoDepthStencilFormat = zf[i];
            h = IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, view, soft || k ? D3DCREATE_SOFTWARE_VERTEXPROCESSING :
                                        D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
            if (FAILED(h)) dev = NULL; else soft |= k;
        }
    if (!dev) {
        say(l_note, "No Direct3D 8 device: error %08X", (unsigned)h);
        return 0;
    }
    say(l_api, "Direct3D 8, vertex shader %d.%d, pixel shader %d.%d, transformation by the %s", D3DSHADER_VERSION_MAJOR(caps.VertexShaderVersion),
        D3DSHADER_VERSION_MINOR(caps.VertexShaderVersion), D3DSHADER_VERSION_MAJOR(caps.PixelShaderVersion),
        D3DSHADER_VERSION_MINOR(caps.PixelShaderVersion), (LPSTR)(soft ? "processor" : "driver"));
    say(l_dev, "%s (%s %d.%d.%d.%d)", (LPSTR)id.Description, (LPSTR)id.Driver, HIWORD(id.DriverVersion.HighPart),
        LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart));
    for (i = 0; i < 2; i++) {
        if (bad(IDirect3DDevice8_CreateVertexBuffer(dev, i ? sizeof(ring) : sizeof(cube), D3DUSAGE_WRITEONLY, FVF, D3DPOOL_MANAGED,
                                                    &vb[i]), "A vertex buffer") ||
            bad(IDirect3DDevice8_CreateIndexBuffer(dev, i ? sizeof(ringi) : sizeof(cubei), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                                                   D3DPOOL_MANAGED, &ib[i]), "An index buffer") ||
            bad(IDirect3DVertexBuffer8_Lock(vb[i], 0, 0, &p, 0), "Locking")) return 0;
        memcpy(p, i ? ring : cube, i ? sizeof(ring) : sizeof(cube));
        IDirect3DVertexBuffer8_Unlock(vb[i]);
        if (bad(IDirect3DIndexBuffer8_Lock(ib[i], 0, 0, &p, 0), "Locking")) return 0;
        memcpy(p, i ? ringi : cubei, i ? sizeof(ringi) : sizeof(cubei));
        IDirect3DIndexBuffer8_Unlock(ib[i]);
    }
    if (bad(IDirect3DDevice8_CreateTexture(dev, TEXN, TEXN, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texs), "The texture") ||
        bad(IDirect3DTexture8_LockRect(texs, 0, &lr, NULL, 0), "Locking")) return 0;
    for (i = 0; i < TEXN; i++) memcpy((BYTE *)lr.pBits + i * lr.Pitch, tex + i * TEXN, TEXN * 4);
    IDirect3DTexture8_UnlockRect(texs, 0);
    m_persp((float *)&m, (float)vw / vh, 1, 0);
    IDirect3DDevice8_SetTransform(dev, D3DTS_PROJECTION, &m);
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 1;
    IDirect3DDevice8_SetTransform(dev, D3DTS_VIEW, &m);
    memset(&l, 0, sizeof(l));
    l.Type = D3DLIGHT_DIRECTIONAL;
    l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 1;
    l.Specular = l.Diffuse;
    l.Direction.x = -LX; l.Direction.y = -LY; l.Direction.z = -LZ;
    IDirect3DDevice8_SetLight(dev, 0, &l);
    IDirect3DDevice8_LightEnable(dev, 0, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_AMBIENT, 0xFFFFFFFF);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SPECULARENABLE, TRUE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    return 1;
}

static int d8_frame(float t)
{
    D3DMATERIAL8 mat;
    D3DMATRIX m;
    HRESULT h;
    int i;

    if (bad(IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF0E1222, 1.0f, 0), "Clear") ||
        bad(IDirect3DDevice8_BeginScene(dev), "BeginScene")) return 0;
    IDirect3DDevice8_SetVertexShader(dev, FVF);
    for (i = 0; i < 2; i++) {
        memset(&mat, 0, sizeof(mat));
        mat.Diffuse.r = 1; mat.Diffuse.g = i ? 0.68f : 1; mat.Diffuse.b = i ? 0.16f : 1;
        mat.Ambient.r = mat.Ambient.g = 0.18f; mat.Ambient.b = 0.22f;
        mat.Specular.r = mat.Specular.g = mat.Specular.b = 0.4f;
        mat.Power = 30;
        IDirect3DDevice8_SetMaterial(dev, &mat);
        IDirect3DDevice8_SetTexture(dev, 0, i ? NULL : (IDirect3DBaseTexture8 *)texs);
        IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, i ? D3DTOP_SELECTARG2 : D3DTOP_MODULATE);
        m_model((float *)&m, t, i);
        IDirect3DDevice8_SetTransform(dev, D3DTS_WORLD, &m);
        IDirect3DDevice8_SetStreamSource(dev, 0, vb[i], sizeof(VTX));
        IDirect3DDevice8_SetIndices(dev, ib[i], 0);
        if (bad(IDirect3DDevice8_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, i ? NRING : NCUBE, 0, (i ? NRINGI : NCUBEI) / 3),
                "Drawing")) return 0;
    }
    IDirect3DDevice8_EndScene(dev);
    h = IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
    return h == D3DERR_DEVICELOST || !bad(h, "Showing the picture");
}

static void d8_stop(void)
{
    int i;
    if (texs) IDirect3DTexture8_Release(texs);
    for (i = 0; i < 2; i++) {
        if (vb[i]) IDirect3DVertexBuffer8_Release(vb[i]);
        if (ib[i]) IDirect3DIndexBuffer8_Release(ib[i]);
        vb[i] = NULL; ib[i] = NULL;
    }
    if (dev) IDirect3DDevice8_Release(dev);
    if (d3d) IDirect3D8_Release(d3d);
    texs = NULL; dev = NULL; d3d = NULL;
}

const SCENE s_d3d8 = { d8_start, d8_frame, d8_stop };
