/*
 * GWKMATH.C - for OpenCL kernels: the five functions of the C library that MinGW's own
 * mathematics (fmaf, floorf, expf and so on, linked to every kernel that calls them)
 * expect from MSVCRT.DLL. A kernel's DLL has no imports.
 *
 * By ages2001, part of GPUWIN and WINVBE.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

static int err;

int *_errno(void)
{
	return &err;
}

void __mingw_raise_matherr(int typ, const char *name, double a, double b, double r)
{
	(void)typ; (void)name; (void)a; (void)b; (void)r;
}

double log10(double x)
{
	double r;

	__asm__("fldlg2\n\tfxch\n\tfyl2x" : "=t" (r) : "0" (x) : "st(1)");
	return r;
}

double tan(double x)
{
	double one, r;
	unsigned short sw;

	__asm__("fptan\n\tfnstsw %2" : "=t" (one), "=u" (r), "=a" (sw) : "0" (x));
	if (sw & 0x400) {                       /* beyond 2^63 */
		double pi2, y = x;

		__asm__("fldpi\n\tfadd %%st(0)" : "=t" (pi2));
		do
			__asm__("fprem1\n\tfnstsw %1" : "=t" (y), "=a" (sw) : "0" (y), "u" (pi2));
		while (sw & 0x400);
		__asm__("fptan" : "=t" (one), "=u" (r) : "0" (y));
	}
	return r;
}

double frexp(double x, int *e)
{
	union { double d; unsigned long long u; } v;
	int k;

	v.d = x;
	k = (int)(v.u >> 52) & 0x7ff;
	*e = 0;
	if (x == 0 || k == 0x7ff)
		return x;
	if (!k) {
		v.d = x * 18014398509481984.0;  /* 2^54 */
		k = ((int)(v.u >> 52) & 0x7ff) - 54;
	}
	*e = k - 1022;
	v.u = (v.u & ~(0x7ffull << 52)) | 1022ull << 52;
	return v.d;
}
