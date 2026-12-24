/*
 * gw_nine.c - nine on Windows, in the DLL that has the gallium driver
 * (gwsw3d.dll, or a GPU's): the adapter object for the Direct3D parts of
 * GPUWIN and WINVBE, and the way of a finished picture to a window.
 *
 * Exports (stdcall):
 *   GwNineAdapter(dc, id, out)   the ID3DAdapter9 of this DLL's driver; id: the
 *                                D3DADAPTER_IDENTIFIER9 programs shall get
 *   GwNineShow(buffer, dc)       a buffer of nine's swap chain into a window
 *
 * Copyright (C) 2026 ages2001, part of GPUWIN. SPDX-License-Identifier: MIT
 */
#include "device9.h"
#include "adapter9.h"
#include "gw_nine.h"
#include "nine_pipe.h"
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "util/u_inlines.h"
#include "util/u_memory.h"

/* the OpenGL target's (src/gallium/targets/wgl/wgl.c): the GPU's screen, or the processor's */
struct pipe_screen *gw_wgl_screen(HDC dc);
void gw_wgl_present(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *res, HDC dc);

static struct pipe_screen *the_screen;

D3DWindowBuffer *
gw_window_buffer(struct pipe_screen *screen, struct pipe_context *pipe, struct pipe_resource *res)
{
    D3DWindowBuffer *b = CALLOC_STRUCT(D3DWindowBuffer);

    if (!b)
        return NULL;
    b->screen = screen;
    b->pipe = pipe;
    pipe_resource_reference(&b->res, res);
    return b;
}

void
gw_window_buffer_free(D3DWindowBuffer *b)
{
    if (!b)
        return;
    pipe_resource_reference(&b->res, NULL);
    FREE(b);
}

__declspec(dllexport) void WINAPI
GwNineShow(D3DWindowBuffer *b, HDC dc)
{
    gw_wgl_present(b->screen, b->pipe, b->res, dc);
}

static void
keep(struct d3dadapter9_context *ctx)
{
    /* the screen and its adapter live until the process ends */
    (void)ctx;
}

__declspec(dllexport) HRESULT WINAPI
GwNineAdapter(HDC dc, const D3DADAPTER_IDENTIFIER9 *id, ID3DAdapter9 **out)
{
    struct d3dadapter9_context *ctx;
    struct NineAdapter9 *a = NULL;
    HRESULT hr;

    *out = NULL;
    if (!the_screen)
        the_screen = gw_wgl_screen(dc);
    if (!the_screen)
        return D3DERR_NOTAVAILABLE;
    ctx = CALLOC_STRUCT(d3dadapter9_context);
    if (!ctx)
        return E_OUTOFMEMORY;
    ctx->hal = ctx->ref = the_screen;
    ctx->destroy = keep;
    ctx->throttling_value = 2;
    ctx->throttling = TRUE;
    ctx->vblank_mode = 1;
    ctx->dynamic_texture_workaround = TRUE;
    ctx->override_vram_size = -1;
    ctx->memfd_virtualsizelimit = 512;
    ctx->csmt_force = 0;                /* one thread: the callers have their own order */
    if (id)
        ctx->identifier = *id;
    hr = NineAdapter9_new(ctx, &a);
    if (FAILED(hr)) {
        FREE(ctx);
        return hr;
    }
    *out = (ID3DAdapter9 *)a;
    return D3D_OK;
}
