/* GPUWIN GWLIBDRM: <sys/sysmacros.h> on Windows (DRM's device numbers). SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef GPUWIN_SYSMACROS_H
#define GPUWIN_SYSMACROS_H
#define major(d) ((unsigned int)(((d) >> 8) & 0xfff))
#define minor(d) ((unsigned int)(((d) & 0xff) | (((d) >> 12) & 0xfff00)))
#define makedev(ma, mi) ((((ma) & 0xfff) << 8) | ((mi) & 0xff) | (((mi) & 0xfff00) << 12))
#endif
