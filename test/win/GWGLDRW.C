/*
 * GWGLDRW.EXE - does the GPU draw? OpenGL pictures with known pixels: clears,
 * a coloured triangle through the fixed pipeline and through GLSL, a texture,
 * the depth test, blending, the scissor and an index buffer, each read back
 * and compared. Every step waits for the GPU (glFinish) and is reported on
 * its own, so "the commands were taken" and "the picture is right" are two
 * lines. Console, COM1 and C:\GWGLDRW.LOG. GWGLDRW <seconds>: a turning
 * cube-like scene for that long and the frames per second.
 *
 * Build: i686-w64-mingw32-gcc -O2 -x c GWGLDRW.C -o GWGLDRW.EXE -lopengl32 -lgdi32
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

#define W 320
#define H 240

static FILE *logf;
static HANDLE com = INVALID_HANDLE_VALUE;
static int passed, failed;

static void print(const char *f, ...)
{
	char b[512];
	DWORD n;
	va_list ap;

	va_start(ap, f);
	vsnprintf(b, sizeof(b), f, ap);
	va_end(ap);
	fputs(b, stdout);
	fflush(stdout);
	if (logf) {
		fputs(b, logf);
		fflush(logf);
	}
	if (com != INVALID_HANDLE_VALUE)
		WriteFile(com, b, strlen(b), &n, NULL);
}

static int near_(unsigned char a, int b)
{
	int d = (int)a - b;

	return d >= -3 && d <= 3;
}

/* the pixel at x, y (from the bottom left) is r, g, b */
static void want(int x, int y, int r, int g, int b, const char *what)
{
	unsigned char p[4] = { 0xee, 0xee, 0xee, 0xee };
	int ok;

	glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
	ok = near_(p[0], r) && near_(p[1], g) && near_(p[2], b);
	ok ? passed++ : failed++;
	print("%s %s: %d,%d is %02x%02x%02x, should be %02x%02x%02x\n", ok ? "ok  " : "FAIL", what, x, y,
	      p[0], p[1], p[2], r, g, b);
}

static void step(const char *what)
{
	DWORD t = GetTickCount();
	GLenum e;

	glFinish();
	e = glGetError();
	print("done %s: %lu ms, error %x\n", what, (unsigned long)(GetTickCount() - t), e);
}

typedef unsigned int (APIENTRY *CreateShader_t)(GLenum);
typedef void (APIENTRY *ShaderSource_t)(unsigned int, int, const char **, const int *);
typedef void (APIENTRY *U1_t)(unsigned int);
typedef void (APIENTRY *U2_t)(unsigned int, unsigned int);
typedef unsigned int (APIENTRY *U0_t)(void);
typedef void (APIENTRY *GetIv_t)(unsigned int, GLenum, int *);
typedef void (APIENTRY *GetLog_t)(unsigned int, int, int *, char *);

static unsigned int program(const char *vs, const char *fs)
{
#define P(t, v, n) t v = (t)wglGetProcAddress(n)
	P(CreateShader_t, mk, "glCreateShader");
	P(ShaderSource_t, src, "glShaderSource");
	P(U1_t, comp, "glCompileShader");
	P(U0_t, mkp, "glCreateProgram");
	P(U2_t, att, "glAttachShader");
	P(U1_t, link, "glLinkProgram");
	P(GetIv_t, iv, "glGetProgramiv");
	P(GetLog_t, lg, "glGetProgramInfoLog");
	unsigned int p, s[2];
	char b[400];
	int i, ok = 0;

	if (!mk || !src || !comp || !mkp || !att || !link || !iv)
		return 0;
	s[0] = mk(0x8B31);
	s[1] = mk(0x8B30);
	src(s[0], 1, &vs, NULL);
	src(s[1], 1, &fs, NULL);
	p = mkp();
	for (i = 0; i < 2; i++) {
		comp(s[i]);
		att(p, s[i]);
	}
	link(p);
	iv(p, 0x8B82, &ok);
	if (!ok) {
		b[0] = 0;
		if (lg)
			lg(p, sizeof(b), NULL, b);
		print("link: %s\n", b);
		return 0;
	}
	return p;
}

static void tri(float x0, float y0, float x1, float y1, float x2, float y2, float z)
{
	glBegin(GL_TRIANGLES);
	glVertex3f(x0, y0, z);
	glVertex3f(x1, y1, z);
	glVertex3f(x2, y2, z);
	glEnd();
}

static void quad(float x0, float y0, float x1, float y1, float z)
{
	glBegin(GL_QUADS);
	glTexCoord2f(0, 0);
	glVertex3f(x0, y0, z);
	glTexCoord2f(1, 0);
	glVertex3f(x1, y0, z);
	glTexCoord2f(1, 1);
	glVertex3f(x1, y1, z);
	glTexCoord2f(0, 1);
	glVertex3f(x0, y1, z);
	glEnd();
}

static void tests(void)
{
	static unsigned char tex[64 * 64 * 4];
	static const float v[] = { -1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0 };
	static const unsigned short ix[] = { 0, 1, 2, 0, 2, 3 };
	U1_t use = (U1_t)wglGetProcAddress("glUseProgram");
	unsigned int p, t;
	int x, y;

	glViewport(0, 0, W, H);
	glDisable(GL_DITHER);
	glClearColor(1.0f, 0.5f, 0.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	step("clear");
	want(W / 2, H / 2, 255, 128, 0, "clear");
	want(1, H - 2, 255, 128, 0, "clear, corner");

	glColor3f(0, 0, 1);
	tri(-0.5f, -0.5f, 0.5f, -0.5f, 0, 0.5f, 0);
	step("triangle");
	want(W / 2, H / 2, 0, 0, 255, "triangle, inside");
	want(W / 4 + 2, H * 3 / 4 - 4, 255, 128, 0, "triangle, outside");

	glBegin(GL_TRIANGLES);
	glColor3f(1, 0, 0);
	glVertex2f(-1, -1);
	glColor3f(1, 0, 0);
	glVertex2f(3, -1);
	glColor3f(0, 0, 1);
	glVertex2f(-1, 3);
	glEnd();
	step("colours between corners");
	want(W / 2, H / 2, 191, 0, 64, "a quarter of the way");
	want(W / 2, H - 1, 128, 0, 127, "half the way");

	for (y = 0; y < 64; y++)
		for (x = 0; x < 64; x++) {
			unsigned char *q = tex + (y * 64 + x) * 4;

			q[0] = x < 32 ? 255 : 0;
			q[1] = y < 32 ? 255 : 0;
			q[2] = 32;
			q[3] = 255;
		}
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, tex);
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glEnable(GL_TEXTURE_2D);
	quad(-1, -1, 1, 1, 0);
	step("texture");
	want(W / 4, H / 4, 255, 255, 32, "texture, lower left");
	want(W * 3 / 4, H / 4, 0, 255, 32, "texture, lower right");
	want(W / 4, H * 3 / 4, 255, 0, 32, "texture, upper left");
	want(W * 3 / 4, H * 3 / 4, 0, 0, 32, "texture, upper right");
	glDisable(GL_TEXTURE_2D);

	glClearDepth(1.0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	glEnable(GL_DEPTH_TEST);
	glColor3f(0, 1, 0);
	quad(-0.5f, -0.5f, 0.5f, 0.5f, -0.5f);		/* near */
	glColor3f(1, 0, 0);
	quad(-1, -1, 1, 0.25f, 0.5f);			/* far */
	glDisable(GL_DEPTH_TEST);
	step("depth");
	want(W / 2, H / 2, 0, 255, 0, "depth, near in front");
	want(8, 8, 255, 0, 0, "depth, far beside it");
	want(8, H - 8, 255, 128, 0, "depth, background");

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glColor4f(1, 1, 1, 0.5f);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	quad(-1, -1, 1, 1, 0);
	glDisable(GL_BLEND);
	step("blend");
	want(W / 2, H / 2, 128, 128, 128, "blend");

	glEnable(GL_SCISSOR_TEST);
	glScissor(10, 10, 20, 20);
	glColor3f(1, 1, 0);
	quad(-1, -1, 1, 1, 0);
	glDisable(GL_SCISSOR_TEST);
	step("scissor");
	want(20, 20, 255, 255, 0, "scissor, inside");
	want(40, 40, 128, 128, 128, "scissor, outside");

	glEnableClientState(GL_VERTEX_ARRAY);
	glVertexPointer(3, GL_FLOAT, 0, v);
	glColor3f(0, 0.5f, 1);
	glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, ix);
	step("indexed");
	want(5, 5, 0, 128, 255, "indexed, first triangle");
	want(W - 6, H - 5, 0, 128, 255, "indexed, second triangle");
	glDisableClientState(GL_VERTEX_ARRAY);

	p = program("varying vec2 t; void main() { t = gl_Vertex.xy * 0.5 + 0.5; gl_Position = gl_Vertex; }",
		    "varying vec2 t; void main() { float d = distance(t, vec2(0.5)); "
		    "gl_FragColor = d < 0.25 ? vec4(t.x, 1.0, 0.0, 1.0) : vec4(0.0, 0.0, t.y, 1.0); }");
	if (p && use) {
		use(p);
		quad(-1, -1, 1, 1, 0);
		use(0);
		step("GLSL");
		want(W / 2, H / 2, 128, 255, 0, "GLSL, circle");
		want(W / 2, H - 1, 0, 0, 255, "GLSL, outside");
	} else {
		print("SKIP GLSL: not there\n");
	}
}

static void run(HDC dc, int seconds)
{
	DWORD t0 = GetTickCount(), t;
	unsigned int n = 0;

	do {
		float a = (GetTickCount() - t0) * 0.09f;

		glClearColor(0.1f, 0.1f, 0.2f, 1);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glLoadIdentity();
		glRotatef(a, 0, 0, 1);
		glColor3f(1, 0.4f, 0.1f);
		quad(-0.5f, -0.5f, 0.5f, 0.5f, 0);
		glColor3f(0.2f, 0.8f, 1);
		tri(-0.4f, -0.4f, 0.4f, -0.4f, 0, 0.5f, 0);
		SwapBuffers(dc);
		n++;
		t = GetTickCount() - t0;
	} while (t < (DWORD)seconds * 1000);
	glLoadIdentity();
	print("frames: %u in %lu ms\n", n, (unsigned long)t);
}

int main(int argc, char **argv)
{
	PIXELFORMATDESCRIPTOR pfd;
	WNDCLASSA wc;
	MSG m;
	HWND w;
	HDC dc;
	HGLRC rc;
	int pf;

	logf = fopen("C:\\GWGLDRW.LOG", "w");
	com = CreateFileA("COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	memset(&wc, 0, sizeof(wc));
	wc.lpfnWndProc = DefWindowProcA;
	wc.hInstance = GetModuleHandleA(NULL);
	wc.lpszClassName = "GWGLDRW";
	RegisterClassA(&wc);
	w = CreateWindowA("GWGLDRW", "GPUWIN: does the GPU draw?", WS_POPUP | WS_VISIBLE, 60, 60, W, H, NULL,
			  NULL, wc.hInstance, NULL);
	while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
		DispatchMessageA(&m);
	dc = GetDC(w);
	memset(&pfd, 0, sizeof(pfd));
	pfd.nSize = sizeof(pfd);
	pfd.nVersion = 1;
	pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	pfd.iPixelType = PFD_TYPE_RGBA;
	pfd.cColorBits = 32;
	pfd.cDepthBits = 24;
	pf = ChoosePixelFormat(dc, &pfd);
	if (pf <= 0 || !SetPixelFormat(dc, pf, &pfd) || !(rc = wglCreateContext(dc)) || !wglMakeCurrent(dc, rc)) {
		print("FAIL no context (pixel format %d, error %lu)\nRESULT pass=0 fail=1\n", pf, (unsigned long)GetLastError());
		return 1;
	}
	print("GL_RENDERER: %s\n", (const char *)glGetString(GL_RENDERER));
	print("GL_VERSION: %s\n", (const char *)glGetString(GL_VERSION));
	tests();
	SwapBuffers(dc);
	if (argc > 1)
		run(dc, atoi(argv[1]));
	wglMakeCurrent(NULL, NULL);
	wglDeleteContext(rc);
	print("RESULT pass=%d fail=%d\n", passed, failed);
	if (logf)
		fclose(logf);
	return failed != 0;
}
