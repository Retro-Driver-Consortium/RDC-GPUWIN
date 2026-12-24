/*
 * GPUWIN GWLIBDRM: <libsync.h> on Windows. Sync files are Linux file
 * descriptors; GWDRM has none, so every call fails and Mesa keeps to its
 * DRM sync objects.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_LIBSYNC_H
#define GPUWIN_LIBSYNC_H
#include <errno.h>

static inline int sync_wait(int fd, int timeout)
{
	(void)fd;
	(void)timeout;
	errno = EINVAL;
	return -1;
}

static inline int sync_merge(const char *name, int fd1, int fd2)
{
	(void)name;
	(void)fd1;
	(void)fd2;
	errno = EINVAL;
	return -1;
}

static inline int sync_accumulate(const char *name, int *fd1, int fd2)
{
	(void)name;
	(void)fd1;
	(void)fd2;
	errno = EINVAL;
	return -1;
}
#endif
