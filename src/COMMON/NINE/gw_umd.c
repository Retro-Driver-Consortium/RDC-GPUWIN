/*
 * gw_umd.c - GPUWIN's user-mode display driver for Windows Vista and later: Direct3D 9's driver
 * interface (d3dumddi.h) on nine, in the DLL that has the gallium driver (gwsw3d.dll, or a GPU's).
 * GWUMD.DLL, the DLL Windows loads, calls GwOpenAdapter of the one that fits.
 *
 * Microsoft's d3d9.dll keeps the state, the managed resources and the checks; this file turns each
 * call into nine's. Everything the desktop window manager (Aero) needs comes this way: it draws the
 * desktop with Direct3D 9 on Vista, and through d3d10level9.dll on Windows 7 and 8.
 *
 * Surfaces that others see (a shared one, what is presented, the primary) also have an allocation of
 * Windows' memory manager (src/COMMON/WDDM/GWWDDM.C). The picture goes there when it is
 * presented or flushed, and comes from there when somebody else changed it: only the changed part
 * (GWTAIL).
 *
 * Copyright (C) 2026 ages2001, part of GPUWIN. SPDX-License-Identifier: MIT
 */
#define D3D_UMD_INTERFACE_VERSION 0x000C        /* Windows Vista's */
#include "device9.h"
#include "adapter9.h"
#include "surface9.h"
#include "texture9.h"
#include "cubetexture9.h"
#include "volumetexture9.h"
#include "vertexbuffer9.h"
#include "indexbuffer9.h"
#include "vertexdeclaration9.h"
#include "vertexshader9.h"
#include "pixelshader9.h"
#include "query9.h"
#include "stateblock9.h"
#include "nine_pipe.h"
#include "gw_nine.h"
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "util/format/u_format.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"
#include "util/box.h"
#include <stdio.h>
#include "GWSAL.H"
#include <d3dumddi.h>
#include "GWWDDM.H"

#define PAGE 4096u

typedef struct {
    HANDLE rt;                          /* the runtime's */
    D3DDDI_ADAPTERCALLBACKS cb;
    GWUMINFO info;
    ID3DAdapter9 *a;
    D3DCAPS9 caps;
} UAD;

typedef struct ures {
    struct udev *u;
    D3DDDI_RESOURCEFLAGS fl;
    D3DDDIFORMAT format;
    enum pipe_format pf;
    UINT count, levels, w, h, d;
    int sysmem;
    D3DDDI_SURFACEINFO *si;             /* sizes; system memory's addresses */
    struct NineUnknown *obj;            /* NineTexture9, NineCubeTexture9, NineVolumeTexture9, NineSurface9 */
    struct NineVertexBuffer9 *vb;
    struct NineIndexBuffer9 *ib;
    struct NineSurface9 **surf;         /* by subresource */
    struct pipe_transfer **map;         /* locked ones */
    /* the allocation others see */
    HANDLE rt;
    D3DKMT_HANDLE km, al;
    GWALLOC g;
    int shared, opened;
    long serial;                        /* the change the picture here has */
    int dl, dt, dr, db;                 /* drawn here, not in the allocation yet */
    struct ures *next;                  /* the device's with an allocation */
} URES;

typedef struct udev {
    UAD *ad;
    HANDLE rt, ctx;
    D3DDDI_DEVICECALLBACKS cb;
    struct NineDevice9 *d;
    struct pipe_context *pipe;
    URES *shared;
    URES *tex[21], *rts[4], *vbs[16], *ibuf;
    int tex_shared;                     /* textures bound that others may change */
    const void *um;                     /* SetStreamSourceUm */
    UINT um_stride, vb_stride;
    const void *ium;
    UINT ium_size;
    D3DVIEWPORT9 vp;
    RECT sc;
    int sc_on;
    ID3DPresentGroup group;
    ID3DPresent present;
} UDEV;

/* ---- log: GWUMD.LOG in %TEMP% when GWUMD_LOG is set (tests), else nothing ---------------------- */

static int ulog_on = -1;

static void
ulog(const char *f, ...)
{
    static char path[MAX_PATH];
    char b[512];
    va_list ap;
    HANDLE h;
    DWORD n;

    if (ulog_on < 0) {
        HKEY k;
        DWORD v = 0, s = sizeof(v);

        ulog_on = 0;
        if (!RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\GPUWIN", 0, KEY_READ, &k)) {
            if (!RegQueryValueExA(k, "UmdLog", NULL, NULL, (BYTE *)&v, &s) && v)
                ulog_on = (int)v;
            RegCloseKey(k);
        }
        if (ulog_on)
            snprintf(path, sizeof(path), "C:\\GW\\UMD%lu.LOG", GetCurrentProcessId());
    }
    if (!ulog_on)
        return;
    va_start(ap, f);
    n = vsnprintf(b, sizeof(b) - 2, f, ap);
    va_end(ap);
    if (n > sizeof(b) - 3)
        n = sizeof(b) - 3;
    b[n++] = '\r';
    b[n++] = '\n';
    h = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, b, n, &n, NULL);
        CloseHandle(h);
    }
}

#define U UDEV *u = (UDEV *)hd
#define BAD(hr, name) do { if (FAILED(hr)) ulog("%s: %08lx", name, (unsigned long)(hr)); } while (0)

/* ---- a presentation group that presents nothing: the runtime does ------------------------------- */

static HRESULT WINAPI G_Query(ID3DPresentGroup *t, REFIID i, void **o) { *o = t; return S_OK; }
static ULONG WINAPI G_One(ID3DPresentGroup *t) { return 1; }
static UINT WINAPI G_Count(ID3DPresentGroup *t) { return 1; }
static HRESULT WINAPI G_Get(ID3DPresentGroup *t, UINT i, ID3DPresent **p)
{
    *p = &CONTAINING_RECORD(t, UDEV, group)->present;
    return i ? D3DERR_INVALIDCALL : D3D_OK;
}
static HRESULT WINAPI G_More(ID3DPresentGroup *t, D3DPRESENT_PARAMETERS *pp, ID3DPresent **p) { return D3DERR_INVALIDCALL; }
static void WINAPI G_Version(ID3DPresentGroup *t, int *a, int *b) { *a = 1; *b = 4; }
static ID3DPresentGroupVtbl g_vtbl = { G_Query, G_One, G_One, G_Count, G_Get, G_More, G_Version };

static HRESULT WINAPI P_Query(ID3DPresent *t, REFIID i, void **o) { *o = t; return S_OK; }
static ULONG WINAPI P_One(ID3DPresent *t) { return 1; }
/* every other method: none of them is reached but the ones below */
static HRESULT WINAPI P_Params(ID3DPresent *t, D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *m) { return D3D_OK; }
static HRESULT WINAPI P_CursorPos(ID3DPresent *t, POINT *p) { p->x = p->y = 0; return D3D_OK; }
static HRESULT WINAPI P_WindowInfo(ID3DPresent *t, HWND w, int *a, int *b, int *c) { *a = *b = 8; *c = 32; return D3D_OK; }
static HRESULT WINAPI P_Mode(ID3DPresent *t, D3DDISPLAYMODEEX *m, D3DDISPLAYROTATION *r)
{
    m->Width = 1024; m->Height = 768; m->RefreshRate = 60; m->Format = D3DFMT_X8R8G8B8;
    m->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    if (r) *r = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}
static ID3DPresentVtbl p_vtbl;

static void
present_init(UDEV *u)
{
    p_vtbl.QueryInterface = (void *)P_Query;
    p_vtbl.AddRef = (void *)P_One;
    p_vtbl.Release = (void *)P_One;
    p_vtbl.SetPresentParameters = (void *)P_Params;
    p_vtbl.GetCursorPos = (void *)P_CursorPos;
    p_vtbl.GetWindowInfo = (void *)P_WindowInfo;
    p_vtbl.GetDisplayMode = (void *)P_Mode;
    u->group.lpVtbl = &g_vtbl;
    u->present.lpVtbl = &p_vtbl;
}

/* ---- pictures between nine's resource and the allocation --------------------------------------------- */

static struct pipe_resource *
res_of(URES *r)
{
    if (r->surf && r->surf[0])
        return NineSurface9_GetResource(r->surf[0]);
    return NULL;
}

static void
drawn(URES *r, int l, int t, int rr, int b)
{
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (rr > (int)r->w) rr = r->w;
    if (b > (int)r->h) b = r->h;
    if (l >= rr || t >= b)
        return;
    if (r->dl >= r->dr) {
        r->dl = l; r->dt = t; r->dr = rr; r->db = b;
        return;
    }
    if (l < r->dl) r->dl = l;
    if (t < r->dt) r->dt = t;
    if (rr > r->dr) r->dr = rr;
    if (b > r->db) r->db = b;
}

static UCHAR *
al_lock(URES *r, int read, int wait)
{
    D3DDDICB_LOCK l;
    HRESULT hr;

    memset(&l, 0, sizeof(l));
    l.hAllocation = r->al;
    l.Flags.LockEntire = 1;
    l.Flags.ReadOnly = read;
    l.Flags.IgnoreSync = !wait;
    hr = r->u->cb.pfnLockCb(r->u->rt, &l);
    if (FAILED(hr)) {
        ulog("lock of allocation %x: %08lx", r->al, (unsigned long)hr);
        return NULL;
    }
    return l.pData;
}

static void
al_unlock(URES *r)
{
    D3DDDICB_UNLOCK l;

    l.NumAllocations = 1;
    l.phAllocations = &r->al;
    r->u->cb.pfnUnlockCb(r->u->rt, &l);
}

static GWTAIL *
tail_of(URES *r, UCHAR *p)
{
    return r->g.flags & GWA_F_TAIL ? (GWTAIL *)(p + ((r->g.size + PAGE - 1) & ~(PAGE - 1)) - PAGE) : NULL;
}

/* what was drawn here goes to the allocation */
static void
al_write(URES *r)
{
    struct pipe_context *pipe = r->u->pipe;
    struct pipe_resource *res = res_of(r);
    struct pipe_transfer *tr = NULL;
    struct pipe_box box;
    unsigned bpp = util_format_get_blocksize(r->pf);
    UCHAR *d;
    void *s;
    int y;

    if (!r->al || !res || r->dl >= r->dr)
        return;
    d = al_lock(r, 0, 1);
    if (!d)
        return;
    u_box_2d(r->dl, r->dt, r->dr - r->dl, r->db - r->dt, &box);
    s = pipe->texture_map(pipe, res, 0, PIPE_MAP_READ, &box, &tr);
    if (s) {
        for (y = 0; y < box.height; y++)
            memcpy(d + r->g.pitch * (r->dt + y) + r->dl * bpp, (UCHAR *)s + tr->stride * y, box.width * bpp);
        pipe->texture_unmap(pipe, tr);
    }
    {
        GWTAIL *t = tail_of(r, d);

        if (t) {
            long n = InterlockedIncrement((volatile LONG *)&t->serial);
            unsigned i = (unsigned long)n % GWA_TAIL_RECTS;

            t->rect[i].l = r->dl; t->rect[i].t = r->dt; t->rect[i].r = r->dr; t->rect[i].b = r->db;
            t->rect[i].serial = n;
            if (n == r->serial + 1)
                r->serial = n;          /* nobody else in between */
        }
    }
    al_unlock(r);
    r->dl = r->dr = 0;
}

/* what others drew into the allocation comes here */
static void
al_read(URES *r)
{
    struct pipe_context *pipe = r->u->pipe;
    struct pipe_resource *res = res_of(r);
    unsigned bpp = util_format_get_blocksize(r->pf);
    int l = 0, t = 0, rr = r->w, b = r->h;
    struct pipe_box box;
    GWTAIL *tl;
    UCHAR *s;

    if (!r->al || !res)
        return;
    s = al_lock(r, 1, 1);
    if (!s)
        return;
    tl = tail_of(r, s);
    if (tl) {
        long now = tl->serial, n;

        if (now == r->serial) {
            al_unlock(r);
            return;
        }
        if (now - r->serial < GWA_TAIL_RECTS && r->serial) {
            l = r->w; t = r->h; rr = b = 0;
            for (n = r->serial + 1; n - now <= 0; n++) {
                unsigned i = (unsigned long)n % GWA_TAIL_RECTS;

                if (tl->rect[i].serial != n) {
                    l = t = 0; rr = r->w; b = r->h;
                    break;
                }
                if (tl->rect[i].l < l) l = tl->rect[i].l;
                if (tl->rect[i].t < t) t = tl->rect[i].t;
                if (tl->rect[i].r > rr) rr = tl->rect[i].r;
                if (tl->rect[i].b > b) b = tl->rect[i].b;
            }
        }
        r->serial = now;
    }
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    if (rr > (int)r->w) rr = r->w;
    if (b > (int)r->h) b = r->h;
    if (l < rr && t < b) {
        u_box_2d(l, t, rr - l, b - t, &box);
        pipe->texture_subdata(pipe, res, 0, PIPE_MAP_WRITE, &box, s + r->g.pitch * t + l * bpp, r->g.pitch, 0);
    }
    al_unlock(r);
}

/* an allocation for a surface that has none yet */
static HRESULT
al_new(URES *r, int shared, UINT source, const D3DDDI_RATIONAL *hz)
{
    D3DDDICB_ALLOCATE a;
    D3DDDI_ALLOCATIONINFO ai;
    HRESULT hr;

    memset(&r->g, 0, sizeof(r->g));
    r->g.magic = GWA_MAGIC;
    r->g.kind = r->fl.Primary ? GWA_PRIMARY : GWA_SURFACE;
    r->g.w = r->w;
    r->g.h = r->h;
    r->g.format = r->format;
    r->g.bpp = util_format_get_blocksizebits(r->pf);
    r->g.pitch = (r->w * r->g.bpp / 8 + 63) & ~63u;
    r->g.size = ((r->g.pitch * r->h + PAGE - 1) & ~(PAGE - 1)) + PAGE;
    r->g.flags = GWA_F_TAIL | (shared ? GWA_F_SHARED : 0);
    if (hz) {
        r->g.hz_num = hz->Numerator;
        r->g.hz_den = hz->Denominator;
    }
    memset(&a, 0, sizeof(a));
    memset(&ai, 0, sizeof(ai));
    ai.pPrivateDriverData = &r->g;
    ai.PrivateDriverDataSize = sizeof(r->g);
    ai.VidPnSourceId = source;
    ai.Flags.Primary = r->fl.Primary;
    a.hResource = r->rt;
    a.NumAllocations = 1;
    a.pAllocationInfo = &ai;
    hr = r->u->cb.pfnAllocateCb(r->u->rt, &a);
    if (FAILED(hr)) {
        ulog("allocate %ux%u format %u: %08lx", r->w, r->h, r->format, (unsigned long)hr);
        return hr;
    }
    r->al = ai.hAllocation;
    r->km = a.hKMResource;
    r->shared = shared;
    r->next = r->u->shared;
    r->u->shared = r;
    drawn(r, 0, 0, r->w, r->h);
    return S_OK;
}

/* before a draw: the shared pictures it reads are the newest; after it: what it drew */
static void
before(UDEV *u)
{
    int i;

    if (u->tex_shared)
        for (i = 0; i < 21; i++)
            if (u->tex[i] && u->tex[i]->shared && u->tex[i]->dl >= u->tex[i]->dr)
                al_read(u->tex[i]);
}

static void
after(UDEV *u)
{
    int i, l = u->vp.X, t = u->vp.Y, r = l + u->vp.Width, b = t + u->vp.Height;

    if (u->sc_on) {
        if (u->sc.left > l) l = u->sc.left;
        if (u->sc.top > t) t = u->sc.top;
        if (u->sc.right < r) r = u->sc.right;
        if (u->sc.bottom < b) b = u->sc.bottom;
    }
    for (i = 0; i < 4; i++)
        if (u->rts[i])
            drawn(u->rts[i], l, t, r, b);
}

/* ---- resources --------------------------------------------------------------------------------------------- */

static void
res_free(URES *r)
{
    UDEV *u = r->u;
    URES **p;
    unsigned i;

    for (i = 0; i < 21; i++)
        if (u->tex[i] == r)
            u->tex[i] = NULL;
    for (i = 0; i < 4; i++)
        if (u->rts[i] == r)
            u->rts[i] = NULL;
    for (i = 0; i < 16; i++)
        if (u->vbs[i] == r)
            u->vbs[i] = NULL;
    if (u->ibuf == r)
        u->ibuf = NULL;
    for (p = &u->shared; *p; p = &(*p)->next)
        if (*p == r) {
            *p = r->next;
            break;
        }
    if (r->surf)
        for (i = 0; i < r->count; i++)
            if (r->surf[i])
                NineUnknown_Release(NineUnknown(r->surf[i]));
    if (r->obj && r->obj != NineUnknown(r->surf ? r->surf[0] : NULL))
        NineUnknown_Release(r->obj);
    if (r->vb)
        NineUnknown_Release(NineUnknown(r->vb));
    if (r->ib)
        NineUnknown_Release(NineUnknown(r->ib));
    if (r->al && !r->opened) {
        D3DDDICB_DEALLOCATE d;

        memset(&d, 0, sizeof(d));
        if (r->km)
            d.hResource = r->rt;
        else {
            d.NumAllocations = 1;
            d.HandleList = &r->al;
        }
        u->cb.pfnDeallocateCb(u->rt, &d);
    } else if (r->al) {
        D3DDDICB_DEALLOCATE d;

        memset(&d, 0, sizeof(d));
        d.hResource = r->rt;
        u->cb.pfnDeallocateCb(u->rt, &d);
    }
    FREE(r->si);
    FREE(r->surf);
    FREE(r->map);
    FREE(r);
}

/* nine's objects for a resource in video memory */
static HRESULT
res_make(URES *r, D3DDDIMULTISAMPLE_TYPE ms, UINT msq)
{
    struct NineDevice9 *d = r->u->d;
    D3DDDI_RESOURCEFLAGS f = r->fl;
    DWORD usage = (f.RenderTarget ? D3DUSAGE_RENDERTARGET : 0) | (f.ZBuffer ? D3DUSAGE_DEPTHSTENCIL : 0) |
                  (f.Dynamic && !f.RenderTarget && !f.ZBuffer ? D3DUSAGE_DYNAMIC : 0) |
                  (f.AutogenMipmap ? D3DUSAGE_AUTOGENMIPMAP : 0);
    D3DFORMAT fmt = (D3DFORMAT)r->format;
    UINT levels = f.AutogenMipmap ? 0 : r->levels, i;
    HRESULT hr;

    if (f.VertexBuffer)
        return NineDevice9_CreateVertexBuffer(d, r->w, f.Dynamic ? D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY : 0, 0, D3DPOOL_DEFAULT,
                                              (IDirect3DVertexBuffer9 **)&r->vb, NULL);
    if (f.IndexBuffer)
        return NineDevice9_CreateIndexBuffer(d, r->w, f.Dynamic ? D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY : 0, fmt, D3DPOOL_DEFAULT,
                                             (IDirect3DIndexBuffer9 **)&r->ib, NULL);
    r->surf = CALLOC(r->count, sizeof(*r->surf));
    r->map = CALLOC(r->count, sizeof(*r->map));
    if (!r->surf || !r->map)
        return E_OUTOFMEMORY;
    if (f.Volume) {
        hr = NineDevice9_CreateVolumeTexture(d, r->w, r->h, r->d, levels, usage, fmt, D3DPOOL_DEFAULT,
                                             (IDirect3DVolumeTexture9 **)&r->obj, NULL);
        return hr;
    }
    if (f.CubeMap) {
        hr = NineDevice9_CreateCubeTexture(d, r->w, levels, usage, fmt, D3DPOOL_DEFAULT, (IDirect3DCubeTexture9 **)&r->obj, NULL);
        for (i = 0; SUCCEEDED(hr) && i < r->count; i++)
            hr = NineCubeTexture9_GetCubeMapSurface(NineCubeTexture9(r->obj), (D3DCUBEMAP_FACES)(i / r->levels), i % r->levels,
                                                    (IDirect3DSurface9 **)&r->surf[i]);
        return hr;
    }
    if (ms > 1 && f.RenderTarget) {
        hr = NineDevice9_CreateRenderTarget(d, r->w, r->h, fmt, (D3DMULTISAMPLE_TYPE)ms, msq, FALSE, (IDirect3DSurface9 **)&r->surf[0], NULL);
        r->obj = NineUnknown(r->surf[0]);
        return hr;
    }
    if (f.ZBuffer && (ms > 1 || !f.Texture)) {
        hr = NineDevice9_CreateDepthStencilSurface(d, r->w, r->h, fmt, (D3DMULTISAMPLE_TYPE)ms, msq, FALSE, (IDirect3DSurface9 **)&r->surf[0], NULL);
        r->obj = NineUnknown(r->surf[0]);
        return hr;
    }
    if (!f.Texture && r->count > 1) {
        /* a chain of back buffers: one resource, each picture on its own */
        for (i = 0, hr = S_OK; SUCCEEDED(hr) && i < r->count; i++)
            hr = NineDevice9_CreateRenderTarget(d, r->w, r->h, fmt, D3DMULTISAMPLE_NONE, 0, FALSE, (IDirect3DSurface9 **)&r->surf[i], NULL);
        r->obj = NineUnknown(r->surf[0]);
        return hr;
    }
    hr = NineDevice9_CreateTexture(d, r->w, r->h, levels ? levels : 1, usage, fmt, D3DPOOL_DEFAULT, (IDirect3DTexture9 **)&r->obj, NULL);
    if (FAILED(hr) && !usage) {
        /* a plain surface of a format that is no texture */
        hr = NineDevice9_CreateOffscreenPlainSurface(d, r->w, r->h, fmt, D3DPOOL_DEFAULT, (IDirect3DSurface9 **)&r->surf[0], NULL);
        r->obj = NineUnknown(r->surf[0]);
        return hr;
    }
    for (i = 0; SUCCEEDED(hr) && i < r->count; i++)
        hr = NineTexture9_GetSurfaceLevel(NineTexture9(r->obj), i, (IDirect3DSurface9 **)&r->surf[i]);
    return hr;
}

static HRESULT APIENTRY
u_CreateResource(HANDLE hd, D3DDDIARG_CREATERESOURCE *a)
{
    U;
    URES *r = CALLOC_STRUCT(ures);
    HRESULT hr = S_OK;
    UINT i;

    if (!r)
        return E_OUTOFMEMORY;
    r->u = u;
    r->fl = a->Flags;
    r->format = a->Format;
    r->rt = a->hResource;
    r->pf = d3d9_to_pipe_format_checked(u->ad->a ? NineAdapter9(u->ad->a)->ctx->hal : NULL, (D3DFORMAT)a->Format, PIPE_TEXTURE_2D, 0, 0,
                                        true, a->Pool == D3DDDIPOOL_SYSTEMMEM);
    r->count = a->SurfCount;
    r->levels = a->MipLevels ? a->MipLevels : a->SurfCount / (a->Flags.CubeMap ? 6 : 1);
    if (!r->levels)
        r->levels = 1;
    r->w = a->pSurfList[0].Width;
    r->h = a->pSurfList[0].Height ? a->pSurfList[0].Height : 1;
    r->d = a->pSurfList[0].Depth ? a->pSurfList[0].Depth : 1;
    r->sysmem = a->Pool == D3DDDIPOOL_SYSTEMMEM;
    r->si = MALLOC(sizeof(*r->si) * a->SurfCount);
    if (!r->si) {
        FREE(r);
        return E_OUTOFMEMORY;
    }
    memcpy(r->si, a->pSurfList, sizeof(*r->si) * a->SurfCount);
    if (!r->sysmem)
        hr = res_make(r, a->MultisampleType, a->MultisampleQuality);
    if (SUCCEEDED(hr) && !r->sysmem && (a->Flags.SharedResource || a->Flags.Primary) && r->surf) {
        for (i = 0; i < 1; i++)
            hr = al_new(r, a->Flags.SharedResource, a->VidPnSourceId, &a->RefreshRate);
    }
    if (ulog_on > 1 || FAILED(hr))
        ulog("resource %p: %ux%ux%u, %u surfaces, %u levels, format %u, pool %u, flags %08x, ms %u: %08lx", r, r->w, r->h, r->d, r->count,
             r->levels, a->Format, a->Pool, a->Flags.Value, a->MultisampleType, (unsigned long)hr);
    if (FAILED(hr)) {
        res_free(r);
        return hr;
    }
    a->hResource = r;
    return S_OK;
}

static HRESULT APIENTRY
u_OpenResource(HANDLE hd, D3DDDIARG_OPENRESOURCE *a)
{
    U;
    URES *r;
    HRESULT hr;
    const GWALLOC *g = a->NumAllocations ? a->pOpenAllocationInfo[0].pPrivateDriverData : NULL;

    if (!g || a->pOpenAllocationInfo[0].PrivateDriverDataSize < sizeof(*g) || g->magic != GWA_MAGIC)
        return E_INVALIDARG;
    r = CALLOC_STRUCT(ures);
    if (!r)
        return E_OUTOFMEMORY;
    r->u = u;
    r->g = *g;
    r->format = g->format;
    r->pf = d3d9_to_pipe_format_checked(NineAdapter9(u->ad->a)->ctx->hal, (D3DFORMAT)g->format, PIPE_TEXTURE_2D, 0, 0, true, false);
    r->rt = a->hResource;
    r->count = r->levels = 1;
    r->w = g->w;
    r->h = g->h;
    r->d = 1;
    r->fl.RenderTarget = 1;
    r->fl.Texture = 1;
    r->fl.SharedResource = 1;
    r->si = CALLOC_STRUCT(_D3DDDI_SURFACEINFO);
    r->si->Width = r->w;
    r->si->Height = r->h;
    hr = res_make(r, 0, 0);
    ulog("opened %p: %ux%u format %u: %08lx", r, r->w, r->h, r->format, (unsigned long)hr);
    if (FAILED(hr)) {
        res_free(r);
        return hr;
    }
    r->al = a->pOpenAllocationInfo[0].hAllocation;
    r->km = a->hKMResource;
    r->shared = r->opened = 1;
    r->next = u->shared;
    u->shared = r;
    a->hResource = r;
    return S_OK;
}

static HRESULT APIENTRY
u_DestroyResource(HANDLE hd, HANDLE hr)
{
    res_free(hr);
    return S_OK;
}

/* bytes of a row of blocks, and rows, of a rectangle */
static void
rect_blocks(enum pipe_format f, const RECT *r, UINT *x, UINT *y, UINT *bytes, UINT *rows)
{
    UINT bw = util_format_get_blockwidth(f), bh = util_format_get_blockheight(f), bs = util_format_get_blocksize(f);

    *x = r->left / bw * bs;
    *y = r->top / bh;
    *bytes = (r->right - r->left + bw - 1) / bw * bs;
    *rows = (r->bottom - r->top + bh - 1) / bh;
}

static struct pipe_resource *
sub_of(URES *r, UINT i, UINT *level, UINT *layer)
{
    *level = *layer = 0;
    if (r->fl.Volume) {
        *level = i;
        return NineBaseTexture9(r->obj)->base.resource;
    }
    if (i >= r->count || !r->surf || !r->surf[i])
        return NULL;
    *level = r->surf[i]->level;
    *layer = r->surf[i]->layer;
    return NineSurface9_GetResource(r->surf[i]);
}

static HRESULT APIENTRY
u_Lock(HANDLE hd, D3DDDIARG_LOCK *a)
{
    U;
    URES *r = a->hResource;
    struct pipe_context *pipe = u->pipe;
    unsigned usage = (a->Flags.WriteOnly ? 0 : PIPE_MAP_READ) | (a->Flags.ReadOnly ? 0 : PIPE_MAP_WRITE);
    UINT level, layer;
    struct pipe_resource *res;
    struct pipe_box box;
    void *p;

    if (r->sysmem) {
        const D3DDDI_SURFACEINFO *s = &r->si[a->SubResourceIndex];
        RECT z = { 0, 0, 1, 1 };
        UINT x = 0, y = 0, n, m;

        a->pSurfData = (void *)s->pSysMem;
        a->Pitch = s->SysMemPitch;
        a->SlicePitch = s->SysMemSlicePitch;
        if (a->Flags.AreaValid) {
            z = a->Area;
            rect_blocks(r->pf, &z, &x, &y, &n, &m);
        } else if (a->Flags.RangeValid)
            x = a->Range.Offset;
        a->pSurfData = (UCHAR *)a->pSurfData + y * s->SysMemPitch + x;
        return S_OK;
    }
    if (a->Flags.NotifyOnly)
        return S_OK;
    if (a->Flags.NoOverwrite)
        usage |= PIPE_MAP_UNSYNCHRONIZED;
    if (r->vb || r->ib) {
        struct pipe_transfer *tr;
        unsigned off;

        res = NineBuffer9_GetResource(r->vb ? &r->vb->base : &r->ib->base, &off);
        u_box_1d(off + (a->Flags.RangeValid ? a->Range.Offset : 0), a->Flags.RangeValid ? a->Range.Size : r->w, &box);
        if (!box.width)
            box.width = r->w;
        if (a->Flags.Discard)
            usage = PIPE_MAP_WRITE | PIPE_MAP_DISCARD_WHOLE_RESOURCE;
        p = pipe->buffer_map(pipe, res, 0, usage, &box, &tr);
        if (!p)
            return E_OUTOFMEMORY;
        if (!r->map)
            r->map = CALLOC(1, sizeof(*r->map));
        r->map[0] = tr;
        a->pSurfData = p;
        a->Pitch = a->SlicePitch = 0;
        return S_OK;
    }
    res = sub_of(r, a->SubResourceIndex, &level, &layer);
    if (!res)
        return E_INVALIDARG;
    if (r->shared && r->dl >= r->dr)
        al_read(r);
    if (a->Flags.BoxValid)
        u_box_3d(a->Box.Left, a->Box.Top, a->Box.Front, a->Box.Right - a->Box.Left, a->Box.Bottom - a->Box.Top, a->Box.Back - a->Box.Front, &box);
    else if (a->Flags.AreaValid)
        u_box_2d_zslice(a->Area.left, a->Area.top, layer, a->Area.right - a->Area.left, a->Area.bottom - a->Area.top, &box);
    else {
        box.x = box.y = 0;
        box.z = layer;
        box.width = u_minify(res->width0, level);
        box.height = u_minify(res->height0, level);
        box.depth = r->fl.Volume ? u_minify(res->depth0, level) : 1;
    }
    if (a->Flags.Discard && !a->Flags.AreaValid && !a->Flags.BoxValid)
        usage = PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE;
    if (r->map[a->SubResourceIndex])
        pipe->texture_unmap(pipe, r->map[a->SubResourceIndex]);
    r->map[a->SubResourceIndex] = NULL;
    p = pipe->texture_map(pipe, res, level, usage, &box, &r->map[a->SubResourceIndex]);
    if (!p) {
        ulog("lock of %p %u failed", r, a->SubResourceIndex);
        return E_OUTOFMEMORY;
    }
    a->pSurfData = p;
    a->Pitch = r->map[a->SubResourceIndex]->stride;
    a->SlicePitch = (UINT)r->map[a->SubResourceIndex]->layer_stride;
    if (!a->Flags.ReadOnly && !a->SubResourceIndex)
        drawn(r, box.x, box.y, box.x + box.width, box.y + box.height);
    return S_OK;
}

static HRESULT APIENTRY
u_Unlock(HANDLE hd, CONST D3DDDIARG_UNLOCK *a)
{
    U;
    URES *r = a->hResource;
    UINT i = r->vb || r->ib ? 0 : a->SubResourceIndex;

    if (r->sysmem || !r->map || !r->map[i])
        return S_OK;
    if (r->vb || r->ib)
        u->pipe->buffer_unmap(u->pipe, r->map[i]);
    else
        u->pipe->texture_unmap(u->pipe, r->map[i]);
    r->map[i] = NULL;
    return S_OK;
}

/* ---- copies ---------------------------------------------------------------------------------------------------- */

static HRESULT
copy_sys_to_vid(UDEV *u, URES *s, UINT si, const RECT *sr, URES *d, UINT di, int dx, int dy)
{
    UINT level, layer, x, y, bytes, rows;
    struct pipe_resource *res = sub_of(d, di, &level, &layer);
    struct pipe_box box;

    if (!res || !s->si[si].pSysMem)
        return E_INVALIDARG;
    rect_blocks(d->pf, sr, &x, &y, &bytes, &rows);
    u_box_2d_zslice(dx, dy, layer, sr->right - sr->left, sr->bottom - sr->top, &box);
    if (box.width <= 0 || box.height <= 0)
        return S_OK;
    u->pipe->texture_subdata(u->pipe, res, level, PIPE_MAP_WRITE, &box, (const UCHAR *)s->si[si].pSysMem + y * s->si[si].SysMemPitch + x,
                             s->si[si].SysMemPitch, s->si[si].SysMemSlicePitch);
    if (!di)
        drawn(d, dx, dy, dx + box.width, dy + box.height);
    return S_OK;
}

static HRESULT
copy_vid_to_sys(UDEV *u, URES *s, UINT si, const RECT *sr, URES *d, UINT di, int dx, int dy)
{
    UINT level, layer, x, y, bytes, rows, i;
    struct pipe_resource *res = sub_of(s, si, &level, &layer);
    struct pipe_transfer *tr;
    struct pipe_box box;
    RECT dr = { dx, dy, dx + sr->right - sr->left, dy + sr->bottom - sr->top };
    UCHAR *p, *q = (UCHAR *)d->si[di].pSysMem;

    if (!res || !q)
        return E_INVALIDARG;
    if (s->shared && s->dl >= s->dr)
        al_read(s);
    rect_blocks(d->pf, &dr, &x, &y, &bytes, &rows);
    u_box_2d_zslice(sr->left, sr->top, layer, sr->right - sr->left, sr->bottom - sr->top, &box);
    p = u->pipe->texture_map(u->pipe, res, level, PIPE_MAP_READ, &box, &tr);
    if (!p)
        return E_OUTOFMEMORY;
    for (i = 0; i < rows; i++)
        memcpy(q + (y + i) * d->si[di].SysMemPitch + x, p + i * tr->stride, bytes);
    u->pipe->texture_unmap(u->pipe, tr);
    return S_OK;
}

static HRESULT APIENTRY
u_Blt(HANDLE hd, CONST D3DDDIARG_BLT *a)
{
    U;
    URES *s = a->hSrcResource, *d = a->hDstResource;
    struct pipe_blit_info b;
    UINT sl, sz, dl, dz;
    HRESULT hr = S_OK;
    int same = a->SrcRect.right - a->SrcRect.left == a->DstRect.right - a->DstRect.left &&
               a->SrcRect.bottom - a->SrcRect.top == a->DstRect.bottom - a->DstRect.top;

    if (ulog_on > 2)
        ulog("blt %p.%u (%ld,%ld %ld,%ld) to %p.%u (%ld,%ld %ld,%ld) flags %x", s, a->SrcSubResourceIndex, a->SrcRect.left, a->SrcRect.top,
             a->SrcRect.right, a->SrcRect.bottom, d, a->DstSubResourceIndex, a->DstRect.left, a->DstRect.top, a->DstRect.right,
             a->DstRect.bottom, a->Flags.Value);
    if (s->sysmem && d->sysmem) {
        UINT x, y, n, rows, dx, dy, i;

        rect_blocks(s->pf, &a->SrcRect, &x, &y, &n, &rows);
        rect_blocks(d->pf, &a->DstRect, &dx, &dy, &i, &i);
        for (i = 0; i < rows; i++)
            memcpy((UCHAR *)d->si[a->DstSubResourceIndex].pSysMem + (dy + i) * d->si[a->DstSubResourceIndex].SysMemPitch + dx,
                   (UCHAR *)s->si[a->SrcSubResourceIndex].pSysMem + (y + i) * s->si[a->SrcSubResourceIndex].SysMemPitch + x, n);
        return S_OK;
    }
    if (s->sysmem) {
        if (!same)
            ulog("blt from system memory stretches");
        hr = copy_sys_to_vid(u, s, a->SrcSubResourceIndex, &a->SrcRect, d, a->DstSubResourceIndex, a->DstRect.left, a->DstRect.top);
    } else if (d->sysmem)
        hr = copy_vid_to_sys(u, s, a->SrcSubResourceIndex, &a->SrcRect, d, a->DstSubResourceIndex, a->DstRect.left, a->DstRect.top);
    else {
        if (s->shared && s->dl >= s->dr)
            al_read(s);
        memset(&b, 0, sizeof(b));
        b.src.resource = sub_of(s, a->SrcSubResourceIndex, &sl, &sz);
        b.dst.resource = sub_of(d, a->DstSubResourceIndex, &dl, &dz);
        if (!b.src.resource || !b.dst.resource)
            return E_INVALIDARG;
        b.src.level = sl;
        b.dst.level = dl;
        u_box_2d_zslice(a->SrcRect.left, a->SrcRect.top, sz, a->SrcRect.right - a->SrcRect.left, a->SrcRect.bottom - a->SrcRect.top, &b.src.box);
        u_box_2d_zslice(a->DstRect.left, a->DstRect.top, dz, a->DstRect.right - a->DstRect.left, a->DstRect.bottom - a->DstRect.top, &b.dst.box);
        if (a->Flags.MirrorLeftRight) {
            b.src.box.x += b.src.box.width;
            b.src.box.width = -b.src.box.width;
        }
        if (a->Flags.MirrorUpDown) {
            b.src.box.y += b.src.box.height;
            b.src.box.height = -b.src.box.height;
        }
        b.src.format = b.src.resource->format;
        b.dst.format = a->Flags.LinearToSrgb ? util_format_srgb(b.dst.resource->format) : b.dst.resource->format;
        b.mask = util_format_is_depth_or_stencil(b.dst.format) ? PIPE_MASK_ZS : PIPE_MASK_RGBA;
        b.filter = a->Flags.Linear && !same ? PIPE_TEX_FILTER_LINEAR : PIPE_TEX_FILTER_NEAREST;
        u->pipe->blit(u->pipe, &b);
        if (!a->DstSubResourceIndex)
            drawn(d, a->DstRect.left, a->DstRect.top, a->DstRect.right, a->DstRect.bottom);
    }
    if (a->Flags.EndPresentToDwm)
        al_write(d);
    BAD(hr, "blt");
    return hr;
}

static HRESULT APIENTRY
u_TexBlt(HANDLE hd, CONST D3DDDIARG_TEXBLT *a)
{
    U;
    URES *s = a->hSrcResource, *d = a->hDstResource;
    UINT skip = 0, l, face = a->CubeMapFace;
    HRESULT hr = S_OK;

    /* the source's levels that the destination does not have */
    while (skip + 1 < s->levels && (s->w >> skip) > d->w)
        skip++;
    while (skip + 1 < s->levels && (s->h >> skip) > d->h)
        skip++;
    for (l = 0; l < d->levels && l + skip < s->levels && SUCCEEDED(hr); l++) {
        UINT si = (s->fl.CubeMap ? face * s->levels : 0) + l + skip, di = (d->fl.CubeMap ? face * d->levels : 0) + l;
        UINT bw = util_format_get_blockwidth(d->pf), bh = util_format_get_blockheight(d->pf);
        int lw = u_minify(d->w, l), lh = u_minify(d->h, l);
        RECT r = { a->SrcRect.left >> (l + skip), a->SrcRect.top >> (l + skip), 0, 0 };
        int dx = a->DstPoint.x >> l, dy = a->DstPoint.y >> l, sh = l + skip;

        r.right = (a->SrcRect.right + (1 << sh) - 1) >> sh;
        r.bottom = (a->SrcRect.bottom + (1 << sh) - 1) >> sh;
        r.left = r.left / bw * bw;
        r.top = r.top / bh * bh;
        dx = dx / bw * bw;
        dy = dy / bh * bh;
        if (r.right <= r.left) r.right = r.left + 1;
        if (r.bottom <= r.top) r.bottom = r.top + 1;
        if (dx + r.right - r.left > lw) r.right = r.left + lw - dx;
        if (dy + r.bottom - r.top > lh) r.bottom = r.top + lh - dy;
        if (r.right <= r.left || r.bottom <= r.top)
            continue;
        if (d->fl.AutogenMipmap && l)
            break;
        if (s->sysmem)
            hr = copy_sys_to_vid(u, s, si, &r, d, di, dx, dy);
        else {
            D3DDDIARG_BLT b;

            memset(&b, 0, sizeof(b));
            b.hSrcResource = s;
            b.SrcSubResourceIndex = si;
            b.SrcRect = r;
            b.hDstResource = d;
            b.DstSubResourceIndex = di;
            SetRect(&b.DstRect, dx, dy, dx + r.right - r.left, dy + r.bottom - r.top);
            hr = u_Blt(hd, &b);
        }
    }
    if (d->fl.AutogenMipmap && d->obj)
        NineBaseTexture9_GenerateMipSubLevels(NineBaseTexture9(d->obj));
    BAD(hr, "texblt");
    return hr;
}

static HRESULT APIENTRY
u_VolBlt(HANDLE hd, CONST D3DDDIARG_VOLUMEBLT *a)
{
    U;
    URES *s = a->hSrcResource, *d = a->hDstResource;
    UINT l;

    for (l = 0; l < d->levels && l < s->levels; l++) {
        const D3DDDI_SURFACEINFO *i = &s->si[l];
        struct pipe_box box;
        UINT level, layer, bs = util_format_get_blocksize(d->pf);
        struct pipe_resource *res = sub_of(d, l, &level, &layer);
        int w = u_minify(d->w, l), h = u_minify(d->h, l), dd = u_minify(d->d, l);

        if (!s->sysmem || !i->pSysMem)
            return E_NOTIMPL;
        u_box_3d(a->DstX >> l, a->DstY >> l, a->DstZ >> l, MAX2(1, (a->SrcBox.Right - a->SrcBox.Left) >> l),
                 MAX2(1, (a->SrcBox.Bottom - a->SrcBox.Top) >> l), MAX2(1, (a->SrcBox.Back - a->SrcBox.Front) >> l), &box);
        if (box.x + box.width > w) box.width = w - box.x;
        if (box.y + box.height > h) box.height = h - box.y;
        if (box.z + box.depth > dd) box.depth = dd - box.z;
        u->pipe->texture_subdata(u->pipe, res, level, PIPE_MAP_WRITE, &box,
                                 (const UCHAR *)i->pSysMem + (a->SrcBox.Front >> l) * i->SysMemSlicePitch +
                                     (a->SrcBox.Top >> l) / util_format_get_blockheight(d->pf) * i->SysMemPitch +
                                     (a->SrcBox.Left >> l) / util_format_get_blockwidth(d->pf) * bs,
                                 i->SysMemPitch, i->SysMemSlicePitch);
    }
    return S_OK;
}

static HRESULT APIENTRY
u_BufBlt(HANDLE hd, CONST D3DDDIARG_BUFFERBLT *a)
{
    U;
    URES *s = a->hSrcResource, *d = a->hDstResource;
    struct pipe_resource *res;
    unsigned off;

    if (!s->sysmem || !(d->vb || d->ib))
        return E_NOTIMPL;
    res = NineBuffer9_GetResource(d->vb ? &d->vb->base : &d->ib->base, &off);
    u->pipe->buffer_subdata(u->pipe, res, PIPE_MAP_WRITE, off + a->Offset, a->SrcRange.Size, (const UCHAR *)s->si[0].pSysMem + a->SrcRange.Offset);
    return S_OK;
}

static HRESULT APIENTRY
u_ColorFill(HANDLE hd, CONST D3DDDIARG_COLORFILL *a)
{
    U;
    URES *r = a->hResource;
    HRESULT hr = E_NOTIMPL;

    if (!r->sysmem && r->surf && r->surf[a->SubResourceIndex])
        hr = NineDevice9_ColorFill(u->d, (IDirect3DSurface9 *)r->surf[a->SubResourceIndex], &a->DstRect, a->Color);
    else if (r->sysmem && util_format_get_blocksize(r->pf) == 4) {
        LONG x, y;

        for (y = a->DstRect.top; y < a->DstRect.bottom; y++)
            for (x = a->DstRect.left; x < a->DstRect.right; x++)
                ((DWORD *)((UCHAR *)r->si[a->SubResourceIndex].pSysMem + y * r->si[a->SubResourceIndex].SysMemPitch))[x] = a->Color;
        hr = S_OK;
    }
    if (!a->SubResourceIndex)
        drawn(r, a->DstRect.left, a->DstRect.top, a->DstRect.right, a->DstRect.bottom);
    BAD(hr, "colorfill");
    return hr;
}

static HRESULT APIENTRY u_DepthFill(HANDLE hd, CONST D3DDDIARG_DEPTHFILL *a)
{
    U;
    URES *r = a->hResource;
    double max = util_format_get_component_bits(r->pf, UTIL_FORMAT_COLORSPACE_ZS, 0) == 16 ? 65535.0 : 16777215.0;

    if (r->sysmem || !r->surf || !r->surf[0])
        return E_NOTIMPL;
    u->pipe->clear_depth_stencil(u->pipe, NineSurface9_GetSurface(r->surf[0], 0), PIPE_CLEAR_DEPTH, a->Depth / max, 0, a->DstRect.left,
                                 a->DstRect.top, a->DstRect.right - a->DstRect.left, a->DstRect.bottom - a->DstRect.top, false);
    return S_OK;
}

static HRESULT APIENTRY u_GenerateMipSubLevels(HANDLE hd, CONST D3DDDIARG_GENERATEMIPSUBLEVELS *a)
{
    URES *r = a->hResource;

    if (r->obj && r->fl.Texture)
        NineBaseTexture9_GenerateMipSubLevels(NineBaseTexture9(r->obj));
    return S_OK;
}

/* ---- state ----------------------------------------------------------------------------------------------------- */

static HRESULT APIENTRY u_SetRenderState(HANDLE hd, CONST D3DDDIARG_RENDERSTATE *a)
{
    U;
    UINT s = a->State;

    if (s == D3DRS_SCISSORTESTENABLE)
        u->sc_on = a->Value != 0;
    if (s < D3DRS_ZENABLE || s > D3DRS_BLENDOPALPHA || s == 62 /* SCENECAPTURE */)
        return S_OK;
    NineDevice9_SetRenderState(u->d, (D3DRENDERSTATETYPE)s, a->Value);
    return S_OK;
}

static HRESULT APIENTRY u_UpdateWInfo(HANDLE hd, CONST D3DDDIARG_WINFO *a) { return S_OK; }

static HRESULT APIENTRY u_ValidateDevice(HANDLE hd, D3DDDIARG_VALIDATETEXTURESTAGESTATE *a)
{
    U;
    DWORD n = 1;
    HRESULT hr = NineDevice9_ValidateDevice(u->d, &n);

    a->NumPasses = n;
    return hr;
}

static HRESULT APIENTRY u_SetTextureStageState(HANDLE hd, CONST D3DDDIARG_TEXTURESTAGESTATE *a)
{
    U;
    DWORD stage = a->Stage < 16 ? a->Stage : D3DDMAPSAMPLER + a->Stage - 16;
    int sam = 0;

    switch (a->State) {
    case D3DDDITSS_ADDRESSU: sam = D3DSAMP_ADDRESSU; break;
    case D3DDDITSS_ADDRESSV: sam = D3DSAMP_ADDRESSV; break;
    case D3DDDITSS_ADDRESSW: sam = D3DSAMP_ADDRESSW; break;
    case D3DDDITSS_BORDERCOLOR: sam = D3DSAMP_BORDERCOLOR; break;
    case D3DDDITSS_MAGFILTER: sam = D3DSAMP_MAGFILTER; break;
    case D3DDDITSS_MINFILTER: sam = D3DSAMP_MINFILTER; break;
    case D3DDDITSS_MIPFILTER: sam = D3DSAMP_MIPFILTER; break;
    case D3DDDITSS_MIPMAPLODBIAS: sam = D3DSAMP_MIPMAPLODBIAS; break;
    case D3DDDITSS_MAXMIPLEVEL: sam = D3DSAMP_MAXMIPLEVEL; break;
    case D3DDDITSS_MAXANISOTROPY: sam = D3DSAMP_MAXANISOTROPY; break;
    case D3DDDITSS_SRGBTEXTURE: sam = D3DSAMP_SRGBTEXTURE; break;
    case D3DDDITSS_ELEMENTINDEX: sam = D3DSAMP_ELEMENTINDEX; break;
    case D3DDDITSS_DMAPOFFSET: sam = D3DSAMP_DMAPOFFSET; break;
    case D3DDDITSS_TEXTUREMAP: case D3DDDITSS_DISABLETEXTURECOLORKEY: case D3DDDITSS_TEXTURECOLORKEYVAL:
        return S_OK;
    default:
        if (a->Stage < 8)
            NineDevice9_SetTextureStageState(u->d, a->Stage, (D3DTEXTURESTAGESTATETYPE)a->State, a->Value);
        return S_OK;
    }
    NineDevice9_SetSamplerState(u->d, stage, (D3DSAMPLERSTATETYPE)sam, a->Value);
    return S_OK;
}

static HRESULT APIENTRY u_SetTexture(HANDLE hd, UINT stage, HANDLE ht)
{
    U;
    URES *r = ht;
    int i;

    if (stage >= 21)
        return S_OK;
    u->tex[stage] = r;
    u->tex_shared = 0;
    for (i = 0; i < 21; i++)
        if (u->tex[i] && u->tex[i]->shared)
            u->tex_shared = 1;
    if (r && !(r->fl.Texture || r->fl.CubeMap || r->fl.Volume))
        r = NULL;
    NineDevice9_SetTexture(u->d, stage < 16 ? stage : D3DDMAPSAMPLER + stage - 16, r ? (IDirect3DBaseTexture9 *)r->obj : NULL);
    return S_OK;
}

static HRESULT APIENTRY u_SetPixelShader(HANDLE hd, HANDLE h) { U; NineDevice9_SetPixelShader(u->d, h); return S_OK; }
static HRESULT APIENTRY u_SetVertexShaderFunc(HANDLE hd, HANDLE h) { U; NineDevice9_SetVertexShader(u->d, h); return S_OK; }
static HRESULT APIENTRY u_SetVertexShaderDecl(HANDLE hd, HANDLE h) { U; NineDevice9_SetVertexDeclaration(u->d, h); return S_OK; }

static HRESULT APIENTRY u_SetPixelShaderConst(HANDLE hd, CONST D3DDDIARG_SETPIXELSHADERCONST *a, CONST FLOAT *v)
{ U; NineDevice9_SetPixelShaderConstantF(u->d, a->Register, v, a->Count); return S_OK; }
static HRESULT APIENTRY u_SetPixelShaderConstI(HANDLE hd, CONST D3DDDIARG_SETPIXELSHADERCONSTI *a, CONST INT *v)
{ U; NineDevice9_SetPixelShaderConstantI(u->d, a->Register, v, a->Count); return S_OK; }
static HRESULT APIENTRY u_SetPixelShaderConstB(HANDLE hd, CONST D3DDDIARG_SETPIXELSHADERCONSTB *a, CONST BOOL *v)
{ U; NineDevice9_SetPixelShaderConstantB(u->d, a->Register, v, a->Count); return S_OK; }
static HRESULT APIENTRY u_SetVertexShaderConst(HANDLE hd, CONST D3DDDIARG_SETVERTEXSHADERCONST *a, CONST VOID *v)
{ U; NineDevice9_SetVertexShaderConstantF(u->d, a->Register, v, a->Count); return S_OK; }
static HRESULT APIENTRY u_SetVertexShaderConstI(HANDLE hd, CONST D3DDDIARG_SETVERTEXSHADERCONSTI *a, CONST INT *v)
{ U; NineDevice9_SetVertexShaderConstantI(u->d, a->Register, v, a->Count); return S_OK; }
static HRESULT APIENTRY u_SetVertexShaderConstB(HANDLE hd, CONST D3DDDIARG_SETVERTEXSHADERCONSTB *a, CONST BOOL *v)
{ U; NineDevice9_SetVertexShaderConstantB(u->d, a->Register, v, a->Count); return S_OK; }

static HRESULT APIENTRY u_CreatePixelShader(HANDLE hd, D3DDDIARG_CREATEPIXELSHADER *a, CONST UINT *code)
{
    U;
    IDirect3DPixelShader9 *s = NULL;
    HRESULT hr = NineDevice9_CreatePixelShader(u->d, (const DWORD *)code, &s);

    BAD(hr, "pixel shader");
    a->ShaderHandle = s;
    return hr;
}

static HRESULT APIENTRY u_CreateVertexShaderFunc(HANDLE hd, D3DDDIARG_CREATEVERTEXSHADERFUNC *a, CONST UINT *code)
{
    U;
    IDirect3DVertexShader9 *s = NULL;
    HRESULT hr = NineDevice9_CreateVertexShader(u->d, (const DWORD *)code, &s);

    BAD(hr, "vertex shader");
    a->ShaderHandle = s;
    return hr;
}

static HRESULT APIENTRY u_CreateVertexShaderDecl(HANDLE hd, D3DDDIARG_CREATEVERTEXSHADERDECL *a, CONST D3DDDIVERTEXELEMENT *e)
{
    U;
    IDirect3DVertexDeclaration9 *s = NULL;
    D3DVERTEXELEMENT9 v[MAXD3DDECLLENGTH + 1];
    static const D3DVERTEXELEMENT9 end = D3DDECL_END();
    UINT i, n = 0;
    HRESULT hr;

    for (i = 0; i < a->NumVertexElements && n < MAXD3DDECLLENGTH; i++) {
        if (e[i].Stream == 0xFF)
            break;
        v[n].Stream = e[i].Stream;
        v[n].Offset = e[i].Offset;
        v[n].Type = e[i].Type;
        v[n].Method = e[i].Method;
        v[n].Usage = e[i].Usage;
        v[n].UsageIndex = e[i].UsageIndex;
        n++;
    }
    v[n] = end;
    hr = NineDevice9_CreateVertexDeclaration(u->d, v, &s);
    BAD(hr, "vertex declaration");
    a->ShaderHandle = s;
    return hr;
}

static HRESULT APIENTRY u_DeleteObject(HANDLE hd, HANDLE h)
{
    if (h)
        NineUnknown_Release(NineUnknown(h));
    return S_OK;
}

static HRESULT APIENTRY u_SetStreamSourceUm(HANDLE hd, CONST D3DDDIARG_SETSTREAMSOURCEUM *a, CONST VOID *p)
{
    U;

    if (!a->Stream) {
        u->um = p;
        u->um_stride = a->Stride;
    }
    return S_OK;
}

/* vertices or indices in system memory: into a buffer of nine's */
static void
sys_buffer(UDEV *u, URES *r, int index, UINT size)
{
    struct pipe_resource *res;
    unsigned off;

    if (!index && !r->vb)
        NineDevice9_CreateVertexBuffer(u->d, r->w, D3DUSAGE_DYNAMIC, 0, D3DPOOL_DEFAULT, (IDirect3DVertexBuffer9 **)&r->vb, NULL);
    if (index && !r->ib)
        NineDevice9_CreateIndexBuffer(u->d, r->w, D3DUSAGE_DYNAMIC, size == 4 ? D3DFMT_INDEX32 : D3DFMT_INDEX16, D3DPOOL_DEFAULT,
                                      (IDirect3DIndexBuffer9 **)&r->ib, NULL);
    if (!(index ? (void *)r->ib : (void *)r->vb) || !r->si[0].pSysMem)
        return;
    res = NineBuffer9_GetResource(index ? &r->ib->base : &r->vb->base, &off);
    u->pipe->buffer_subdata(u->pipe, res, PIPE_MAP_WRITE | PIPE_MAP_DISCARD_WHOLE_RESOURCE, off, r->w, r->si[0].pSysMem);
}

static HRESULT APIENTRY u_SetStreamSource(HANDLE hd, CONST D3DDDIARG_SETSTREAMSOURCE *a)
{
    U;
    URES *r = a->hVertexBuffer;

    if (a->Stream >= 16)
        return S_OK;
    if (!a->Stream)
        u->um = NULL;
    u->vbs[a->Stream] = r;
    if (!a->Stream)
        u->vb_stride = a->Stride;
    if (r && r->sysmem)
        sys_buffer(u, r, 0, 0);
    NineDevice9_SetStreamSource(u->d, a->Stream, r ? (IDirect3DVertexBuffer9 *)r->vb : NULL, a->Offset, a->Stride);
    return S_OK;
}

static HRESULT APIENTRY u_SetStreamSourceFreq(HANDLE hd, CONST D3DDDIARG_SETSTREAMSOURCEFREQ *a)
{ U; NineDevice9_SetStreamSourceFreq(u->d, a->Stream, a->Divider); return S_OK; }

static HRESULT APIENTRY u_SetIndices(HANDLE hd, CONST D3DDDIARG_SETINDICES *a)
{
    U;
    URES *r = a->hIndexBuffer;

    u->ium = NULL;
    u->ibuf = r;
    if (r && r->sysmem)
        sys_buffer(u, r, 1, a->Stride);
    NineDevice9_SetIndices(u->d, r ? (IDirect3DIndexBuffer9 *)r->ib : NULL);
    return S_OK;
}

static HRESULT APIENTRY u_SetIndicesUm(HANDLE hd, UINT size, CONST VOID *p)
{
    U;

    u->ium = p;
    u->ium_size = size;
    return S_OK;
}

static UINT
verts(D3DPRIMITIVETYPE t, UINT n)
{
    switch (t) {
    case D3DPT_POINTLIST: return n;
    case D3DPT_LINELIST: return n * 2;
    case D3DPT_LINESTRIP: return n + 1;
    case D3DPT_TRIANGLELIST: return n * 3;
    default: return n + 2;
    }
}

static HRESULT APIENTRY u_DrawPrimitive(HANDLE hd, CONST D3DDDIARG_DRAWPRIMITIVE *a, CONST UINT *flags)
{
    U;
    HRESULT hr;

    before(u);
    if (u->um)
        hr = NineDevice9_DrawPrimitiveUP(u->d, a->PrimitiveType, a->PrimitiveCount, (const UCHAR *)u->um + a->VStart * u->um_stride, u->um_stride);
    else
        hr = NineDevice9_DrawPrimitive(u->d, a->PrimitiveType, a->VStart, a->PrimitiveCount);
    after(u);
    BAD(hr, "draw");
    return S_OK;
}

static HRESULT APIENTRY u_DrawIndexedPrimitive(HANDLE hd, CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE *a)
{
    U;
    HRESULT hr;

    before(u);
    if (u->um && u->ium)
        hr = NineDevice9_DrawIndexedPrimitiveUP(u->d, a->PrimitiveType, a->MinIndex, a->NumVertices, a->PrimitiveCount,
                                                (const UCHAR *)u->ium + a->StartIndex * u->ium_size, u->ium_size == 4 ? D3DFMT_INDEX32 : D3DFMT_INDEX16,
                                                (const UCHAR *)u->um + (INT)(a->BaseVertexIndex * (INT)u->um_stride), u->um_stride);
    else
        hr = NineDevice9_DrawIndexedPrimitive(u->d, a->PrimitiveType, a->BaseVertexIndex, a->MinIndex, a->NumVertices, a->StartIndex, a->PrimitiveCount);
    after(u);
    BAD(hr, "indexed draw");
    return S_OK;
}

/* transformed vertices, by byte offsets */
static HRESULT APIENTRY u_DrawPrimitive2(HANDLE hd, CONST D3DDDIARG_DRAWPRIMITIVE2 *a)
{
    U;
    HRESULT hr;

    before(u);
    if (u->um)
        hr = NineDevice9_DrawPrimitiveUP(u->d, a->PrimitiveType, a->PrimitiveCount, (const UCHAR *)u->um + a->FirstVertexOffset, u->um_stride);
    else
        hr = NineDevice9_DrawPrimitive(u->d, a->PrimitiveType, u->vb_stride ? a->FirstVertexOffset / u->vb_stride : 0,
                                       a->PrimitiveCount);
    after(u);
    BAD(hr, "draw 2");
    return S_OK;
}

static HRESULT APIENTRY u_DrawIndexedPrimitive2(HANDLE hd, CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE2 *a, UINT isize, CONST VOID *ind, CONST UINT *flags)
{
    U;
    HRESULT hr;
    const UCHAR *v = u->um;
    UINT stride = u->um_stride;

    before(u);
    if (!ind)
        ind = u->ium, isize = u->ium_size;
    if (!v && u->vbs[0] && u->vbs[0]->sysmem) {
        v = u->vbs[0]->si[0].pSysMem;
        stride = u->vb_stride;
    }
    if (v && ind)
        hr = NineDevice9_DrawIndexedPrimitiveUP(u->d, a->PrimitiveType, a->MinIndex, a->NumVertices, a->PrimitiveCount,
                                                (const UCHAR *)ind + a->StartIndexOffset, isize == 4 ? D3DFMT_INDEX32 : D3DFMT_INDEX16,
                                                v + a->BaseVertexOffset, stride);
    else
        hr = E_NOTIMPL;
    after(u);
    BAD(hr, "indexed draw 2");
    return S_OK;
}

static HRESULT APIENTRY u_NotImpl(HANDLE hd, CONST VOID *a) { ulog("a call that is not there"); return E_NOTIMPL; }
static HRESULT APIENTRY u_DrawPatch(HANDLE hd, CONST VOID *a, CONST VOID *b, CONST FLOAT *c) { return E_NOTIMPL; }

static HRESULT APIENTRY u_StateSet(HANDLE hd, D3DDDIARG_STATESET *a)
{
    U;
    IDirect3DStateBlock9 *b = NULL;
    HRESULT hr = S_OK;

    switch (a->Operation) {
    case 0: hr = NineDevice9_BeginStateBlock(u->d); break;
    case 1: hr = NineDevice9_EndStateBlock(u->d, &b); a->hStateSet = b; break;
    case 2: if (a->hStateSet) NineUnknown_Release(NineUnknown(a->hStateSet)); break;
    case 3: hr = NineStateBlock9_Apply(NineStateBlock9(a->hStateSet)); break;
    case 4: hr = NineStateBlock9_Capture(NineStateBlock9(a->hStateSet)); break;
    case 5: hr = NineDevice9_CreateStateBlock(u->d, a->StateBlockType, &b); a->hStateSet = b; break;
    default: hr = E_INVALIDARG;
    }
    return hr;
}

static HRESULT APIENTRY u_SetPriority(HANDLE hd, CONST D3DDDIARG_SETPRIORITY *a) { return S_OK; }

static HRESULT APIENTRY u_Clear(HANDLE hd, CONST D3DDDIARG_CLEAR *a, UINT n, CONST RECT *r)
{
    U;
    HRESULT hr;
    UINT i, j;

    before(u);
    hr = NineDevice9_Clear(u->d, n, (const D3DRECT *)r, a->Flags & 7, a->FillColor, a->FillDepth, a->FillStencil);
    if (a->Flags & D3DCLEAR_TARGET) {
        if (!n)
            after(u);
        for (j = 0; j < n; j++)
            for (i = 0; i < 4; i++)
                if (u->rts[i])
                    drawn(u->rts[i], r[j].left, r[j].top, r[j].right, r[j].bottom);
    }
    BAD(hr, "clear");
    return S_OK;
}

static HRESULT APIENTRY u_UpdatePalette(HANDLE hd, CONST D3DDDIARG_UPDATEPALETTE *a, CONST PALETTEENTRY *p)
{
    U;
    PALETTEENTRY e[256];

    if (a->StartIndex + a->NumEntries > 256)
        return E_INVALIDARG;
    memset(e, 0, sizeof(e));
    NineDevice9_GetPaletteEntries(u->d, a->PaletteHandle, e);
    memcpy(e + a->StartIndex, p, a->NumEntries * sizeof(*p));
    NineDevice9_SetPaletteEntries(u->d, a->PaletteHandle, e);
    return S_OK;
}

static HRESULT APIENTRY u_SetPalette(HANDLE hd, CONST D3DDDIARG_SETPALETTE *a)
{ U; NineDevice9_SetCurrentTexturePalette(u->d, a->PaletteHandle); return S_OK; }
static HRESULT APIENTRY u_MultiplyTransform(HANDLE hd, CONST D3DDDIARG_MULTIPLYTRANSFORM *a)
{ U; NineDevice9_MultiplyTransform(u->d, a->TransformType, &a->Matrix); return S_OK; }
static HRESULT APIENTRY u_SetTransform(HANDLE hd, CONST D3DDDIARG_SETTRANSFORM *a)
{ U; NineDevice9_SetTransform(u->d, a->TransformType, &a->Matrix); return S_OK; }

static HRESULT APIENTRY u_SetViewport(HANDLE hd, CONST D3DDDIARG_VIEWPORTINFO *a)
{
    U;

    u->vp.X = a->X; u->vp.Y = a->Y; u->vp.Width = a->Width; u->vp.Height = a->Height;
    NineDevice9_SetViewport(u->d, &u->vp);
    return S_OK;
}

static HRESULT APIENTRY u_SetZRange(HANDLE hd, CONST D3DDDIARG_ZRANGE *a)
{
    U;

    u->vp.MinZ = a->MinZ;
    u->vp.MaxZ = a->MaxZ;
    NineDevice9_SetViewport(u->d, &u->vp);
    return S_OK;
}

static HRESULT APIENTRY u_SetMaterial(HANDLE hd, CONST D3DDDIARG_SETMATERIAL *a)
{ U; NineDevice9_SetMaterial(u->d, (const D3DMATERIAL9 *)a); return S_OK; }

static HRESULT APIENTRY u_SetLight(HANDLE hd, CONST D3DDDIARG_SETLIGHT *a, CONST D3DDDI_LIGHT *l)
{
    U;

    if (a->DataType == D3DDDI_SETLIGHT_DATA && l)
        NineDevice9_SetLight(u->d, a->Index, (const D3DLIGHT9 *)l);
    NineDevice9_LightEnable(u->d, a->Index, a->DataType != D3DDDI_SETLIGHT_DISABLE);
    return S_OK;
}

static HRESULT APIENTRY u_LightNop(HANDLE hd, CONST VOID *a) { return S_OK; }
static HRESULT APIENTRY u_SetClipPlane(HANDLE hd, CONST D3DDDIARG_SETCLIPPLANE *a)
{ U; NineDevice9_SetClipPlane(u->d, a->Index, a->Plane); return S_OK; }
static HRESULT APIENTRY u_GetInfo(HANDLE hd, UINT id, VOID *p, UINT n) { return S_FALSE; }

static HRESULT APIENTRY u_SetScissorRect(HANDLE hd, CONST RECT *r)
{
    U;

    u->sc = *r;
    NineDevice9_SetScissorRect(u->d, r);
    return S_OK;
}

static HRESULT APIENTRY u_SetRenderTarget(HANDLE hd, CONST D3DDDIARG_SETRENDERTARGET *a)
{
    U;
    URES *r = a->hRenderTarget;
    HRESULT hr;

    if (a->RenderTargetIndex >= 4)
        return E_INVALIDARG;
    u->rts[a->RenderTargetIndex] = r && !a->SubResourceIndex ? r : NULL;
    if (r && r->shared && r->dl >= r->dr)
        al_read(r);
    hr = NineDevice9_SetRenderTarget(u->d, a->RenderTargetIndex, r && r->surf ? (IDirect3DSurface9 *)r->surf[a->SubResourceIndex] : NULL);
    if (!a->RenderTargetIndex) {
        /* nine sets the whole target as Direct3D does; the runtime's own values stay */
        if (u->vp.Width)
            NineDevice9_SetViewport(u->d, &u->vp);
        if (u->sc.right > u->sc.left)
            NineDevice9_SetScissorRect(u->d, &u->sc);
    }
    BAD(hr, "render target");
    return hr;
}

static HRESULT APIENTRY u_SetDepthStencil(HANDLE hd, CONST D3DDDIARG_SETDEPTHSTENCIL *a)
{
    U;
    URES *r = a->hZBuffer;
    HRESULT hr = NineDevice9_SetDepthStencilSurface(u->d, r && r->surf ? (IDirect3DSurface9 *)r->surf[0] : NULL);

    BAD(hr, "depth");
    return hr;
}

/* ---- queries -------------------------------------------------------------------------------------------------- */

static HRESULT APIENTRY u_CreateQuery(HANDLE hd, D3DDDIARG_CREATEQUERY *a)
{
    U;
    IDirect3DQuery9 *q = NULL;
    HRESULT hr = NineDevice9_CreateQuery(u->d, (D3DQUERYTYPE)a->QueryType, &q);

    BAD(hr, "query");
    a->hQuery = q;
    return hr;
}

static HRESULT APIENTRY u_DestroyQuery(HANDLE hd, CONST HANDLE h) { NineUnknown_Release(NineUnknown(h)); return S_OK; }

static HRESULT APIENTRY u_IssueQuery(HANDLE hd, CONST D3DDDIARG_ISSUEQUERY *a)
{
    if (a->Flags.Begin)
        NineQuery9_Issue(NineQuery9(a->hQuery), D3DISSUE_BEGIN);
    if (a->Flags.End)
        NineQuery9_Issue(NineQuery9(a->hQuery), D3DISSUE_END);
    return S_OK;
}

static HRESULT APIENTRY u_GetQueryData(HANDLE hd, CONST D3DDDIARG_GETQUERYDATA *a)
{
    return NineQuery9_GetData(NineQuery9(a->hQuery), a->pData, a->pData ? NineQuery9_GetDataSize(NineQuery9(a->hQuery)) : 0, D3DGETDATA_FLUSH);
}

/* ---- to the screen ---------------------------------------------------------------------------------------------- */

static void
flush(UDEV *u)
{
    URES *r;

    for (r = u->shared; r; r = r->next)
        if (r->shared)
            al_write(r);
}

static HRESULT APIENTRY u_Flush(HANDLE hd)
{
    U;

    flush(u);
    u->pipe->flush(u->pipe, NULL, 0);
    return S_OK;
}

static HRESULT APIENTRY u_Present(HANDLE hd, CONST D3DDDIARG_PRESENT *a)
{
    U;
    URES *s = a->hSrcResource, *d = a->hDstResource;
    D3DDDICB_PRESENT p;
    HRESULT hr;

    if (ulog_on > 2)
        ulog("present %p.%u to %p flags %x", s, a->SrcSubResourceIndex, d, a->Flags.Value);
    if (!s)
        return S_OK;
    if (!s->al) {
        hr = al_new(s, 0, 0, NULL);
        if (FAILED(hr))
            return hr;
    }
    flush(u);
    al_write(s);
    memset(&p, 0, sizeof(p));
    p.hSrcAllocation = s->al;
    p.hDstAllocation = d ? d->al : 0;
    p.hContext = u->ctx;
    hr = u->cb.pfnPresentCb(u->rt, &p);
    BAD(hr, "present");
    return hr;
}

static HRESULT APIENTRY u_SetDisplayMode(HANDLE hd, CONST D3DDDIARG_SETDISPLAYMODE *a)
{
    U;
    URES *r = a->hResource;
    D3DDDICB_SETDISPLAYMODE m;
    HRESULT hr;

    memset(&m, 0, sizeof(m));
    m.hPrimaryAllocation = r->al;
    hr = u->cb.pfnSetDisplayModeCb(u->rt, &m);
    BAD(hr, "display mode");
    return hr;
}

static HRESULT APIENTRY u_SetConvolution(HANDLE hd, CONST D3DDDIARG_SETCONVOLUTIONKERNELMONO *a) { return S_OK; }

static HRESULT APIENTRY u_ComposeRects(HANDLE hd, CONST D3DDDIARG_COMPOSERECTS *a) { ulog("ComposeRects"); return E_NOTIMPL; }

static HRESULT APIENTRY u_Residency(HANDLE hd, CONST D3DDDIARG_QUERYRESOURCERESIDENCY *a) { return S_OK; }

static HRESULT APIENTRY u_DestroyDevice(HANDLE hd)
{
    U;
    int i;

    ulog("device %p closed", u);
    for (i = 0; i < 21; i++)
        if (u->tex[i])
            u_SetTexture(hd, i, NULL);
    while (u->shared)
        res_free(u->shared);
    NineUnknown_Release(NineUnknown(u->d));
    if (u->ctx) {
        D3DDDICB_DESTROYCONTEXT c;

        memset(&c, 0, sizeof(c));
        c.hContext = u->ctx;
        u->cb.pfnDestroyContextCb(u->rt, &c);
    }
    FREE(u);
    return S_OK;
}

/* ---- the adapter ------------------------------------------------------------------------------------------------- */

static const D3DDDIFORMAT formats[] = {
    D3DDDIFMT_X8R8G8B8, D3DDDIFMT_A8R8G8B8, D3DDDIFMT_R5G6B5, D3DDDIFMT_X1R5G5B5, D3DDDIFMT_A1R5G5B5, D3DDDIFMT_A4R4G4B4,
    D3DDDIFMT_X4R4G4B4, D3DDDIFMT_A2B10G10R10, D3DDDIFMT_A2R10G10B10, D3DDDIFMT_A8B8G8R8, D3DDDIFMT_X8B8G8R8, D3DDDIFMT_G16R16,
    D3DDDIFMT_A16B16G16R16, D3DDDIFMT_A8, D3DDDIFMT_L8, D3DDDIFMT_A8L8, D3DDDIFMT_A4L4, D3DDDIFMT_L16, D3DDDIFMT_P8, D3DDDIFMT_A8P8,
    D3DDDIFMT_V8U8, D3DDDIFMT_L6V5U5, D3DDDIFMT_X8L8V8U8, D3DDDIFMT_Q8W8V8U8, D3DDDIFMT_V16U16, D3DDDIFMT_A2W10V10U10, D3DDDIFMT_Q16W16V16U16,
    D3DDDIFMT_R16F, D3DDDIFMT_G16R16F, D3DDDIFMT_A16B16G16R16F, D3DDDIFMT_R32F, D3DDDIFMT_G32R32F, D3DDDIFMT_A32B32G32R32F, D3DDDIFMT_CxV8U8,
    D3DDDIFMT_UYVY, D3DDDIFMT_YUY2, D3DDDIFMT_DXT1, D3DDDIFMT_DXT2, D3DDDIFMT_DXT3, D3DDDIFMT_DXT4, D3DDDIFMT_DXT5,
    D3DDDIFMT_D16, D3DDDIFMT_D16_LOCKABLE, D3DDDIFMT_D15S1, D3DDDIFMT_D24S8, D3DDDIFMT_D24X8, D3DDDIFMT_D24X4S4, D3DDDIFMT_D32,
    D3DDDIFMT_D32F_LOCKABLE, D3DDDIFMT_D24FS8, D3DDDIFMT_S8D24, D3DDDIFMT_X8D24,
    MAKEFOURCC('I', 'N', 'T', 'Z'), MAKEFOURCC('D', 'F', '1', '6'), MAKEFOURCC('D', 'F', '2', '4'), MAKEFOURCC('N', 'U', 'L', 'L'),
    MAKEFOURCC('A', 'T', 'I', '1'), MAKEFOURCC('A', 'T', 'I', '2'), MAKEFOURCC('N', 'V', '1', '2'), MAKEFOURCC('Y', 'V', '1', '2'),
};

/* what a format can do; 0: nothing */
static UINT
format_ops(UAD *ad, D3DDDIFORMAT f, UINT *ms)
{
    struct NineAdapter9 *a = NineAdapter9(ad->a);
    D3DFORMAT x = D3DFMT_X8R8G8B8, d = (D3DFORMAT)f;
    UINT o = 0, i;
    int z;

#define OK(usage, type) SUCCEEDED(NineAdapter9_CheckDeviceFormat(a, D3DDEVTYPE_HAL, x, usage, type, d))
    z = OK(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE);
    if (OK(0, D3DRTYPE_TEXTURE)) o |= FORMATOP_TEXTURE;
    if (OK(0, D3DRTYPE_VOLUMETEXTURE)) o |= FORMATOP_VOLUMETEXTURE;
    if (OK(0, D3DRTYPE_CUBETEXTURE)) o |= FORMATOP_CUBETEXTURE;
    if (z)
        o |= FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH;
    else {
        if (OK(D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE))
            o |= FORMATOP_OFFSCREEN_RENDERTARGET | FORMATOP_SAME_FORMAT_RENDERTARGET;
        if (OK(0, D3DRTYPE_SURFACE)) o |= FORMATOP_OFFSCREENPLAIN;
        if (o & FORMATOP_OFFSCREEN_RENDERTARGET) {
            if (!OK(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING, D3DRTYPE_TEXTURE)) o |= FORMATOP_NOALPHABLEND;
            if (OK(D3DUSAGE_RENDERTARGET | D3DUSAGE_QUERY_SRGBWRITE, D3DRTYPE_TEXTURE)) o |= FORMATOP_SRGBWRITE;
            if (OK(D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP, D3DRTYPE_TEXTURE) == 1) o |= FORMATOP_AUTOGENMIPMAP;
        }
        if (o & FORMATOP_TEXTURE) {
            if (!OK(D3DUSAGE_QUERY_FILTER, D3DRTYPE_TEXTURE)) o |= FORMATOP_NOFILTER;
            if (OK(D3DUSAGE_QUERY_SRGBREAD, D3DRTYPE_TEXTURE)) o |= FORMATOP_SRGBREAD;
            if (OK(D3DUSAGE_QUERY_VERTEXTEXTURE, D3DRTYPE_TEXTURE)) o |= FORMATOP_VERTEXTEXTURE;
            if (OK(D3DUSAGE_QUERY_LEGACYBUMPMAP, D3DRTYPE_TEXTURE)) o |= FORMATOP_BUMPMAP;
        }
    }
#undef OK
    switch (f) {
    case D3DDDIFMT_X8R8G8B8: case D3DDDIFMT_R5G6B5: case D3DDDIFMT_X1R5G5B5:
        o |= FORMATOP_DISPLAYMODE | FORMATOP_3DACCELERATION | FORMATOP_MEMBEROFGROUP_ARGB | FORMATOP_CONVERT_TO_ARGB;
        break;
    case D3DDDIFMT_A8R8G8B8: case D3DDDIFMT_A1R5G5B5: case D3DDDIFMT_A2R10G10B10:
        o |= FORMATOP_MEMBEROFGROUP_ARGB | FORMATOP_CONVERT_TO_ARGB | FORMATOP_SAME_FORMAT_UP_TO_ALPHA_RENDERTARGET;
        break;
    default:
        break;
    }
    *ms = 0;
    if (o & (FORMATOP_OFFSCREEN_RENDERTARGET | FORMATOP_ZSTENCIL))
        for (i = 2; i <= 16; i++)
            if (SUCCEEDED(NineAdapter9_CheckDeviceMultiSampleType(a, D3DDEVTYPE_HAL, d, TRUE, (D3DMULTISAMPLE_TYPE)i, NULL)))
                *ms |= 1u << (i - 1);
    return o;
}

static const D3DDDIQUERYTYPE queries[] = {
    D3DDDIQUERYTYPE_VCACHE, D3DDDIQUERYTYPE_EVENT, D3DDDIQUERYTYPE_OCCLUSION, D3DDDIQUERYTYPE_TIMESTAMP, D3DDDIQUERYTYPE_TIMESTAMPDISJOINT,
    D3DDDIQUERYTYPE_TIMESTAMPFREQ,
};

static HRESULT APIENTRY u_GetCaps(HANDLE ha, CONST D3DDDIARG_GETCAPS *a)
{
    UAD *ad = ha;
    UINT i, n = 0, ms;

    switch (a->Type) {
    case D3DDDICAPS_DDRAW: {
        DDRAW_CAPS *c = a->pData;

        memset(c, 0, a->DataSize);
        c->Caps = DDRAW_CAPS_ZBLTS | DDRAW_CAPS_BLTDEPTHFILL;
        c->Caps2 = DDRAW_CAPS2_CANDROPZ16BIT | DDRAW_CAPS2_FLIPINTERVAL | DDRAW_CAPS2_FLIPNOVSYNC | DDRAW_CAPS2_DYNAMICTEXTURES;
        return S_OK;
    }
    case D3DDDICAPS_DDRAW_MODE_SPECIFIC:
        memset(a->pData, 0, a->DataSize);
        return S_OK;
    case D3DDDICAPS_GETFORMATCOUNT:
        for (i = 0; i < ARRAY_SIZE(formats); i++)
            if (format_ops(ad, formats[i], &ms))
                n++;
        *(UINT *)a->pData = n;
        ulog("%u formats", n);
        return S_OK;
    case D3DDDICAPS_GETFORMATDATA: {
        FORMATOP *f = a->pData;

        for (i = 0; i < ARRAY_SIZE(formats) && (n + 1) * sizeof(*f) <= a->DataSize; i++) {
            UINT o = format_ops(ad, formats[i], &ms);

            if (!o)
                continue;
            memset(&f[n], 0, sizeof(*f));
            f[n].Format = formats[i];
            f[n].Operations = o;
            f[n].BltMsTypes = ms;
            n++;
        }
        return S_OK;
    }
    case D3DDDICAPS_GETMULTISAMPLEQUALITYLEVELS: {
        DDIMULTISAMPLEQUALITYLEVELSDATA *q = a->pData;
        DWORD lv = 0;

        if (FAILED(NineAdapter9_CheckDeviceMultiSampleType(NineAdapter9(ad->a), D3DDEVTYPE_HAL, (D3DFORMAT)q->Format, TRUE,
                                                           (D3DMULTISAMPLE_TYPE)q->MsType, &lv)))
            lv = 0;
        q->QualityLevels = lv;
        return S_OK;
    }
    case D3DDDICAPS_GETD3DQUERYCOUNT:
        *(UINT *)a->pData = ARRAY_SIZE(queries);
        return S_OK;
    case D3DDDICAPS_GETD3DQUERYDATA:
        memcpy(a->pData, queries, a->DataSize < sizeof(queries) ? a->DataSize : sizeof(queries));
        return S_OK;
    case D3DDDICAPS_GETD3D9CAPS: case D3DDDICAPS_GETD3D8CAPS:
        memcpy(a->pData, &ad->caps, a->DataSize < sizeof(ad->caps) ? a->DataSize : sizeof(ad->caps));
        return S_OK;
    case D3DDDICAPS_GETDECODEGUIDCOUNT: case D3DDDICAPS_GETVIDEOPROCESSORDEVICEGUIDCOUNT: case D3DDDICAPS_GETEXTENSIONGUIDCOUNT:
        *(UINT *)a->pData = 0;
        return S_OK;
    case D3DDDICAPS_GETGAMMARAMPCAPS:
        memset(a->pData, 0, a->DataSize);
        return S_OK;
    default:
        ulog("caps %d, %u bytes", a->Type, a->DataSize);
        if (a->pData && a->DataSize)
            memset(a->pData, 0, a->DataSize);
        return E_NOTIMPL;
    }
}

static HRESULT APIENTRY u_CreateDevice(HANDLE ha, D3DDDIARG_CREATEDEVICE *a)
{
    UAD *ad = ha;
    UDEV *u = CALLOC_STRUCT(udev);
    D3DDDI_DEVICEFUNCS *f = a->pDeviceFuncs;
    D3DDEVICE_CREATION_PARAMETERS cp;
    D3DPRESENT_PARAMETERS pp;
    D3DDDICB_CREATECONTEXT c;
    struct NineAdapter9 *na = NineAdapter9(ad->a);
    static struct { void *vtbl; } d3d9;     /* nine only counts its references */
    static struct { void *q, *add, *rel; } d3d9_vtbl;
    HRESULT hr;

    if (!u)
        return E_OUTOFMEMORY;
    u->ad = ad;
    u->rt = a->hDevice;
    u->cb = *a->pCallbacks;
    present_init(u);
    d3d9_vtbl.q = (void *)P_Query;
    d3d9_vtbl.add = d3d9_vtbl.rel = (void *)P_One;
    d3d9.vtbl = &d3d9_vtbl;
    memset(&cp, 0, sizeof(cp));
    cp.DeviceType = D3DDEVTYPE_HAL;
    cp.BehaviorFlags = D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_MULTITHREADED;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = pp.BackBufferHeight = 8;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.Windowed = TRUE;
    hr = NineDevice9_new(na->ctx->hal, &cp, &ad->caps, &pp, (IDirect3D9 *)&d3d9, &u->group, na->ctx, false, NULL, &u->d, 4);
    if (FAILED(hr)) {
        ulog("device: %08lx", (unsigned long)hr);
        FREE(u);
        return hr;
    }
    u->pipe = NineDevice9_GetPipe(u->d);
    memset(&c, 0, sizeof(c));
    c.EngineAffinity = 1;
    hr = u->cb.pfnCreateContextCb(u->rt, &c);
    if (FAILED(hr)) {
        ulog("context: %08lx", (unsigned long)hr);
        NineUnknown_Release(NineUnknown(u->d));
        FREE(u);
        return hr;
    }
    u->ctx = c.hContext;
    u->vp.MaxZ = 1.0f;
    memset(f, 0, FIELD_OFFSET(D3DDDI_DEVICEFUNCS, pfnUnlockAsync));
#define F(n) f->pfn##n = (void *)u_##n
    F(SetRenderState); F(UpdateWInfo); F(ValidateDevice); F(SetTextureStageState); F(SetTexture); F(SetPixelShader); F(SetPixelShaderConst);
    F(SetStreamSourceUm); F(SetIndices); F(SetIndicesUm); F(DrawPrimitive); F(DrawIndexedPrimitive); F(DrawPrimitive2);
    F(DrawIndexedPrimitive2); F(VolBlt); F(BufBlt); F(TexBlt); F(StateSet); F(SetPriority); F(Clear); F(UpdatePalette); F(SetPalette);
    F(SetVertexShaderConst); F(MultiplyTransform); F(SetTransform); F(SetViewport); F(SetZRange); F(SetMaterial); F(SetLight); F(SetClipPlane);
    F(GetInfo); F(Lock); F(Unlock); F(CreateResource); F(DestroyResource); F(SetDisplayMode); F(Present); F(Flush); F(CreateVertexShaderFunc);
    F(SetVertexShaderFunc); F(CreateVertexShaderDecl); F(SetVertexShaderDecl); F(SetVertexShaderConstI); F(SetVertexShaderConstB);
    F(SetScissorRect); F(SetStreamSource); F(SetStreamSourceFreq); F(ComposeRects); F(Blt); F(ColorFill); F(DepthFill); F(CreateQuery);
    F(DestroyQuery); F(IssueQuery); F(GetQueryData); F(SetRenderTarget); F(SetDepthStencil); F(GenerateMipSubLevels); F(SetPixelShaderConstI);
    F(SetPixelShaderConstB); F(CreatePixelShader); F(DestroyDevice); F(OpenResource);
#undef F
    f->pfnCreateLight = f->pfnDestroyLight = (void *)u_LightNop;
    f->pfnDrawRectPatch = f->pfnDrawTriPatch = (void *)u_DrawPatch;
    f->pfnDeletePixelShader = f->pfnDeleteVertexShaderFunc = f->pfnDeleteVertexShaderDecl = (void *)u_DeleteObject;
    f->pfnSetConvolutionKernelMono = (void *)u_SetConvolution;
    f->pfnQueryResourceResidency = (void *)u_Residency;
    f->pfnGetCaptureAllocationHandle = f->pfnCaptureToSysMem = (void *)u_NotImpl;
    f->pfnCreateDecodeDevice = (void *)u_NotImpl;
    f->pfnCreateVideoProcessDevice = (void *)u_NotImpl;
    f->pfnCreateExtensionDevice = (void *)u_NotImpl;
    f->pfnCreateOverlay = (void *)u_NotImpl;
    a->hDevice = u;
    a->pCommandBuffer = NULL;
    ulog("device %p, interface %u version %u", u, a->Interface, a->Version);
    return S_OK;
}

static HRESULT APIENTRY u_CloseAdapter(HANDLE ha)
{
    UAD *ad = ha;

    /* the screen stays: another adapter of this program may use it */
    FREE(ad);
    return S_OK;
}

HRESULT WINAPI GwNineAdapter(HDC dc, const D3DADAPTER_IDENTIFIER9 *id, ID3DAdapter9 **out);

__declspec(dllexport) HRESULT APIENTRY
GwOpenAdapter(D3DDDIARG_OPENADAPTER *a)
{
    static ID3DAdapter9 *one;
    UAD *ad = CALLOC(1, sizeof(UAD));
    D3DDDICB_QUERYADAPTERINFO q;
    HRESULT hr;

    if (!ad)
        return E_OUTOFMEMORY;
    ad->rt = a->hAdapter;
    ad->cb = *a->pAdapterCallbacks;
    q.pPrivateDriverData = &ad->info;
    q.PrivateDriverDataSize = sizeof(ad->info);
    hr = ad->cb.pfnQueryAdapterInfoCb(ad->rt, &q);
    ulog("open: interface %u version %u, %s: %08lx", a->Interface, a->Version, ad->info.name, (unsigned long)hr);
    if (FAILED(hr) || ad->info.magic != GWUM_MAGIC) {
        FREE(ad);
        return FAILED(hr) ? hr : E_FAIL;
    }
    if (!one) {
        hr = GwNineAdapter(NULL, NULL, &one);
        if (FAILED(hr)) {
            ulog("no screen: %08lx", (unsigned long)hr);
            FREE(ad);
            return hr;
        }
    }
    ad->a = one;
    hr = NineAdapter9_GetDeviceCaps(NineAdapter9(one), D3DDEVTYPE_HAL, &ad->caps);
    if (FAILED(hr)) {
        FREE(ad);
        return hr;
    }
    a->pAdapterFuncs->pfnGetCaps = u_GetCaps;
    a->pAdapterFuncs->pfnCreateDevice = u_CreateDevice;
    a->pAdapterFuncs->pfnCloseAdapter = u_CloseAdapter;
    a->DriverVersion = D3D_UMD_INTERFACE_VERSION;
    a->hAdapter = ad;
    return S_OK;
}
