/*
 * GPUWIN LKPI - more kernel services (LKPIEXT.H): wait queue entries,
 * tasklets, the radix tree's slots, slab caches, io_mapping, kobjects,
 * notifier chains, random numbers.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "../GWOS/GWOS.H"

/* ---- wait queues --------------------------------------------------------------- */

static void lkpi_wake_entries(wait_queue_head_t *q, unsigned int mode, int nr, void *key)
{
	struct wait_queue_entry *w, *n;

	list_for_each_entry_safe(w, n, &q->head, entry) {
		int r = w->func(w, mode, 0, key);

		if (r < 0)
			break;
		if (r && (w->flags & WQ_FLAG_EXCLUSIVE) && nr > 0 && !--nr)
			break;
	}
}

void lkpi_wake_up_locked(wait_queue_head_t *q, unsigned int mode, int nr, void *key)
{
	q->seq++;
	lkpi_wake_entries(q, mode, nr, key);
}

void lkpi_wake_up(wait_queue_head_t *q, unsigned int mode, int nr, void *key)
{
	unsigned long f;

	spin_lock_irqsave(&q->lock, f);
	lkpi_wake_up_locked(q, mode, nr, key);
	spin_unlock_irqrestore(&q->lock, f);
}

int default_wake_function(struct wait_queue_entry *w, unsigned int mode, int flags, void *key)
{
	(void)w;
	(void)mode;
	(void)flags;
	(void)key;
	return 1;
}

int autoremove_wake_function(struct wait_queue_entry *w, unsigned int mode, int flags, void *key)
{
	int r = default_wake_function(w, mode, flags, key);

	if (r)
		list_del_init(&w->entry);
	return r;
}

int woken_wake_function(struct wait_queue_entry *w, unsigned int mode, int flags, void *key)
{
	w->flags |= WQ_FLAG_WOKEN;
	return default_wake_function(w, mode, flags, key);
}

void add_wait_queue(wait_queue_head_t *q, struct wait_queue_entry *w)
{
	unsigned long f;

	w->flags &= ~WQ_FLAG_EXCLUSIVE;
	spin_lock_irqsave(&q->lock, f);
	list_add(&w->entry, &q->head);
	spin_unlock_irqrestore(&q->lock, f);
}

void add_wait_queue_exclusive(wait_queue_head_t *q, struct wait_queue_entry *w)
{
	unsigned long f;

	w->flags |= WQ_FLAG_EXCLUSIVE;
	spin_lock_irqsave(&q->lock, f);
	list_add_tail(&w->entry, &q->head);
	spin_unlock_irqrestore(&q->lock, f);
}

void remove_wait_queue(wait_queue_head_t *q, struct wait_queue_entry *w)
{
	unsigned long f;

	spin_lock_irqsave(&q->lock, f);
	list_del_init(&w->entry);
	spin_unlock_irqrestore(&q->lock, f);
}

void prepare_to_wait(wait_queue_head_t *q, struct wait_queue_entry *w, int state)
{
	unsigned long f;

	(void)state;
	w->flags &= ~WQ_FLAG_EXCLUSIVE;
	spin_lock_irqsave(&q->lock, f);
	if (list_empty(&w->entry))
		list_add(&w->entry, &q->head);
	spin_unlock_irqrestore(&q->lock, f);
}

void prepare_to_wait_exclusive(wait_queue_head_t *q, struct wait_queue_entry *w, int state)
{
	unsigned long f;

	(void)state;
	w->flags |= WQ_FLAG_EXCLUSIVE;
	spin_lock_irqsave(&q->lock, f);
	if (list_empty(&w->entry))
		list_add_tail(&w->entry, &q->head);
	spin_unlock_irqrestore(&q->lock, f);
}

long prepare_to_wait_event(wait_queue_head_t *q, struct wait_queue_entry *w, int state)
{
	prepare_to_wait(q, w, state);
	return 0;
}

void finish_wait(wait_queue_head_t *q, struct wait_queue_entry *w)
{
	unsigned long f;

	if (!list_empty(&w->entry)) {
		spin_lock_irqsave(&q->lock, f);
		list_del_init(&w->entry);
		spin_unlock_irqrestore(&q->lock, f);
	}
}

/* one step of a wait: let timers run; the caller loops until woken */
long wait_woken(struct wait_queue_entry *w, unsigned int mode, long timeout)
{
	(void)mode;
	if (!(w->flags & WQ_FLAG_WOKEN) && timeout > 0) {
		lkpi_relax();
		msleep(1);
		timeout = timeout > 1 ? timeout - 1 : 0;
	}
	w->flags &= ~WQ_FLAG_WOKEN;
	return timeout;
}

/* ---- tasklets ------------------------------------------------------------------- */

void tasklet_init(struct tasklet_struct *t, void (*func)(unsigned long), unsigned long data)
{
	memset(t, 0, sizeof(*t));
	t->func = func;
	t->data = data;
}

void tasklet_setup(struct tasklet_struct *t, void (*callback)(struct tasklet_struct *))
{
	memset(t, 0, sizeof(*t));
	t->use_callback = true;
	t->callback = callback;
}

/* ---- the radix tree's slots ---------------------------------------------------------- */

void *lkpi_radix_slot(struct radix_tree_root *r, unsigned long index)
{
	unsigned int i;

	for (i = 0; i < r->xa.count; i++)
		if (r->xa.slots[i].index == index)
			return &r->xa.slots[i].entry;
	return NULL;
}

unsigned int radix_tree_gang_lookup_tag(struct radix_tree_root *r, void **results, unsigned long first,
					unsigned int max, unsigned int tag)
{
	unsigned long i = first;
	unsigned int n = 0;
	void *t;

	for (t = xa_find(&r->tags[tag], &i, ULONG_MAX, 0); t && n < max;
	     t = (i == ULONG_MAX ? NULL : xa_find_after(&r->tags[tag], &i, ULONG_MAX, 0)))
		results[n++] = xa_load(&r->xa, i);
	return n;
}

/* ---- broken-down time (UTC plus an offset in seconds) ---------------------------------- */

void time64_to_tm(time64_t t, int offset, struct tm *res)
{
	static const unsigned char mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	long long days, secs;
	long y = 1970;
	int m, leap;

	t += offset;
	days = t / 86400;
	secs = t % 86400;
	if (secs < 0) {
		secs += 86400;
		days--;
	}
	res->tm_hour = (int)(secs / 3600);
	res->tm_min = (int)(secs % 3600 / 60);
	res->tm_sec = (int)(secs % 60);
	res->tm_wday = (int)((4 + days % 7 + 7) % 7);         /* 1 January 1970 was a Thursday */
	for (;;) {
		long long ylen;

		leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
		ylen = leap ? 366 : 365;
		if (days < 0) {
			y--;
			leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
			days += leap ? 366 : 365;
			continue;
		}
		if (days < ylen)
			break;
		days -= ylen;
		y++;
	}
	res->tm_year = y - 1900;
	res->tm_yday = (int)days;
	for (m = 0; m < 12; m++) {
		int ml = mdays[m] + (m == 1 && leap);

		if (days < ml)
			break;
		days -= ml;
	}
	res->tm_mon = m;
	res->tm_mday = (int)days + 1;
}

/* ---- slab caches ------------------------------------------------------------------- */

struct kmem_cache *kmem_cache_create(const char *name, unsigned int size, unsigned int align, unsigned int flags,
				     void (*ctor)(void *))
{
	struct kmem_cache *c = kzalloc(sizeof(*c), GFP_KERNEL);

	(void)align;
	(void)flags;
	if (!c)
		return NULL;
	c->name = name;
	c->size = size;
	c->ctor = ctor;
	return c;
}

void kmem_cache_destroy(struct kmem_cache *c)
{
	kfree(c);
}

void *kmem_cache_alloc(struct kmem_cache *c, gfp_t gfp)
{
	void *p = kzalloc(c->size, gfp);

	if (p && c->ctor)
		c->ctor(p);
	return p;
}

void kmem_cache_free(struct kmem_cache *c, void *p)
{
	(void)c;
	kfree(p);
}

/* ---- kobjects: named, not in sysfs ---------------------------------------------- */

static void lkpi_kobject_name(struct kobject *k, const char *fmt, va_list ap)
{
	if (fmt)
		k->name = kvasprintf(GFP_KERNEL, fmt, ap);
	if (!k->name)
		k->name = "";
}

int kobject_init_and_add(struct kobject *k, const void *t, struct kobject *p, const char *fmt, ...)
{
	va_list ap;

	(void)t;
	k->parent = p;
	va_start(ap, fmt);
	lkpi_kobject_name(k, fmt, ap);
	va_end(ap);
	return 0;
}

int kobject_add(struct kobject *k, struct kobject *p, const char *fmt, ...)
{
	va_list ap;

	k->parent = p;
	va_start(ap, fmt);
	lkpi_kobject_name(k, fmt, ap);
	va_end(ap);
	return 0;
}

/* ---- io_mapping ------------------------------------------------------------------- */

static struct io_mapping *lkpi_io_maps;

/* where a piece of a card's memory is mapped already, or NULL */
void *lkpi_io_mapping_find(phys_addr_t pa, size_t size)
{
	struct io_mapping *m;

	for (m = lkpi_io_maps; m; m = m->next)
		if (pa >= m->base && pa + size <= m->base + m->size)
			return (char *)m->iomem + (unsigned long)(pa - m->base);
	return NULL;
}

bool lkpi_io_mapping_has(const void *va)
{
	struct io_mapping *m;

	for (m = lkpi_io_maps; m; m = m->next)
		if ((const char *)va >= (const char *)m->iomem && (const char *)va < (const char *)m->iomem + m->size)
			return true;
	return false;
}

struct io_mapping *io_mapping_init_wc(struct io_mapping *m, resource_size_t base, unsigned long size)
{
	memset(m, 0, sizeof(*m));
	m->base = base;
	m->size = size;
	m->iomem = ioremap_wc(base, size);
	if (!m->iomem)
		printk(KERN_INFO "GPUWIN: aperture %llx+%lx mapped in windows\n", (unsigned long long)base, size);
	if (m->iomem) {
		m->next = lkpi_io_maps;
		lkpi_io_maps = m;
	}
	return m;
}

void io_mapping_fini(struct io_mapping *m)
{
	struct io_mapping **p;
	int i;

	for (p = &lkpi_io_maps; *p; p = &(*p)->next)
		if (*p == m) {
			*p = m->next;
			break;
		}
	if (m->iomem)
		iounmap(m->iomem);
	m->iomem = NULL;
	for (i = 0; i < LKPI_IOWIN; i++)
		if (m->win[i].va) {
			iounmap(m->win[i].va);
			m->win[i].va = NULL;
		}
}

/* mappings io_mapping_map_wc made itself, until io_mapping_unmap */
struct lkpi_iomap { void __iomem *va; struct lkpi_iomap *next; };
static struct lkpi_iomap *lkpi_iomaps;

void __iomem *lkpi_io_mapping_map(struct io_mapping *m, unsigned long off, unsigned long size)
{
	struct lkpi_iomap *e;
	void __iomem *va;

	if (m->iomem)
		return (u8 __iomem *)m->iomem + off;
	if (off >= m->size)
		return NULL;
	if (size > m->size - off)
		size = m->size - off;
	va = ioremap_wc(m->base + off, size);
	e = va ? kzalloc(sizeof(*e), GFP_KERNEL) : NULL;
	if (!e) {
		if (va)
			iounmap(va);
		return NULL;
	}
	e->va = va;
	e->next = lkpi_iomaps;
	lkpi_iomaps = e;
	return va;
}

void lkpi_io_mapping_unmap(void __iomem *va)
{
	struct lkpi_iomap **pp;

	for (pp = &lkpi_iomaps; *pp; pp = &(*pp)->next)
		if ((*pp)->va == va) {
			struct lkpi_iomap *e = *pp;

			*pp = e->next;
			iounmap(e->va);
			kfree(e);
			return;
		}
}

/* a page: from one of the 1 MB windows (the least recently used one moves); the
 * pointer is used before the next page is asked for (kmap_atomic rules) */
void __iomem *lkpi_io_mapping_page(struct io_mapping *m, unsigned long off)
{
	resource_size_t wo = off & ~(resource_size_t)(SZ_1M - 1);
	unsigned long len = m->size - wo < SZ_1M ? m->size - wo : SZ_1M;
	int i, lru = 0;

	if (m->iomem)
		return (u8 __iomem *)m->iomem + off;
	if (off >= m->size)
		return NULL;
	for (i = 0; i < LKPI_IOWIN; i++) {
		if (m->win[i].va && m->win[i].off == wo) {
			m->win[i].used = ++m->tick;
			return (u8 __iomem *)m->win[i].va + (off - wo);
		}
		if (!m->win[i].va || m->win[i].used < m->win[lru].used)
			lru = i;
		if (!m->win[lru].va)
			break;
	}
	if (m->win[lru].va)
		iounmap(m->win[lru].va);
	m->win[lru].va = ioremap_wc(m->base + wo, len);
	m->win[lru].off = wo;
	m->win[lru].used = ++m->tick;
	return m->win[lru].va ? (u8 __iomem *)m->win[lru].va + (off - wo) : NULL;
}

struct io_mapping *io_mapping_create_wc(resource_size_t base, unsigned long size)
{
	struct io_mapping *m = kzalloc(sizeof(*m), GFP_KERNEL);

	if (m && !io_mapping_init_wc(m, base, size)) {
		kfree(m);
		m = NULL;
	}
	return m;
}

void io_mapping_free(struct io_mapping *m)
{
	if (m) {
		io_mapping_fini(m);
		kfree(m);
	}
}

/* ---- kobjects ------------------------------------------------------------------------ */

static ssize_t lkpi_kobj_show(struct kobject *k, struct attribute *a, char *b)
{
	struct kobj_attribute *ka = container_of(a, struct kobj_attribute, attr);

	return ka->show ? ka->show(k, ka, b) : -EIO;
}

static ssize_t lkpi_kobj_store(struct kobject *k, struct attribute *a, const char *b, size_t n)
{
	struct kobj_attribute *ka = container_of(a, struct kobj_attribute, attr);

	return ka->store ? ka->store(k, ka, b, n) : -EIO;
}

const struct sysfs_ops kobj_sysfs_ops = { .show = lkpi_kobj_show, .store = lkpi_kobj_store };

struct kobject *kobject_create_and_add(const char *name, struct kobject *parent)
{
	struct kobject *k = kzalloc(sizeof(*k), GFP_KERNEL);

	if (k) {
		k->name = name;
		k->parent = parent;
	}
	return k;
}

/* ---- notifier chains ------------------------------------------------------------- */

int lkpi_notifier_register(struct notifier_block **head, struct notifier_block *nb)
{
	while (*head && (*head)->priority >= nb->priority)
		head = &(*head)->next;
	nb->next = *head;
	*head = nb;
	return 0;
}

int lkpi_notifier_unregister(struct notifier_block **head, struct notifier_block *nb)
{
	for (; *head; head = &(*head)->next)
		if (*head == nb) {
			*head = nb->next;
			return 0;
		}
	return -ENOENT;
}

int lkpi_notifier_call(struct notifier_block **head, unsigned long v, void *d)
{
	struct notifier_block *nb;
	int r = NOTIFY_DONE;

	for (nb = *head; nb; nb = nb->next) {
		r = nb->notifier_call(nb, v, d);
		if (r & NOTIFY_STOP_MASK)
			break;
	}
	return r;
}

/* ---- random numbers: xorshift seeded from the clock ------------------------------- */

u64 lkpi_random_u64(void)
{
	static u64 s;

	if (!s)
		s = ktime_get_ns() | 1;
	s ^= s << 13;
	s ^= s >> 7;
	s ^= s << 17;
	return s;
}

/* ---- list LRUs and shrinkers ------------------------------------------------------ */

int list_lru_init(struct list_lru *lru)
{
	INIT_LIST_HEAD(&lru->one.list);
	lru->one.nr_items = 0;
	spin_lock_init(&lru->lock);
	return 0;
}

bool list_lru_add(struct list_lru *lru, struct list_head *item, int nid, struct mem_cgroup *memcg)
{
	(void)nid;
	(void)memcg;
	if (!list_empty(item))
		return false;
	spin_lock(&lru->lock);
	list_add_tail(item, &lru->one.list);
	lru->one.nr_items++;
	spin_unlock(&lru->lock);
	return true;
}

bool list_lru_del(struct list_lru *lru, struct list_head *item, int nid, struct mem_cgroup *memcg)
{
	(void)nid;
	(void)memcg;
	if (list_empty(item))
		return false;
	spin_lock(&lru->lock);
	list_del_init(item);
	lru->one.nr_items--;
	spin_unlock(&lru->lock);
	return true;
}

unsigned long list_lru_walk_node(struct list_lru *lru, int nid, list_lru_walk_cb isolate, void *cb_arg,
				 unsigned long *nr_to_walk)
{
	struct list_head *item, *n;
	unsigned long isolated = 0;

	(void)nid;
	spin_lock(&lru->lock);
restart:
	list_for_each_safe(item, n, &lru->one.list) {
		if (!*nr_to_walk)
			break;
		--*nr_to_walk;
		switch (isolate(item, &lru->one, cb_arg)) {
		case LRU_REMOVED:
			isolated++;
			break;
		case LRU_REMOVED_RETRY:
			isolated++;
			goto restart;
		case LRU_ROTATE:
			list_move_tail(item, &lru->one.list);
			break;
		case LRU_SKIP:
			break;
		case LRU_RETRY:
			goto restart;
		case LRU_STOP:
			goto done;
		}
	}
done:
	spin_unlock(&lru->lock);
	return isolated;
}

struct shrinker *shrinker_alloc(unsigned int flags, const char *fmt, ...)
{
	struct shrinker *s = kzalloc(sizeof(*s), GFP_KERNEL);

	(void)fmt;
	if (s) {
		s->flags = flags;
		s->seeks = DEFAULT_SEEKS;
		INIT_LIST_HEAD(&s->list);
	}
	return s;
}

/* ---- many small services ----------------------------------------------------------- */

int lkpi_sysctl_vals[] = { 0, 1 };
DECLARE_WAIT_QUEUE_HEAD(lkpi_var_wq);

unsigned long lkpi_get_free_pages(gfp_t g, unsigned int order)
{
	struct page *p = alloc_pages(g, order);

	return p ? (unsigned long)page_address(p) : 0;
}

int kstrtoull(const char *s, unsigned int base, unsigned long long *res)
{
	unsigned long long v = 0;
	const char *p = s;

	if (*p == '+')
		p++;
	if (!base) {
		base = 10;
		if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
			base = 16;
			p += 2;
		} else if (p[0] == '0' && p[1]) {
			base = 8;
		}
	} else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		p += 2;
	}
	if (!*p || *p == '\n')
		return -EINVAL;
	for (; *p && *p != '\n'; p++) {
		int d = isdigit(*p) ? *p - '0' : isalpha(*p) ? tolower(*p) - 'a' + 10 : 99;

		if (d >= (int)base)
			return -EINVAL;
		v = v * base + d;
	}
	*res = v;
	return 0;
}

int kstrtou32(const char *s, unsigned int base, u32 *res)
{
	unsigned long long v;
	int r = kstrtoull(s, base, &v);

	if (!r && v > U32_MAX)
		r = -ERANGE;
	if (!r)
		*res = (u32)v;
	return r;
}

int kstrtou16(const char *s, unsigned int base, u16 *res)
{
	unsigned long long v;
	int r = kstrtoull(s, base, &v);

	if (!r && v > U16_MAX)
		r = -ERANGE;
	if (!r)
		*res = (u16)v;
	return r;
}

int kstrtou8(const char *s, unsigned int base, u8 *res)
{
	unsigned long long v;
	int r = kstrtoull(s, base, &v);

	if (!r && v > U8_MAX)
		r = -ERANGE;
	if (!r)
		*res = (u8)v;
	return r;
}

char *strchrnul(const char *s, int c)
{
	while (*s && *s != (char)c)
		s++;
	return (char *)s;
}

char *strim(char *s)
{
	size_t n = strlen(s);

	while (n && isspace(s[n - 1]))
		s[--n] = 0;
	while (isspace(*s))
		s++;
	return s;
}

int vscnprintf(char *buf, size_t size, const char *fmt, va_list args)
{
	int i = vsnprintf(buf, size, fmt, args);

	if ((size_t)i < size)
		return i;
	return size ? (int)size - 1 : 0;
}

u64 int_pow(u64 base, unsigned int exp)
{
	u64 r = 1;

	while (exp) {
		if (exp & 1)
			r *= base;
		exp >>= 1;
		base *= base;
	}
	return r;
}

/* log2 and log10 of value in 8.24 fixed point (lib/math/int_log.c), by
 * successive squaring */
unsigned int intlog2(u32 value)
{
	unsigned int msb, r = 0, i;
	u64 x;

	if (!value)
		return 0;
	msb = fls(value) - 1;
	x = ((u64)value << 32) >> msb;      /* 1.32 fixed point in [1, 2) */
	for (i = 0; i < 24; i++) {
		x = (x * x) >> 32;
		r <<= 1;
		if (x >= (2ULL << 32)) {
			x >>= 1;
			r |= 1;
		}
	}
	return (msb << 24) + r;
}

unsigned int intlog10(u32 value)
{
	/* log10(x) = log2(x) * log10(2); 646456993 = log10(2) * 2^31 */
	return (unsigned int)(((u64)intlog2(value) * 646456993) >> 31);
}

void *bsearch(const void *key, const void *base, size_t num, size_t size, int (*cmp)(const void *key, const void *elt))
{
	const u8 *b = base;

	while (num) {
		const u8 *p = b + (num >> 1) * size;
		int r = cmp(key, p);

		if (!r)
			return (void *)p;
		if (r > 0) {
			b = p + size;
			num--;
		}
		num >>= 1;
	}
	return NULL;
}

void bitmap_or(unsigned long *d, const unsigned long *a, const unsigned long *b, unsigned int n)
{
	unsigned int k;

	for (k = 0; k < BITS_TO_LONGS(n); k++)
		d[k] = a[k] | b[k];
}

bool bitmap_and(unsigned long *d, const unsigned long *a, const unsigned long *b, unsigned int n)
{
	unsigned int k;
	unsigned long r = 0;

	for (k = 0; k < BITS_TO_LONGS(n); k++)
		r |= (d[k] = a[k] & b[k]);
	return r != 0;
}

bool bitmap_andnot(unsigned long *d, const unsigned long *a, const unsigned long *b, unsigned int n)
{
	unsigned int k;
	unsigned long r = 0;

	for (k = 0; k < BITS_TO_LONGS(n); k++)
		r |= (d[k] = a[k] & ~b[k]);
	return r != 0;
}

bool bitmap_intersects(const unsigned long *a, const unsigned long *b, unsigned int n)
{
	unsigned int k;

	for (k = 0; k < n; k++)
		if (test_bit(k, a) && test_bit(k, b))
			return true;
	return false;
}

bool bitmap_subset(const unsigned long *a, const unsigned long *b, unsigned int n)
{
	unsigned int k;

	for (k = 0; k < n; k++)
		if (test_bit(k, a) && !test_bit(k, b))
			return false;
	return true;
}

bool bitmap_equal(const unsigned long *a, const unsigned long *b, unsigned int n)
{
	unsigned int k;

	for (k = 0; k < n; k++)
		if (!test_bit(k, a) != !test_bit(k, b))
			return false;
	return true;
}

void bitmap_shift_right(unsigned long *d, const unsigned long *s, unsigned int sh, unsigned int n)
{
	unsigned int k;

	for (k = 0; k < n; k++) {
		if (k + sh < n && test_bit(k + sh, s))
			set_bit(k, d);
		else
			clear_bit(k, d);
	}
}

int bitmap_find_free_region(unsigned long *b, unsigned int bits, int order)
{
	unsigned int pos, len = 1U << order, k;

	for (pos = 0; pos + len <= bits; pos += len) {
		for (k = 0; k < len && !test_bit(pos + k, b); k++)
			;
		if (k == len) {
			bitmap_set(b, pos, len);
			return pos;
		}
	}
	return -ENOMEM;
}

void bitmap_release_region(unsigned long *b, unsigned int pos, int order)
{
	bitmap_clear(b, pos, 1U << order);
}

/* ---- PCI by bus and function ---------------------------------------------------------- */

int pci_bus_read_config_dword(struct pci_bus *b, unsigned int devfn, int where, u32 *v)
{
	gw_u32 x = ~0u;
	int r = gwos_pci_read(b->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, 4, &x);

	*v = x;
	return r ? -EIO : 0;
}

int pci_bus_read_config_word(struct pci_bus *b, unsigned int devfn, int where, u16 *v)
{
	gw_u32 x = ~0u;
	int r = gwos_pci_read(b->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, 2, &x);

	*v = (u16)x;
	return r ? -EIO : 0;
}

int pci_bus_read_config_byte(struct pci_bus *b, unsigned int devfn, int where, u8 *v)
{
	gw_u32 x = ~0u;
	int r = gwos_pci_read(b->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, 1, &x);

	*v = (u8)x;
	return r ? -EIO : 0;
}

int pci_bus_write_config_dword(struct pci_bus *b, unsigned int devfn, int where, u32 v)
{
	return gwos_pci_write(b->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, 4, v) ? -EIO : 0;
}

int pci_bus_write_config_word(struct pci_bus *b, unsigned int devfn, int where, u16 v)
{
	return gwos_pci_write(b->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, 2, v) ? -EIO : 0;
}

int pci_bus_write_config_byte(struct pci_bus *b, unsigned int devfn, int where, u8 v)
{
	return gwos_pci_write(b->number, PCI_SLOT(devfn), PCI_FUNC(devfn), where, 1, v) ? -EIO : 0;
}

/* the next function of a class on bus 0 (the PCH and host bridge live there) */
struct pci_dev *pci_get_class(unsigned int cls, struct pci_dev *from)
{
	unsigned int start = from ? from->devfn + 1 : 0, devfn;

	for (devfn = start; devfn < 256; devfn++) {
		gw_u32 id = ~0u, cc = 0;

		if (gwos_pci_read(0, PCI_SLOT(devfn), PCI_FUNC(devfn), 0, 4, &id) || (id & 0xffff) == 0xffff ||
		    !(id & 0xffff))
			continue;
		gwos_pci_read(0, PCI_SLOT(devfn), PCI_FUNC(devfn), 8, 4, &cc);
		if ((cc >> 8) == cls)
			return pci_get_domain_bus_and_slot(0, 0, devfn);
	}
	return NULL;
}

void __iomem *pci_iomap_range(struct pci_dev *p, int bar, unsigned long off, unsigned long maxlen)
{
	resource_size_t len = pci_resource_len(p, bar);

	if (!len || off >= len)
		return NULL;
	len -= off;
	if (maxlen && len > maxlen)
		len = maxlen;
	if (pci_resource_flags(p, bar) & IORESOURCE_IO)
		return (u8 *)pci_iomap(p, bar, 0) + off;       /* ports: a cookie */
	return ioremap(pci_resource_start(p, bar) + off, len);
}

const struct pci_device_id *pci_match_id(const struct pci_device_id *ids, struct pci_dev *dev)
{
	for (; ids && (ids->vendor || ids->subvendor || ids->class_mask); ids++)
		if ((ids->vendor == PCI_ANY_ID || ids->vendor == dev->vendor) &&
		    (ids->device == PCI_ANY_ID || ids->device == dev->device) &&
		    (ids->subvendor == PCI_ANY_ID || ids->subvendor == dev->subsystem_vendor) &&
		    (ids->subdevice == PCI_ANY_ID || ids->subdevice == dev->subsystem_device) &&
		    !((ids->class ^ dev->class) & ids->class_mask))
			return ids;
	return NULL;
}

/* ---- PCI Express capability (radeon, amdgpu) -------------------------------------- */

static int lkpi_pcie_pos(struct pci_dev *dev, int pos)
{
	int cap = pci_find_capability(dev, 0x10);

	return cap ? cap + pos : 0;
}

int pcie_capability_read_word(struct pci_dev *dev, int pos, u16 *val)
{
	int at = lkpi_pcie_pos(dev, pos);

	*val = 0;
	return at ? pci_read_config_word(dev, at, val) : 0;
}

int pcie_capability_read_dword(struct pci_dev *dev, int pos, u32 *val)
{
	int at = lkpi_pcie_pos(dev, pos);

	*val = 0;
	return at ? pci_read_config_dword(dev, at, val) : 0;
}

int pcie_capability_write_word(struct pci_dev *dev, int pos, u16 val)
{
	int at = lkpi_pcie_pos(dev, pos);

	return at ? pci_write_config_word(dev, at, val) : 0;
}

int pcie_capability_clear_and_set_word(struct pci_dev *dev, int pos, u16 clear, u16 set)
{
	u16 v;

	if (!lkpi_pcie_pos(dev, pos))
		return 0;
	pcie_capability_read_word(dev, pos, &v);
	return pcie_capability_write_word(dev, pos, (v & ~clear) | set);
}

/* the speeds the device's link supports: Link Capabilities' Max Link Speed */
enum pci_bus_speed pcie_get_speed_cap(struct pci_dev *dev)
{
	static const enum pci_bus_speed sp[] = { PCI_SPEED_UNKNOWN, PCIE_SPEED_2_5GT, PCIE_SPEED_5_0GT,
						 PCIE_SPEED_8_0GT, PCIE_SPEED_16_0GT, PCIE_SPEED_32_0GT,
						 PCIE_SPEED_64_0GT };
	u32 lnkcap;

	if (!pci_is_pcie(dev))
		return PCI_SPEED_UNKNOWN;
	pcie_capability_read_dword(dev, 0x0c, &lnkcap);
	return (lnkcap & 0xf) < 7 ? sp[lnkcap & 0xf] : PCI_SPEED_UNKNOWN;
}

enum pcie_link_width pcie_get_width_cap(struct pci_dev *dev)
{
	u32 lnkcap;

	if (!pci_is_pcie(dev))
		return PCIE_LNK_WIDTH_UNKNOWN;
	pcie_capability_read_dword(dev, 0x0c, &lnkcap);
	return (lnkcap >> 4) & 0x3f ? (enum pcie_link_width)((lnkcap >> 4) & 0x3f) : PCIE_LNK_WIDTH_UNKNOWN;
}

/* the negotiated link of the device itself (LKPI walks no bridges); Mb/s, as Linux */
u32 pcie_bandwidth_available(struct pci_dev *dev, struct pci_dev **limiting, enum pci_bus_speed *speed,
			     enum pcie_link_width *width)
{
	static const u32 mbps[] = { 0, 2000, 4000, 7877, 15754, 31508, 63015 };   /* per lane, after coding */
	static const enum pci_bus_speed sp[] = { PCI_SPEED_UNKNOWN, PCIE_SPEED_2_5GT, PCIE_SPEED_5_0GT,
						 PCIE_SPEED_8_0GT, PCIE_SPEED_16_0GT, PCIE_SPEED_32_0GT,
						 PCIE_SPEED_64_0GT };
	u16 lnksta = 0;
	unsigned int s, w;

	if (limiting)
		*limiting = dev;
	if (pci_is_pcie(dev))
		pcie_capability_read_word(dev, 0x12, &lnksta);
	s = lnksta & 0xf;
	w = (lnksta >> 4) & 0x3f;
	if (s >= 7)
		s = 0;
	if (speed)
		*speed = sp[s];
	if (width)
		*width = w ? (enum pcie_link_width)w : PCIE_LNK_WIDTH_UNKNOWN;
	return w * mbps[s];
}

int pcie_get_readrq(struct pci_dev *dev)
{
	u16 ctl;

	pcie_capability_read_word(dev, 0x08, &ctl);
	return 128 << ((ctl >> 12) & 7);
}

int pcie_set_readrq(struct pci_dev *dev, int rq)
{
	int v = 0;

	while (v < 5 && (128 << v) < rq)
		v++;
	return pcie_capability_clear_and_set_word(dev, 0x08, 7 << 12, v << 12);
}

void *kvrealloc(const void *p, size_t size, gfp_t flags)
{
	size_t old = ksize(p);
	void *n;

	if (!size) {
		kvfree(p);
		return ZERO_SIZE_PTR;
	}
	if (p && size <= old)
		return (void *)p;
	n = kvmalloc(size, flags);
	if (n && p) {
		memcpy(n, p, old);
		kvfree(p);
	}
	return n;
}

unsigned long gcd(unsigned long a, unsigned long b)
{
	while (b) {
		unsigned long t = a % b;

		a = b;
		b = t;
	}
	return a;
}

int kstrtoll(const char *s, unsigned int base, long long *res)
{
	unsigned long long v;
	int neg = *s == '-', r;

	r = kstrtoull(s + neg, base, &v);
	if (r)
		return r;
	if (v > (unsigned long long)S64_MAX + neg)
		return -ERANGE;
	*res = neg ? -(long long)v : (long long)v;
	return 0;
}

int kstrtol(const char *s, unsigned int base, long *res)
{
	long long v;
	int r = kstrtoll(s, base, &v);

	if (!r && (v > LONG_MAX || v < LONG_MIN))
		r = -ERANGE;
	if (!r)
		*res = (long)v;
	return r;
}

char *kstrndup(const char *s, size_t max, gfp_t gfp)
{
	size_t n = 0;
	char *d;

	if (!s)
		return NULL;
	while (n < max && s[n])
		n++;
	d = kmalloc(n + 1, gfp);
	if (d) {
		memcpy(d, s, n);
		d[n] = 0;
	}
	return d;
}

size_t strcspn(const char *s, const char *reject)
{
	size_t n = 0;

	while (s[n] && !strchr(reject, s[n]))
		n++;
	return n;
}

/* maple tree (see LKPIEXT.H) */
static struct maple_range *mt_first_after(struct maple_tree *mt, unsigned long index)
{
	struct maple_range *r;

	list_for_each_entry(r, &mt->ranges, link)
		if (r->last >= index)
			return r;
	return NULL;
}

void *mas_walk(struct ma_state *mas)
{
	struct maple_range *r = mt_first_after(mas->tree, mas->index);
	struct maple_range *prev;

	if (r && r->index <= mas->index) {
		mas->node = r;
		mas->index = r->index;
		mas->last = r->last;
		return r->entry;
	}
	/* the gap around index */
	prev = r ? (r->link.prev != &mas->tree->ranges ? list_prev_entry(r, link) : NULL)
		 : (list_empty(&mas->tree->ranges) ? NULL : list_last_entry(&mas->tree->ranges, struct maple_range, link));
	mas->index = prev ? prev->last + 1 : 0;
	mas->last = r ? r->index - 1 : ULONG_MAX;
	mas->node = NULL;
	return NULL;
}

void *mas_find(struct ma_state *mas, unsigned long max)
{
	struct maple_range *r;

	if (mas->done)
		return NULL;
	if (!mas->node)
		r = mt_first_after(mas->tree, mas->index);
	else
		r = list_is_last(&mas->node->link, &mas->tree->ranges) ? NULL : list_next_entry(mas->node, link);
	if (!r || r->index > max) {
		mas->done = true;
		return NULL;
	}
	mas->node = r;
	mas->index = r->index;
	mas->last = r->last;
	return r->entry;
}

void *mas_erase(struct ma_state *mas)
{
	struct maple_range *r = mas->node;
	void *e;

	if (!r || r->index > mas->index || r->last < mas->index) {
		r = mt_first_after(mas->tree, mas->index);
		if (!r || r->index > mas->index)
			return NULL;
	}
	e = r->entry;
	/* mas_for_each goes on from the range before the erased one */
	mas->node = r->link.prev != &mas->tree->ranges ? list_prev_entry(r, link) : NULL;
	if (!mas->node)
		mas->index = r->last + 1;
	list_del(&r->link);
	kfree(r);
	return e;
}

/* the ranges [index, last] covered are replaced (callers store over gaps) */
int mas_store_gfp(struct ma_state *mas, void *entry, gfp_t gfp)
{
	struct maple_range *r, *n, *at = NULL;

	list_for_each_entry_safe(r, n, &mas->tree->ranges, link) {
		if (r->last < mas->index)
			continue;
		if (r->index > mas->last) {
			at = r;
			break;
		}
		list_del(&r->link);	/* overlapped: replaced */
		kfree(r);
	}
	if (!entry)
		return 0;
	r = kzalloc(sizeof(*r), gfp);
	if (!r)
		return -ENOMEM;
	r->index = mas->index;
	r->last = mas->last;
	r->entry = entry;
	if (at)
		list_add_tail(&r->link, &at->link);
	else
		list_add_tail(&r->link, &mas->tree->ranges);
	mas->node = r;
	return 0;
}

void *mtree_load(struct maple_tree *mt, unsigned long index)
{
	struct maple_range *r = mt_first_after(mt, index);

	return r && r->index <= index ? r->entry : NULL;
}

int mtree_insert_range(struct maple_tree *mt, unsigned long first, unsigned long last, void *entry, gfp_t gfp)
{
	MA_STATE(mas, mt, first, first);

	if (mas_walk(&mas) || mas.last < last)
		return -EEXIST;
	mas.index = first;
	mas.last = last;
	return mas_store_gfp(&mas, entry, gfp);
}

void *mtree_erase(struct maple_tree *mt, unsigned long index)
{
	MA_STATE(mas, mt, index, index);

	return mas_erase(&mas);
}

void mtree_destroy(struct maple_tree *mt)
{
	struct maple_range *r, *n;

	list_for_each_entry_safe(r, n, &mt->ranges, link) {
		list_del(&r->link);
		kfree(r);
	}
}

int match_string(const char * const *array, size_t n, const char *string)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (!array[i])
			break;
		if (!strcmp(array[i], string))
			return (int)i;
	}
	return -EINVAL;
}

/* CRC-32 (IEEE 802.3, reflected), as lib/crc32.c's crc32_le */
u32 crc32_le(u32 crc, const void *p, size_t len)
{
	const u8 *b = p;
	int k;

	while (len--) {
		crc ^= *b++;
		for (k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320 & -(crc & 1));
	}
	return crc;
}

/* a program's data into a shmem file (i915's PWRITE of an object without pages yet) */
static ssize_t lkpi_shmem_write_iter(struct kiocb *k, struct iov_iter *i)
{
	return lkpi_shmem_write(k->ki_filp, i->ubuf, i->count, &k->ki_pos);
}

const struct file_operations lkpi_shmem_fops = { .write_iter = lkpi_shmem_write_iter };
