/*
 * MKDXBC.C - compiles GW3D.HLSL with the D3DCOMPILER_47.DLL of the machine
 * that builds (Windows, or Wine: it has one of its own) and writes the
 * shaders as C arrays. MKDXBC <GW3D.HLSL> <GW3DDXBC.H>
 * By ages2001, part of GPUWIN. SPDX-License-Identifier: GPL-2.0-or-later
 */
#define COBJMACROS
#include <windows.h>
#include <d3dcompiler.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    static const char *const w[4][3] = { { "vs", "vs_4_0", "dx_vs40" }, { "ps", "ps_4_0", "dx_ps40" },
                                         { "vs", "vs_5_0", "dx_vs50" }, { "ps", "ps_5_0", "dx_ps50" } };
    static char src[65536];
    pD3DCompile comp = (pD3DCompile)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile");
    FILE *f = argc > 2 ? fopen(argv[1], "rb") : NULL;
    size_t n, k;
    int i;
    if (!f || !comp) { fprintf(stderr, "MKDXBC <GW3D.HLSL> <GW3DDXBC.H>\n"); return 1; }
    n = fread(src, 1, sizeof(src), f);
    fclose(f);
    f = fopen(argv[2], "wb");
    fprintf(f, "/* GW3D.HLSL compiled (MKDXBC.C); do not edit. SPDX-License-Identifier: GPL-2.0-or-later */\r\n");
    for (i = 0; i < 4; i++) {
        ID3DBlob *b = NULL, *e = NULL;
        const unsigned char *p;
        HRESULT h = comp(src, n, "GW3D.HLSL", NULL, NULL, w[i][0], w[i][1], D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
        if (e) fprintf(stderr, "%s", (char *)ID3D10Blob_GetBufferPointer(e));
        if (FAILED(h)) { fprintf(stderr, "%s: %08lx\n", w[i][1], h); return 1; }
        p = ID3D10Blob_GetBufferPointer(b);
        fprintf(f, "static const DWORD %s[] = {", w[i][2]);
        for (k = 0; k < ID3D10Blob_GetBufferSize(b); k += 4)
            fprintf(f, "%s0x%08lx,", k % 32 ? " " : "\r\n    ", *(const unsigned long *)(p + k));
        fprintf(f, "\r\n};\r\n");
        printf("%s %s: %u bytes\n", w[i][1], w[i][2], (unsigned)ID3D10Blob_GetBufferSize(b));
    }
    fclose(f);
    return 0;
}
