/*
 * GPUWIN GWDRM requests: what the user-mode DRM library (GWDRMU, libdrm's
 * place) sends to the OS front-ends, and the Linux ioctl number encoding
 * DRM's headers need on Windows. Plain C, for user mode and kernel mode.
 * See docs/GWDRM.MD.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWDRMIO_H
#define GPUWIN_GWDRMIO_H

/* ---- Linux ioctl numbers (asm-generic/ioctl.h): the kernel side decodes
 * them as Linux does, so user mode encodes them the same way ---------- */
#if !defined(__KERNEL__) && !defined(__linux__)
/* winsock.h has BSD's _IO* macros: Linux's replace them */
#undef _IO
#undef _IOR
#undef _IOW
#undef _IOWR
#undef _IOC
#undef _IOC_SIZE
#define _IOC_NRBITS 8
#define _IOC_TYPEBITS 8
#define _IOC_SIZEBITS 14
#define _IOC_NRSHIFT 0
#define _IOC_TYPESHIFT (_IOC_NRSHIFT + _IOC_NRBITS)
#define _IOC_SIZESHIFT (_IOC_TYPESHIFT + _IOC_TYPEBITS)
#define _IOC_DIRSHIFT (_IOC_SIZESHIFT + _IOC_SIZEBITS)
#define _IOC_NONE 0U
#define _IOC_WRITE 1U
#define _IOC_READ 2U
#define _IOC(dir, type, nr, size) \
	(((dir) << _IOC_DIRSHIFT) | ((type) << _IOC_TYPESHIFT) | ((nr) << _IOC_NRSHIFT) | ((size) << _IOC_SIZESHIFT))
#define _IO(type, nr) _IOC(_IOC_NONE, (type), (nr), 0)
#define _IOR(type, nr, t) _IOC(_IOC_READ, (type), (nr), sizeof(t))
#define _IOW(type, nr, t) _IOC(_IOC_WRITE, (type), (nr), sizeof(t))
#define _IOWR(type, nr, t) _IOC(_IOC_READ | _IOC_WRITE, (type), (nr), sizeof(t))
#define _IOC_SIZE(nr) (((nr) >> _IOC_SIZESHIFT) & ((1 << _IOC_SIZEBITS) - 1))
#define _IOC_NR(nr) (((nr) >> _IOC_NRSHIFT) & ((1 << _IOC_NRBITS) - 1))
/* xf86drm.h's non-Linux names for the directions, as _IOC takes them */
#undef IOC_VOID
#undef IOC_OUT
#undef IOC_IN
#undef IOC_INOUT
#define IOC_VOID _IOC_NONE
#define IOC_OUT _IOC_READ
#define IOC_IN _IOC_WRITE
#define IOC_INOUT (_IOC_READ | _IOC_WRITE)
#endif

/* ---- Windows NT 3.1 to XP x64: GPUWIN.SYS's control device ----------
 * \\.\GPUWIN0, \\.\GPUWIN1, ... (one per adapter): every handle is a DRM
 * file (the render node). DeviceIoControl with METHOD_NEITHER: the input
 * buffer is the request, read and written in place. */
#define GWDRM_NT_DEVICE_FMT "\\\\.\\GPUWIN%u"
#define GWDRM_NT_CTL(fn) ((0x22u << 16) | (((fn) + 0x900u) << 2) | 3u)   /* FILE_DEVICE_UNKNOWN, METHOD_NEITHER */
#define IOCTL_GWDRM_IOCTL GWDRM_NT_CTL(0)       /* struct gwdrm_req_ioctl */
#define IOCTL_GWDRM_MAP GWDRM_NT_CTL(1)         /* struct gwdrm_req_map */
#define IOCTL_GWDRM_UNMAP GWDRM_NT_CTL(2)       /* struct gwdrm_req_unmap */
#define IOCTL_GWDRM_INFO GWDRM_NT_CTL(3)        /* struct gwdrm_req_info */
#define IOCTL_GWDRM_SND GWDRM_NT_CTL(4)         /* GWSND_REQ and its data (SND/GWSND.H), in and out */

/* ---- Windows 95, 98, ME: GPUWIN.386 (\\.\GPUWIN.VXD) DeviceIoControl
 * codes, the same requests ------------------------------------------- */
#define GWDRM_VXD_OPEN 0x900u                   /* out: struct gwdrm_req_open */
#define GWDRM_VXD_IOCTL 0x901u
#define GWDRM_VXD_MAP 0x902u
#define GWDRM_VXD_UNMAP 0x903u
#define GWDRM_VXD_INFO 0x904u

/* the requests: fixed-size fields, the same layout for 32- and 64-bit
 * processes */
struct gwdrm_req_open {
	unsigned int adapter;
	unsigned int file;                      /* out (Windows 9x): the file's number */
};

struct gwdrm_req_ioctl {
	unsigned int cmd;                       /* DRM_IOCTL_* as on Linux */
	int result;                             /* out: 0 or -errno */
	unsigned long long arg;                 /* the argument's address in the process */
	unsigned int file;                      /* Windows 9x */
	unsigned int pad;
};

struct gwdrm_req_map {
	unsigned long long offset;              /* from the driver's MMAP ioctl */
	unsigned long long size;
	unsigned long long addr;                /* out: where the process sees it */
	int result;                             /* out: 0 or -errno */
	unsigned int file;                      /* Windows 9x */
};

struct gwdrm_req_unmap {
	unsigned long long addr;
	int result;
	unsigned int file;                      /* Windows 9x */
};

/* the adapter behind a file: what libdrm reads from sysfs on Linux */
struct gwdrm_req_info {
	unsigned int adapter;                   /* out */
	unsigned int file;                      /* Windows 9x */
	unsigned short vendor, device, subvendor, subdevice;
	unsigned char revision, bus, dev, func;
	char driver[16];                        /* the Linux driver: "amdgpu", "i915", ... */
	int result;
	unsigned int pad;
};

#endif /* GPUWIN_GWDRMIO_H */
