/* gw_nine.h - nine on Windows (gw_nine.c). SPDX-License-Identifier: MIT */
#ifndef GW_NINE_H
#define GW_NINE_H
#include "d3dadapter/d3dadapter9.h"

struct pipe_screen;
struct pipe_context;
struct pipe_resource;

/* what nine's swap chain shows; ID3DPresent gives it back to GwNineShow */
struct D3DWindowBuffer {
    struct pipe_screen *screen;
    struct pipe_context *pipe;
    struct pipe_resource *res;
};

D3DWindowBuffer *gw_window_buffer(struct pipe_screen *screen, struct pipe_context *pipe, struct pipe_resource *res);
void gw_window_buffer_free(D3DWindowBuffer *b);
#endif
