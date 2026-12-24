/*
 * GWSNDCV.H - what programs play, made into what goes over HDMI and DisplayPort: 16 or 32
 * bits (24 used), an even number of channels, 32 kHz and up. Shared by the 32-bit driver of
 * Windows NT (GWSNDNT.C) and the 16-bit one of Windows 3.x to ME (GWSND16.C); integers only.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

typedef struct {
	/* in */
	unsigned long irate;
	unsigned short ibits, ich, iframe;
	/* out */
	unsigned long orate;
	unsigned short obits, och, oframe;
	/* between two samples: 16.16 of an input sample per output sample */
	unsigned long step, at;
	short l0, r0, l1, r1;
	int direct;                             /* the same rate and channels: sample by sample */
} CONV;

/* 0: it can be played */
static int cv_init(CONV FARP *c, unsigned long rate, unsigned bits, unsigned ch, unsigned long rates, unsigned maxch, int wide)
{
	static const unsigned long r[7] = { 32000, 44100, 48000, 88200, 96000, 176400UL, 192000UL };
	int i;

	if ((bits != 8 && bits != 16 && bits != 24 && bits != 32) || !ch || ch > 8 || rate < 4000 || rate > 192000UL)
		return 1;
	c->irate = rate;
	c->ibits = (unsigned short)bits;
	c->ich = (unsigned short)ch;
	c->iframe = (unsigned short)(ch * bits / 8);
	for (i = 0; i < 7 && r[i] != rate; i++) ;
	c->direct = i < 7 && (rates >> i & 1) && bits >= 16 && ch >= 2 && !(ch & 1) && ch <= maxch && (bits == 16 || wide);
	if (!c->direct && ch > 2)
		return 1;
	c->orate = c->direct ? rate : rate % 11025 == 0 ? 44100UL : 48000UL;
	c->och = (unsigned short)(c->direct ? ch : 2);
	c->obits = (unsigned short)(c->direct && bits > 16 ? 32 : 16);
	c->oframe = (unsigned short)(c->och * (c->obits / 8));
	/* irate / orate in 16.16 */
	c->step = (rate << 12) / c->orate * 16 + ((rate << 12) % c->orate * 16) / c->orate;
	c->at = 0x20000UL;                              /* two samples are wanted first */
	c->l0 = c->r0 = c->l1 = c->r1 = 0;
	return 0;
}

static short cv_vol(long v, unsigned vol) { return (short)(vol >= 0xFFFFU ? v : v * (long)(vol >> 1) >> 15); }

static short cv_one(const unsigned char FARP *p, unsigned bits)
{
	switch (bits) {
	case 8: return (short)((p[0] - 128) << 8);
	case 16: return *(const short FARP *)p;
	case 24: return (short)(p[1] | p[2] << 8);
	}
	return *(const short FARP *)(p + 2);
}

/*
 * At most in bytes at s to at most out bytes at d; vl, vr: the volume. *used: the input
 * bytes that are done with. Returns the output bytes.
 */
static unsigned cv_run(CONV FARP *c, const unsigned char FARP *s, unsigned long in, unsigned char FARP *d, unsigned out,
                       unsigned vl, unsigned vr, unsigned long FARP *used)
{
	unsigned long u = 0;
	unsigned o = 0, k;

	if (c->direct) {
		static const unsigned char order[2][8] = { { 0, 1, 3, 2, 4, 5, 6, 7 }, { 0, 1, 3, 2, 6, 7, 4, 5 } };
		const unsigned char *q = order[c->och > 6];

		while (in - u >= c->iframe && o + c->oframe <= out) {
			for (k = 0; k < c->och; k++) {
				const unsigned char FARP *p = s + u + (c->och > 2 ? q[k] : k) * (c->ibits / 8);
				unsigned v = k & 1 ? vr : vl;

				if (c->obits == 16)
					*(short FARP *)(d + o) = cv_vol(*(const short FARP *)p, v);
				else {
					long x = c->ibits == 24 ? (long)((unsigned long)p[0] << 8 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 24)
								: *(const long FARP *)p;
					*(long FARP *)(d + o) = v >= 0xFFFFU ? x : (x >> 16) * (long)v;
				}
				o += c->obits / 8;
			}
			u += c->iframe;
		}
		*used = u;
		return o;
	}
	while (o + 4 <= out) {
		long f;

		while (c->at >= 0x10000UL) {
			if (in - u < c->iframe)
				goto end;
			c->l0 = c->l1;
			c->r0 = c->r1;
			c->l1 = cv_one(s + u, c->ibits);
			c->r1 = c->ich > 1 ? cv_one(s + u + c->ibits / 8, c->ibits) : c->l1;
			u += c->iframe;
			c->at -= 0x10000UL;
		}
		f = (long)(c->at >> 2);                 /* 14 bits: the products fit */
		((short FARP *)(d + o))[0] = cv_vol(c->l0 + (((long)c->l1 - c->l0) * (f >> 1) >> 13), vl);
		((short FARP *)(d + o))[1] = cv_vol(c->r0 + (((long)c->r1 - c->r0) * (f >> 1) >> 13), vr);
		o += 4;
		c->at += c->step;
	}
end:
	*used = u;
	return o;
}
