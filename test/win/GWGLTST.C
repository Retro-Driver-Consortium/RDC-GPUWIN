/*
 * GWGLTST.EXE - OpenGL through GPUWIN: a window, a WGL context on the
 * system's opengl32.dll (Mesa's, next to the program), the driver's
 * strings, a clear and a read-back. Output to the console, the debugger,
 * COM1 (a test machine's serial log: kept even if the machine stops) and
 * C:\GWGLTST.LOG; as GWGLOFF.EXE it powers the machine off when done.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

static FILE *logf;
static HANDLE com = INVALID_HANDLE_VALUE;
static int passed, failed;

static void print(const char *f, ...)
{
	char b[1024];
	va_list ap;

	va_start(ap, f);
	vsnprintf(b, sizeof(b), f, ap);
	va_end(ap);
	fputs(b, stdout);
	if (logf) {
		fputs(b, logf);
		fflush(logf);
	}
	OutputDebugStringA(b);
	if (com != INVALID_HANDLE_VALUE) {
		DWORD n;

		WriteFile(com, b, (DWORD)strlen(b), &n, NULL);
	}
}

static void check(int ok, const char *what)
{
	ok ? passed++ : failed++;
	print("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static void poweroff(void)
{
	HANDLE tok;
	TOKEN_PRIVILEGES tp;

	if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
		LookupPrivilegeValueA(NULL, "SeShutdownPrivilege", &tp.Privileges[0].Luid);
		tp.PrivilegeCount = 1;
		tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
		AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
		CloseHandle(tok);
	}
	ExitWindowsEx(EWX_POWEROFF | EWX_FORCE, 0);
}

int main(void)
{
	PIXELFORMATDESCRIPTOR pfd;
	WNDCLASSA wc;
	HWND w;
	HDC dc;
	HGLRC rc;
	int pf;
	unsigned char px[4] = { 0 };
	char me[MAX_PATH];
	const char *s;

	logf = fopen("C:\\GWGLTST.LOG", "w");
	com = CreateFileA("COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	memset(&wc, 0, sizeof(wc));
	wc.lpfnWndProc = DefWindowProcA;
	wc.hInstance = GetModuleHandleA(NULL);
	wc.lpszClassName = "GWGLTST";
	RegisterClassA(&wc);
	w = CreateWindowA("GWGLTST", "GPUWIN OpenGL test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 320, 240, NULL,
			  NULL, wc.hInstance, NULL);
	dc = GetDC(w);
	memset(&pfd, 0, sizeof(pfd));
	pfd.nSize = sizeof(pfd);
	pfd.nVersion = 1;
	pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	pfd.iPixelType = PFD_TYPE_RGBA;
	pfd.cColorBits = 32;
	pfd.cDepthBits = 24;
	pf = ChoosePixelFormat(dc, &pfd);
	check(pf > 0 && SetPixelFormat(dc, pf, &pfd), "pixel format");
	rc = wglCreateContext(dc);
	check(rc != NULL, "wglCreateContext");
	if (rc && wglMakeCurrent(dc, rc)) {
		check(1, "wglMakeCurrent");
		s = (const char *)glGetString(GL_VENDOR);
		print("GL_VENDOR: %s\n", s ? s : "(none)");
		s = (const char *)glGetString(GL_RENDERER);
		print("GL_RENDERER: %s\n", s ? s : "(none)");
		/* a GPU driver: not Mesa's software, D3D12 or Zink screens, not GDI */
		check(s && !strstr(s, "llvmpipe") && !strstr(s, "softpipe") && !strstr(s, "GDI Generic") &&
		      !strstr(s, "D3D12") && !strstr(s, "zink"), "renderer is the GPU");
		s = (const char *)glGetString(GL_VERSION);
		print("GL_VERSION: %s\n", s ? s : "(none)");
		check(s != NULL, "GL_VERSION");
		glViewport(0, 0, 320, 240);
		glClearColor(1.0f, 0.5f, 0.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		glFinish();
		glReadPixels(160, 120, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
		print("clear read back: %02x %02x %02x %02x, error %x\n", px[0], px[1], px[2], px[3], glGetError());
		check(px[0] == 0xff && px[1] >= 0x7f && px[1] <= 0x80 && px[2] == 0, "clear color read back");
		print("step: SwapBuffers\n");
		SwapBuffers(dc);
		print("step: wglMakeCurrent(NULL)\n");
		wglMakeCurrent(NULL, NULL);
		print("step: wglDeleteContext\n");
		wglDeleteContext(rc);
		print("step: done\n");
	} else {
		check(0, "wglMakeCurrent");
	}
	print("RESULT pass=%d fail=%d\n", passed, failed);
	if (logf)
		fclose(logf);
	GetModuleFileNameA(NULL, me, sizeof(me));
	if (strstr(me, "GWGLOFF"))
		poweroff();
	return failed != 0;
}
