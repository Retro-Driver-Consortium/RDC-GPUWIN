/*
 * GPUWIN GWWGL - Mesa's WGL target on GPUWIN's DRM adapters (GWWGL.C).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWWGL_H
#define GPUWIN_GWWGL_H

#include <windows.h>

struct pipe_screen;
struct pipe_context;
struct pipe_resource;

struct pipe_screen *gwwgl_screen_create(void);
void gwwgl_present(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *res, HDC hdc);

#endif
