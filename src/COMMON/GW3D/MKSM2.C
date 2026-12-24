/*
 * MKSM2.C - assembles Direct3D 9 shaders (D3DAssemble of D3DCOMPILER_47.DLL,
 * Microsoft's or Wine's) and prints them as C arrays; used by MKSH.PY.
 *   MKSM2 <file> <array> [<file> <array>]...
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <stdio.h>
typedef struct IDB { struct { HRESULT (WINAPI *qi)(void*,void*,void**); ULONG (WINAPI *ar)(void*); ULONG (WINAPI *rel)(void*);
 void *(WINAPI *ptr)(void*); SIZE_T (WINAPI *size)(void*);} *v; } IDB;
typedef HRESULT (WINAPI *ASM)(const void*,SIZE_T,const char*,const void*,void*,UINT,IDB**,IDB**);
int main(int c, char **a)
{
    HMODULE m = LoadLibraryA("d3dcompiler_47.dll"); ASM f = (ASM)GetProcAddress(m, "D3DAssemble");
    int i; printf("/* the shaders of GW3DD9.C as bytecode, assembled from GW3D.VSA and GW3D.PSA */\n");
    for (i = 1; i < c; i += 2) {
        static char t[65536]; FILE *h = fopen(a[i], "rb"); size_t n = fread(t, 1, 65535, h); IDB *b = 0, *e = 0; HRESULT r;
        fclose(h); t[n] = 0; r = f(t, n, a[i], 0, 0, 0, &b, &e);
        if (r < 0 || !b) { fprintf(stderr, "%s: %08lx %s\n", a[i], (long)r, e ? (char *)e->v->ptr(e) : ""); return 1; }
        { DWORD *d = b->v->ptr(b); SIZE_T k, z = b->v->size(b) / 4; printf("static const DWORD %s[] = {", a[i + 1]);
          for (k = 0; k < z; k++) printf("%s0x%08lX%s", k % 8 ? " " : "\n    ", (long)d[k], k + 1 < z ? "," : ""); printf("\n};\n"); }
    }
    return 0;
}
