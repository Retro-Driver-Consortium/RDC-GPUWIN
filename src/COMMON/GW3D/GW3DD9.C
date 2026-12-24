/*
 * GW3DD9.C - the Direct3D 9 scene of the 3D test: vertex and pixel shaders
 * 2.0 (GW3D.VSA, GW3D.PSA); on a driver without them Direct3D's own
 * transformation, lights and texture stages. By ages2001, part of GPUWIN and
 * WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include "GW3D.H"
#include "GW3DSM2.H"

#define FVF (D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1)
static HMODULE lib;
static IDirect3D9 *d3d;
static IDirect3DDevice9 *dev;
static IDirect3DVertexBuffer9 *vb[2];
static IDirect3DIndexBuffer9 *ib[2];
static IDirect3DTexture9 *texs;
static IDirect3DVertexShader9 *vs;
static IDirect3DPixelShader9 *ps;

static int bad(HRESULT h, const char *what)
{
    if (SUCCEEDED(h)) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %08X", (LPSTR)what, (unsigned)h);
    return 1;
}

static int d9_start(void)
{
    IDirect3D9 *(WINAPI *create)(UINT);
    static D3DADAPTER_IDENTIFIER9 id;
    static const D3DFORMAT zf[] = { D3DFMT_D24S8, D3DFMT_D24X8, D3DFMT_D32, D3DFMT_D16 };
    D3DPRESENT_PARAMETERS pp;
    D3DCAPS9 caps;
    D3DLIGHT9 l;
    D3DMATRIX m;
    D3DLOCKED_RECT lr;
    HRESULT h = E_FAIL;
    void *p;
    int i, k, soft;

    if (!lib) lib = LoadLibraryA("D3D9.DLL");
    create = lib ? (void *)GetProcAddress(lib, "Direct3DCreate9") : NULL;
    d3d = create ? create(D3D_SDK_VERSION) : NULL;
    if (!d3d) {
        if (lib && simd_why()) say(l_note, "Direct3D 9 needs SSE2: %s.", (LPSTR)simd_why());
        else say(l_note, lib ? "Direct3D 9 did not start." : "DirectX 9 is not installed.");
        return 0;
    }
    memset(&id, 0, sizeof(id));
    IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id);
    if (bad(IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps), "No Direct3D 9 driver; GetDeviceCaps")) return 0;
    soft = !(caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT);
    for (k = 0; k < 2 && !dev; k++)
        for (i = 0; i < 4 && !dev; i++) {
            memset(&pp, 0, sizeof(pp));
            pp.BackBufferWidth = vw;
            pp.BackBufferHeight = vh;
            pp.BackBufferCount = 1;
            pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
            pp.hDeviceWindow = view;
            pp.Windowed = TRUE;
            pp.EnableAutoDepthStencil = TRUE;
            pp.AutoDepthStencilFormat = zf[i];
            pp.PresentationInterval = vsync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
            h = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, view, soft || k ? D3DCREATE_SOFTWARE_VERTEXPROCESSING :
                                        D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
            if (FAILED(h)) dev = NULL; else soft |= k;
        }
    if (!dev) {
        say(l_note, "No Direct3D 9 device: error %08X", (unsigned)h);
        return 0;
    }
    say(l_api, "Direct3D 9, vertex shader %d.%d, pixel shader %d.%d, vertices by the %s", D3DSHADER_VERSION_MAJOR(caps.VertexShaderVersion),
        D3DSHADER_VERSION_MINOR(caps.VertexShaderVersion), D3DSHADER_VERSION_MAJOR(caps.PixelShaderVersion),
        D3DSHADER_VERSION_MINOR(caps.PixelShaderVersion), (LPSTR)(soft ? "processor" : "driver"));
    say(l_dev, "%s (%s %d.%d.%d.%d)", (LPSTR)id.Description, (LPSTR)id.Driver, HIWORD(id.DriverVersion.HighPart),
        LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart));
    for (i = 0; i < 2; i++) {
        if (bad(IDirect3DDevice9_CreateVertexBuffer(dev, i ? sizeof(ring) : sizeof(cube), D3DUSAGE_WRITEONLY, FVF, D3DPOOL_MANAGED,
                                                    &vb[i], NULL), "A vertex buffer") ||
            bad(IDirect3DDevice9_CreateIndexBuffer(dev, i ? sizeof(ringi) : sizeof(cubei), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16,
                                                   D3DPOOL_MANAGED, &ib[i], NULL), "An index buffer") ||
            bad(IDirect3DVertexBuffer9_Lock(vb[i], 0, 0, &p, 0), "Locking")) return 0;
        memcpy(p, i ? ring : cube, i ? sizeof(ring) : sizeof(cube));
        IDirect3DVertexBuffer9_Unlock(vb[i]);
        if (bad(IDirect3DIndexBuffer9_Lock(ib[i], 0, 0, &p, 0), "Locking")) return 0;
        memcpy(p, i ? ringi : cubei, i ? sizeof(ringi) : sizeof(cubei));
        IDirect3DIndexBuffer9_Unlock(ib[i]);
    }
    if (bad(IDirect3DDevice9_CreateTexture(dev, TEXN, TEXN, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texs, NULL), "The texture") ||
        bad(IDirect3DTexture9_LockRect(texs, 0, &lr, NULL, 0), "Locking")) return 0;
    for (i = 0; i < TEXN; i++) memcpy((BYTE *)lr.pBits + i * lr.Pitch, tex + i * TEXN, TEXN * 4);
    IDirect3DTexture9_UnlockRect(texs, 0);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(dev, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetFVF(dev, FVF);
    if (caps.PixelShaderVersion >= D3DPS_VERSION(2, 0)) {       /* vertex shaders run on the processor where the driver has none */
        if (bad(IDirect3DDevice9_CreateVertexShader(dev, d3d_vs, &vs), "The vertex shader") ||
            bad(IDirect3DDevice9_CreatePixelShader(dev, d3d_ps, &ps), "The pixel shader")) return 0;
        IDirect3DDevice9_SetVertexShader(dev, vs);
        IDirect3DDevice9_SetPixelShader(dev, ps);
        return 1;
    }
    m_persp((float *)&m, (float)vw / vh, 1, 0);
    IDirect3DDevice9_SetTransform(dev, D3DTS_PROJECTION, &m);
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 1;
    IDirect3DDevice9_SetTransform(dev, D3DTS_VIEW, &m);
    memset(&l, 0, sizeof(l));
    l.Type = D3DLIGHT_DIRECTIONAL;
    l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 1;
    l.Specular = l.Diffuse;
    l.Direction.x = -LX; l.Direction.y = -LY; l.Direction.z = -LZ;
    IDirect3DDevice9_SetLight(dev, 0, &l);
    IDirect3DDevice9_LightEnable(dev, 0, TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, TRUE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_AMBIENT, 0xFFFFFFFF);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_SPECULARENABLE, TRUE);
    return 1;
}

static void rows(int reg, const float *m, int n)        /* the first n rows of a matrix */
{
    float r[16];
    int i;
    for (i = 0; i < n * 4; i++) r[i] = m[(i & 3) * 4 + (i >> 2)];
    IDirect3DDevice9_SetVertexShaderConstantF(dev, reg, r, n);
}

static int d9_frame(float t)
{
    D3DMATERIAL9 mat;
    float mv[16], pr[16], mvp[16], c0[4] = { 0, 0, 0, 0 };
    HRESULT h;
    int i;

    if (bad(IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF0E1222, 1.0f, 0), "Clear") ||
        bad(IDirect3DDevice9_BeginScene(dev), "BeginScene")) return 0;
    m_persp(pr, (float)vw / vh, 1, 0);
    for (i = 0; i < 2; i++) {
        m_model(mv, t, i);
        if (ps) {
            m_mul(mvp, pr, mv);
            rows(0, mvp, 4);
            rows(4, mv, 3);
            c0[0] = (float)i;
            IDirect3DDevice9_SetPixelShaderConstantF(dev, 0, c0, 1);
            IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9 *)texs);
        } else {
            memset(&mat, 0, sizeof(mat));
            mat.Diffuse.r = 1; mat.Diffuse.g = i ? 0.68f : 1; mat.Diffuse.b = i ? 0.16f : 1;
            mat.Ambient.r = mat.Ambient.g = 0.18f; mat.Ambient.b = 0.22f;
            mat.Specular.r = mat.Specular.g = mat.Specular.b = 0.4f;
            mat.Power = 30;
            IDirect3DDevice9_SetMaterial(dev, &mat);
            IDirect3DDevice9_SetTexture(dev, 0, i ? NULL : (IDirect3DBaseTexture9 *)texs);
            IDirect3DDevice9_SetTextureStageState(dev, 0, D3DTSS_COLOROP, i ? D3DTOP_SELECTARG2 : D3DTOP_MODULATE);
            IDirect3DDevice9_SetTransform(dev, D3DTS_WORLD, (D3DMATRIX *)mv);
        }
        IDirect3DDevice9_SetStreamSource(dev, 0, vb[i], 0, sizeof(VTX));
        IDirect3DDevice9_SetIndices(dev, ib[i]);
        if (bad(IDirect3DDevice9_DrawIndexedPrimitive(dev, D3DPT_TRIANGLELIST, 0, 0, i ? NRING : NCUBE, 0, (i ? NRINGI : NCUBEI) / 3),
                "Drawing")) return 0;
    }
    IDirect3DDevice9_EndScene(dev);
    h = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
    return h == D3DERR_DEVICELOST || !bad(h, "Showing the picture");
}

static void d9_stop(void)
{
    int i;
    if (texs) IDirect3DTexture9_Release(texs);
    if (vs) IDirect3DVertexShader9_Release(vs);
    if (ps) IDirect3DPixelShader9_Release(ps);
    for (i = 0; i < 2; i++) {
        if (vb[i]) IDirect3DVertexBuffer9_Release(vb[i]);
        if (ib[i]) IDirect3DIndexBuffer9_Release(ib[i]);
        vb[i] = NULL; ib[i] = NULL;
    }
    if (dev) IDirect3DDevice9_Release(dev);
    if (d3d) IDirect3D9_Release(d3d);
    texs = NULL; vs = NULL; ps = NULL; dev = NULL; d3d = NULL;
}

const SCENE s_d3d9 = { d9_start, d9_frame, d9_stop };
