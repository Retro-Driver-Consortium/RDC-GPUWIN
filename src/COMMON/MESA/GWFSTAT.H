/*
 * src/COMMON/MESA/GWFSTAT.H - fstat on GPUWIN's DRM descriptors for Mesa
 * (copied into the Mesa tree as src/util/gw_fstat.h by PATCH.PY)
 *
 * Mesa's Intel buffer managers fstat the DRM file and compare st_rdev to
 * find a buffer manager already open on the same device; radv stats the
 * DRM nodes' paths for VK_EXT_physical_device_drm (gw_stat_node). A GWDRMU
 * descriptor is no C runtime file, so this gives it the render node's
 * device number (GWLIBDRM's gw_drm_rdev) and sends other descriptors to
 * the C runtime's fstat.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */
#ifndef GW_FSTAT_H
#define GW_FSTAT_H

#ifdef GPUWIN_DRM
#include <string.h>
#include <sys/stat.h>

int gw_drm_rdev(int fd);

static inline int gw_fstat(int fd, struct stat *st)
{
   int rdev = gw_drm_rdev(fd);

   if (rdev < 0)
      return fstat(fd, st);
   memset(st, 0, sizeof(*st));
   st->st_mode = S_IFCHR | 0666;
   st->st_rdev = rdev;
   return 0;
}
#define fstat(fd, st) gw_fstat(fd, st)

/* the device number Linux gives a DRM node's path (/dev/dri/card0,
 * /dev/dri/renderD128), or -1 for another path */
static inline int gw_drm_node_rdev(const char *path)
{
   const char *n;
   int minor = 0;

   if (!strncmp(path, "/dev/dri/card", 13))
      n = path + 13;
   else if (!strncmp(path, "/dev/dri/renderD", 16))
      n = path + 16;
   else
      return -1;
   while (*n >= '0' && *n <= '9')
      minor = minor * 10 + (*n++ - '0');
   return (226 << 8) | minor;
}

/* stat for a DRM node's path, whatever struct stat the C runtime's headers
 * chose (stat can be a macro there): PATCH.PY puts it at radv's calls */
#define gw_stat_node(path, st)                                                    \
   (gw_drm_node_rdev(path) >= 0                                                   \
       ? (memset((st), 0, sizeof(*(st))), (st)->st_mode = S_IFCHR | 0666,         \
          (st)->st_rdev = gw_drm_node_rdev(path), 0)                              \
       : stat(path, st))
#endif

#endif /* GW_FSTAT_H */
