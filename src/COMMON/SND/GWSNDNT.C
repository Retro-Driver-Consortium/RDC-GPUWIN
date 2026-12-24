/*
 * GWSND.DLL - the wave driver for the sound of HDMI and DisplayPort monitors on Windows NT
 * 3.1 to XP and Server 2003, 32 and 64 bit (registry: ...\Windows NT\CurrentVersion\
 * Drivers32, "wave" = gwsnd.dll). It talks to GPUWIN's display driver, which has the card's
 * sound controller (GWSND.C): there is no other kernel driver.
 *
 * Every output of every card is a device of its own. One program at a time plays on a
 * card, as with other drivers of this kind; DirectSound mixes above it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <windows.h>
#include <mmsystem.h>
#include <mmddk.h>
#include "GWSND.H"

#define FARP
#include "GWSNDCV.H"

#define CTL_SND ((0x22u << 16) | (0x904u << 2) | 3u)    /* IOCTL_GWDRM_SND */
#define DATA    8192
#define QUEUE_MS 130                                    /* sound given ahead of time */

typedef struct { char dev[24]; WORD out; GWSND_OUT o; } DEV;
static DEV g_dev[16];
static UINT g_n;
static BOOL g_known;
static CRITICAL_SECTION g_cs;

typedef struct {
	HANDLE h, thread;
	CRITICAL_SECTION cs;
	WAVEOPENDESC wd;
	DWORD flags;
	CONV cv;
	WAVEHDR *q, *next;              /* what the program gave; the one that is sent now */
	DWORD sent;                     /* of next */
	WAVEHDR *loop;
	DWORD loops;
	DWORD vol;
	BOOL paused, quit;
	DWORDLONG out_bytes;            /* given to the driver */
	DWORDLONG played;               /* bytes of the output, since the last reset */
	DWORDLONG in_done;
	BYTE req[sizeof(GWSND_REQ) + DATA];
	DWORD fill, off;                /* converted, not yet taken */
} WAVE;
static DWORD g_vol[16];

static BOOL ask(HANDLE h, GWSND_REQ *r, DWORD len)
{
	DWORD n;

	r->magic = GWSND_MAGIC;
	return DeviceIoControl(h, CTL_SND, r, len, r, len, &n, NULL) && r->result == GWSND_OK;
}

static HANDLE dev_open(const char *name)
{
	return CreateFileA(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static void look(void)
{
	static const char *const base[] = { "GWAMD", "GWNV", "GWINTEL", "GWVIRT", "GPUWIN" };
	struct { GWSND_REQ r; GWSND_OUT o[GWSND_OUTS]; } x;
	int b, a;
	UINT i;

	EnterCriticalSection(&g_cs);
	if (g_known) {
		LeaveCriticalSection(&g_cs);
		return;
	}
	g_known = TRUE;
	for (b = 0; b < 5; b++)
		for (a = 0; a < 4; a++) {
			char name[24];
			HANDLE h;

			wsprintfA(name, "\\\\.\\%s%d", base[b], a);
			h = dev_open(name);
			if (h == INVALID_HANDLE_VALUE)
				break;
			ZeroMemory(&x, sizeof(x));
			x.r.op = GWSND_QUERY;
			if (ask(h, &x.r, sizeof(x)))
				for (i = 0; i < x.r.n && g_n < 16; i++) {
					lstrcpyA(g_dev[g_n].dev, name);
					g_dev[g_n].out = (WORD)i;
					g_dev[g_n].o = x.o[i];
					g_vol[g_n++] = 0xFFFFFFFF;
				}
			CloseHandle(h);
		}
	LeaveCriticalSection(&g_cs);
}

static void tell(WAVE *w, UINT msg, DWORD_PTR p)
{
	DriverCallback(w->wd.dwCallback, HIWORD(w->flags), (HDRVR)w->wd.hWave, msg, w->wd.dwInstance, p, 0);
}

/* ---- the work -------------------------------------------------------------------------- */

static void done(WAVE *w, WAVEHDR *h)
{
	h->dwFlags = (h->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
	tell(w, WOM_DONE, (DWORD_PTR)h);
}

/* how far the card is, and the headers it is done with. The end of each header, in output
 * bytes, is in its "reserved" */
static void where(WAVE *w)
{
	GWSND_REQ r;

	ZeroMemory(&r, sizeof(r));
	r.op = GWSND_POS;
	if (ask(w->h, &r, sizeof(r)))
		w->played = r.pos | (DWORDLONG)r.pos_hi << 32;
}

static WAVEHDR *finished(WAVE *w)
{
	WAVEHDR *h = w->q;

	if (!h || h == w->next || h == w->loop || (LONG_PTR)((DWORD_PTR)w->played - h->reserved) < 0)
		return NULL;
	w->q = h->lpNext;
	h->lpNext = NULL;
	return h;
}

static void pump(WAVE *w)
{
	GWSND_REQ *r = (GWSND_REQ *)w->req;
	BYTE *d = w->req + sizeof(*r);
	DWORD most = w->cv.orate / 1000 * QUEUE_MS * w->cv.oframe, n;

	if (w->paused)
		return;
	for (;;) {
		if (w->off == w->fill) {
			DWORD used, v = w->vol;

			w->off = w->fill = 0;
			while (w->next && w->fill < DATA) {
				WAVEHDR *h = w->next;

				if (!w->sent && (h->dwFlags & WHDR_BEGINLOOP) && w->loop != h && !w->loops && h->dwLoops) {
					w->loop = h;
					w->loops = h->dwLoops;
				}
				w->fill += cv_run(&w->cv, (BYTE *)h->lpData + w->sent, h->dwBufferLength - w->sent, d + w->fill,
						  DATA - w->fill, LOWORD(v), HIWORD(v), &used);
				w->sent += used;
				w->in_done += used;
				if (h->dwBufferLength - w->sent >= w->cv.iframe)
					break;                  /* the buffer is full */
				h->reserved = (DWORD_PTR)(w->out_bytes + w->fill);
				w->sent = 0;
				if ((h->dwFlags & WHDR_ENDLOOP) && w->loop) {
					if (w->loops > 1) {
						w->loops--;
						w->next = w->loop;
						continue;
					}
					w->loop = NULL;
					w->loops = 0;
				}
				w->next = h->lpNext;
			}
			if (!w->fill)
				return;
			w->out_bytes += w->fill;
		}
		if (w->out_bytes - (w->fill - w->off) - w->played > most)
			return;
		if (w->off)
			for (n = 0; n < w->fill - w->off; n++)
				d[n] = d[n + w->off];
		w->fill -= w->off;
		w->off = 0;
		ZeroMemory(r, sizeof(*r));
		r->op = GWSND_WRITE;
		r->n = w->fill;
		if (!ask(w->h, r, sizeof(*r) + w->fill) || !r->n)
			return;
		w->off = r->n;
		w->played = r->pos | (DWORDLONG)r->pos_hi << 32;
	}
}

static DWORD WINAPI worker(LPVOID p)
{
	WAVE *w = p;
	WAVEHDR *h;

	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	while (!w->quit) {
		EnterCriticalSection(&w->cs);
		if (w->q && !w->paused)
			where(w);
		pump(w);
		while ((h = finished(w)) != NULL) {
			LeaveCriticalSection(&w->cs);   /* the program may call us */
			done(w, h);
			EnterCriticalSection(&w->cs);
		}
		LeaveCriticalSection(&w->cs);
		Sleep(5);
	}
	return 0;
}

static void simple(WAVE *w, int op, DWORD n)
{
	GWSND_REQ r;

	ZeroMemory(&r, sizeof(r));
	r.op = (WORD)op;
	r.n = n;
	ask(w->h, &r, sizeof(r));
}

/* ---- the driver's messages --------------------------------------------------------------- */

static DWORD caps(UINT id, void *p, DWORD size, BOOL wide)
{
	DEV *v = &g_dev[id];
	DWORD f = 0xFFF | WAVE_FORMAT_44M08 | WAVE_FORMAT_44S08 | WAVE_FORMAT_44M16 | WAVE_FORMAT_44S16;
	char name[MAXPNAMELEN];

	wsprintfA(name, "%s (GPUWIN)", v->o.name);
#ifdef WAVE_FORMAT_48S16
	f |= 0xF000;                    /* 48 kHz */
	if (v->o.rates & 16)
		f |= 0xF0000;           /* 96 kHz */
#endif
	if (wide) {
		WAVEOUTCAPSW c;

		ZeroMemory(&c, sizeof(c));
		c.wMid = 0xFFFF;                /* MM_UNMAPPED: no number of a maker */
		c.wPid = 0xFFFF;
		c.vDriverVersion = 0x0100;
		MultiByteToWideChar(CP_ACP, 0, name, -1, c.szPname, MAXPNAMELEN);
		c.dwFormats = f;
		c.wChannels = v->o.channels > 2 ? v->o.channels : 2;
		c.dwSupport = WAVECAPS_VOLUME | WAVECAPS_LRVOLUME | WAVECAPS_SAMPLEACCURATE;
		CopyMemory(p, &c, size < sizeof(c) ? size : sizeof(c));
	} else {
		WAVEOUTCAPSA c;

		ZeroMemory(&c, sizeof(c));
		c.wMid = c.wPid = 0xFFFF;
		c.vDriverVersion = 0x0100;
		lstrcpyA(c.szPname, name);
		c.dwFormats = f;
		c.wChannels = v->o.channels > 2 ? v->o.channels : 2;
		c.dwSupport = WAVECAPS_VOLUME | WAVECAPS_LRVOLUME | WAVECAPS_SAMPLEACCURATE;
		CopyMemory(p, &c, size < sizeof(c) ? size : sizeof(c));
	}
	return MMSYSERR_NOERROR;
}

static DWORD wave_open(UINT id, DWORD_PTR *user, WAVEOPENDESC *wd, DWORD flags)
{
	const WAVEFORMATEX *f = (const WAVEFORMATEX *)wd->lpFormat;
	DEV *v = &g_dev[id];
	WORD tag = f->wFormatTag;
	GWSND_REQ r;
	CONV cv;
	WAVE *w;
	DWORD tid;

	if (tag == 0xFFFE && f->cbSize >= 22)           /* WAVE_FORMAT_EXTENSIBLE: its GUID starts with the tag */
		tag = *(const WORD *)((const BYTE *)f + 24);
	if (tag != WAVE_FORMAT_PCM ||
	    cv_init(&cv, f->nSamplesPerSec, *(const WORD *)&((const PCMWAVEFORMAT *)f)->wBitsPerSample, f->nChannels, v->o.rates,
		    v->o.channels > 2 ? v->o.channels : 2, v->o.bits24))
		return WAVERR_BADFORMAT;
	if (flags & WAVE_FORMAT_QUERY)
		return MMSYSERR_NOERROR;
	w = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*w));
	if (!w)
		return MMSYSERR_NOMEM;
	w->h = dev_open(v->dev);
	if (w->h == INVALID_HANDLE_VALUE) {
		HeapFree(GetProcessHeap(), 0, w);
		return MMSYSERR_NOTENABLED;
	}
	ZeroMemory(&r, sizeof(r));
	r.op = GWSND_OPEN;
	r.out = v->out;
	r.rate = cv.orate;
	r.bits = cv.obits;
	r.channels = cv.och;
	if (!ask(w->h, &r, sizeof(r))) {
		CloseHandle(w->h);
		HeapFree(GetProcessHeap(), 0, w);
		return r.result == GWSND_E_BUSY ? MMSYSERR_ALLOCATED : r.result == GWSND_E_FORMAT ? WAVERR_BADFORMAT : MMSYSERR_NOTENABLED;
	}
	w->cv = cv;
	w->wd = *wd;
	w->flags = flags;
	w->vol = g_vol[id];
	InitializeCriticalSection(&w->cs);
	w->thread = CreateThread(NULL, 0, worker, w, 0, &tid);
	*user = (DWORD_PTR)w;
	tell(w, WOM_OPEN, 0);
	return MMSYSERR_NOERROR;
}

static void wave_reset(WAVE *w)
{
	WAVEHDR *h, *n;

	EnterCriticalSection(&w->cs);
	simple(w, GWSND_RESET, 0);
	h = w->q;
	w->q = w->next = w->loop = NULL;
	w->loops = w->sent = w->fill = w->off = 0;
	w->out_bytes = w->played = w->in_done = 0;
	w->paused = FALSE;
	w->cv.at = 0x20000;
	LeaveCriticalSection(&w->cs);
	for (; h; h = n) {
		n = h->lpNext;
		h->lpNext = NULL;
		done(w, h);
	}
}

static DWORD wave_pos(WAVE *w, MMTIME *t)
{
	DWORDLONG n;

	EnterCriticalSection(&w->cs);
	if (!w->paused)
		where(w);
	n = w->played / w->cv.oframe;                   /* output samples ... */
	LeaveCriticalSection(&w->cs);
	n = n * w->cv.irate / w->cv.orate;              /* ... of the program's rate */
	switch (t->wType) {
	case TIME_MS:
		t->u.ms = (DWORD)(n * 1000 / w->cv.irate);
		break;
	case TIME_SAMPLES:
		t->u.sample = (DWORD)n;
		break;
	default:
		t->wType = TIME_BYTES;
		t->u.cb = (DWORD)(n * w->cv.iframe);
	}
	return MMSYSERR_NOERROR;
}

DWORD WINAPI wodMessage(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR p1, DWORD_PTR p2)
{
	WAVE *w = (WAVE *)user;
	WAVEHDR *h, **pp;

	switch (msg) {
	case WODM_INIT:
		return MMSYSERR_NOERROR;
	case WODM_GETNUMDEVS:
		look();
		return g_n;
	case WODM_GETDEVCAPS:
		return id < g_n ? caps(id, (void *)p1, (DWORD)p2, TRUE) : MMSYSERR_BADDEVICEID;
	case WODM_OPEN:
		look();
		return id < g_n ? wave_open(id, (DWORD_PTR *)user, (WAVEOPENDESC *)p1, (DWORD)p2) : MMSYSERR_BADDEVICEID;
	case WODM_CLOSE:
		if (w->q)
			return WAVERR_STILLPLAYING;
		w->quit = TRUE;
		WaitForSingleObject(w->thread, 1000);
		CloseHandle(w->thread);
		simple(w, GWSND_CLOSE, 0);
		CloseHandle(w->h);
		tell(w, WOM_CLOSE, 0);
		DeleteCriticalSection(&w->cs);
		HeapFree(GetProcessHeap(), 0, w);
		return MMSYSERR_NOERROR;
	case WODM_WRITE:
		h = (WAVEHDR *)p1;
		if (!(h->dwFlags & WHDR_PREPARED))
			return WAVERR_UNPREPARED;
		if (h->dwFlags & WHDR_INQUEUE)
			return WAVERR_STILLPLAYING;
		h->dwFlags = (h->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE;
		h->lpNext = NULL;
		h->reserved = 0;
		EnterCriticalSection(&w->cs);
		for (pp = &w->q; *pp; pp = &(*pp)->lpNext) ;
		*pp = h;
		if (!w->next) {
			w->next = h;
			w->sent = 0;
		}
		pump(w);
		LeaveCriticalSection(&w->cs);
		return MMSYSERR_NOERROR;
	case WODM_PAUSE:
		EnterCriticalSection(&w->cs);
		where(w);
		w->paused = TRUE;
		simple(w, GWSND_PAUSE, 1);
		LeaveCriticalSection(&w->cs);
		return MMSYSERR_NOERROR;
	case WODM_RESTART:
		EnterCriticalSection(&w->cs);
		w->paused = FALSE;
		if (w->out_bytes)
			simple(w, GWSND_PAUSE, 0);
		pump(w);
		LeaveCriticalSection(&w->cs);
		return MMSYSERR_NOERROR;
	case WODM_RESET:
		wave_reset(w);
		return MMSYSERR_NOERROR;
	case WODM_BREAKLOOP:
		EnterCriticalSection(&w->cs);
		w->loops = w->loop ? 1 : 0;
		LeaveCriticalSection(&w->cs);
		return MMSYSERR_NOERROR;
	case WODM_GETPOS:
		return wave_pos(w, (MMTIME *)p1);
	case WODM_GETVOLUME:
		if (id >= g_n)
			return MMSYSERR_BADDEVICEID;
		*(DWORD *)p1 = g_vol[id];
		return MMSYSERR_NOERROR;
	case WODM_SETVOLUME:
		if (id >= g_n)
			return MMSYSERR_BADDEVICEID;
		g_vol[id] = (DWORD)p1;
		if (w)
			w->vol = (DWORD)p1;
		return MMSYSERR_NOERROR;
	}
	return MMSYSERR_NOTSUPPORTED;
}

LRESULT WINAPI DriverProc(DWORD_PTR id, HDRVR h, UINT msg, LPARAM p1, LPARAM p2)
{
	switch (msg) {
	case DRV_LOAD:
	case DRV_ENABLE:
	case DRV_OPEN:
	case DRV_CLOSE:
	case DRV_DISABLE:
	case DRV_FREE:
		return 1;
	case DRV_QUERYCONFIGURE:
		return 0;
	case DRV_INSTALL:
	case DRV_REMOVE:
		return DRVCNF_RESTART;
	}
	return DefDriverProc(id, h, msg, p1, p2);
}

BOOL WINAPI DllMainCRTStartup(HINSTANCE h, DWORD why, LPVOID r)
{
	(void)h; (void)r;
	if (why == DLL_PROCESS_ATTACH)
		InitializeCriticalSection(&g_cs);
	return TRUE;
}

/* what the compiler calls by itself */
void *memset(void *p, int c, size_t n)
{
	volatile BYTE *d = p;

	while (n--)
		*d++ = (BYTE)c;
	return p;
}

void *memcpy(void *p, const void *q, size_t n)
{
	volatile BYTE *d = p;
	const BYTE *s = q;

	while (n--)
		*d++ = *s++;
	return p;
}
