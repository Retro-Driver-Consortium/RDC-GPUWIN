/*
 * GPUWIN LKPI - kernel infrastructure for the DRM core (LKPIKRN.H): 64-bit
 * atomics, wound/wait mutexes, the XArray subset with IDR and IDA on top,
 * high-resolution timers and the current task.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "../GWOS/GWOS.H"

struct task_struct lkpi_task = { .comm = "gpuwin", .pid = 1, .tgid = 1, .group_leader = &lkpi_task };

u64 lkpi_div64_u64_rem(u64 a, u64 b, u64 *rem)
{
	u64 q = div64_u64(a, b);

	*rem = a - q * b;
	return q;
}

int lkpi_vprintk(const char *fmt, va_list ap)
{
	char line[512];
	int r = vsnprintf(line, sizeof(line), fmt, ap);

	return lkpi_printk("%s", line) ? r : r;
}

int lkpi_dev_printk(const char *lvl, const struct device *d, const char *fmt, ...)
{
	char line[512];
	va_list ap;
	int n;

	if (lvl && lvl[0] == '\001' && lvl[1])
		n = snprintf(line, sizeof(line), "%s%s: ", lvl, dev_name(d));
	else
		n = snprintf(line, sizeof(line), "%s: ", dev_name(d));
	va_start(ap, fmt);
	vsnprintf(line + n, sizeof(line) - n, fmt, ap);
	va_end(ap);
	return lkpi_printk("%s", line);
}

/* ---- 64-bit atomics: one CPU, interrupts off around the update ------------- */

s64 lkpi_atomic64_op(atomic64_t *v, s64 add, int ret_old, int set, s64 setv)
{
	unsigned long f = lkpi_irq_save();
	s64 old = v->counter;

	v->counter = set ? setv : old + add;
	lkpi_irq_restore(f);
	return ret_old ? old : v->counter;
}

s64 lkpi_atomic64_cmpxchg(atomic64_t *v, s64 o, s64 n)
{
	unsigned long f = lkpi_irq_save();
	s64 old = v->counter;

	if (old == o)
		v->counter = n;
	lkpi_irq_restore(f);
	return old;
}

/* ---- wound/wait mutexes ----------------------------------------------------
 * (ww_mutex_lock is in LKPISCH.C: it waits as a mutex does) */

int ww_mutex_trylock(struct ww_mutex *l, struct ww_acquire_ctx *c)
{
	if (c && l->ctx == c)
		return 0;
	if (!mutex_trylock(&l->base))
		return 0;
	l->ctx = c;
	if (c)
		c->acquired++;
	return 1;
}

void ww_mutex_unlock(struct ww_mutex *l)
{
	if (l->ctx)
		l->ctx->acquired--;
	l->ctx = NULL;
	mutex_unlock(&l->base);
}

/* ---- XArray: sorted (index, entry) pairs ---------------------------------- */

void xa_init_flags(struct xarray *xa, gfp_t flags)
{
	spin_lock_init(&xa->xa_lock);
	xa->xa_flags = flags;
	xa->count = xa->size = 0;
	xa->slots = NULL;
	xa->next = 0;
}

void xa_destroy(struct xarray *xa)
{
	kfree(xa->slots);
	xa->slots = NULL;
	xa->count = xa->size = 0;
}

/* position of index, or where it would go */
static unsigned int xa_pos(const struct xarray *xa, unsigned long index, bool *found)
{
	unsigned int lo = 0, hi = xa->count;

	while (lo < hi) {
		unsigned int mid = (lo + hi) / 2;

		if (xa->slots[mid].index < index)
			lo = mid + 1;
		else
			hi = mid;
	}
	*found = lo < xa->count && xa->slots[lo].index == index;
	return lo;
}

static int xa_put(struct xarray *xa, unsigned int pos, unsigned long index, void *entry)
{
	if (xa->count == xa->size) {
		unsigned int n = xa->size ? xa->size * 2 : 16;
		struct lkpi_xa_slot *s = krealloc(xa->slots, n * sizeof(*s), GFP_KERNEL);

		if (!s)
			return -ENOMEM;
		xa->slots = s;
		xa->size = n;
	}
	memmove(&xa->slots[pos + 1], &xa->slots[pos], (xa->count - pos) * sizeof(xa->slots[0]));
	xa->slots[pos].index = index;
	xa->slots[pos].entry = entry;
	xa->count++;
	return 0;
}

static void xa_drop(struct xarray *xa, unsigned int pos)
{
	memmove(&xa->slots[pos], &xa->slots[pos + 1], (xa->count - pos - 1) * sizeof(xa->slots[0]));
	xa->count--;
}

void *xa_load(struct xarray *xa, unsigned long index)
{
	bool found;
	unsigned int pos = xa_pos(xa, index, &found);
	void *e = found ? xa->slots[pos].entry : NULL;

	return xa_is_zero(e) ? NULL : e;
}

void *xa_store(struct xarray *xa, unsigned long index, void *entry, gfp_t gfp)
{
	bool found;
	unsigned int pos;
	void *old = NULL;

	(void)gfp;
	if (!entry && (xa->xa_flags & XA_FLAGS_TRACK_FREE))
		entry = NULL;
	pos = xa_pos(xa, index, &found);
	if (found) {
		old = xa->slots[pos].entry;
		if (entry)
			xa->slots[pos].entry = entry;
		else
			xa_drop(xa, pos);
	} else if (entry && xa_put(xa, pos, index, entry)) {
		return XA_ERROR(-ENOMEM);
	}
	return xa_is_zero(old) ? NULL : old;
}

void *xa_erase(struct xarray *xa, unsigned long index)
{
	return xa_store(xa, index, NULL, 0);
}

void *xa_cmpxchg(struct xarray *xa, unsigned long index, void *old, void *entry, gfp_t gfp)
{
	bool found;
	unsigned int pos = xa_pos(xa, index, &found);
	void *cur = found ? xa->slots[pos].entry : NULL;

	if (cur != old && !(old == NULL && xa_is_zero(cur)))
		return xa_is_zero(cur) ? NULL : cur;
	if (found && !entry)
		xa_drop(xa, pos);
	else if (found)
		xa->slots[pos].entry = entry;
	else if (entry && xa_put(xa, pos, index, entry))
		return XA_ERROR(-ENOMEM);
	(void)gfp;
	return xa_is_zero(cur) ? NULL : cur;
}

int xa_insert(struct xarray *xa, unsigned long index, void *entry, gfp_t gfp)
{
	bool found;
	unsigned int pos = xa_pos(xa, index, &found);

	(void)gfp;
	if (found)
		return -EBUSY;
	return xa_put(xa, pos, index, entry ? entry : XA_ZERO_ENTRY);
}

int xa_reserve(struct xarray *xa, unsigned long index, gfp_t gfp)
{
	int r = xa_insert(xa, index, NULL, gfp);

	return r == -EBUSY ? 0 : r;
}

/* the lowest free index in [min, max] */
static int xa_free_index(struct xarray *xa, unsigned long min, unsigned long max, unsigned long *out)
{
	bool found;
	unsigned int pos = xa_pos(xa, min, &found);
	unsigned long want = min;

	for (; pos < xa->count && xa->slots[pos].index == want; pos++) {
		if (want == max)
			return -EBUSY;
		want++;
	}
	if (want > max)
		return -EBUSY;
	*out = want;
	return 0;
}

int xa_alloc(struct xarray *xa, u32 *id, void *entry, struct xa_limit limit, gfp_t gfp)
{
	unsigned long idx, min = limit.min;
	bool found;
	int r;

	(void)gfp;
	if ((xa->xa_flags & XA_FLAGS_ZERO_BUSY) && min == 0)
		min = 1;
	r = xa_free_index(xa, min, limit.max, &idx);
	if (r)
		return r;
	r = xa_put(xa, xa_pos(xa, idx, &found), idx, entry ? entry : XA_ZERO_ENTRY);
	if (!r)
		*id = (u32)idx;
	return r;
}

int xa_alloc_cyclic(struct xarray *xa, u32 *id, void *entry, struct xa_limit limit, u32 *next, gfp_t gfp)
{
	u32 min = limit.min;
	int r;

	if (*next > min && *next <= limit.max)
		limit.min = *next;
	r = xa_alloc(xa, id, entry, limit, gfp);
	if (r == -EBUSY && limit.min != min) {
		limit.min = min;
		r = xa_alloc(xa, id, entry, limit, gfp);
		if (!r)
			r = 1;                   /* wrapped */
	}
	if (r >= 0)
		*next = *id + 1;
	return r;
}

void *xa_find(struct xarray *xa, unsigned long *index, unsigned long max, unsigned int filter)
{
	bool found;
	unsigned int pos = xa_pos(xa, *index, &found);

	(void)filter;
	for (; pos < xa->count && xa->slots[pos].index <= max; pos++) {
		if (!xa_is_zero(xa->slots[pos].entry)) {
			*index = xa->slots[pos].index;
			return xa->slots[pos].entry;
		}
	}
	return NULL;
}

void *xa_find_after(struct xarray *xa, unsigned long *index, unsigned long max, unsigned int filter)
{
	unsigned long i = *index + 1;
	void *e;

	if (*index == ULONG_MAX)
		return NULL;
	e = xa_find(xa, &i, max, filter);
	if (e)
		*index = i;
	return e;
}

/* ---- IDR and IDA ------------------------------------------------------------ */

int idr_alloc_u32(struct idr *idr, void *ptr, u32 *id, unsigned long max, gfp_t gfp)
{
	u32 base = idr->idr_base;
	int r;

	if (*id < base)
		*id = base;
	r = xa_alloc(&idr->idr_rt, id, ptr, XA_LIMIT(*id, max > UINT_MAX ? UINT_MAX : (u32)max), gfp);
	return r == -EBUSY ? -ENOSPC : r;
}

int idr_alloc(struct idr *idr, void *ptr, int start, int end, gfp_t gfp)
{
	u32 id = start < 0 ? 0 : (u32)start;
	int r;

	if (WARN_ON_ONCE(start < 0))
		return -EINVAL;
	r = idr_alloc_u32(idr, ptr, &id, end > 0 ? (unsigned long)end - 1 : INT_MAX, gfp);
	return r ? r : (int)id;
}

int idr_alloc_cyclic(struct idr *idr, void *ptr, int start, int end, gfp_t gfp)
{
	u32 id = idr->idr_next > (u32)start ? idr->idr_next : (u32)start;
	int r = idr_alloc_u32(idr, ptr, &id, end > 0 ? (unsigned long)end - 1 : INT_MAX, gfp);

	if (r == -ENOSPC && id != (u32)start) {
		id = start;
		r = idr_alloc_u32(idr, ptr, &id, end > 0 ? (unsigned long)end - 1 : INT_MAX, gfp);
	}
	if (r)
		return r;
	idr->idr_next = id + 1;
	return id;
}

void *idr_replace(struct idr *idr, void *ptr, unsigned long id)
{
	bool found;
	unsigned int pos = xa_pos(&idr->idr_rt, id, &found);
	void *old;

	if (!found)
		return ERR_PTR(-ENOENT);
	old = idr->idr_rt.slots[pos].entry;
	idr->idr_rt.slots[pos].entry = ptr ? ptr : XA_ZERO_ENTRY;
	return xa_is_zero(old) ? NULL : old;
}

void *idr_get_next_ul(struct idr *idr, unsigned long *nextid)
{
	return xa_find(&idr->idr_rt, nextid, ULONG_MAX, 0);
}

void *idr_get_next(struct idr *idr, int *nextid)
{
	unsigned long id = *nextid;
	void *e = idr_get_next_ul(idr, &id);

	if (e)
		*nextid = (int)id;
	return e;
}

int idr_for_each(const struct idr *idr, int (*fn)(int id, void *p, void *data), void *data)
{
	unsigned int i;

	for (i = 0; i < idr->idr_rt.count; i++) {
		void *e = idr->idr_rt.slots[i].entry;
		int r;

		if (xa_is_zero(e))
			continue;
		r = fn((int)idr->idr_rt.slots[i].index, e, data);
		if (r)
			return r;
	}
	return 0;
}

int ida_alloc_range(struct ida *ida, unsigned int min, unsigned int max, gfp_t gfp)
{
	u32 id;
	int r = xa_alloc(&ida->xa, &id, XA_ZERO_ENTRY, XA_LIMIT(min, max > INT_MAX ? INT_MAX : max), gfp);

	return r ? (r == -EBUSY ? -ENOSPC : r) : (int)id;
}

/* ---- high-resolution timers: a list LKPI polls while it waits ------------ */

static struct hrtimer *lkpi_hrtimers;
static int lkpi_hrtimer_running;

static void lkpi_hrtimer_unlink(struct hrtimer *t)
{
	struct hrtimer **pp;

	for (pp = &lkpi_hrtimers; *pp; pp = &(*pp)->next)
		if (*pp == t) {
			*pp = t->next;
			break;
		}
	t->next = NULL;
	t->active = 0;
}

void hrtimer_setup(struct hrtimer *t, enum hrtimer_restart (*fn)(struct hrtimer *), int clock, enum hrtimer_mode mode)
{
	(void)clock;
	(void)mode;
	t->function = fn;
	t->node.expires = 0;
	t->active = 0;
	t->next = NULL;
}

void hrtimer_start_range_ns(struct hrtimer *t, ktime_t tim, u64 slack, enum hrtimer_mode mode)
{
	unsigned long f = lkpi_irq_save();

	(void)slack;
	if (t->active)
		lkpi_hrtimer_unlink(t);
	t->node.expires = (mode & HRTIMER_MODE_REL) ? ktime_get() + tim : tim;
	t->active = 1;
	t->next = lkpi_hrtimers;
	lkpi_hrtimers = t;
	lkpi_irq_restore(f);
}

int hrtimer_cancel(struct hrtimer *t)
{
	unsigned long f = lkpi_irq_save();
	int a = t->active;

	if (a)
		lkpi_hrtimer_unlink(t);
	lkpi_irq_restore(f);
	return a;
}

void lkpi_hrtimer_poll(void)
{
	ktime_t now;
	struct hrtimer *t;

	if (lkpi_hrtimer_running)
		return;
	lkpi_hrtimer_running = 1;
	now = ktime_get();          /* once: a periodic timer that is late runs once, not until it caught up */
again:
	for (t = lkpi_hrtimers; t; t = t->next)
		if (t->node.expires <= now) {
			lkpi_hrtimer_unlink(t);
			if (t->function && t->function(t) == HRTIMER_RESTART && !t->active)
				hrtimer_start_range_ns(t, t->node.expires, 0, HRTIMER_MODE_ABS);
			goto again;         /* the list changed */
		}
	lkpi_hrtimer_running = 0;
}

u64 hrtimer_forward(struct hrtimer *t, ktime_t now, ktime_t interval)
{
	u64 n;

	if (interval <= 0 || now < t->node.expires)
		return 0;
	n = div64_u64((u64)(now - t->node.expires), (u64)interval) + 1;
	t->node.expires += (ktime_t)n * interval;
	return n;
}

/* ---- bitmaps ----------------------------------------------------------------- */

unsigned long find_next_bit(const unsigned long *addr, unsigned long size, unsigned long offset)
{
	for (; offset < size; offset++)
		if (addr[BIT_WORD(offset)] & BIT_MASK(offset))
			return offset;
	return size;
}

unsigned long find_next_zero_bit(const unsigned long *addr, unsigned long size, unsigned long offset)
{
	for (; offset < size; offset++)
		if (!(addr[BIT_WORD(offset)] & BIT_MASK(offset)))
			return offset;
	return size;
}

unsigned int bitmap_weight(const unsigned long *s, unsigned int n)
{
	unsigned int i, w = 0;

	for (i = 0; i < n; i++)
		w += (s[BIT_WORD(i)] >> (i % BITS_PER_LONG)) & 1;
	return w;
}

void bitmap_set(unsigned long *map, unsigned int start, unsigned int n)
{
	while (n--) {
		map[BIT_WORD(start)] |= BIT_MASK(start);
		start++;
	}
}

void bitmap_clear(unsigned long *map, unsigned int start, unsigned int n)
{
	while (n--) {
		map[BIT_WORD(start)] &= ~BIT_MASK(start);
		start++;
	}
}

/* ---- the FPU in kernel code ------------------------------------------------- */

/* the interrupted state of each nesting level: i386 fnsave (108 bytes; the
 * code here uses the x87 only, -mno-sse), amd64 fxsave (512 bytes); CR0.TS
 * cleared for the time (lazy FPU switching of the OS) and put back */
#define LKPI_FPU_DEPTH 4
static unsigned char lkpi_fpu_area[LKPI_FPU_DEPTH][512] __attribute__((aligned(16)));
static unsigned long lkpi_fpu_cr0[LKPI_FPU_DEPTH];
static int lkpi_fpu_depth;

void lkpi_fpu_begin(void)
{
	unsigned long cr0;
	int d = lkpi_fpu_depth++;

	if (d >= LKPI_FPU_DEPTH)
		return;                 /* deeper: the state of the level above is kept */
	__asm__ __volatile__("mov %%cr0, %0" : "=r"(cr0));
	lkpi_fpu_cr0[d] = cr0;
	__asm__ __volatile__("clts");
#ifdef __x86_64__
	__asm__ __volatile__("fxsave %0" : "=m"(lkpi_fpu_area[d]));
#else
	__asm__ __volatile__("fnsave %0" : "=m"(lkpi_fpu_area[d]));
#endif
	__asm__ __volatile__("fninit");
}

void lkpi_fpu_end(void)
{
	int d = --lkpi_fpu_depth;
	unsigned long cr0;

	if (d < 0) {
		lkpi_fpu_depth = 0;
		return;
	}
	if (d >= LKPI_FPU_DEPTH)
		return;
#ifdef __x86_64__
	__asm__ __volatile__("fxrstor %0" : : "m"(lkpi_fpu_area[d]));
#else
	__asm__ __volatile__("frstor %0" : : "m"(lkpi_fpu_area[d]));
#endif
	if (lkpi_fpu_cr0[d] & 8) {      /* TS was set: set again */
		__asm__ __volatile__("mov %%cr0, %0" : "=r"(cr0));
		__asm__ __volatile__("mov %0, %%cr0" : : "r"(cr0 | 8));
	}
}
