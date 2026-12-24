/*
 * GWSND - sound of the monitor (HDMI, DisplayPort) for every Windows GPUWIN runs on.
 *
 * Graphics cards of AMD and NVIDIA and Intel's Arc have an HD Audio controller as a second
 * PCI function of the card, with a codec whose pins are the HDMI and DisplayPort outputs.
 * The graphics driver tells the codec what the monitor can play (the ported Linux drivers
 * do that with each mode set); this file is the other half, the controller and the codec.
 * It follows the HD Audio specification and Linux' sound/hda (the verbs of AMD's codecs,
 * NVIDIA's switch for the function, the snoop settings).
 *
 * No interrupts: the buffer lasts a third of a second and the callers look at the position
 * every few milliseconds. What was played is overwritten with silence, so a late program
 * makes a gap, not an echo.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "../GWOS/GWOS.H"
#include "../CORE/GWCORE.H"
#include "GWSND.H"

#define SND_BUF   65536u
#define SND_FRAGS 16u
#define SND_TAG   1u                    /* the stream's number on the link */
#define SND_CONV  8

#define R8(o)     (*(volatile gw_u8 *)(s.r + (o)))
#define R16(o)    (*(volatile gw_u16 *)(s.r + (o)))
#define R32(o)    (*(volatile gw_u32 *)(s.r + (o)))

/* controller */
#define GCAP      0x00
#define GCTL      0x08
#define STATESTS  0x0E
#define INTCTL    0x20
#define CORBLBASE 0x40
#define CORBWP    0x48
#define CORBRP    0x4A
#define CORBCTL   0x4C
#define CORBSIZE  0x4E
#define RIRBLBASE 0x50
#define RIRBWP    0x58
#define RINTCNT   0x5A
#define RIRBCTL   0x5C
#define RIRBSTS   0x5D
#define RIRBSIZE  0x5E
#define DPLBASE   0x70
/* the stream's descriptor */
#define SD_CTL    0x00
#define SD_STS    0x03
#define SD_LPIB   0x04
#define SD_CBL    0x08
#define SD_LVI    0x0C
#define SD_FMT    0x12
#define SD_BDPL   0x18

struct snd_out { gw_u8 cad, pin, afg, dp; gw_u8 conv[SND_CONV], nconv; };

static struct {
	int adapter;                    /* whose sound is up; -1 none */
	volatile gw_u8 *r;
	unsigned bus, dev, fn, vendor;
	gw_u8 *mem;                     /* CORB 0, RIRB 1024, buffer list 3072 */
	gw_u64 mem_phys;
	gw_u8 *buf;
	gw_u64 buf_phys;
	unsigned corb_n, rirb_n, rirb_rp, sd;
	int nosnoop, clflush;
	struct snd_out out[GWSND_OUTS];
	int nout;
	int open, running, cur, conv;   /* conv: the converter's node */
	unsigned frame;                 /* bytes of one sample of all channels */
	unsigned last;                  /* the hardware's place in the buffer, last seen */
	gw_u64 played, written, base;
} s = { .adapter = -1 };

static void snd_log(const char *t) { gwos_log(t); }

/* the card reads memory past the processor's caches: written back first */
static void snd_flush(const void *p, unsigned n)
{
	const gw_u8 *q = (const gw_u8 *)((gw_size)p & ~(gw_size)31);

	if (!s.nosnoop) {
		__asm__ __volatile__("" : : : "memory");
		return;
	}
	if (!s.clflush) {
		__asm__ __volatile__("wbinvd" : : : "memory");
		return;
	}
	for (; q < (const gw_u8 *)p + n; q += 32)
		__asm__ __volatile__("clflush %0" : : "m"(*q));
	__asm__ __volatile__("mfence" : : : "memory");
}

static void snd_zero(void *p, unsigned n)
{
	gw_u8 *d = p;

	while (n--)
		*d++ = 0;
}

static int snd_has_clflush(void)
{
	gw_u32 a = 1, b, c, d;
#ifdef __i386__
	gw_u32 f, g;

	/* a processor with CPUID at all? */
	__asm__ __volatile__("pushfl; popl %0; movl %0, %1; xorl $0x200000, %0; pushl %0; popfl; pushfl; popl %0; pushl %1; popfl"
			     : "=&r"(f), "=&r"(g));
	if (!((f ^ g) & 0x200000))
		return 0;
#endif
	__asm__ __volatile__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
	return d >> 19 & 1;
}

static int snd_wait(unsigned o, gw_u32 mask, gw_u32 want, unsigned us)
{
	for (;;) {
		if ((R32(o & ~3u) >> (o & 3) * 8 & mask) == want)
			return 0;
		if (us < 10)
			return -1;
		gwos_udelay(10);
		us -= 10;
	}
}

/* ---- commands to the codec -------------------------------------------------------------- */

static int snd_send(unsigned cad, unsigned nid, gw_u32 verb, gw_u32 *res)
{
	volatile gw_u32 *corb = (volatile gw_u32 *)s.mem, *rirb = (volatile gw_u32 *)(s.mem + 1024);
	unsigned wp = (R16(CORBWP) + 1u) % s.corb_n, us;

	corb[wp] = cad << 28 | nid << 20 | verb;
	snd_flush((const void *)&corb[wp], 4);
	R16(CORBWP) = (gw_u16)wp;
	for (us = 0; us < 50000; us += 10) {
		while (s.rirb_rp != (R16(RIRBWP) & 0xffu)) {
			gw_u32 v, ex;

			s.rirb_rp = (s.rirb_rp + 1) % s.rirb_n;
			snd_flush((const void *)&rirb[2 * s.rirb_rp], 8);
			v = rirb[2 * s.rirb_rp];
			ex = rirb[2 * s.rirb_rp + 1];
			R8(RIRBSTS) = 5;
			if (ex & 0x10)          /* unsolicited: a monitor came or went */
				continue;
			if (res)
				*res = v;
			return 0;
		}
		gwos_udelay(10);
	}
	return -1;
}

static gw_u32 snd_get(unsigned cad, unsigned nid, unsigned verb, unsigned par)
{
	gw_u32 v = 0;

	return snd_send(cad, nid, verb << 8 | par, &v) ? 0 : v;
}

#define snd_set(cad, nid, verb, par) (void)snd_get(cad, nid, verb, par)
#define snd_par(cad, nid, p) snd_get(cad, nid, 0xF00, p)

static void snd_codec(unsigned cad)
{
	gw_u32 v = snd_par(cad, 0, 4);
	unsigned fg = v >> 16 & 0xff, nfg = v & 0xff, i, k, n, w;

	for (i = 0; i < nfg; i++, fg++) {
		if ((snd_par(cad, fg, 5) & 0xff) != 1)
			continue;
		snd_set(cad, fg, 0x705, 0);     /* D0 */
		v = snd_par(cad, fg, 4);
		w = v >> 16 & 0xff;
		n = v & 0xff;
		for (; n && s.nout < GWSND_OUTS; n--, w++) {
			struct snd_out *o = &s.out[s.nout];
			gw_u32 cap = snd_par(cad, w, 9), pin, len;

			if ((cap >> 20 & 15) != 4)
				continue;
			pin = snd_par(cad, w, 0x0C);
			if (!(pin & 1u << 4) || !(pin & (1u << 7 | 1u << 24)))
				continue;       /* no output, or an analog one */
			if (snd_get(cad, w, 0xF1C, 0) >> 30 == 1)
				continue;       /* the board has no socket for it */
			o->cad = (gw_u8)cad;
			o->pin = (gw_u8)w;
			o->afg = (gw_u8)fg;
			o->dp = (pin & 1u << 24) && !(pin & 1u << 7);
			o->nconv = 0;
			len = snd_par(cad, w, 0x0E) & 0x7f;     /* (HDMI codecs have short entries) */
			for (k = 0; k < len && o->nconv < SND_CONV; k += 4) {
				gw_u32 c = snd_get(cad, w, 0xF02, k);
				unsigned j;

				for (j = 0; j < 4 && k + j < len && o->nconv < SND_CONV; j++)
					o->conv[o->nconv++] = (gw_u8)(c >> 8 * j);
			}
			if (o->nconv)
				s.nout++;
		}
	}
}

/* ---- the controller --------------------------------------------------------------------- */

static void snd_down(void)
{
	if (s.r) {
		R32(0x80 + 0x20 * s.sd + SD_CTL) &= ~2u;
		R8(CORBCTL) = 0;
		R8(RIRBCTL) = 0;
		gwos_udelay(100);
		R32(GCTL) &= ~1u;
		gwos_unmap_phys((void *)s.r, 0x4000);
	}
	if (s.buf)
		gwos_free_contig(s.buf, SND_BUF);
	if (s.mem)
		gwos_free_contig(s.mem, 4096);
	s.r = 0;
	s.buf = s.mem = 0;
	s.nout = s.open = s.running = 0;
	s.adapter = -1;
}

static int snd_find(const struct gwcore_info *gi)
{
	gw_u32 v;
	unsigned fn;

	if (gi->vendor == 0x10DE) {     /* NVIDIA: the BIOS of some notebooks leaves it off */
		if (!gwos_pci_read(gi->bus, gi->slot, 0, 0x488, 4, &v) && v != 0xffffffffu && !(v & 1u << 25))
			gwos_pci_write(gi->bus, gi->slot, 0, 0x488, 4, v | 1u << 25);
	}
	for (fn = 1; fn < 8; fn++) {
		if (gwos_pci_read(gi->bus, gi->slot, fn, 8, 4, &v) || v == 0xffffffffu)
			continue;
		if (v >> 16 != 0x0403 && v >> 16 != 0x0401)
			continue;
		s.bus = gi->bus;
		s.dev = gi->slot;
		s.fn = fn;
		return 0;
	}
	return -1;
}

static int snd_up(int adapter)
{
	static const struct { gw_u8 code; gw_u16 n; } sizes[3] = { { 2, 256 }, { 1, 16 }, { 0, 2 } };
	struct gwcore_info gi;
	gw_u32 v, hi, i;
	gw_u64 bar;

	if (s.adapter == adapter)
		return 0;
	if (s.adapter >= 0) {
		if (s.open)
			return GWSND_E_BUSY;
		snd_down();
	}
	gi.size = sizeof(gi);
	if (gwcore_info(adapter, &gi) || snd_find(&gi))
		return GWSND_E_NONE;
	if (gwos_pci_read(s.bus, s.dev, s.fn, 0x10, 4, &v) || !(v & ~0xfu) || v & 1)
		return GWSND_E_NONE;            /* no address: the BIOS did not know the function */
	bar = v & ~0xfu;
	if ((v & 6) == 4 && !gwos_pci_read(s.bus, s.dev, s.fn, 0x14, 4, &hi))
		bar |= (gw_u64)hi << 32;
	gwos_pci_read(s.bus, s.dev, s.fn, 0, 4, &v);
	s.vendor = v & 0xffff;
	gwos_pci_read(s.bus, s.dev, s.fn, 4, 4, &v);
	gwos_pci_write(s.bus, s.dev, s.fn, 4, 2, (v & 0xffff) | 6 | 1u << 10);  /* memory, bus master, no INTx */
	s.r = gwos_map_phys(bar, 0x4000, 0);
	if (!s.r)
		return GWSND_E_FAILED;
	if (R32(GCTL) & 1 && R8(CORBCTL) & 2) { /* another sound driver has it */
		gwos_unmap_phys((void *)s.r, 0x4000);
		s.r = 0;
		snd_log("GWSND: another driver has the card's sound\n");
		return GWSND_E_NONE;
	}
	s.adapter = adapter;
	s.clflush = snd_has_clflush();
	s.nosnoop = 1;                  /* (harmless where the card does look into the caches) */
	if (s.vendor == 0x10DE) {
		gwos_pci_read(s.bus, s.dev, s.fn, 0x4C, 4, &v);         /* 4Eh: coherent transfers */
		gwos_pci_write(s.bus, s.dev, s.fn, 0x4E, 1, (v >> 16 & 0xf0) | 0x0f);
	}
	s.mem = gwos_alloc_contig(4096, &s.mem_phys);
	s.buf = gwos_alloc_contig(SND_BUF, &s.buf_phys);
	if (!s.mem || !s.buf || (!(R16(GCAP) & 1) && (s.mem_phys | s.buf_phys) >> 32)) {
		snd_down();
		return GWSND_E_FAILED;
	}
	/* reset */
	R32(GCTL) &= ~1u;
	snd_wait(GCTL, 1, 0, 10000);
	gwos_udelay(200);
	R32(GCTL) |= 1u;
	if (snd_wait(GCTL, 1, 1, 10000)) {
		snd_log("GWSND: the sound controller stays in reset\n");
		snd_down();
		return GWSND_E_FAILED;
	}
	gwos_msleep(2);                 /* the codecs report: 521 us at least */
	R32(INTCTL) = 0;
	R32(DPLBASE) = 0;
	/* the rings */
	R8(CORBCTL) = 0;
	R8(RIRBCTL) = 0;
	snd_wait(CORBCTL, 2, 0, 1000);
	snd_wait(RIRBCTL, 2, 0, 1000);
	for (i = 0; i < 2 && !(R8(CORBSIZE) >> 4 & 1u << sizes[i].code); i++)
		;
	s.corb_n = sizes[i].n;
	R8(CORBSIZE) = sizes[i].code;
	for (i = 0; i < 2 && !(R8(RIRBSIZE) >> 4 & 1u << sizes[i].code); i++)
		;
	s.rirb_n = sizes[i].n;
	R8(RIRBSIZE) = sizes[i].code;
	snd_zero(s.mem, 4096);
	snd_flush(s.mem, 4096);
	R32(CORBLBASE) = (gw_u32)s.mem_phys;
	R32(CORBLBASE + 4) = (gw_u32)(s.mem_phys >> 32);
	R32(RIRBLBASE) = (gw_u32)(s.mem_phys + 1024);
	R32(RIRBLBASE + 4) = (gw_u32)((s.mem_phys + 1024) >> 32);
	R16(CORBRP) = 0x8000;
	snd_wait(CORBRP, 0x8000, 0x8000, 1000);
	R16(CORBRP) = 0;
	snd_wait(CORBRP, 0x8000, 0, 1000);
	R16(CORBWP) = 0;
	R16(RIRBWP) = 0x8000;
	s.rirb_rp = 0;
	R16(RINTCNT) = 1;
	R8(CORBCTL) = 2;
	R8(RIRBCTL) = 3;                /* (with the response flag, which some controllers wait for) */
	s.sd = R16(GCAP) >> 8 & 15;     /* the first output stream comes after the inputs */
	v = R16(STATESTS);
	for (i = 0; i < 15; i++)
		if (v >> i & 1)
			snd_codec(i);
	R16(STATESTS) = (gw_u16)v;
	if (!s.nout) {
		snd_log("GWSND: a sound controller, but no HDMI or DisplayPort output\n");
		snd_down();
		return GWSND_E_NONE;
	}
	return 0;
}

/* ---- playing ----------------------------------------------------------------------------- */

static const gw_u32 snd_rate[7] = { 32000, 44100, 48000, 88200, 96000, 176400, 192000 };
/* base 44.1 kHz, times, divided by */
static const gw_u16 snd_fmt[7] = { 1u << 11 | 2u << 8, 1u << 14, 0, 1u << 14 | 1u << 11, 1u << 11, 1u << 14 | 3u << 11, 3u << 11 };

static void snd_infoframe(const struct snd_out *o, unsigned ch)
{
	static const gw_u8 ca[9] = { 0, 0, 0, 1, 3, 7, 0x0B, 0x0F, 0x13 };     /* the usual speakers for 2 to 8 */
	gw_u8 f[14];
	unsigned i, n, sum;

	if (s.vendor == 0x1002 || s.vendor == 0x1022) { /* AMD makes the packet itself */
		snd_set(o->cad, o->pin, 0x771, ca[ch]);
		snd_set(o->cad, o->pin, 0x772, 0);
		return;
	}
	for (i = 0; i < sizeof(f); i++)
		f[i] = 0;
	f[0] = 0x84;
	if (o->dp) {
		f[1] = 0x1B;
		f[2] = 0x11 << 2;
		f[3] = (gw_u8)(ch - 1);
		f[6] = ca[ch];
		n = 8;
	} else {
		f[1] = 0x01;
		f[2] = 0x0A;
		f[4] = (gw_u8)(ch - 1);
		f[7] = ca[ch];
		n = 14;
		for (i = sum = 0; i < n; i++)
			sum += f[i];
		f[3] = (gw_u8)(0 - sum);
	}
	snd_set(o->cad, o->pin, 0x730, 0);
	snd_set(o->cad, o->pin, 0x732, 0);      /* not sent while it changes */
	snd_set(o->cad, o->pin, 0x730, 0);
	for (i = 0; i < n; i++)
		snd_set(o->cad, o->pin, 0x731, f[i]);
	snd_set(o->cad, o->pin, 0x730, 0);
	snd_set(o->cad, o->pin, 0x732, 0xC0);
}

static int snd_open(unsigned out, gw_u32 rate, unsigned bits, unsigned ch)
{
	const struct snd_out *o;
	gw_u32 *bdl;
	unsigned i, k, sd;
	gw_u16 fmt;

	if (s.open)
		return GWSND_E_BUSY;
	if (out >= (unsigned)s.nout)
		return GWSND_E_PARAM;
	for (i = 0; i < 7 && snd_rate[i] != rate; i++)
		;
	if (i == 7 || (bits != 16 && bits != 32) || ch < 2 || ch > 8 || ch & 1)
		return GWSND_E_FORMAT;          /* 32: 24 bits in the upper bytes */
	o = &s.out[out];
	fmt = (gw_u16)(snd_fmt[i] | (bits == 16 ? 1u << 4 : 3u << 4) | (ch - 1));
	sd = 0x80 + 0x20 * s.sd;
	R32(sd + SD_CTL) = 1;
	snd_wait(sd + SD_CTL, 1, 1, 3000);
	R32(sd + SD_CTL) = 0;
	snd_wait(sd + SD_CTL, 1, 0, 3000);
	snd_zero(s.buf, SND_BUF);
	snd_flush(s.buf, SND_BUF);
	bdl = (gw_u32 *)(s.mem + 3072);
	for (k = 0; k < SND_FRAGS; k++) {
		gw_u64 a = s.buf_phys + k * (SND_BUF / SND_FRAGS);

		bdl[4 * k] = (gw_u32)a;
		bdl[4 * k + 1] = (gw_u32)(a >> 32);
		bdl[4 * k + 2] = SND_BUF / SND_FRAGS;
		bdl[4 * k + 3] = 0;
	}
	snd_flush(bdl, SND_FRAGS * 16);
	R32(sd + SD_BDPL) = (gw_u32)(s.mem_phys + 3072);
	R32(sd + SD_BDPL + 4) = (gw_u32)((s.mem_phys + 3072) >> 32);
	R32(sd + SD_CBL) = SND_BUF;
	R16(sd + SD_LVI) = SND_FRAGS - 1;
	R16(sd + SD_FMT) = fmt;
	R32(sd + SD_CTL) = SND_TAG << 20;
	/* the codec: converter, then pin */
	s.conv = o->conv[out < o->nconv ? out : 0];
	for (k = 0; k < o->nconv && o->conv[k] != s.conv; k++)
		;
	snd_set(o->cad, s.conv, 0x705, 0);
	snd_set(o->cad, o->pin, 0x705, 0);
	if (o->nconv > 1)
		snd_set(o->cad, o->pin, 0x701, k);
	(void)snd_send(o->cad, s.conv, 2u << 16 | fmt, 0);
	snd_set(o->cad, s.conv, 0x72D, ch - 1);
	snd_set(o->cad, s.conv, 0x70D, 1);              /* digital output on, PCM */
	if (snd_par(o->cad, o->pin, 9) & 4)             /* an amplifier: not muted */
		(void)snd_send(o->cad, o->pin, 3u << 16 | 0xB000, 0);
	snd_infoframe(o, ch);
	snd_set(o->cad, s.conv, 0x706, SND_TAG << 4);
	snd_set(o->cad, o->pin, 0x707, 0x40);
	s.cur = (int)out;
	s.frame = ch * bits / 8;
	s.open = 1;
	s.running = 0;
	s.last = 0;
	s.played = s.written = s.base = 0;
	return GWSND_OK;
}

static void snd_run(int on)
{
	unsigned sd = 0x80 + 0x20 * s.sd;

	if (on == s.running)
		return;
	if (on)
		R32(sd + SD_CTL) |= 2u;
	else
		R32(sd + SD_CTL) &= ~2u;
	snd_wait(sd + SD_CTL, 2, on ? 2 : 0, 3000);
	s.running = on;
}

/* how far it is; what was played becomes silence */
void gwsnd_tick(void)
{
	unsigned at, n, k;

	if (!s.open || !s.running)
		return;
	at = R32(0x80 + 0x20 * s.sd + SD_LPIB) % SND_BUF;
	n = (at - s.last) & (SND_BUF - 1);
	if (!n)
		return;
	k = SND_BUF - s.last;
	if (k > n)
		k = n;
	snd_zero(s.buf + s.last, k);
	snd_flush(s.buf + s.last, k);
	if (n > k) {
		snd_zero(s.buf, n - k);
		snd_flush(s.buf, n - k);
	}
	s.last = at;
	s.played += n;
}

static unsigned snd_write(const gw_u8 *d, unsigned n)
{
	/* 64 bytes: what the controller has read ahead */
	unsigned room, at, k, i;

	gwsnd_tick();
	if (s.played + 256 > s.written) {               /* late, or the first */
		gw_u64 to = s.played + (s.running ? 1024 : 0);

		to -= (to - s.base) % s.frame;
		s.base += to - s.written;               /* the gap is not part of what the program gave */
		s.written = to;
	}
	room = SND_BUF - 512 - (unsigned)(s.written - s.played);
	if (n > room)
		n = room;
	n -= n % s.frame;
	for (i = 0; i < n; i += k) {
		at = (unsigned)((s.written + i) % SND_BUF);
		k = SND_BUF - at < n - i ? SND_BUF - at : n - i;
		{
			gw_u8 *t = s.buf + at;
			unsigned j;

			for (j = 0; j < k; j++)
				t[j] = d[i + j];
			snd_flush(t, k);
		}
	}
	s.written += n;
	return n;
}

void gwsnd_stop(void)
{
	if (s.adapter >= 0)
		snd_down();
}

void gwsnd_request(int adapter, GWSND_REQ *r, unsigned int len)
{
	int e;

	if (len < sizeof(*r) || r->magic != GWSND_MAGIC)
		return;
	r->result = GWSND_E_PARAM;
	if (r->op == GWSND_QUERY) {
		GWSND_OUT *o = (GWSND_OUT *)(r + 1);
		unsigned i, n, room = (len - sizeof(*r)) / sizeof(*o), nh = 0, nd = 0;

		r->n = 0;
		e = snd_up(adapter);
		if (e) {
			r->result = (unsigned)e;
			return;
		}
		n = (unsigned)s.nout < room ? (unsigned)s.nout : room;
		for (i = 0; i < n; i++) {
			const struct snd_out *q = &s.out[i];
			const char *t = q->dp ? "DisplayPort " : "HDMI ";
			gw_u32 c, sense;
			unsigned k = 0;

			snd_zero(&o[i], sizeof(o[i]));
			while (t[k]) {
				o[i].name[k] = t[k];
				k++;
			}
			o[i].name[k] = (char)('0' + (q->dp ? ++nd : ++nh));
			sense = snd_get(q->cad, q->pin, 0xF09, 0);
			o[i].present = sense >> 31;
			o[i].displayport = q->dp;
			c = snd_par(q->cad, q->conv[0], 9);
			o[i].channels = (gw_u8)(((c >> 13 & 7) << 1 | (c & 1)) + 1);
			c = snd_par(q->cad, q->conv[0], 0x0A);
			if (!c)
				c = snd_par(q->cad, q->afg, 0x0A);
			o[i].bits24 = c >> 19 & 1;
			o[i].rates = c >> 4 & 0x7f;     /* bit 4: 32 kHz ... bit 10: 192 kHz */
		}
		r->n = n;
		r->result = GWSND_OK;
		return;
	}
	if (r->op == GWSND_OPEN) {
		e = snd_up(adapter);
		r->result = e ? (unsigned)e : (unsigned)snd_open(r->out, r->rate, r->bits, r->channels);
		r->size = SND_BUF - 512;
		return;
	}
	if (!s.open || s.adapter != adapter)
		return;
	r->result = GWSND_OK;
	switch (r->op) {
	case GWSND_WRITE:
		if (r->n > len - sizeof(*r))
			r->n = len - sizeof(*r);
		r->n = snd_write((const gw_u8 *)(r + 1), r->n);
		if (r->n && !r->channels)       /* channels 1: the program has it paused */
			snd_run(1);
		break;
	case GWSND_POS:
		gwsnd_tick();
		break;
	case GWSND_PAUSE:
		gwsnd_tick();
		snd_run(!r->n);
		break;
	case GWSND_RESET:
		snd_run(0);
		gwsnd_tick();
		snd_zero(s.buf, SND_BUF);
		snd_flush(s.buf, SND_BUF);
		s.written = s.base = s.played;
		break;
	case GWSND_CLOSE:
		snd_run(0);
		snd_set(s.out[s.cur].cad, s.conv, 0x706, 0);
		snd_set(s.out[s.cur].cad, s.out[s.cur].pin, 0x732, 0);
		s.open = 0;
		break;
	default:
		r->result = GWSND_E_PARAM;
		return;
	}
	{
		gw_u64 p = s.played < s.written ? s.played : s.written;

		p = p > s.base ? p - s.base : 0;
		r->pos = (unsigned)p;
		r->pos_hi = (unsigned)(p >> 32);
		r->queued = s.written > s.played ? (unsigned)(s.written - s.played) : 0;
	}
}
