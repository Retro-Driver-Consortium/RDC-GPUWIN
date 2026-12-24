/*
 * GPUWIN GWLLVM - what a static LLVM wants from zlib, for the software
 * OpenGL and Vulkan drivers (llvmpipe, lavapipe). LLVM calls it for
 * compressed debug sections in object files, which a JIT neither writes nor
 * reads: every call reports an error, and LLVM goes on without compression.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define Z_STREAM_ERROR (-2)

typedef unsigned char Bytef;
typedef unsigned long uLong;

int compress2(Bytef *dst, uLong *dlen, const Bytef *src, uLong slen, int level)
{
    (void)dst;
    (void)src;
    (void)slen;
    (void)level;
    *dlen = 0;
    return Z_STREAM_ERROR;
}

uLong compressBound(uLong n)
{
    return n + (n >> 12) + (n >> 14) + (n >> 25) + 13;
}

int uncompress(Bytef *dst, uLong *dlen, const Bytef *src, uLong slen)
{
    (void)dst;
    (void)src;
    (void)slen;
    *dlen = 0;
    return Z_STREAM_ERROR;
}

/* the CRC itself is real: LLVM also names things by it */
uLong crc32(uLong crc, const Bytef *p, unsigned n)
{
    int i;

    if (!p)
        return 0;
    crc = ~crc & 0xFFFFFFFFUL;
    while (n--) {
        crc ^= *p++;
        for (i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
    }
    return ~crc & 0xFFFFFFFFUL;
}
