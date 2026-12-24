/*
 * GPUWIN GWDRMU - the user-mode side of GWDRM: a DRM file for Mesa's
 * drivers on Windows, with libdrm's primitives (open, ioctl, mmap, munmap,
 * close). Windows NT 3.1 to XP x64 through GPUWIN.SYS's control device;
 * Windows 9x through GPUWIN.386 (to come). See docs/GWDRM.MD.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWDRMU_H
#define GPUWIN_GWDRMU_H

#include <stddef.h>

#define GWDRMU_MAP_FAILED ((void *)-1)
/* descriptors start here, clear of the C runtime's own */
#define GWDRMU_FD_BASE 0x4000
#define GWDRMU_IS_FD(fd) ((fd) >= GWDRMU_FD_BASE && (fd) < GWDRMU_FD_BASE + 64)

struct gwdrm_req_info;

/* a DRM file on adapter n (render node): a descriptor, or -1 */
int gwdrmu_open(unsigned int adapter);
/* another descriptor for the same DRM file (dup) */
int gwdrmu_dup(int fd);
/* the adapter behind the file (PCI identity, Linux driver name) */
int gwdrmu_info(int fd, struct gwdrm_req_info *info);
/* the ioctl: 0, or minus a Linux errno value (several threads may be here: not
 * gwdrmu_errno, which is for the calls below) */
int gwdrmu_ioctl(int fd, unsigned long cmd, void *arg);
/* an mmap at offset (from the driver's MMAP ioctl); GWDRMU_MAP_FAILED */
void *gwdrmu_mmap(size_t len, int fd, unsigned long long offset);
int gwdrmu_munmap(void *addr, size_t len);
int gwdrmu_close(int fd);
/* the last error (Linux errno values: EINVAL 22, ENOMEM 12, ...) */
extern int gwdrmu_errno;

#endif /* GPUWIN_GWDRMU_H */
