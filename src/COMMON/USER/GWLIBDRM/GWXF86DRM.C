/*
 * GPUWIN GWLIBDRM - the parts of libdrm (xf86drm.c) that read sysfs and
 * device nodes on Linux, from GWDRM instead: device names, node types and
 * drmDevice (PCI identity from GPUWIN.SYS). libdrm's own versions are
 * renamed away when xf86drm.c is built (src/COMMON/USER/BUILD.PY).
 *
 * Every GWDRM file is a render node: /dev/dri/renderD<128+n> for adapter n,
 * whose primary node is /dev/dri/card<n>.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "INC/gwposix.h"
#include "xf86drm.h"
#include "libdrm_macros.h"
#include "../../GWOS/GWDRMIO.H"
#include "../GWDRMU/GWDRMU.H"

static int gwx_info(int fd, struct gwdrm_req_info *i)
{
	if (gwdrmu_info(fd, i)) {
		errno = ENODEV;
		return -1;
	}
	return 0;
}

static char *gwx_name(int fd, int type)
{
	struct gwdrm_req_info i;
	char b[32];

	if (gwx_info(fd, &i))
		return NULL;
	if (type == DRM_NODE_RENDER)
		snprintf(b, sizeof(b), "/dev/dri/renderD%u", 128 + i.adapter);
	else
		snprintf(b, sizeof(b), "/dev/dri/card%u", i.adapter);
	return strdup(b);
}

drm_public char *drmGetPrimaryDeviceNameFromFd(int fd)
{
	return gwx_name(fd, DRM_NODE_PRIMARY);
}

drm_public char *drmGetRenderDeviceNameFromFd(int fd)
{
	return gwx_name(fd, DRM_NODE_RENDER);
}

drm_public char *drmGetDeviceNameFromFd(int fd)
{
	return gwx_name(fd, DRM_NODE_RENDER);
}

drm_public char *drmGetDeviceNameFromFd2(int fd)
{
	return gwx_name(fd, DRM_NODE_RENDER);
}

drm_public int drmGetNodeTypeFromFd(int fd)
{
	struct gwdrm_req_info i;

	return gwx_info(fd, &i) ? -1 : DRM_NODE_RENDER;
}

/* one block, as libdrm's drmDeviceAlloc lays it out (drmFreeDevice frees it) */
static drmDevicePtr gwx_device(const struct gwdrm_req_info *i)
{
	size_t sz = sizeof(drmDevice) + DRM_NODE_MAX * (sizeof(char *) + 32) + sizeof(drmPciBusInfo) +
		    sizeof(drmPciDeviceInfo) + 16;
	char *p = calloc(1, sz), *names;
	drmDevicePtr d = (drmDevicePtr)p;
	int n;

	if (!d)
		return NULL;
	p += sizeof(drmDevice);
	d->nodes = (char **)p;
	p += DRM_NODE_MAX * sizeof(char *);
	names = p;
	for (n = 0; n < DRM_NODE_MAX; n++)
		d->nodes[n] = names + n * 32;
	p += DRM_NODE_MAX * 32;
	snprintf(d->nodes[DRM_NODE_PRIMARY], 32, "/dev/dri/card%u", i->adapter);
	snprintf(d->nodes[DRM_NODE_RENDER], 32, "/dev/dri/renderD%u", 128 + i->adapter);
	d->available_nodes = (1 << DRM_NODE_PRIMARY) | (1 << DRM_NODE_RENDER);
	d->bustype = DRM_BUS_PCI;
	p = (char *)(((uintptr_t)p + 7) & ~(uintptr_t)7);
	d->businfo.pci = (drmPciBusInfoPtr)p;
	p += sizeof(drmPciBusInfo);
	d->deviceinfo.pci = (drmPciDeviceInfoPtr)p;
	d->businfo.pci->domain = 0;
	d->businfo.pci->bus = i->bus;
	d->businfo.pci->dev = i->dev;
	d->businfo.pci->func = i->func;
	d->deviceinfo.pci->vendor_id = i->vendor;
	d->deviceinfo.pci->device_id = i->device;
	d->deviceinfo.pci->subvendor_id = i->subvendor;
	d->deviceinfo.pci->subdevice_id = i->subdevice;
	d->deviceinfo.pci->revision_id = i->revision;
	return d;
}

drm_public int drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
	struct gwdrm_req_info i;

	(void)flags;
	if (!device)
		return -EINVAL;
	*device = NULL;
	if (gwx_info(fd, &i))
		return -ENODEV;
	*device = gwx_device(&i);
	return *device ? 0 : -ENOMEM;
}

drm_public int drmGetDevice(int fd, drmDevicePtr *device)
{
	return drmGetDevice2(fd, DRM_DEVICE_GET_PCI_REVISION, device);
}

/* every adapter with a DRM driver behind it */
drm_public int drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
	struct gwdrm_req_info i;
	unsigned int a;
	int n = 0, fd;

	(void)flags;
	for (a = 0; a < 10; a++) {
		fd = gwdrmu_open(a);
		if (fd < 0)
			continue;
		if (!gwdrmu_info(fd, &i)) {
			if (devices && n < max_devices)
				devices[n] = gwx_device(&i);
			n++;
		}
		gwdrmu_close(fd);
	}
	return devices ? (n < max_devices ? n : max_devices) : n;
}

drm_public int drmGetDevices(drmDevicePtr devices[], int max_devices)
{
	return drmGetDevices2(DRM_DEVICE_GET_PCI_REVISION, devices, max_devices);
}

/* the device of a node's device number (226, minor): card N is minor N,
 * renderD(128 + N) is minor 128 + N; both name adapter N */
drm_public int drmGetDeviceFromDevId(dev_t devid, uint32_t flags, drmDevicePtr *device)
{
	struct gwdrm_req_info i;
	unsigned int minor = (unsigned int)devid & 0xff;
	int fd, r;

	(void)flags;
	if (!device)
		return -EINVAL;
	*device = NULL;
	if (((unsigned int)devid >> 8) != 226)
		return -ENODEV;
	fd = gwdrmu_open(minor >= 128 ? minor - 128 : minor);
	if (fd < 0)
		return -ENODEV;
	r = gwdrmu_info(fd, &i);
	gwdrmu_close(fd);
	if (r)
		return -ENODEV;
	*device = gwx_device(&i);
	return *device ? 0 : -ENOMEM;
}
