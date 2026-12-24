/*
 * GW3DD12.C - the Direct3D 12 scene of the 3D test: a root signature with the
 * matrices as constants and the texture in a table, one pipeline, two frames
 * in flight. By ages2001, part of GPUWIN and WINVBE.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS          /* methods that return a structure */
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include "GW3D.H"
#include "GW3DDXBC.H"

#define NBUF 2
static const GUID I_FACTORY4 = { 0x1bc6ea02, 0xef36, 0x464f, { 0xbf, 0x0c, 0x21, 0xca, 0x39, 0xe5, 0x16, 0x8a } };
static const GUID I_ADAPTER = { 0x2411e7e1, 0x12ac, 0x4ccf, { 0xbd, 0x14, 0x97, 0x98, 0xe8, 0x53, 0x4d, 0xc0 } };
static const GUID I_CHAIN3 = { 0x94d99bdb, 0xf1f8, 0x4ab0, { 0xb2, 0x36, 0x7d, 0xa0, 0x17, 0x0e, 0xda, 0xb1 } };
static const GUID I_DEVICE = { 0x189819f1, 0x1db6, 0x4b57, { 0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7 } };
static const GUID I_QUEUE = { 0x0ec870a6, 0x5d7e, 0x4c22, { 0x8c, 0xfc, 0x5b, 0xaa, 0xe0, 0x76, 0x16, 0xed } };
static const GUID I_ALLOC = { 0x6102dee4, 0xaf59, 0x4b09, { 0xb9, 0x99, 0xb4, 0x4d, 0x73, 0xf0, 0x9b, 0x24 } };
static const GUID I_LIST = { 0x5b160d0f, 0xac1b, 0x4185, { 0x8b, 0xa8, 0xb3, 0xae, 0x42, 0xa5, 0xa4, 0x55 } };
static const GUID I_HEAP = { 0x8efb471d, 0x616c, 0x4f49, { 0x90, 0xf7, 0x12, 0x7b, 0xb7, 0x63, 0xfa, 0x51 } };
static const GUID I_RES = { 0x696442be, 0xa72e, 0x4059, { 0xbc, 0x79, 0x5b, 0x5c, 0x98, 0x04, 0x0f, 0xad } };
static const GUID I_ROOT = { 0xc54a6b66, 0x72df, 0x4ee8, { 0x8b, 0xe5, 0xa9, 0x46, 0xa1, 0x42, 0x92, 0x14 } };
static const GUID I_PSO = { 0x765a30f3, 0xf624, 0x4c6f, { 0xa8, 0x28, 0xac, 0xe9, 0x48, 0x62, 0x24, 0x45 } };
static const GUID I_FENCE = { 0x0a753dcf, 0xc4d8, 0x4b91, { 0xad, 0xf6, 0xbe, 0x5a, 0x60, 0xd9, 0x5a, 0x76 } };

static HMODULE lib, libx;
static IDXGIFactory4 *fac;
static IDXGISwapChain3 *chain;
static ID3D12Device *dev;
static ID3D12CommandQueue *queue;
static ID3D12CommandAllocator *al[NBUF];
static ID3D12GraphicsCommandList *cl;
static ID3D12DescriptorHeap *hr, *hd, *hs;      /* views of the pictures, the depth buffer, the texture */
static ID3D12Resource *back[NBUF], *depth, *vib, *texr, *up;
static ID3D12RootSignature *root;
static ID3D12PipelineState *pso;
static ID3D12Fence *fence;
static HANDLE ev;
static UINT64 done[NBUF], count;
static UINT rstep;

static int bad(HRESULT h, const char *what)
{
    if (SUCCEEDED(h)) return 0;
    if (!l_note[0]) say(l_note, "%s failed: error %08X", (LPSTR)what, (unsigned)h);
    return 1;
}

static void wait_for(UINT64 n)
{
    /* as long as it takes: on a slow processor one picture can need more than ten seconds. A lost device answers ~0 */
    while (fence && ev && n && ID3D12Fence_GetCompletedValue(fence) < n)
        if (FAILED(ID3D12Fence_SetEventOnCompletion(fence, n, ev)) || WaitForSingleObject(ev, 10000) == WAIT_FAILED) return;
}

static UINT64 mark(void)                        /* a number that comes when everything so far is drawn */
{
    count++;
    return SUCCEEDED(ID3D12CommandQueue_Signal(queue, fence, count)) ? count : 0;
}

static HRESULT resource(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC *d, D3D12_RESOURCE_STATES st, const D3D12_CLEAR_VALUE *cv,
                        ID3D12Resource **out)
{
    D3D12_HEAP_PROPERTIES p;
    memset(&p, 0, sizeof(p));
    p.Type = type;
    p.CreationNodeMask = p.VisibleNodeMask = 1;
    return ID3D12Device_CreateCommittedResource(dev, &p, D3D12_HEAP_FLAG_NONE, d, st, cv, &I_RES, (void **)out);
}

static void plain(D3D12_RESOURCE_DESC *d, UINT64 size)
{
    memset(d, 0, sizeof(*d));
    d->Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d->Width = size;
    d->Height = d->DepthOrArraySize = d->MipLevels = d->SampleDesc.Count = 1;
    d->Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
}

static HRESULT heap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, int visible, ID3D12DescriptorHeap **out)
{
    D3D12_DESCRIPTOR_HEAP_DESC d;
    memset(&d, 0, sizeof(d));
    d.Type = type;
    d.NumDescriptors = n;
    d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    return ID3D12Device_CreateDescriptorHeap(dev, &d, &I_HEAP, (void **)out);
}

static D3D12_CPU_DESCRIPTOR_HANDLE cpu(ID3D12DescriptorHeap *h)
{
    return ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(h);
}

static void barrier(ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER x;
    memset(&x, 0, sizeof(x));
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition.pResource = r;
    x.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    x.Transition.StateBefore = a;
    x.Transition.StateAfter = b;
    ID3D12GraphicsCommandList_ResourceBarrier(cl, 1, &x);
}

static int make_device(void)
{
    static const D3D_FEATURE_LEVEL fl[] = { 0xC200, 0xC100, 0xC000, 0xB100, 0xB000 };
    HRESULT (WINAPI *mkf)(REFIID, void **);
    PFN_D3D12_CREATE_DEVICE mkd;
    static DXGI_ADAPTER_DESC ad;
    static char name[128];
    IDXGIAdapter *xa = NULL;
    HRESULT h = E_FAIL;
    LUID id;
    int i;

    if (!lib) lib = LoadLibraryA("D3D12.DLL");
    if (!libx) libx = LoadLibraryA("DXGI.DLL");
    mkd = lib ? (void *)GetProcAddress(lib, "D3D12CreateDevice") : NULL;
    mkf = libx ? (void *)GetProcAddress(libx, "CreateDXGIFactory1") : NULL;
    if (!mkd || !mkf) { say(l_note, "Direct3D 12 is not on this computer."); return 0; }
    if (bad(mkf(&I_FACTORY4, (void **)&fac), "DXGI 1.4")) return 0;
    for (i = 0; i < 5 && FAILED(h); i++) h = mkd(NULL, fl[i], &I_DEVICE, (void **)&dev);
    if (FAILED(h)) {
        if (simd_why()) say(l_note, "Direct3D 12 needs SSE2: %s.", (LPSTR)simd_why());
        else say(l_note, "No Direct3D 12 device: error %08X", (unsigned)h);
        return 0;
    }
    i--;
    say(l_api, "Direct3D 12, feature level %d.%d", (fl[i] >> 12) & 15, (fl[i] >> 8) & 15);
    id = ID3D12Device_GetAdapterLuid(dev);
    if (SUCCEEDED(IDXGIFactory4_EnumAdapterByLuid(fac, id, &I_ADAPTER, (void **)&xa)) && xa) {
        if (SUCCEEDED(IDXGIAdapter_GetDesc(xa, &ad))) {
            for (i = 0; i < 127 && ad.Description[i]; i++) name[i] = ad.Description[i] < 128 ? (char)ad.Description[i] : '?';
            name[i] = 0;
            say(l_dev, "%s, %04X:%04X, %d MB", (LPSTR)name, ad.VendorId, ad.DeviceId, (int)(ad.DedicatedVideoMemory >> 20));
        }
        IDXGIAdapter_Release(xa);
    }
    return 1;
}

static int make_pipeline(void)
{
    static const D3D12_INPUT_ELEMENT_DESC el[3] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 } };
    HRESULT (WINAPI *ser)(const D3D12_ROOT_SIGNATURE_DESC *, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob **, ID3DBlob **) =
        (void *)GetProcAddress(lib, "D3D12SerializeRootSignature");
    D3D12_ROOT_SIGNATURE_DESC rd;
    D3D12_ROOT_PARAMETER rp[2];
    D3D12_DESCRIPTOR_RANGE rg;
    D3D12_STATIC_SAMPLER_DESC sm;
    static D3D12_GRAPHICS_PIPELINE_STATE_DESC pd;
    ID3DBlob *b = NULL, *e = NULL;
    HRESULT h;
    int i;

    memset(rp, 0, sizeof(rp));
    memset(&rg, 0, sizeof(rg));
    memset(&sm, 0, sizeof(sm));
    memset(&rd, 0, sizeof(rd));
    memset(&pd, 0, sizeof(pd));
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = 36;
    rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    rg.NumDescriptors = 1;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[1].DescriptorTable.NumDescriptorRanges = 1;
    rp[1].DescriptorTable.pDescriptorRanges = &rg;
    sm.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sm.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    rd.NumParameters = 2;
    rd.pParameters = rp;
    rd.NumStaticSamplers = 1;
    rd.pStaticSamplers = &sm;
    rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    if (!ser || bad(ser(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e), "The root signature")) return 0;
    h = ID3D12Device_CreateRootSignature(dev, 0, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), &I_ROOT, (void **)&root);
    ID3D10Blob_Release(b);
    if (e) ID3D10Blob_Release(e);
    if (bad(h, "The root signature")) return 0;
    pd.pRootSignature = root;
    pd.VS.pShaderBytecode = dx_vs50;
    pd.VS.BytecodeLength = sizeof(dx_vs50);
    pd.PS.pShaderBytecode = dx_ps50;
    pd.PS.BytecodeLength = sizeof(dx_ps50);
    for (i = 0; i < 8; i++) {
        pd.BlendState.RenderTarget[i].SrcBlend = pd.BlendState.RenderTarget[i].SrcBlendAlpha = D3D12_BLEND_ONE;
        pd.BlendState.RenderTarget[i].DestBlend = pd.BlendState.RenderTarget[i].DestBlendAlpha = D3D12_BLEND_ZERO;
        pd.BlendState.RenderTarget[i].BlendOp = pd.BlendState.RenderTarget[i].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        pd.BlendState.RenderTarget[i].LogicOp = D3D12_LOGIC_OP_NOOP;
        pd.BlendState.RenderTarget[i].RenderTargetWriteMask = 15;
    }
    pd.SampleMask = 0xFFFFFFFF;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.InputLayout.pInputElementDescs = el;
    pd.InputLayout.NumElements = 3;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    return !bad(ID3D12Device_CreateGraphicsPipelineState(dev, &pd, &I_PSO, (void **)&pso), "The pipeline");
}

static int make_scene(void)
{
    D3D12_RESOURCE_DESC d;
    D3D12_CLEAR_VALUE cv;
    D3D12_TEXTURE_COPY_LOCATION a, b;
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    ID3D12CommandList *run;
    BYTE *p;
    int i;

    for (i = 0; i < NBUF; i++) {
        if (bad(IDXGISwapChain3_GetBuffer(chain, i, &I_RES, (void **)&back[i]), "A picture")) return 0;
        h = cpu(hr);
        h.ptr += i * rstep;
        ID3D12Device_CreateRenderTargetView(dev, back[i], NULL, h);
    }
    memset(&d, 0, sizeof(d));
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = vw;
    d.Height = vh;
    d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_D32_FLOAT;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    memset(&cv, 0, sizeof(cv));
    cv.Format = d.Format;
    cv.DepthStencil.Depth = 1;
    if (bad(resource(D3D12_HEAP_TYPE_DEFAULT, &d, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, &depth), "The depth buffer")) return 0;
    ID3D12Device_CreateDepthStencilView(dev, depth, NULL, cpu(hd));
    /* the vertices and indices of both, one behind the other */
    plain(&d, sizeof(cube) + sizeof(ring) + sizeof(cubei) + sizeof(ringi));
    if (bad(resource(D3D12_HEAP_TYPE_UPLOAD, &d, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &vib), "The vertex buffer") ||
        bad(ID3D12Resource_Map(vib, 0, NULL, (void **)&p), "Mapping")) return 0;
    memcpy(p, cube, sizeof(cube));
    memcpy(p + sizeof(cube), ring, sizeof(ring));
    memcpy(p + sizeof(cube) + sizeof(ring), cubei, sizeof(cubei));
    memcpy(p + sizeof(cube) + sizeof(ring) + sizeof(cubei), ringi, sizeof(ringi));
    ID3D12Resource_Unmap(vib, 0, NULL);
    /* the texture: rows of 256 bytes, which TEXN * 4 is */
    plain(&d, TEXN * TEXN * 4);
    if (bad(resource(D3D12_HEAP_TYPE_UPLOAD, &d, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &up), "The texture's buffer") ||
        bad(ID3D12Resource_Map(up, 0, NULL, (void **)&p), "Mapping")) return 0;
    memcpy(p, tex, TEXN * TEXN * 4);
    ID3D12Resource_Unmap(up, 0, NULL);
    memset(&d, 0, sizeof(d));
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = d.Height = TEXN;
    d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (bad(resource(D3D12_HEAP_TYPE_DEFAULT, &d, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &texr), "The texture")) return 0;
    ID3D12Device_CreateShaderResourceView(dev, texr, NULL, cpu(hs));
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.pResource = texr;
    a.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    b.pResource = up;
    b.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    b.PlacedFootprint.Footprint.Format = d.Format;
    b.PlacedFootprint.Footprint.Width = b.PlacedFootprint.Footprint.Height = TEXN;
    b.PlacedFootprint.Footprint.Depth = 1;
    b.PlacedFootprint.Footprint.RowPitch = TEXN * 4;
    ID3D12GraphicsCommandList_CopyTextureRegion(cl, &a, 0, 0, 0, &b, NULL);
    barrier(texr, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (bad(ID3D12GraphicsCommandList_Close(cl), "The first commands")) return 0;
    run = (ID3D12CommandList *)cl;
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, &run);
    wait_for(mark());
    return 1;
}

static int d12_start(void)
{
    D3D12_COMMAND_QUEUE_DESC qd;
    DXGI_SWAP_CHAIN_DESC1 sd;
    IDXGISwapChain1 *c1 = NULL;
    HRESULT h;
    int i;

    if (!make_device()) return 0;
    memset(&qd, 0, sizeof(qd));
    memset(&sd, 0, sizeof(sd));
    sd.Width = vw;
    sd.Height = vh;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = NBUF;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (bad(ID3D12Device_CreateCommandQueue(dev, &qd, &I_QUEUE, (void **)&queue), "The command queue") ||
        bad(IDXGIFactory4_CreateSwapChainForHwnd(fac, (IUnknown *)queue, view, &sd, NULL, NULL, &c1), "The swap chain")) return 0;
    h = IDXGISwapChain1_QueryInterface(c1, &I_CHAIN3, (void **)&chain);
    IDXGISwapChain1_Release(c1);
    if (bad(h, "The swap chain")) return 0;
    for (i = 0; i < NBUF; i++)
        if (bad(ID3D12Device_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &I_ALLOC, (void **)&al[i]), "An allocator")) return 0;
    if (bad(ID3D12Device_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, al[0], NULL, &I_LIST, (void **)&cl), "The command list") ||
        bad(ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &I_FENCE, (void **)&fence), "The fence") ||
        bad(heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, NBUF, 0, &hr), "A descriptor heap") ||
        bad(heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, 0, &hd), "A descriptor heap") ||
        bad(heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, 1, &hs), "A descriptor heap")) return 0;
    rstep = ID3D12Device_GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    return ev && make_pipeline() && make_scene();
}

static int d12_frame(float t)
{
    static const float clear[4] = { CLEAR_R, CLEAR_G, CLEAR_B, 1 };
    float c[36], pr[16];
    D3D12_VIEWPORT vp;
    D3D12_RECT sc;
    D3D12_CPU_DESCRIPTOR_HANDLE hv = cpu(hr), hz = cpu(hd);
    D3D12_GPU_DESCRIPTOR_HANDLE hg;
    D3D12_GPU_VIRTUAL_ADDRESS at = ID3D12Resource_GetGPUVirtualAddress(vib);
    ID3D12CommandList *run = (ID3D12CommandList *)cl;
    int i, n = IDXGISwapChain3_GetCurrentBackBufferIndex(chain);

    wait_for(done[n]);
    if (bad(ID3D12CommandAllocator_Reset(al[n]), "The allocator") ||
        bad(ID3D12GraphicsCommandList_Reset(cl, al[n], pso), "The command list")) return 0;
    memset(&vp, 0, sizeof(vp));
    vp.Width = (float)vw;
    vp.Height = (float)vh;
    vp.MaxDepth = 1;
    sc.left = sc.top = 0;
    sc.right = vw;
    sc.bottom = vh;
    hv.ptr += n * rstep;
    barrier(back[n], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12GraphicsCommandList_ClearRenderTargetView(cl, hv, clear, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(cl, hz, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, NULL);
    ID3D12GraphicsCommandList_OMSetRenderTargets(cl, 1, &hv, FALSE, &hz);
    ID3D12GraphicsCommandList_RSSetViewports(cl, 1, &vp);
    ID3D12GraphicsCommandList_RSSetScissorRects(cl, 1, &sc);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(cl, root);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(cl, 1, &hs);
    hg = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(hs);
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cl, 1, hg);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(cl, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_persp(pr, (float)vw / vh, 1, 0);
    for (i = 0; i < 2; i++) {
        D3D12_VERTEX_BUFFER_VIEW v;
        D3D12_INDEX_BUFFER_VIEW x;
        m_model(c + 16, t, i);
        m_mul(c, pr, c + 16);
        c[32] = (float)i;
        c[33] = c[34] = c[35] = 0;
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cl, 0, 36, c, 0);
        v.BufferLocation = at + (i ? sizeof(cube) : 0);
        v.SizeInBytes = i ? sizeof(ring) : sizeof(cube);
        v.StrideInBytes = sizeof(VTX);
        x.BufferLocation = at + sizeof(cube) + sizeof(ring) + (i ? sizeof(cubei) : 0);
        x.SizeInBytes = i ? sizeof(ringi) : sizeof(cubei);
        x.Format = DXGI_FORMAT_R16_UINT;
        ID3D12GraphicsCommandList_IASetVertexBuffers(cl, 0, 1, &v);
        ID3D12GraphicsCommandList_IASetIndexBuffer(cl, &x);
        ID3D12GraphicsCommandList_DrawIndexedInstanced(cl, i ? NRINGI : NCUBEI, 1, 0, 0, 0);
    }
    barrier(back[n], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (bad(ID3D12GraphicsCommandList_Close(cl), "The commands")) return 0;
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, &run);
    if (bad(IDXGISwapChain3_Present(chain, vsync ? 1 : 0, 0), "Showing the picture")) return 0;
    done[n] = mark();
    return 1;
}

#define DROP(p) do { if (p) ((IUnknown *)(p))->lpVtbl->Release((IUnknown *)(p)); (p) = NULL; } while (0)
static void d12_stop(void)
{
    int i;
    if (queue && fence) wait_for(mark());
    for (i = 0; i < NBUF; i++) { DROP(back[i]); DROP(al[i]); done[i] = 0; }
    DROP(cl); DROP(pso); DROP(root); DROP(texr); DROP(up); DROP(vib); DROP(depth); DROP(hr); DROP(hd); DROP(hs); DROP(fence);
    DROP(chain); DROP(queue); DROP(dev); DROP(fac);
    if (ev) CloseHandle(ev);
    ev = NULL;
    count = 0;
}

const SCENE s_d3d12 = { d12_start, d12_frame, d12_stop };
