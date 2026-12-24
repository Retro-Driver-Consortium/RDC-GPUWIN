/*
 * GPUWIN GWWGL - Mesa's WGL target (opengl32.dll, libgallium_wgl.dll) on
 * GPUWIN's DRM adapters. src/COMMON/MESA/PATCH.PY copies this file into Mesa's
 * src/gallium/targets/wgl and hooks it into wgl.c:
 *   gwwgl_screen_create   the first GPUWIN adapter whose Linux driver has a
 *                         Mesa driver built in, opened as Linux does it
 *                         (/dev/dri/renderD128, GWLIBDRM): radeonsi on
 *                         amdgpu; r300 or r600 on radeon (by PCI ID, as
 *                         Mesa's loader picks); iris, else crocus, on i915
 *                         (i915g on gen 3); nouveau on nouveau; virgl on
 *                         virtio-gpu, svga on VMware's adapters
 *   gwwgl_present         the back buffer to the window: read back through
 *                         the driver and drawn with SetDIBitsToDevice (a
 *                         GPU path through GPUWIN.DLL comes later)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <xf86drm.h>
#include "pipe/p_screen.h"
#include "pipe/p_context.h"
#include "pipe/p_state.h"
#include "util/format/u_format.h"
#include "util/xmlconfig.h"
#include "util/driconf.h"
#include "util/u_memory.h"
#include "util/box.h"
#include "util/macros.h"
#include "GWWGL.H"

#ifdef GALLIUM_RADEONSI
#include "radeonsi/si_public.h"
static const driOptionDescription gwwgl_radeonsi_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
#include "radeonsi/driinfo_radeonsi.h"
};
#endif
#if defined(GALLIUM_R300) || defined(GALLIUM_R600)
#include "winsys/radeon_winsys.h"
#endif
#ifdef GALLIUM_R300
#include "r300/r300_public.h"
static const driOptionDescription gwwgl_r300_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
#include "r300/driinfo_r300.h"
};
#define CHIPSET(id, name, family) id,
static const unsigned short gwwgl_r300_ids[] = {
#include "pci_ids/r300_pci_ids.h"
};
#undef CHIPSET
#endif
#ifdef GALLIUM_R600
#include "r600/r600_public.h"
#define CHIPSET(id, name, family) id,
static const unsigned short gwwgl_r600_ids[] = {
#include "pci_ids/r600_pci_ids.h"
};
#undef CHIPSET
#endif
#ifdef GALLIUM_IRIS
#include "iris/drm/iris_drm_public.h"
static const driOptionDescription gwwgl_iris_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
#include "iris/driinfo_iris.h"
};
#endif
#ifdef GALLIUM_CROCUS
#include "crocus/drm/crocus_drm_public.h"
static const driOptionDescription gwwgl_crocus_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
#include "crocus/driinfo_crocus.h"
};
#endif
#ifdef GALLIUM_I915
#include "i915/drm/i915_drm_public.h"
#include "i915/i915_public.h"
#endif
#ifdef GALLIUM_NOUVEAU
#include "nouveau/drm/nouveau_drm_public.h"
#endif

#ifdef GALLIUM_VIRGL
#include "virgl/drm/virgl_drm_public.h"
#include "virgl/virgl_public.h"
static const driOptionDescription gwwgl_virgl_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
#include "virgl/virgl_driinfo.h.in"
};
#endif
#ifdef GALLIUM_SVGA
#include "svga/drm/svga_drm_public.h"
#include "svga/svga_public.h"
#endif

static const driOptionDescription gwwgl_gallium_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
};

static driOptionCache gwwgl_info, gwwgl_cache;
static int gwwgl_fd = -1;

/* the options a driver takes, parsed as the pipe loader does */
static const struct pipe_screen_config *gwwgl_config(const driOptionDescription *d, unsigned n, const char *driver)
{
   static struct pipe_screen_config cfg;

   if (gwwgl_info.info) {
      driDestroyOptionCache(&gwwgl_cache);
      driDestroyOptionInfo(&gwwgl_info);
   }
   driParseOptionInfo(&gwwgl_info, d, n);
   driParseConfigFiles(&gwwgl_cache, &gwwgl_info, &(driConfigFileParseParams){ .driverName = driver });
   memset(&cfg, 0, sizeof(cfg));
   cfg.options = &gwwgl_cache;
   cfg.options_info = &gwwgl_info;
   return &cfg;
}

static UNUSED bool gwwgl_has_id(const unsigned short *ids, unsigned n, unsigned id)
{
   while (n--)
      if (ids[n] == id)
         return true;
   return false;
}

static struct pipe_screen *gwwgl_try(int fd, const char *name)
{
   unsigned id = 0;
   drmDevicePtr dev = NULL;

   if (!drmGetDevice2(fd, 0, &dev) && dev->bustype == DRM_BUS_PCI)
      id = dev->deviceinfo.pci->device_id;
   drmFreeDevice(&dev);
   (void)id;
   (void)gwwgl_gallium_driconf;
#ifdef GALLIUM_RADEONSI
   if (!strcmp(name, "amdgpu"))
      return radeonsi_screen_create(fd, gwwgl_config(gwwgl_radeonsi_driconf,
                                                     ARRAY_SIZE(gwwgl_radeonsi_driconf), "radeonsi"));
#endif
#ifdef GALLIUM_R300
   if (!strcmp(name, "radeon") && gwwgl_has_id(gwwgl_r300_ids, ARRAY_SIZE(gwwgl_r300_ids), id)) {
      struct radeon_winsys *rw = radeon_drm_winsys_create(fd, gwwgl_config(gwwgl_r300_driconf,
                                                          ARRAY_SIZE(gwwgl_r300_driconf), "r300"),
                                                          r300_screen_create, 0);
      return rw ? rw->screen : NULL;
   }
#endif
#ifdef GALLIUM_R600
   if (!strcmp(name, "radeon") && gwwgl_has_id(gwwgl_r600_ids, ARRAY_SIZE(gwwgl_r600_ids), id)) {
      struct radeon_winsys *rw = radeon_drm_winsys_create(fd, gwwgl_config(gwwgl_gallium_driconf,
                                                          ARRAY_SIZE(gwwgl_gallium_driconf), "r600"),
                                                          r600_screen_create, 0);
      return rw ? rw->screen : NULL;
   }
#endif
#ifdef GALLIUM_RADEONSI
   /* Southern and Sea Islands on radeon: radeonsi drives them through the radeon winsys */
   if (!strcmp(name, "radeon"))
      return radeonsi_screen_create(fd, gwwgl_config(gwwgl_radeonsi_driconf,
                                                     ARRAY_SIZE(gwwgl_radeonsi_driconf), "radeonsi"));
#endif
   if (!strcmp(name, "i915")) {
      struct pipe_screen *s = NULL;
#ifdef GALLIUM_I915
      /* 915G to G33 and Pineview */
      switch (id) {
      case 0x2582: case 0x258a: case 0x2592: case 0x2772: case 0x27a2: case 0x27ae: case 0x29b2: case 0x29c2:
      case 0x29d2: case 0xa001: case 0xa011: {
         struct i915_winsys *iws = i915_drm_winsys_create(fd);

         return iws ? i915_screen_create(iws) : NULL;
      }
      }
#endif
#ifdef GALLIUM_IRIS
      s = iris_drm_screen_create(fd, gwwgl_config(gwwgl_iris_driconf, ARRAY_SIZE(gwwgl_iris_driconf), "iris"));
#endif
#ifdef GALLIUM_CROCUS
      if (!s)
         s = crocus_drm_screen_create(fd, gwwgl_config(gwwgl_crocus_driconf, ARRAY_SIZE(gwwgl_crocus_driconf),
                                                       "crocus"));
#endif
      return s;
   }
#ifdef GALLIUM_NOUVEAU
   if (!strcmp(name, "nouveau"))
      return nouveau_drm_screen_create(fd);
#endif
#ifdef GALLIUM_VIRGL
   /* only when the host has its 3D on (virtio-vga-gl); NULL otherwise */
   if (!strcmp(name, "virtio_gpu"))
      return virgl_drm_screen_create(fd, gwwgl_config(gwwgl_virgl_driconf, ARRAY_SIZE(gwwgl_virgl_driconf), "virtio_gpu"));
#endif
#ifdef GALLIUM_SVGA
   if (!strcmp(name, "vmwgfx")) {
      struct svga_winsys_screen *sws = svga_drm_winsys_screen_create(fd);

      return sws ? svga_screen_create(sws) : NULL;
   }
#endif
   return NULL;
}

struct pipe_screen *gwwgl_screen_create(void)
{
   char path[32];
   int a;

   for (a = 0; a < 10; a++) {
      struct pipe_screen *s = NULL;
      drmVersionPtr v;
      int fd;

      snprintf(path, sizeof(path), "/dev/dri/renderD%d", 128 + a);
      fd = open(path, O_RDWR | O_CLOEXEC);
      if (fd < 0)
         continue;
      v = drmGetVersion(fd);
      if (v)
         s = gwwgl_try(fd, v->name);
      {
         char msg[160];

         snprintf(msg, sizeof(msg), "GWWGL: %s: %s, %s\n", path, v ? v->name : "no DRM version",
                  s ? "screen created" : "no screen");
         OutputDebugStringA(msg);
      }
      drmFreeVersion(v);
      if (s) {
         gwwgl_fd = fd;
         return s;
      }
      close(fd);
   }
   return NULL;
}

/* the color buffer into the window, read back through the driver */
void gwwgl_present(struct pipe_screen *screen, struct pipe_context *ctx, struct pipe_resource *res, HDC hdc)
{
   struct pipe_transfer *t = NULL;
   struct pipe_box box;
   BITMAPINFO bmi;
   unsigned w = res->width0, h = res->height0, y;
   const uint8_t *map;
   uint32_t *rows;

   (void)screen;
   if (!ctx || util_format_get_blocksize(res->format) != 4)
      return;
   u_box_2d(0, 0, w, h, &box);
   map = ctx->texture_map(ctx, res, 0, PIPE_MAP_READ, &box, &t);
   if (!map)
      return;
   rows = MALLOC(w * 4 * h);
   if (rows) {
      for (y = 0; y < h; y++)
         memcpy(rows + y * w, map + y * t->stride, w * 4);
      memset(&bmi, 0, sizeof(bmi));
      bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
      bmi.bmiHeader.biWidth = (LONG)w;
      bmi.bmiHeader.biHeight = -(LONG)h;        /* top-down */
      bmi.bmiHeader.biPlanes = 1;
      bmi.bmiHeader.biBitCount = 32;
      bmi.bmiHeader.biCompression = BI_RGB;     /* B8G8R8X8, the formats WGL asks for */
      SetDIBitsToDevice(hdc, 0, 0, w, h, 0, 0, 0, h, rows, &bmi, DIB_RGB_COLORS);
      FREE(rows);
   }
   ctx->texture_unmap(ctx, t);
}
