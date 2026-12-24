/*
 * GW3D.H - shared by the parts of GW3D.EXE (WVB3D.EXE in WINVBE), the 3D
 * test: one scene drawn through every 3D interface of Windows.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GW3D_H
#define GW3D_H

#ifdef GW3D_WINVBE
#define APP_NAME "WVB3D"
#define APP_TITLE "WINVBE 3D Test"
#define APP_MAKER "WINVBE"
#else
#define APP_NAME "GW3D"
#define APP_TITLE "GPUWIN 3D Test"
#define APP_MAKER "GPUWIN"
#endif

#ifndef RC_INVOKED
/* the scene: a cube with a texture inside a ring, both lit from the front */
typedef struct { float x, y, z, nx, ny, nz, u, v; } VTX;
#define NCUBE 24
#define NCUBEI 36
#define RINGN 40
#define RINGM 16
#define NRING ((RINGN + 1) * (RINGM + 1))
#define NRINGI (RINGN * RINGM * 6)
#define TEXN 64
extern VTX cube[NCUBE], ring[NRING];
extern WORD cubei[NCUBEI], ringi[NRINGI];
extern DWORD tex[TEXN * TEXN];          /* 0xAARRGGBB */

/* matrices: 16 floats, element [column * 4 + row] for column vectors as
   OpenGL has them - the same memory as Direct3D's rows for row vectors */
void m_mul(float *o, const float *a, const float *b);   /* o = a * b: b first */
void m_persp(float *o, float aspect, int z01, int flipy);
void m_model(float *o, float t, int which);             /* which: 0 cube, 1 ring */
float m_sin(float x);
float m_cos(float x);
#define LX 0.324443f                    /* towards the light, for the eye */
#define LY 0.486664f
#define LZ 0.811107f
#define CLEAR_R 0.055f
#define CLEAR_G 0.070f
#define CLEAR_B 0.135f

/* the window of the scene that runs */
extern HWND view;
extern int vw, vh, vsync;
/* what the scene reports: the interface with its version, the device, more */
extern char l_api[256], l_dev[256], l_note[256];
void say(char *line, const char *fmt, ...);             /* 255 characters */
void note(const char *fmt, ...);                        /* a line of the log */
/* why the drivers which calculate with the processor (OpenGL 4.6, Vulkan,
   Direct3D 9) do not run here; NULL: they do */
const char *simd_why(void);

typedef struct {
    int (*start)(void);                 /* 1: it runs; 0: l_note says why not */
    int (*frame)(float t);              /* 0: it stopped working */
    void (*stop)(void);                 /* also after a failed start */
} SCENE;
extern const SCENE s_gl1, s_gl2, s_gl4, s_gles, s_vk, s_opencl, s_ddraw, s_d3d3, s_d3d5, s_d3d6, s_d3d7, s_d3d8, s_d3d9, s_d3d10, s_d3d11, s_d3d12, s_openal;

int slen(const char *s);
int same(const char *a, const char *b);
const char *sfind(const char *s, const char *what);
int num(const char **s);                /* digits at *s, which moves on */
#endif

#define IDD_MAIN 100
#define IDI_APP 1
#define IDC_VIEW 500
#define IDC_FULL 501
#define IDC_VSYNC 502
#define IDC_ALL 503
#define IDC_SAVE 504
#define IDC_LOG 510

#endif
