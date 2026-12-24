/*
 * GPUWIN GWLIBDRM: <dlfcn.h> on Windows (LoadLibrary, GetProcAddress in
 * GWPOSIX.C; this header keeps <windows.h> out, as Mesa's core asks).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_DLFCN_H
#define GPUWIN_DLFCN_H
#ifdef __cplusplus
extern "C" {
#endif
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100
void *gw_dlopen(const char *name, int flags);
void *gw_dlsym(void *h, const char *name);
int gw_dlclose(void *h);
const char *gw_dlerror(void);
#define dlopen gw_dlopen
#define dlsym gw_dlsym
#define dlclose gw_dlclose
#define dlerror gw_dlerror
#ifdef __cplusplus
}
#endif
#endif
