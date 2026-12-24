/*
 * GPUWIN GWLIBDRM: <poll.h> on Windows. DRM files have no events to poll
 * through GWDRM yet: poll reports nothing ready.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_POLL_H
#define GPUWIN_POLL_H
#ifndef POLLIN
#define POLLIN 0x001
#define POLLPRI 0x002
#define POLLOUT 0x004
#define POLLERR 0x008
#define POLLHUP 0x010
#define POLLNVAL 0x020
struct pollfd {
	int fd;
	short events, revents;
};
#endif
typedef unsigned int nfds_t;

static inline int gw_poll(struct pollfd *f, nfds_t n, int timeout)
{
	nfds_t i;

	(void)timeout;
	for (i = 0; i < n; i++)
		f[i].revents = 0;
	return 0;
}
#define poll gw_poll
#endif
