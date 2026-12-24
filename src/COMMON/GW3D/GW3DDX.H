/*
 * GW3DDX.H - the scene of the 3D test through Direct3D 10 or 11: the two
 * have the same calls under other names (10 has no context of its own).
 * GW3DD10.C and GW3DD11.C include this with DXV 10 and 11. By ages2001, part
 * of GPUWIN and WINVBE. SPDX-License-Identifier: GPL-2.0-or-later
 */
#define J3(a, b, c) a##b##c
#define X3(a, b, c) J3(a, b, c)
#define T(n) X3(D3D, DXV, _##n)                 /* D3D11_BUFFER_DESC */
#define I(n) X3(ID3D, DXV, n)                   /* ID3D11Buffer */
#define DEV(n) X3(ID3D, DXV, Device_##n)
#if DXV == 11
#define CTX(n) ID3D11DeviceContext_##n
#else
#define CTX(n) ID3D10Device_##n
#endif

static HMODULE lib;
static IDXGISwapChain *chain;
static I(Device) *dev;
#if DXV == 11
static ID3D11DeviceContext *ctx;
#else
#define ctx dev
#endif
static I(RenderTargetView) *rtv;
static I(DepthStencilView) *dsv;
static I(Buffer) *vb[2], *ib[2], *cb;
static I(InputLayout) *lay;
static I(VertexShader) *vs;
static I(PixelShader) *ps;
static I(ShaderResourceView) *srv;
static I(SamplerState) *smp;
static I(RasterizerState) *rs;

static int bad(HRESULT h, const char *what)
{
    if (SUCCEEDED(h)) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %08X", (LPSTR)what, (unsigned)h);
    return 1;
}

static HRESULT buffer(UINT size, UINT bind, const void *data, I(Buffer) **out)
{
    T(BUFFER_DESC) d;
    T(SUBRESOURCE_DATA) s;
    memset(&d, 0, sizeof(d));
    memset(&s, 0, sizeof(s));
    d.ByteWidth = size;
    d.Usage = T(USAGE_DEFAULT);
    d.BindFlags = bind;
    s.pSysMem = data;
    return DEV(CreateBuffer)(dev, &d, data ? &s : NULL, out);
}

static void who(void)                           /* the graphics chip's name */
{
    static DXGI_ADAPTER_DESC ad;
    static char name[128];
    IDXGIDevice *xd = NULL;
    IDXGIAdapter *xa = NULL;
    int i;
    if (SUCCEEDED(DEV(QueryInterface)(dev, &IID_IDXGIDevice_, (void **)&xd)) && xd) {
        if (SUCCEEDED(IDXGIDevice_GetAdapter(xd, &xa)) && xa) {
            memset(&ad, 0, sizeof(ad));
            if (SUCCEEDED(IDXGIAdapter_GetDesc(xa, &ad))) {
                for (i = 0; i < 127 && ad.Description[i]; i++) name[i] = ad.Description[i] < 128 ? (char)ad.Description[i] : '?';
                name[i] = 0;
                say(l_dev, "%s, %04X:%04X, %d MB", (LPSTR)name, ad.VendorId, ad.DeviceId, (int)(ad.DedicatedVideoMemory >> 20));
            }
            IDXGIAdapter_Release(xa);
        }
        IDXGIDevice_Release(xd);
    }
}

static int dx_start(void)
{
    static const T(INPUT_ELEMENT_DESC) el[3] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, T(INPUT_PER_VERTEX_DATA), 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, T(INPUT_PER_VERTEX_DATA), 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, T(INPUT_PER_VERTEX_DATA), 0 } };
    DXGI_SWAP_CHAIN_DESC sd;
    T(TEXTURE2D_DESC) td;
    T(SUBRESOURCE_DATA) s;
    T(SAMPLER_DESC) sm;
    T(RASTERIZER_DESC) rd;
    I(Texture2D) *t2 = NULL;
    HRESULT h;
    int i;

    memset(&sd, 0, sizeof(sd));
    sd.BufferDesc.Width = vw;
    sd.BufferDesc.Height = vh;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = view;
    sd.Windowed = TRUE;
#if DXV == 11
    {
        static const D3D_FEATURE_LEVEL fl[] = { 0xC100, 0xC000, 0xB100, 0xB000, 0xA100, 0xA000, 0x9300, 0x9200, 0x9100 };
        PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN create;
        D3D_FEATURE_LEVEL got = 0;
        if (!lib) lib = LoadLibraryA("D3D11.DLL");
        create = lib ? (void *)GetProcAddress(lib, "D3D11CreateDeviceAndSwapChain") : NULL;
        if (!create) { say(l_note, "Direct3D 11 is not on this computer."); return 0; }
        h = E_FAIL;
        for (i = 0; i < 4 && FAILED(h); i++)            /* older ones know only their own levels */
            h = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, fl + i, 9 - i, D3D11_SDK_VERSION, &sd, &chain, &dev, &got, &ctx);
        if (FAILED(h)) {
            if (simd_why()) say(l_note, "Direct3D 11 needs SSE2: %s.", (LPSTR)simd_why());
            else say(l_note, "No Direct3D 11 device: error %08X", (unsigned)h);
            return 0;
        }
        say(l_api, "Direct3D 11, feature level %d.%d", (got >> 12) & 15, (got >> 8) & 15);
    }
#else
    {
        HRESULT (WINAPI *create)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, UINT, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **,
                                 ID3D10Device **);
        if (!lib) lib = LoadLibraryA("D3D10.DLL");
        create = lib ? (void *)GetProcAddress(lib, "D3D10CreateDeviceAndSwapChain") : NULL;
        if (!create) { say(l_note, "Direct3D 10 is not on this computer."); return 0; }
        h = create(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_SDK_VERSION, &sd, &chain, &dev);
        if (FAILED(h)) {
            if (simd_why()) say(l_note, "Direct3D 10 needs SSE2: %s.", (LPSTR)simd_why());
            else say(l_note, "No Direct3D 10 device: error %08X", (unsigned)h);
            return 0;
        }
        say(l_api, "Direct3D 10, shader model 4.0");
    }
#endif
    who();
    if (bad(IDXGISwapChain_GetBuffer(chain, 0, &IID_TEX2D, (void **)&t2), "The back buffer")) return 0;
    h = DEV(CreateRenderTargetView)(dev, (I(Resource) *)t2, NULL, &rtv);
    I2(Texture2D_Release)(t2);
    if (bad(h, "The view of the back buffer")) return 0;
    memset(&td, 0, sizeof(td));
    td.Width = vw;
    td.Height = vh;
    td.MipLevels = td.ArraySize = td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    td.BindFlags = T(BIND_DEPTH_STENCIL);
    if (bad(DEV(CreateTexture2D)(dev, &td, NULL, &t2), "The depth buffer")) return 0;
    h = DEV(CreateDepthStencilView)(dev, (I(Resource) *)t2, NULL, &dsv);
    I2(Texture2D_Release)(t2);
    if (bad(h, "The view of the depth buffer")) return 0;
    td.Width = td.Height = TEXN;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.BindFlags = T(BIND_SHADER_RESOURCE);
    memset(&s, 0, sizeof(s));
    s.pSysMem = tex;
    s.SysMemPitch = TEXN * 4;
    if (bad(DEV(CreateTexture2D)(dev, &td, &s, &t2), "The texture")) return 0;
    h = DEV(CreateShaderResourceView)(dev, (I(Resource) *)t2, NULL, &srv);
    I2(Texture2D_Release)(t2);
    if (bad(h, "The view of the texture")) return 0;
    for (i = 0; i < 2; i++)
        if (bad(buffer(i ? sizeof(ring) : sizeof(cube), T(BIND_VERTEX_BUFFER), i ? ring : cube, &vb[i]), "A vertex buffer") ||
            bad(buffer(i ? sizeof(ringi) : sizeof(cubei), T(BIND_INDEX_BUFFER), i ? ringi : cubei, &ib[i]), "An index buffer")) return 0;
    if (bad(buffer(36 * 4, T(BIND_CONSTANT_BUFFER), NULL, &cb), "The constant buffer")) return 0;
#if DXV == 11
    h = DEV(CreateVertexShader)(dev, dx_vs40, sizeof(dx_vs40), NULL, &vs);
    if (SUCCEEDED(h)) h = DEV(CreatePixelShader)(dev, dx_ps40, sizeof(dx_ps40), NULL, &ps);
#else
    h = DEV(CreateVertexShader)(dev, dx_vs40, sizeof(dx_vs40), &vs);
    if (SUCCEEDED(h)) h = DEV(CreatePixelShader)(dev, dx_ps40, sizeof(dx_ps40), &ps);
#endif
    if (bad(h, "A shader") || bad(DEV(CreateInputLayout)(dev, el, 3, dx_vs40, sizeof(dx_vs40), &lay), "The input layout")) return 0;
    memset(&sm, 0, sizeof(sm));
    sm.Filter = T(FILTER_MIN_MAG_MIP_LINEAR);
    sm.AddressU = sm.AddressV = sm.AddressW = T(TEXTURE_ADDRESS_WRAP);
    sm.ComparisonFunc = T(COMPARISON_NEVER);
    memset(&rd, 0, sizeof(rd));
    rd.FillMode = T(FILL_SOLID);
    rd.CullMode = T(CULL_NONE);
    rd.DepthClipEnable = TRUE;
    return !bad(DEV(CreateSamplerState)(dev, &sm, &smp), "The sampler") &&
           !bad(DEV(CreateRasterizerState)(dev, &rd, &rs), "The rasterizer state");
}

static int dx_frame(float t)
{
    static const float clear[4] = { CLEAR_R, CLEAR_G, CLEAR_B, 1 };
    float c[36], pr[16];
    T(VIEWPORT) vp;
    UINT stride = sizeof(VTX), off = 0;
    int i;

    memset(&vp, 0, sizeof(vp));
    vp.Width = vw;
    vp.Height = vh;
    vp.MaxDepth = 1;
    CTX(OMSetRenderTargets)(ctx, 1, &rtv, dsv);
    CTX(RSSetViewports)(ctx, 1, &vp);
    CTX(RSSetState)(ctx, rs);
    CTX(ClearRenderTargetView)(ctx, rtv, clear);
    CTX(ClearDepthStencilView)(ctx, dsv, T(CLEAR_DEPTH), 1, 0);
    CTX(IASetInputLayout)(ctx, lay);
    CTX(IASetPrimitiveTopology)(ctx, T(PRIMITIVE_TOPOLOGY_TRIANGLELIST));
#if DXV == 11
    CTX(VSSetShader)(ctx, vs, NULL, 0);
    CTX(PSSetShader)(ctx, ps, NULL, 0);
#else
    CTX(VSSetShader)(ctx, vs);
    CTX(PSSetShader)(ctx, ps);
#endif
    CTX(VSSetConstantBuffers)(ctx, 0, 1, &cb);
    CTX(PSSetConstantBuffers)(ctx, 0, 1, &cb);
    CTX(PSSetShaderResources)(ctx, 0, 1, &srv);
    CTX(PSSetSamplers)(ctx, 0, 1, &smp);
    m_persp(pr, (float)vw / vh, 1, 0);
    for (i = 0; i < 2; i++) {
        m_model(c + 16, t, i);
        m_mul(c, pr, c + 16);
        c[32] = (float)i;
        c[33] = c[34] = c[35] = 0;
        CTX(UpdateSubresource)(ctx, (I(Resource) *)cb, 0, NULL, c, 0, 0);
        CTX(IASetVertexBuffers)(ctx, 0, 1, &vb[i], &stride, &off);
        CTX(IASetIndexBuffer)(ctx, ib[i], DXGI_FORMAT_R16_UINT, 0);
        CTX(DrawIndexed)(ctx, i ? NRINGI : NCUBEI, 0, 0);
    }
    return !bad(IDXGISwapChain_Present(chain, vsync ? 1 : 0, 0), "Showing the picture");
}

#define DROP(p) do { if (p) ((IUnknown *)(p))->lpVtbl->Release((IUnknown *)(p)); (p) = NULL; } while (0)
static void dx_stop(void)
{
    int i;
#if DXV == 11
    if (ctx) ID3D11DeviceContext_ClearState(ctx);
#else
    if (dev) ID3D10Device_ClearState(dev);
#endif
    for (i = 0; i < 2; i++) { DROP(vb[i]); DROP(ib[i]); }
    DROP(cb); DROP(lay); DROP(vs); DROP(ps); DROP(srv); DROP(smp); DROP(rs); DROP(rtv); DROP(dsv); DROP(chain);
#if DXV == 11
    DROP(ctx);
#endif
    DROP(dev);
}
