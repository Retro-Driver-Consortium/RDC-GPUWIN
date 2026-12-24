/*
 * GPUWIN GWLIBDRM: <sys/utsname.h> on Windows (Mesa's driver queries print
 * the system's name and release).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_UTSNAME_H
#define GPUWIN_UTSNAME_H
#include <string.h>

struct utsname {
	char sysname[65], nodename[65], release[65], version[65], machine[65];
};

static inline int uname(struct utsname *u)
{
	memset(u, 0, sizeof(*u));
	strcpy(u->sysname, "Windows");
	strcpy(u->release, "GPUWIN");
	strcpy(u->machine, sizeof(void *) == 8 ? "x86_64" : "i686");
	return 0;
}
#endif
