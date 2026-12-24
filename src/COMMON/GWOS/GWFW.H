/*
 * GPUWIN - the firmware package (GPUWIN.FW, tools/MKFW.PY): a blob by the
 * name request_firmware asks for. Shared by the OS backends.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_GWFW_H
#define GPUWIN_GWFW_H

static inline gw_u32 gwfw_le32(const unsigned char *p)
{
	return p[0] | (gw_u32)p[1] << 8 | (gw_u32)p[2] << 16 | (gw_u32)p[3] << 24;
}

/* 0 and the blob's place in the package, -1 if the package or the name is
 * not there */
static inline int gwfw_find(const void *pkg, gw_size pkg_size, const char *name, void **data, gw_size *size)
{
	const unsigned char *p = pkg;
	gw_u32 n, i, off, len;
	int j;

	if (!p || pkg_size < 16 || p[0] != 'G' || p[1] != 'W' || p[2] != 'F' || p[3] != 'W' || gwfw_le32(p + 4) != 1)
		return -1;
	n = gwfw_le32(p + 8);
	if (16 + (gw_size)n * 64 > pkg_size)
		return -1;
	for (i = 0; i < n; i++) {
		const unsigned char *e = p + 16 + i * 64;

		for (j = 0; j < 56 && e[j] && e[j] == (unsigned char)name[j]; j++)
			;
		if (j == 56 || e[j] != (unsigned char)name[j])
			continue;
		off = gwfw_le32(e + 56);
		len = gwfw_le32(e + 60);
		if ((gw_size)off + len > pkg_size)
			return -1;
		*data = (void *)(p + off);
		*size = len;
		return 0;
	}
	return -1;
}

#endif /* GPUWIN_GWFW_H */
