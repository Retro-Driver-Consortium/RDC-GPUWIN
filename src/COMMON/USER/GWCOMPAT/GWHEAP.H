/*
 * GWHEAP.H - memory for programs on Windows 95 to ME and NT 3.1 to 4.0: the heap
 * of these Windows walks a list of its free blocks at every HeapFree, and after a
 * renderer or a compiler has run for a while that list has many thousands of them
 * (Windows 98: four fifths of the processor's time). Here every step takes the same
 * short time whatever there is: free blocks are kept by size in 16 lists for each
 * power of two, with a bit for each list that is not empty (the two-level segregated
 * fit of Masmano, Ripoll, Crespo and Real, 2004, written anew).
 *
 * Blocks lie in pieces of 1 MB from VirtualAlloc; what is larger than 512 KB gets a
 * piece of its own. Addresses are multiples of 16. 32 bit only.
 *
 * Copyright (C) 2026 ages2001. SPDX-License-Identifier: GPL-2.0-or-later
 */

#define GWH_PIECE  0x100000u
#define GWH_OWN    0x80000u             /* from here on, a piece of its own */
#define GWH_FREE   1u
#define GWH_ALONE  2u                   /* a piece of its own */
#define GWH_FLAGS  7u

typedef struct gwh_block {
	struct gwh_block *before;       /* the block in front of it in the piece, NULL: the first */
	DWORD size;                     /* bytes behind this head, 8 more than a multiple of 16; and the flags */
	struct gwh_block *next, *prev;  /* free ones: their list */
} gwh_block;

#define GWH_HEAD 8u
#define GWH_MIN  24u

static gwh_block *gwh_list[25][16];
static DWORD gwh_rows, gwh_row[25];     /* lists that are not empty */
static LONG gwh_lock_;
static void *gwh_spare;                 /* one empty piece is kept */

static void gwh_lock(void)
{
	int n = 0;

	while (InterlockedExchange(&gwh_lock_, 1))
		Sleep(++n < 8 ? 0 : 1);
}

static void gwh_unlock(void)
{
	InterlockedExchange(&gwh_lock_, 0);
}

static unsigned gwh_top(DWORD v)        /* the highest bit; v is not 0 */
{
	DWORD r;

	__asm__("bsrl %1, %0" : "=r"(r) : "rm"(v));
	return r;
}

static unsigned gwh_low(DWORD v)
{
	DWORD r;

	__asm__("bsfl %1, %0" : "=r"(r) : "rm"(v));
	return r;
}

static void gwh_where(DWORD size, unsigned *f, unsigned *s)
{
	if (size < 256) {
		*f = 0;
		*s = size >> 4;
	} else {
		unsigned t = gwh_top(size);

		*f = t - 7;
		*s = size >> (t - 4) & 15;
	}
}

#define GWH_SIZE(b) ((b)->size & ~GWH_FLAGS)
#define GWH_AFTER(b) ((gwh_block *)((char *)(b) + GWH_HEAD + GWH_SIZE(b)))

static void gwh_put(gwh_block *b)
{
	unsigned f, s;

	gwh_where(GWH_SIZE(b), &f, &s);
	b->size |= GWH_FREE;
	b->prev = NULL;
	b->next = gwh_list[f][s];
	if (b->next)
		b->next->prev = b;
	gwh_list[f][s] = b;
	gwh_rows |= 1u << f;
	gwh_row[f] |= 1u << s;
}

static void gwh_take(gwh_block *b)
{
	unsigned f, s;

	gwh_where(GWH_SIZE(b), &f, &s);
	b->size &= ~GWH_FREE;
	if (b->next)
		b->next->prev = b->prev;
	if (b->prev) {
		b->prev->next = b->next;
	} else if (!(gwh_list[f][s] = b->next) && !(gwh_row[f] &= ~(1u << s))) {
		gwh_rows &= ~(1u << f);
	}
}

static gwh_block *gwh_find(DWORD size)
{
	unsigned f, s;
	DWORD m, up = size >= 256 ? size + (1u << (gwh_top(size) - 4)) - 1 : size;

	gwh_where(up, &f, &s);          /* every block of this list and the later ones is large enough */
	m = gwh_row[f] & ~0u << s;
	if (!m) {
		m = f < 24 ? gwh_rows & ~0u << (f + 1) : 0;
		if (!m)
			return NULL;
		f = gwh_low(m);
		m = gwh_row[f];
	}
	return gwh_list[f][gwh_low(m)];
}

/* what is behind the first bytes of a block becomes a free one */
static void gwh_cut(gwh_block *b, DWORD size)
{
	DWORD have = GWH_SIZE(b);
	gwh_block *r, *n;

	if (have < size + GWH_HEAD + GWH_MIN)
		return;
	b->size = size | (b->size & GWH_FLAGS);
	r = GWH_AFTER(b);
	r->before = b;
	r->size = have - size - GWH_HEAD;
	n = GWH_AFTER(r);
	if (n->size & GWH_FREE) {
		gwh_take(n);
		r->size += GWH_HEAD + GWH_SIZE(n);
		n = GWH_AFTER(r);
	}
	n->before = r;
	gwh_put(r);
}

static int gwh_piece(void)
{
	char *p = gwh_spare;
	gwh_block *b, *end;

	gwh_spare = NULL;
	if (!p)
		p = VirtualAlloc(NULL, GWH_PIECE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!p)
		return 0;
	b = (gwh_block *)(p + 8);
	b->before = NULL;
	b->size = GWH_PIECE - 24;       /* 8 bytes, its head, the head of the end */
	end = GWH_AFTER(b);
	end->before = b;
	end->size = 0;
	gwh_put(b);
	return 1;
}

static void *gwh_alloc(size_t n)
{
	DWORD size = n <= GWH_MIN ? GWH_MIN : ((DWORD)n + 7 & ~15u) + 8;
	gwh_block *b;
	char *p;

	if (n > 0x7FFF0000u)
		return NULL;
	if (size >= GWH_OWN) {
		p = VirtualAlloc(NULL, n + 16, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
		if (!p)
			return NULL;
		b = (gwh_block *)(p + 8);
		b->before = NULL;
		b->size = ((DWORD)n + 7 & ~7u) | GWH_ALONE;
		return p + 16;
	}
	gwh_lock();
	b = gwh_find(size);
	if (!b && gwh_piece())
		b = gwh_find(size);
	if (b) {
		gwh_take(b);
		gwh_cut(b, size);
	}
	gwh_unlock();
	return b ? (char *)b + GWH_HEAD : NULL;
}

static size_t gwh_msize(void *p)
{
	return GWH_SIZE((gwh_block *)((char *)p - GWH_HEAD));
}

static void gwh_free(void *p)
{
	gwh_block *b = (gwh_block *)((char *)p - GWH_HEAD), *n;
	void *back = NULL;

	if (b->size & GWH_ALONE) {
		VirtualFree((char *)b - 8, 0, MEM_RELEASE);
		return;
	}
	gwh_lock();
	if (b->size & GWH_FREE) {               /* freed twice: the second time is ignored, as HeapFree does */
		gwh_unlock();
		return;
	}
	n = GWH_AFTER(b);
	if (n->size & GWH_FREE) {
		gwh_take(n);
		b->size += GWH_HEAD + GWH_SIZE(n);
		n = GWH_AFTER(b);
		n->before = b;
	}
	if (b->before && b->before->size & GWH_FREE) {
		gwh_block *f = b->before;

		gwh_take(f);
		f->size += GWH_HEAD + GWH_SIZE(b);
		b = f;
		n->before = b;
	}
	if (!b->before && !n->size) {           /* the whole piece */
		if (gwh_spare)
			back = (char *)b - 8;
		else
			gwh_spare = (char *)b - 8;
	} else {
		gwh_put(b);
	}
	gwh_unlock();
	if (back)
		VirtualFree(back, 0, MEM_RELEASE);
}

/* the same place when it fits; NULL: elsewhere */
static void *gwh_resize(void *p, size_t n)
{
	gwh_block *b = (gwh_block *)((char *)p - GWH_HEAD), *a;
	DWORD size = n <= GWH_MIN ? GWH_MIN : ((DWORD)n + 7 & ~15u) + 8, have = GWH_SIZE(b);

	if (n > 0x7FFF0000u)
		return NULL;
	if (b->size & GWH_ALONE)
		return n <= have && n >= have / 2 ? p : NULL;
	if (size >= GWH_OWN)
		return NULL;
	gwh_lock();
	if (size > have) {
		a = GWH_AFTER(b);
		if (!(a->size & GWH_FREE) || have + GWH_HEAD + GWH_SIZE(a) < size) {
			gwh_unlock();
			return NULL;
		}
		gwh_take(a);
		b->size += GWH_HEAD + GWH_SIZE(a);
		GWH_AFTER(b)->before = b;
	}
	gwh_cut(b, size);
	gwh_unlock();
	return p;
}
