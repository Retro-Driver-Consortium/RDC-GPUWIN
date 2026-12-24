/*
 * src/COMMON/MESA/GWPACE.C - pictures in step with the monitor, for the
 * drivers that show them with GDI: OpenGL's swap interval and Vulkan's FIFO
 * (copied into the Mesa tree as src/util/gw_pace.c by PATCH.PY).
 *
 * The time of a picture comes from the display driver where that is
 * GPUWIN's or WINVBE's (GWESC_VBLANK: to the nanosecond, and with the
 * moment of the last vertical blank, so that the copy starts in the blank),
 * else from the refresh rate of the mode. The waiting is done here, not in
 * the driver: a driver that waits stops all drawing on the screen.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GW_PACE_H              /* D3D9.DLL includes this file */
#include "gw_pace.h"
#endif

static int64_t freq;

static int64_t
clock_now(void)
{
   LARGE_INTEGER t;

   QueryPerformanceCounter(&t);
   return t.QuadPart;
}

/* Sleep() to the millisecond instead of to the 10 or 15 of the system clock */
static void
fine_clock(void)
{
   static int done;
   UINT (WINAPI *begin)(UINT);
   HMODULE m;

   if (done)
      return;
   done = 1;
   m = LoadLibraryA("WINMM.DLL");
   begin = m ? (UINT (WINAPI *)(UINT))(void *)GetProcAddress(m, "timeBeginPeriod") : NULL;
   if (begin)
      begin(1);
}

static void
ask(struct gw_pace *p, HDC dc)
{
   GW_VBLANK v;
   DEVMODEA m;
   int hz = 0;

   memset(&v, 0, sizeof(v));
   if (ExtEscape(dc, GWESC_VBLANK, 0, NULL, sizeof(v), (LPSTR)&v) > 0 && v.size == sizeof(v) &&
       v.period_ns > 500000 && v.period_ns < 100000000) {
      p->period = (int64_t)v.period_ns * freq / 1000000000;
      p->phase = v.last;
      return;
   }
   p->phase = 0;
   hz = GetDeviceCaps(dc, 116 /* VREFRESH */);
   if (hz <= 1 || hz > 2000) {
      /* (not in the USER32.DLL of NT 3.1) */
      BOOL (WINAPI *settings)(LPCSTR, DWORD, DEVMODEA *) = (BOOL (WINAPI *)(LPCSTR, DWORD, DEVMODEA *))(void *)
         GetProcAddress(GetModuleHandleA("USER32.DLL"), "EnumDisplaySettingsA");

      memset(&m, 0, sizeof(m));
      m.dmSize = sizeof(m);
      if (settings && settings(NULL, (DWORD)-1 /* ENUM_CURRENT_SETTINGS */, &m))
         hz = m.dmDisplayFrequency;
   }
   if (hz <= 1 || hz > 2000)
      hz = 60;
   p->period = freq / hz;
}

void
gw_pace(struct gw_pace *p, HDC dc, unsigned interval)
{
   int64_t now, left;

   if (!interval)
      return;
   if (!freq) {
      LARGE_INTEGER f;

      QueryPerformanceFrequency(&f);
      freq = f.QuadPart ? f.QuadPart : 1000;
      fine_clock();
   }
   now = clock_now();
   if (!p->period || now - p->asked > freq || now < p->asked) {
      ask(p, dc);
      p->asked = now;
   }
   if (!p->period)
      return;
   if (!p->next || p->next < now - p->period || p->next > now + p->period * (interval + 1))
      p->next = now;            /* the first one, or the program was late */
   if (p->phase) {              /* the start of the blank at or after that */
      int64_t k = p->next - p->phase;

      if (k > 0)
         p->next = p->phase + (k + p->period - 1 - p->period / 8) / p->period * p->period;
   }
   while ((left = p->next - clock_now()) > 0) {
      int64_t ms = left * 1000 / freq;

      Sleep(ms > 1 ? (DWORD)(ms - 1) : 0);
   }
   p->next += p->period * interval;
}
