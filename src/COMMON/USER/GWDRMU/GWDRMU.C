/*
 * GPUWIN GWDRMU - the user-mode side of GWDRM (GWDRMU.H).
 *
 * Only Win32 calls every NT version has (CreateFileA, DeviceIoControl,
 * CloseHandle), so the library runs from NT 3.1 on.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../../GWOS/GWDRMIO.H"
#include "GWDRMU.H"

#define GWDRMU_MAX_FD 64
#define GWDRMU_MAX_MAPS 4096

int gwdrmu_errno;

static HANDLE gwdrmu_fd[GWDRMU_MAX_FD];
static struct { void *addr; int fd; LONG taken; } gwdrmu_maps[GWDRMU_MAX_MAPS];

static HANDLE gwdrmu_handle(int fd)
{
	fd -= GWDRMU_FD_BASE;
	if (fd < 0 || fd >= GWDRMU_MAX_FD || !gwdrmu_fd[fd]) {
		gwdrmu_errno = 9;       /* EBADF */
		return NULL;
	}
	return gwdrmu_fd[fd];
}

/* METHOD_NEITHER: the request is read and written in place. The device is
 * opened FILE_FLAG_OVERLAPPED: on a synchronous handle Windows lets in one
 * request at a time, and a thread that waits for a fence would keep out the
 * one that submits the work it waits for (Direct3D 12 stopped after its first
 * picture). The driver ends each request before the call returns. */
static int gwdrmu_send(HANDLE h, DWORD code, void *req, DWORD len)
{
	OVERLAPPED o;
	DWORD got = 0;

	ZeroMemory(&o, sizeof(o));
	if (!DeviceIoControl(h, code, req, len, NULL, 0, &got, &o) &&
	    (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult(h, &o, &got, TRUE))) {
		gwdrmu_errno = 5;       /* EIO */
		return -1;
	}
	return 0;
}

int gwdrmu_open(unsigned int adapter)
{
	char name[16] = "\\\\.\\GPUWIN0";
	HANDLE h;
	int fd;

	if (adapter > 9) {
		gwdrmu_errno = 19;      /* ENODEV */
		return -1;
	}
	name[10] = (char)('0' + adapter);
	for (fd = 0; fd < GWDRMU_MAX_FD && gwdrmu_fd[fd]; fd++)
		;
	if (fd == GWDRMU_MAX_FD) {
		gwdrmu_errno = 24;      /* EMFILE */
		return -1;
	}
	h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
			FILE_FLAG_OVERLAPPED, NULL);
	if (h == INVALID_HANDLE_VALUE) {
		gwdrmu_errno = 19;      /* ENODEV */
		return -1;
	}
	gwdrmu_fd[fd] = h;
	return fd + GWDRMU_FD_BASE;
}

int gwdrmu_dup(int fd)
{
	HANDLE h = gwdrmu_handle(fd), d;
	int n;

	if (!h)
		return -1;
	for (n = 0; n < GWDRMU_MAX_FD && gwdrmu_fd[n]; n++)
		;
	if (n == GWDRMU_MAX_FD) {
		gwdrmu_errno = 24;      /* EMFILE */
		return -1;
	}
	/* the same file object: the same DRM file, handles and all */
	if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
		gwdrmu_errno = 24;
		return -1;
	}
	gwdrmu_fd[n] = d;
	return n + GWDRMU_FD_BASE;
}

int gwdrmu_info(int fd, struct gwdrm_req_info *info)
{
	HANDLE h = gwdrmu_handle(fd);

	if (!h)
		return -1;
	ZeroMemory(info, sizeof(*info));
	if (gwdrmu_send(h, IOCTL_GWDRM_INFO, info, sizeof(*info)))
		return -1;
	if (info->result) {
		gwdrmu_errno = -info->result;
		return -1;
	}
	return 0;
}

int gwdrmu_ioctl(int fd, unsigned long cmd, void *arg)
{
	struct gwdrm_req_ioctl r;
	HANDLE h = gwdrmu_handle(fd);

	if (!h)
		return -9;              /* EBADF */
	ZeroMemory(&r, sizeof(r));
	r.cmd = (unsigned int)cmd;
	r.arg = (ULONG_PTR)arg;
	if (gwdrmu_send(h, IOCTL_GWDRM_IOCTL, &r, sizeof(r)))
		return -5;              /* EIO */
	return r.result < 0 ? r.result : 0;
}

void *gwdrmu_mmap(size_t len, int fd, unsigned long long offset)
{
	struct gwdrm_req_map r;
	HANDLE h = gwdrmu_handle(fd);
	int i;

	if (!h)
		return GWDRMU_MAP_FAILED;
	/* a free place, taken with one instruction: threads map at the same time */
	for (i = 0; i < GWDRMU_MAX_MAPS; i++)
		if (!gwdrmu_maps[i].addr && !InterlockedExchange(&gwdrmu_maps[i].taken, 1))
			break;
	if (i == GWDRMU_MAX_MAPS) {
		gwdrmu_errno = 12;      /* ENOMEM */
		return GWDRMU_MAP_FAILED;
	}
	ZeroMemory(&r, sizeof(r));
	r.offset = offset;
	r.size = len;
	if (gwdrmu_send(h, IOCTL_GWDRM_MAP, &r, sizeof(r))) {
		gwdrmu_maps[i].taken = 0;
		return GWDRMU_MAP_FAILED;
	}
	if (r.result || !r.addr) {
		gwdrmu_maps[i].taken = 0;
		gwdrmu_errno = r.result ? -r.result : 12;
		return GWDRMU_MAP_FAILED;
	}
	gwdrmu_maps[i].fd = fd;
	gwdrmu_maps[i].addr = (void *)(ULONG_PTR)r.addr;
	return gwdrmu_maps[i].addr;
}

int gwdrmu_munmap(void *addr, size_t len)
{
	struct gwdrm_req_unmap r;
	int i, fd;

	(void)len;
	for (i = 0; i < GWDRMU_MAX_MAPS && gwdrmu_maps[i].addr != addr; i++)
		;
	if (!addr || i == GWDRMU_MAX_MAPS) {
		gwdrmu_errno = 22;      /* EINVAL */
		return -1;
	}
	ZeroMemory(&r, sizeof(r));
	r.addr = (ULONG_PTR)addr;
	fd = gwdrmu_maps[i].fd;
	/* the place first: the address may be another thread's as soon as it is free */
	gwdrmu_maps[i].addr = NULL;
	gwdrmu_maps[i].taken = 0;
	if (gwdrmu_handle(fd) && gwdrmu_send(gwdrmu_handle(fd), IOCTL_GWDRM_UNMAP, &r,
								 sizeof(r)) == 0 && r.result)
		gwdrmu_errno = -r.result;
	return r.result ? -1 : 0;
}

int gwdrmu_close(int fd)
{
	HANDLE h = gwdrmu_handle(fd);
	int i;

	if (!h)
		return -1;
	for (i = 0; i < GWDRMU_MAX_MAPS; i++)
		if (gwdrmu_maps[i].addr && gwdrmu_maps[i].fd == fd) {
			gwdrmu_maps[i].addr = NULL;     /* the device unmaps them with the handle */
			gwdrmu_maps[i].taken = 0;
		}
	CloseHandle(h);
	gwdrmu_fd[fd - GWDRMU_FD_BASE] = NULL;
	return 0;
}
