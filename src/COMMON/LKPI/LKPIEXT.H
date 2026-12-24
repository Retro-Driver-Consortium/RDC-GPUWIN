/*
 * GPUWIN LKPI - more kernel services, for large DRM drivers (i915 first):
 * tasklets, wait queue entries, the radix tree (on LKPI's XArray), slab
 * caches, runtime power management and PM QoS (devices stay powered),
 * PWM state, io_mapping, kobject attributes, reference trackers, notifier
 * chains, and smaller pieces. Implementations: LKPIEXT.C.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LKPIEXT_H
#define GPUWIN_LKPIEXT_H

/* ---- wait queue entries ------------------------------------------------------ */

struct wait_queue_entry;
typedef int (*wait_queue_func_t)(struct wait_queue_entry *wq_entry, unsigned int mode, int flags, void *key);
typedef struct wait_queue_entry {
	unsigned int flags;
	void *private;
	wait_queue_func_t func;
	struct list_head entry;
	/* i915 shares a union with it and a struct holding a 64-bit time;
	 * 32-bit Windows compilers align that to 8 bytes, Linux to 4 */
	unsigned long lkpi_pad;
} wait_queue_entry_t;
#define WQ_FLAG_EXCLUSIVE 0x01
#define WQ_FLAG_WOKEN 0x02
int default_wake_function(struct wait_queue_entry *w, unsigned int mode, int flags, void *key);
int autoremove_wake_function(struct wait_queue_entry *w, unsigned int mode, int flags, void *key);
int woken_wake_function(struct wait_queue_entry *w, unsigned int mode, int flags, void *key);
#define DEFINE_WAIT_FUNC(n, f) struct wait_queue_entry n = { .private = current, .func = (f), \
	.entry = LIST_HEAD_INIT((n).entry) }
#define DEFINE_WAIT(n) DEFINE_WAIT_FUNC(n, autoremove_wake_function)
#define DECLARE_WAITQUEUE(n, t) struct wait_queue_entry n = { .private = (t), .func = default_wake_function }
static inline void init_waitqueue_entry(struct wait_queue_entry *w, void *p)
{ w->flags = 0; w->private = p; w->func = default_wake_function; INIT_LIST_HEAD(&w->entry); }
static inline void init_waitqueue_func_entry(struct wait_queue_entry *w, wait_queue_func_t f)
{ w->flags = 0; w->private = NULL; w->func = f; INIT_LIST_HEAD(&w->entry); }
void add_wait_queue(wait_queue_head_t *q, struct wait_queue_entry *w);
void add_wait_queue_exclusive(wait_queue_head_t *q, struct wait_queue_entry *w);
void remove_wait_queue(wait_queue_head_t *q, struct wait_queue_entry *w);
#define __add_wait_queue(q, w) list_add(&(w)->entry, &(q)->head)
#define __add_wait_queue_entry_tail(q, w) list_add_tail(&(w)->entry, &(q)->head)
#define __remove_wait_queue(q, w) list_del(&(w)->entry)
void prepare_to_wait(wait_queue_head_t *q, struct wait_queue_entry *w, int state);
void prepare_to_wait_exclusive(wait_queue_head_t *q, struct wait_queue_entry *w, int state);
long prepare_to_wait_event(wait_queue_head_t *q, struct wait_queue_entry *w, int state);
void finish_wait(wait_queue_head_t *q, struct wait_queue_entry *w);
long wait_woken(struct wait_queue_entry *w, unsigned int mode, long timeout);
#define waitqueue_active(q) (!list_empty(&(q)->head))
#define wq_has_sleeper(q) waitqueue_active(q)
#define wake_up_locked(q) lkpi_wake_up_locked(q, 3, 1, NULL)
#define wake_up_all_locked(q) lkpi_wake_up_locked(q, 3, 0, NULL)
#define wake_up_nr(q, n) lkpi_wake_up(q, 3, n, NULL)
#define __wake_up(q, m, n, k) lkpi_wake_up(q, m, n, k)
#define wake_up_var(v) do { } while (0)
#define wait_var_event(v, c) do { while (!(c)) lkpi_relax(); } while (0)
#define wait_var_event_killable(v, c) ({ wait_var_event(v, c); 0; })
#define wait_var_event_timeout(v, c, t) ({ unsigned long _e = lkpi_jiffies() + (t); long _r = 1; \
	while (!(c)) { if (time_after(lkpi_jiffies(), _e)) { _r = 0; break; } lkpi_relax(); } _r; })
#define clear_and_wake_up_bit(b, w) clear_bit(b, w)
#define wait_on_bit(w, b, m) ({ while (test_bit(b, w)) lkpi_relax(); 0; })
#define wake_up_bit(w, b) do { } while (0)
void lkpi_wake_up_locked(wait_queue_head_t *q, unsigned int mode, int nr, void *key);
#define wait_event_killable(q, c) ({ wait_event(q, c); 0; })
#define wait_event_killable_timeout(q, c, t) wait_event_timeout(q, c, t)
#define wait_event_interruptible_locked(q, c) ({ spin_unlock(&(q).lock); wait_event(q, c); spin_lock(&(q).lock); 0; })

/* ---- tasklets: run where a task waits or bottom halves come back on (LKPISCH.C) ---- */

struct tasklet_struct {
	struct tasklet_struct *next;
	unsigned long state;
	atomic_t count;
	bool use_callback;
	union {
		void (*func)(unsigned long data);
		void (*callback)(struct tasklet_struct *t);
	};
	unsigned long data;
};
enum { TASKLET_STATE_SCHED, TASKLET_STATE_RUN };
void tasklet_init(struct tasklet_struct *t, void (*func)(unsigned long), unsigned long data);
void tasklet_setup(struct tasklet_struct *t, void (*callback)(struct tasklet_struct *));
void tasklet_schedule(struct tasklet_struct *t);
#define tasklet_hi_schedule(t) tasklet_schedule(t)
void tasklet_kill(struct tasklet_struct *t);
#define tasklet_disable(t) atomic_inc(&(t)->count)
#define tasklet_disable_nosync(t) atomic_inc(&(t)->count)
#define tasklet_disable_in_atomic(t) atomic_inc(&(t)->count)
#define tasklet_enable(t) (atomic_dec_and_test(&(t)->count) && ((t)->state & BIT(TASKLET_STATE_SCHED)) ? \
	(tasklet_schedule(t), true) : false)
#define tasklet_trylock(t) !test_and_set_bit(TASKLET_STATE_RUN, &(t)->state)
#define tasklet_unlock(t) clear_bit(TASKLET_STATE_RUN, &(t)->state)
#define tasklet_unlock_wait(t) do { } while (0)
#define tasklet_unlock_spin_wait(t) do { } while (0)
#define from_tasklet(var, t, field) container_of(t, __typeof__(*var), field)
#define DECLARE_TASKLET(n, cb) struct tasklet_struct n = { .count = ATOMIC_INIT(0), .callback = (cb), .use_callback = true }
#define local_bh_disable_nested() do { } while (0)

/* ---- the radix tree: an XArray, as in Linux ------------------------------------ */

/* tags (RADIX_TREE_MAX_TAGS): one XArray each of the tagged indices */
#define RADIX_TREE_MAX_TAGS 3
struct radix_tree_root { struct xarray xa; struct xarray tags[RADIX_TREE_MAX_TAGS]; };
#define RADIX_TREE_INIT(n, m) { .xa = XARRAY_INIT(n.xa, 0), .tags = { XARRAY_INIT(n.tags[0], 0), \
	XARRAY_INIT(n.tags[1], 0), XARRAY_INIT(n.tags[2], 0) } }
#define RADIX_TREE(n, m) struct radix_tree_root n = RADIX_TREE_INIT(n, m)
#define INIT_RADIX_TREE(r, m) do { xa_init(&(r)->xa); xa_init(&(r)->tags[0]); xa_init(&(r)->tags[1]); \
	xa_init(&(r)->tags[2]); } while (0)
#define radix_tree_tag_set(r, i, t) (xa_store(&(r)->tags[t], i, (void *)1, GFP_ATOMIC), radix_tree_lookup(r, i))
#define radix_tree_tag_clear(r, i, t) (xa_erase(&(r)->tags[t], i), radix_tree_lookup(r, i))
#define radix_tree_tag_get(r, i, t) (xa_load(&(r)->tags[t], i) != NULL)
unsigned int radix_tree_gang_lookup_tag(struct radix_tree_root *r, void **results, unsigned long first,
					unsigned int max, unsigned int tag);
#define radix_tree_insert(r, i, e) xa_insert(&(r)->xa, i, e, 0)
#define radix_tree_lookup(r, i) xa_load(&(r)->xa, i)
#define radix_tree_delete(r, i) ({ unsigned long __ri = (i); xa_erase(&(r)->tags[0], __ri); \
	xa_erase(&(r)->tags[1], __ri); xa_erase(&(r)->tags[2], __ri); xa_erase(&(r)->xa, __ri); })
#define radix_tree_empty(r) xa_empty(&(r)->xa)
#define radix_tree_preload(g) 0
#define radix_tree_preload_end() do { } while (0)
#define radix_tree_maybe_preload(g) 0
void *lkpi_radix_slot(struct radix_tree_root *r, unsigned long index);
#define radix_tree_lookup_slot(r, i) ((void __rcu **)lkpi_radix_slot(r, i))
#define radix_tree_replace_slot(r, s, e) (*(s) = (e))
#define radix_tree_deref_slot(s) (*(s))
#define radix_tree_deref_slot_protected(s, l) (*(s))
struct radix_tree_iter { unsigned long index; void *entry; };
#define LKPI_RTI(iter) ((struct radix_tree_iter *)(iter))
#define radix_tree_for_each_slot(slot, root, iter, start) \
	for (LKPI_RTI(iter)->index = (start); \
	     (LKPI_RTI(iter)->entry = xa_find(&(root)->xa, &LKPI_RTI(iter)->index, ULONG_MAX, 0)) && \
	     ((slot) = (void __rcu **)lkpi_radix_slot(root, LKPI_RTI(iter)->index)); LKPI_RTI(iter)->index++)
#define radix_tree_iter_delete(r, iter, slot) xa_erase(&(r)->xa, LKPI_RTI(iter)->index)
#define radix_tree_iter_resume(slot, iter) (slot)
#define radix_tree_exception(e) 0

/* ---- slab caches: kmalloc with a fixed size ------------------------------------ */

struct kmem_cache { size_t size; void (*ctor)(void *); const char *name; };
#define SLAB_HWCACHE_ALIGN 0x00002000u
#define SLAB_RECLAIM_ACCOUNT 0x00020000u
#define SLAB_TYPESAFE_BY_RCU 0x00080000u
#define SLAB_PANIC 0x00040000u
#define SLAB_ACCOUNT 0x04000000u
#define SLAB_NO_MERGE 0x01000000u
#define POISON_INUSE 0x5a
#define POISON_FREE 0x6b
struct kmem_cache *kmem_cache_create(const char *name, unsigned int size, unsigned int align, unsigned int flags,
				     void (*ctor)(void *));
#define kmem_cache_create_usercopy(n, s, a, f, uo, us, c) kmem_cache_create(n, s, a, f, c)
#define KMEM_CACHE(s, f) kmem_cache_create(#s, sizeof(struct s), __alignof__(struct s), f, NULL)
#define KMEM_CACHE_USERCOPY(s, f, m) KMEM_CACHE(s, f)
void kmem_cache_destroy(struct kmem_cache *c);
void *kmem_cache_alloc(struct kmem_cache *c, gfp_t gfp);
#define kmem_cache_zalloc(c, g) kmem_cache_alloc(c, (g) | __GFP_ZERO)
#define kmem_cache_alloc_noprof kmem_cache_alloc
void kmem_cache_free(struct kmem_cache *c, void *p);
#define kmem_cache_shrink(c) 0
#define kmem_cache_size(c) ((c)->size)

/* ---- runtime power management and PM QoS: devices stay powered ------------------- */

#define pm_runtime_get_if_in_use(d) 1
#define pm_runtime_get_if_active(d) 1
#define pm_runtime_get_noresume(d) do { } while (0)
#define pm_runtime_put_noidle(d) do { } while (0)
#define pm_runtime_put_sync(d) 0
#define pm_runtime_put_sync_suspend(d) 0
#define pm_runtime_mark_last_busy(d) do { } while (0)
#define pm_runtime_set_active(d) 0
#define pm_runtime_set_suspended(d) 0
#define pm_runtime_allow(d) do { } while (0)
#define pm_runtime_forbid(d) do { } while (0)
#define pm_runtime_use_autosuspend(d) do { } while (0)
#define pm_runtime_dont_use_autosuspend(d) do { } while (0)
#define pm_runtime_set_autosuspend_delay(d, ms) do { } while (0)
#define pm_runtime_suspended(d) 0
#define pm_runtime_active(d) 1
#define pm_runtime_status_suspended(d) 0
#define pm_runtime_enabled(d) 0
#define pm_runtime_resume(d) 0
#define pm_runtime_resume_and_get(d) 0
#define pm_runtime_irq_safe(d) do { } while (0)
#define pm_runtime_get(d) 0
#define pm_runtime_get_noresume(d) do { } while (0)
#define pm_runtime_barrier(d) do { } while (0)
#define pm_runtime_idle(d) 0
#define pm_suspend_ignore_children(d, e) do { } while (0)
#define pm_suspend_via_firmware() false
#define pm_resume_via_firmware() false
#define pm_suspend_target_state 0
#define PM_SUSPEND_TO_IDLE 1
#define device_set_pm_not_required(d) do { } while (0)
#define dev_pm_set_driver_flags(d, f) do { } while (0)
#define DPM_FLAG_NO_DIRECT_COMPLETE 1
#define dev_pm_domain_detach(d, p) do { } while (0)
struct pm_qos_request { int value; };
#define PM_QOS_DEFAULT_VALUE (-1)
#define PM_QOS_CPU_LATENCY_DEFAULT_VALUE (2000 * USEC_PER_SEC)
#define cpu_latency_qos_add_request(r, v) ((r)->value = (v))
#define cpu_latency_qos_update_request(r, v) ((r)->value = (v))
#define cpu_latency_qos_remove_request(r) do { } while (0)
#define cpu_latency_qos_request_active(r) 0

/* ---- PWM (panel backlights) -------------------------------------------------------- */

enum pwm_polarity { PWM_POLARITY_NORMAL, PWM_POLARITY_INVERSED };
struct pwm_args { u64 period; enum pwm_polarity polarity; };
struct pwm_state { u64 period; u64 duty_cycle; enum pwm_polarity polarity; bool enabled; bool usage_power; };
struct pwm_device;
/* a function: nouveau calls a member of that name (->pwm_get(t, l, d, u)) */
static inline struct pwm_device *pwm_get(struct device *d, const char *n) { (void)d; (void)n; return (struct pwm_device *)ERR_PTR(-ENODEV); }
#define devm_pwm_get(d, n) ((struct pwm_device *)ERR_PTR(-ENODEV))
#define pwm_put(p) do { } while (0)
#define pwm_get_state(p, s) memset(s, 0, sizeof(*(s)))
#define pwm_init_state(p, s) memset(s, 0, sizeof(*(s)))
#define pwm_apply_might_sleep(p, s) (-ENODEV)
#define pwm_apply_state(p, s) (-ENODEV)
#define pwm_set_relative_duty_cycle(s, d, sc) 0
#define pwm_get_relative_duty_cycle(s, sc) 0
#define pwm_disable(p) do { } while (0)

/* ---- io_mapping: a write-combined view of an aperture ------------------------------ */

/*
 * The whole aperture is mapped at once where the OS has the address space for it;
 * otherwise (NT 3.x with 256 MB of aperture and few system PTEs) io_mapping_map_wc
 * maps the range asked for, and the page mappings come from a few 1 MB windows.
 */
#define LKPI_IOWIN 8
struct lkpi_iowin { resource_size_t off; void __iomem *va; unsigned long used; };
struct io_mapping {
	resource_size_t base;
	unsigned long size;
	pgprot_t prot;
	void __iomem *iomem;            /* the whole aperture, or NULL: windows */
	struct lkpi_iowin win[LKPI_IOWIN];
	unsigned long tick;
	struct io_mapping *next;        /* the list of those mapped as a whole */
};
void *lkpi_io_mapping_find(phys_addr_t pa, size_t size);
bool lkpi_io_mapping_has(const void *va);
struct io_mapping *io_mapping_init_wc(struct io_mapping *m, resource_size_t base, unsigned long size);
void io_mapping_fini(struct io_mapping *m);
struct io_mapping *io_mapping_create_wc(resource_size_t base, unsigned long size);
void io_mapping_free(struct io_mapping *m);
void __iomem *lkpi_io_mapping_map(struct io_mapping *m, unsigned long off, unsigned long size);
void __iomem *lkpi_io_mapping_page(struct io_mapping *m, unsigned long off);
void lkpi_io_mapping_unmap(void __iomem *va);
#define io_mapping_map_wc(m, off, sz) lkpi_io_mapping_map((m), (off), (sz))
#define io_mapping_map_atomic_wc(m, off) lkpi_io_mapping_page((m), (off))
#define io_mapping_map_local_wc(m, off) lkpi_io_mapping_page((m), (off))
#define io_mapping_map_user(m, v, a, p, s) (-ENOSYS)
#define io_mapping_unmap(v) lkpi_io_mapping_unmap(v)
#define io_mapping_unmap_atomic(v) do { (void)(v); } while (0)
#define io_mapping_unmap_local(v) do { (void)(v); } while (0)
#define arch_phys_wc_index(h) (-1)

/* ---- kobjects with attributes --------------------------------------------------- */

struct kobj_attribute {
	struct attribute attr;
	ssize_t (*show)(struct kobject *kobj, struct kobj_attribute *attr, char *buf);
	ssize_t (*store)(struct kobject *kobj, struct kobj_attribute *attr, const char *buf, size_t count);
};
struct kobj_type { void (*release)(struct kobject *); const struct sysfs_ops *sysfs_ops; const struct attribute_group **default_groups; };
struct sysfs_ops {
	ssize_t (*show)(struct kobject *, struct attribute *, char *);
	ssize_t (*store)(struct kobject *, struct attribute *, const char *, size_t);
};
extern const struct sysfs_ops kobj_sysfs_ops;
struct kobject *kobject_create_and_add(const char *name, struct kobject *parent);
/* no sysfs; the name is kept: drivers look at it (i915: is_object_gt) */
int kobject_init_and_add(struct kobject *k, const void *t, struct kobject *p, const char *fmt, ...);
#define kobject_init(k, t) do { } while (0)
int kobject_add(struct kobject *k, struct kobject *p, const char *fmt, ...);
#define kobject_del(k) do { } while (0)
#define sysfs_create_files(k, a) 0
#define sysfs_remove_files(k, a) do { } while (0)
#define sysfs_create_bin_file_ns(k, a) 0
#define sysfs_attr_init(a) do { } while (0)
#define sysfs_bin_attr_init(a) do { } while (0)
#define sysfs_add_file_to_group(k, a, g) 0
#define sysfs_remove_file_from_group(k, a, g) do { } while (0)
#define sysfs_merge_group(k, g) 0
#define sysfs_unmerge_group(k, g) do { } while (0)
#define UUID_STRING_LEN 36

/* ---- reference trackers (debugging only) ------------------------------------- */

struct ref_tracker;
struct ref_tracker_dir { int dummy; };
#define ref_tracker_dir_init(d, q, n, ...) do { } while (0)
#define ref_tracker_dir_exit(d) do { } while (0)
#define ref_tracker_dir_print(d, n) do { } while (0)
#define ref_tracker_dir_snprint(d, b, s) 0
#define ref_tracker_alloc(d, t, g) 0
#define ref_tracker_free(d, t) 0

/* ---- notifier chains ----------------------------------------------------------- */

struct atomic_notifier_head { spinlock_t lock; struct notifier_block *head; };
struct blocking_notifier_head { struct rw_semaphore rwsem; struct notifier_block *head; };
#define ATOMIC_INIT_NOTIFIER_HEAD(h) do { spin_lock_init(&(h)->lock); (h)->head = NULL; } while (0)
#define BLOCKING_INIT_NOTIFIER_HEAD(h) do { init_rwsem(&(h)->rwsem); (h)->head = NULL; } while (0)
int lkpi_notifier_register(struct notifier_block **head, struct notifier_block *nb);
int lkpi_notifier_unregister(struct notifier_block **head, struct notifier_block *nb);
int lkpi_notifier_call(struct notifier_block **head, unsigned long v, void *d);
#define atomic_notifier_chain_register(h, n) lkpi_notifier_register(&(h)->head, n)
#define atomic_notifier_chain_unregister(h, n) lkpi_notifier_unregister(&(h)->head, n)
#define atomic_notifier_call_chain(h, v, d) lkpi_notifier_call(&(h)->head, v, d)
#define blocking_notifier_chain_register(h, n) lkpi_notifier_register(&(h)->head, n)
#define blocking_notifier_chain_unregister(h, n) lkpi_notifier_unregister(&(h)->head, n)
#define blocking_notifier_call_chain(h, v, d) lkpi_notifier_call(&(h)->head, v, d)
#define NOTIFY_STOP_MASK 0x8000
#define NOTIFY_BAD (NOTIFY_STOP_MASK | 2)
#define NOTIFY_STOP (NOTIFY_OK | NOTIFY_STOP_MASK)

/* ---- list LRUs (TTM's page pools) and shrinkers (never asked to shrink) ---- */

enum lru_status { LRU_REMOVED, LRU_REMOVED_RETRY, LRU_ROTATE, LRU_SKIP, LRU_RETRY, LRU_STOP };
struct list_lru_one { struct list_head list; long nr_items; };
struct list_lru { struct list_lru_one one; spinlock_t lock; };
struct mem_cgroup;
typedef enum lru_status (*list_lru_walk_cb)(struct list_head *item, struct list_lru_one *list, void *cb_arg);
int list_lru_init(struct list_lru *lru);
#define list_lru_init_memcg(l, s) list_lru_init(l)
#define list_lru_destroy(l) do { } while (0)
bool list_lru_add(struct list_lru *lru, struct list_head *item, int nid, struct mem_cgroup *memcg);
bool list_lru_del(struct list_lru *lru, struct list_head *item, int nid, struct mem_cgroup *memcg);
#define list_lru_add_obj(l, i) list_lru_add(l, i, 0, NULL)
#define list_lru_del_obj(l, i) list_lru_del(l, i, 0, NULL)
#define list_lru_count(l) ((unsigned long)(l)->one.nr_items)
#define list_lru_count_node(l, n) list_lru_count(l)
#define list_lru_count_one(l, n, m) list_lru_count(l)
unsigned long list_lru_walk_node(struct list_lru *lru, int nid, list_lru_walk_cb isolate, void *cb_arg,
				 unsigned long *nr_to_walk);
static inline unsigned long list_lru_walk(struct list_lru *lru, list_lru_walk_cb isolate, void *cb_arg,
					  unsigned long nr_to_walk)
{ return list_lru_walk_node(lru, 0, isolate, cb_arg, &nr_to_walk); }
static inline void list_lru_isolate(struct list_lru_one *l, struct list_head *item)
{ list_del_init(item); l->nr_items--; }
static inline void list_lru_isolate_move(struct list_lru_one *l, struct list_head *item, struct list_head *head)
{ list_move(item, head); l->nr_items--; }
#define for_each_node(n) for ((n) = 0; (n) < 1; (n)++)
#define for_each_node_state(n, s) for_each_node(n)
#define for_each_online_node(n) for_each_node(n)
#define nr_node_ids 1
#define numa_node_id() 0
#define NUMA_NO_NODE (-1)
#define page_to_nid(p) 0
#define folio_nid(f) 0
#define dev_to_node(d) (-1)

struct shrink_control { gfp_t gfp_mask; int nid; unsigned long nr_to_scan; unsigned long nr_scanned; struct mem_cgroup *memcg; };
struct shrinker {
	unsigned long (*count_objects)(struct shrinker *, struct shrink_control *sc);
	unsigned long (*scan_objects)(struct shrinker *, struct shrink_control *sc);
	long batch;
	int seeks;
	unsigned flags;
	void *private_data;
	struct list_head list;
};
#define SHRINK_STOP (~0UL)
#define SHRINK_EMPTY (~0UL - 1)
#define DEFAULT_SEEKS 2
#define SHRINKER_NUMA_AWARE 0x1
#define SHRINKER_MEMCG_AWARE 0x2
struct shrinker *shrinker_alloc(unsigned int flags, const char *fmt, ...);
#define shrinker_register(s) do { } while (0)
#define shrinker_free(s) kfree(s)
#define register_oom_notifier(n) 0
#define unregister_oom_notifier(n) 0
#define register_vmap_purge_notifier(n) 0
#define unregister_vmap_purge_notifier(n) 0

/* ---- perf events: no PMU; the struct for the types that embed it ----------------- */

struct pmu { struct module *module; struct device *dev; const char *name; int type; void *gw; };
struct perf_event;

/* ---- lockdep pins ---------------------------------------------------------- */

struct pin_cookie { unsigned int val; };
#define NIL_COOKIE ((struct pin_cookie){ 0 })
#define lockdep_pin_lock(l) NIL_COOKIE
#define lockdep_repin_lock(l, c) do { (void)(c); } while (0)
#define lockdep_unpin_lock(l, c) do { (void)(c); } while (0)

/* ---- smaller pieces ------------------------------------------------------------- */

#ifndef ENOEXEC
#define ENOEXEC 8
#endif
#define MAX_PAGE_ORDER 10
#define NR_PAGE_ORDERS (MAX_PAGE_ORDER + 1)
#define get_order(s) ((int)order_base_2(((s) + PAGE_SIZE - 1) >> PAGE_SHIFT))
#define typecheck(t, x) ({ t __dummy; __typeof__(x) __dummy2; (void)(&__dummy == &__dummy2); 1; })
#define typecheck_fn(t, f) ({ __typeof__(t) __tmp = f; (void)__tmp; })
#define castable_to_type(n, T) 1
u64 lkpi_random_u64(void);
#define get_random_u32() ((u32)lkpi_random_u64())
#define get_random_u64() lkpi_random_u64()
#define get_random_u32_below(c) ((u32)(lkpi_random_u64() % (c)))
#define get_random_bytes(b, n) do { u8 *_p = (u8 *)(b); size_t _i; for (_i = 0; _i < (n); _i++) _p[_i] = (u8)lkpi_random_u64(); } while (0)
#define prandom_u32_max(c) get_random_u32_below(c)
static inline void memset32(u32 *s, u32 v, size_t n) { while (n--) *s++ = v; }
static inline void memset64(u64 *s, u64 v, size_t n) { while (n--) *s++ = v; }
static inline void memset16(u16 *s, u16 v, size_t n) { while (n--) *s++ = v; }
#define local_clock() ktime_get_ns()
#define sched_clock() ktime_get_ns()
#define cpu_clock(c) ktime_get_ns()
#define ktime_get_real_ts64(t) (*(t) = ktime_to_timespec64(ktime_get()))
#define ktime_get_ts64(t) (*(t) = ktime_to_timespec64(ktime_get()))
#define ktime_get_coarse_real_ts64(t) ktime_get_real_ts64(t)
#define ktime_get_boottime_ns() ktime_get_ns()
#define ktime_get_boottime_seconds() ktime_get_seconds()
#define ktime_get_with_offset(o) ktime_get()
#define ktime_get_coarse() ktime_get()
#define poll_timeout_us(op, cond, sleep_us, timeout_us, sleep_before) ({ \
	u64 _end = ktime_get_ns() + (u64)(timeout_us) * 1000; int _r = -ETIMEDOUT; \
	if (sleep_before && (sleep_us)) udelay(sleep_us); \
	for (;;) { op; if (cond) { _r = 0; break; } if (ktime_get_ns() > _end) { op; _r = (cond) ? 0 : -ETIMEDOUT; break; } \
		   if (sleep_us) udelay(sleep_us); else cpu_relax(); } _r; })
#define poll_timeout_us_atomic(op, cond, d, t, s) poll_timeout_us(op, cond, d, t, s)
#define read_poll_timeout(op, val, cond, sleep_us, timeout_us, sleep_before, args...) \
	poll_timeout_us((val) = op(args), cond, sleep_us, timeout_us, sleep_before)
#define read_poll_timeout_atomic read_poll_timeout
#define readx_poll_timeout(op, addr, val, cond, s, t) read_poll_timeout(op, val, cond, s, t, false, addr)
#define readl_poll_timeout(addr, val, cond, s, t) readx_poll_timeout(readl, addr, val, cond, s, t)
#define readl_poll_timeout_atomic(addr, val, cond, s, t) readx_poll_timeout(readl, addr, val, cond, s, t)
#define cpu_latency_qos_limit() 0
#define mutex_lock_interruptible_nested(m, s) (mutex_lock(m), 0)

/* ---- for large drivers (i915): many small services ---------------------------- */

#define EBADSLT 57
#define ECHRNG 44
#define EMULTIHOP 72
#define ENOPKG 65
#define EREMOTE 66
#define EWOULDBLOCK EAGAIN
typedef unsigned long kernel_ulong_t;
#define U64_C(x) x##ULL
#define U32_C(x) x##U
#define AOP_WRITEPAGE_ACTIVATE 0x80000
#define CIRC_CNT(h, t, s) (((h) - (t)) & ((s) - 1))
#define CIRC_SPACE(h, t, s) CIRC_CNT((t), ((h) + 1), (s))
#define DIV64_U64_ROUND_CLOSEST(d, dv) div64_u64((d) + (dv) / 2, (dv))
#define __KERNEL_DIV_ROUND_CLOSEST(x, d) DIV_ROUND_CLOSEST(x, d)
#define DMI_EXACT_MATCH(a, b) { .slot = (a), .substr = (b) }
#define dmi_first_match(l) ((const struct dmi_system_id *)NULL)
#define IOMEM_ERR_PTR(e) ((void __iomem *)ERR_PTR(e))
#define IORES_DESC_NONE 0
#define MAX_LFS_FILESIZE LLONG_MAX
#define MAX_NR_ZONES 4
#define MAX_NUMNODES 1
#define MAX_RW_COUNT (INT_MAX & PAGE_MASK)
#define MEMREMAP_WB 1
#define MEMREMAP_WT 2
#define MEMREMAP_WC 4
#define memremap(o, s, f) ((void *)ioremap(o, s))
#define memunmap(p) iounmap(p)
typedef struct pglist_data { int node_id; } pg_data_t;
#define NODE_DATA(n) ((pg_data_t *)NULL)
enum node_stat_item { NR_GPU_ACTIVE, NR_GPU_RECLAIM };
#define mod_lruvec_page_state(p, i, v) do { } while (0)
#define mod_node_page_state(p, i, v) do { } while (0)
#define PCIBIOS_MIN_MEM 0x10000000
#define PCI_DEVID(bus, devfn) ((((u16)(bus)) << 8) | (devfn))
#define PROT_READ 0x1
#define PROT_WRITE 0x2
#define MAP_SHARED 0x01
#define PTR_IF(c, p) ((c) ? (p) : NULL)
#define SWAP_CLUSTER_MAX 32UL
extern int lkpi_sysctl_vals[];
#define SYSCTL_ZERO ((void *)&lkpi_sysctl_vals[0])
#define SYSCTL_ONE ((void *)&lkpi_sysctl_vals[1])
#define register_sysctl(p, t) ((void *)NULL)
#define unregister_sysctl_table(t) do { } while (0)
#define proc_dointvec_minmax NULL
#define TIMER_IRQSAFE 0x00200000
#define timer_pending(t) ((t)->gw != NULL)
#define timer_shutdown_sync(t) timer_delete_sync(t)
#define timer_shutdown(t) timer_delete_sync(t)
#define VGA_RSRC_NONE 0x00
#define VGA_RSRC_LEGACY_IO 0x01
#define VGA_RSRC_LEGACY_MEM 0x02
#define VGA_RSRC_LEGACY_MASK (VGA_RSRC_LEGACY_IO | VGA_RSRC_LEGACY_MEM)
#define VGA_RSRC_NORMAL_IO 0x04
#define VGA_RSRC_NORMAL_MEM 0x08
#define vga_client_register(p, f) 0
#define vga_client_unregister(p) do { } while (0)
/* virtio rings: barriers against the host (x86: the compiler barrier is enough
 * for rmb/wmb, a locked operation for mb) */
#define virt_mb() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define virt_rmb() __asm__ __volatile__("" ::: "memory")
#define virt_wmb() __asm__ __volatile__("" ::: "memory")
#define virt_store_mb(v, x) do { WRITE_ONCE(v, x); virt_mb(); } while (0)
#define notifier_from_errno(e) ((e) ? (0x8000 | -(e)) : 0)
#ifndef __KERNEL_DIV_ROUND_UP
#define __KERNEL_DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#endif
#ifndef PAGE_ALIGNED
#define PAGE_ALIGNED(a) ((((unsigned long)(a)) & (PAGE_SIZE - 1)) == 0)
#endif
#ifndef import_uuid
#define import_uuid(dst, src) memcpy((dst), (src), 16)
#endif
#define vga_get_uninterruptible(p, r) 0
#define vga_get_interruptible(p, r) 0
#define vga_get(p, r, i) 0
#define pci_is_vga(p) (((p)->class >> 8) == PCI_CLASS_DISPLAY_VGA || ((p)->class >> 8) == PCI_CLASS_NOT_DEFINED_VGA)
#define vga_put(p, r) do { } while (0)
#define vga_set_legacy_decoding(p, d) do { } while (0)
#define vga_default_device() ((struct pci_dev *)NULL)
enum vga_switcheroo_state { VGA_SWITCHEROO_OFF, VGA_SWITCHEROO_ON, VGA_SWITCHEROO_NOT_FOUND };
struct vga_switcheroo_client_ops {
	void (*set_gpu_state)(struct pci_dev *dev, enum vga_switcheroo_state state);
	void (*reprobe)(struct pci_dev *dev);
	bool (*can_switch)(struct pci_dev *dev);
	void (*gpu_bound)(struct pci_dev *dev, int id);
};
#define VGA_SWITCHEROO_CAN_SWITCH_DDC 1
#define vga_switcheroo_register_client(p, o, d) 0
#define vga_switcheroo_unregister_client(p) do { } while (0)
#define VM_FAULT_ERROR (VM_FAULT_OOM | VM_FAULT_SIGBUS | VM_FAULT_SIGSEGV)
#define VM_MAP_PUT_PAGES 0x00000200
#define FAULT_FLAG_WRITE 0x01
#define FAULT_FLAG_ALLOW_RETRY 0x04
#define FAULT_FLAG_RETRY_NOWAIT 0x08
#define fault_flag_allow_retry_first(f) 0
#define EMPTY_VMA_FLAGS ((vma_flags_t)0)
struct vma_iterator { unsigned long addr; };
#define VMA_ITERATOR(n, m, a) struct vma_iterator n = { a }
#define for_each_vma_range(vmi, vma, end) for ((vma) = NULL; (vma); )
#define find_vma(m, a) ((struct vm_area_struct *)NULL)
#define vma_end_pgoff(v) ((v)->vm_pgoff + vma_pages(v))
#define vm_mmap(f, a, l, p, fl, o) ((unsigned long)-ENOSYS)
#define vfs_mmap(f, v) (-ENOSYS)
#define linear_page_index(v, a) ((pgoff_t)((((a) - (v)->vm_start) >> PAGE_SHIFT) + (v)->vm_pgoff))
#define zap_special_vma_range(v, a, s) do { } while (0)
/* pte_t (LKPIEXT.H): bit 0 present, the frame number above it */
int lkpi_apply_to_page_range(struct mm_struct *mm, unsigned long addr, unsigned long size,
			     int (*fn)(void *pte, unsigned long addr, void *data), void *data);
#define apply_to_page_range(m, a, s, f, d) \
	lkpi_apply_to_page_range((m), (a), (s), (int (*)(void *, unsigned long, void *))(f), (d))
#define flush_cache_range(v, s, e) do { } while (0)
#define WARN_RATELIMIT(c, fmt, ...) WARN(c, fmt, ##__VA_ARGS__)
#define WB_SYNC_NONE 0
#define WB_SYNC_ALL 1
struct writeback_control { long nr_to_write; int sync_mode; unsigned for_reclaim:1; loff_t range_start, range_end;
			  unsigned int range_cyclic:1; };
#define writeback_iter(m, w, f, e) ((struct folio *)NULL)
#define WQ_UNBOUND_MAX_ACTIVE WQ_MAX_ACTIVE
#define _PAGE_PWT (1UL << 3)
#define _PAGE_PCD (1UL << 4)
#define _PAGE_PAT (1UL << 7)
#define _PAGE_CACHE_MASK (_PAGE_PWT | _PAGE_PCD | _PAGE_PAT)
#define __GFP_HIGH 0x20u
#define __get_free_pages(g, o) lkpi_get_free_pages(g, o)
unsigned long lkpi_get_free_pages(gfp_t g, unsigned int order);
#define free_pages(a, o) lkpi_free_page_addr(a)
#define alloc_pages_node(n, g, o) alloc_pages(g, o)
/* physically contiguous, whole pages (virtio rings) */
#define alloc_pages_exact(s, g) ((void *)__get_free_pages((g), get_order(s)))
#define free_pages_exact(v, s) free_pages((unsigned long)(v), get_order(s))
#define split_page(p, o) do { } while (0)
#define clear_highpage(p) memset(page_address(p), 0, PAGE_SIZE)
#define copy_highpage(d, s) memcpy(page_address(d), page_address(s), PAGE_SIZE)
struct page *lkpi_pfn_to_page(unsigned long pfn);
#define pfn_to_page(p) lkpi_pfn_to_page(p)
#define kmap_local_page_prot(p, pr) page_address(p)
#define kmap_local_page_try_from_panic(p) page_address(p)
#define folio_clear_dirty_for_io(f) false
#define folio_clear_reclaim(f) do { } while (0)
#define folio_set_reclaim(f) do { } while (0)
#define folio_mapped(f) false
#define folio_next_index(f) (folio_index(f) + 1)
#define folio_redirty_for_writepage(w, f) false
#define folio_test_writeback(f) false
#define shmem_write_folio(...) (-ENOSYS)
#define current_is_kswapd() 0
#define get_nr_swap_pages() 0L
#define zone_managed_pages(z) 0UL
struct sysinfo { unsigned long totalram, freeram, totalhigh, freehigh; unsigned int mem_unit; };
#define si_meminfo(i) do { (i)->totalram = totalram_pages(); (i)->freeram = (i)->totalram / 2; (i)->totalhigh = 0; \
	(i)->freehigh = 0; (i)->mem_unit = PAGE_SIZE; } while (0)
#define want_init_on_free() 0
#define kmemleak_update_trace(p) do { } while (0)
#define might_alloc(g) do { } while (0)
#define __copy_from_user(d, s, n) (memcpy(d, (const void *)(s), n), 0UL)
#define __copy_to_user(d, s, n) (memcpy((void *)(d), s, n), 0UL)
#define __copy_from_user_inatomic __copy_from_user
/* the bytes up to and with the NUL, at most n; returns the length without it */
static inline long strncpy_from_user(char *d, const char __user *s, long n)
{
	long i;

	for (i = 0; i < n; i++) {
		d[i] = ((const char *)s)[i];
		if (!d[i])
			return i;
	}
	return n;
}
#define __copy_to_user_inatomic __copy_to_user
#define copy_from_user_inatomic_nontemporal(d, s, n) __copy_from_user(d, s, n)
#define __get_user(x, p) get_user(x, p)
#define __put_user(x, p) put_user(x, p)
#define unsafe_put_user(x, p, l) do { *(p) = (x); } while (0)
#define unsafe_get_user(x, p, l) do { (x) = *(p); } while (0)
#define user_access_begin(p, n) 1
#define user_access_end() do { } while (0)
#define user_write_access_begin(p, n) 1
#define user_write_access_end() do { } while (0)
#define user_read_access_begin(p, n) 1
#define user_read_access_end() do { } while (0)
#define pagefault_disable() do { } while (0)
#define pagefault_enable() do { } while (0)
#define pagefault_disabled() 0
#define kstrtobool_from_user(s, c, r) kstrtobool(s, r)
#define kstrtoint_from_user(s, c, b, r) kstrtoint(s, b, r)
#define kstrtouint_from_user(s, c, b, r) kstrtouint(s, b, r)
int kstrtoull(const char *s, unsigned int base, unsigned long long *res);
int kstrtou32(const char *s, unsigned int base, u32 *res);
int kstrtou16(const char *s, unsigned int base, u16 *res);
int kstrtou8(const char *s, unsigned int base, u8 *res);
int kstrtoll(const char *s, unsigned int base, long long *res);
int kstrtol(const char *s, unsigned int base, long *res);
char *kstrndup(const char *s, size_t max, gfp_t gfp);
size_t strcspn(const char *s, const char *reject);
#define kmemdup_array(s, n, sz, g) kmemdup(s, size_mul(n, sz), g)
static inline void *kvcalloc(size_t n, size_t size, gfp_t flags)
{
	return size && n > (size_t)-1 / size ? NULL : kvmalloc(n * size, flags);
}
#define kvmalloc_array(n, s, g) kvcalloc(n, s, (g) & ~__GFP_ZERO)
#define ktime_get_raw_fast_ns() ktime_get_ns()
#define ktime_get_real_fast_ns() ktime_get_ns()
#define list_for_each_entry_lockless(p, h, m) list_for_each_entry(p, h, m)
#define memset_p(p, v, n) do { void **_q = (void **)(p); size_t _i; for (_i = 0; _i < (n); _i++) _q[_i] = (v); } while (0)
#define min_array(a, n) ({ __typeof__((a)[0]) _m = (a)[0]; size_t _i; for (_i = 1; _i < (n); _i++) if ((a)[_i] < _m) _m = (a)[_i]; _m; })
#define max_array(a, n) ({ __typeof__((a)[0]) _m = (a)[0]; size_t _i; for (_i = 1; _i < (n); _i++) if ((a)[_i] > _m) _m = (a)[_i]; _m; })
#define in_range32(v, s, l) ((u32)(v) - (u32)(s) < (u32)(l))
#define in_range64(v, s, l) ((u64)(v) - (u64)(s) < (u64)(l))
#define time_after32(a, b) ((s32)((u32)(b) - (u32)(a)) < 0)
#define time_before32(a, b) time_after32(b, a)
#define try_cmpxchg64(p, po, n) try_cmpxchg(p, po, n)
#define cmpxchg64(p, o, n) cmpxchg(p, o, n)
#define str_plural(n) ((n) == 1 ? "" : "s")
#define str_true_false(v) ((v) ? "true" : "false")
#define str_up_down(v) ((v) ? "up" : "down")
#define str_read_write(v) ((v) ? "read" : "write")
#define str_high_low(v) ((v) ? "high" : "low")
char *strchrnul(const char *s, int c);
char *strim(char *s);
#define strstrip strim
int vscnprintf(char *buf, size_t size, const char *fmt, va_list args);
u64 int_pow(u64 base, unsigned int exp);
unsigned int intlog10(u32 value);
unsigned int intlog2(u32 value);
void *bsearch(const void *key, const void *base, size_t num, size_t size, int (*cmp)(const void *key, const void *elt));
#define bitmap_from_arr32(b, a, n) memcpy(b, a, DIV_ROUND_UP(n, 32) * 4)
#define bitmap_to_arr32(a, b, n) memcpy(a, b, DIV_ROUND_UP(n, 32) * 4)
void bitmap_or(unsigned long *d, const unsigned long *a, const unsigned long *b, unsigned int n);
/* nbits (at most BITS_PER_LONG) at bit start */
static inline unsigned long bitmap_read(const unsigned long *map, unsigned long start, unsigned long nbits)
{
	unsigned long v = 0, i;

	for (i = 0; i < nbits; i++)
		if (map[(start + i) / BITS_PER_LONG] & (1UL << ((start + i) % BITS_PER_LONG)))
			v |= 1UL << i;
	return v;
}

static inline void bitmap_write(unsigned long *map, unsigned long value, unsigned long start, unsigned long nbits)
{
	unsigned long i;

	for (i = 0; i < nbits; i++) {
		unsigned long *w = &map[(start + i) / BITS_PER_LONG], b = 1UL << ((start + i) % BITS_PER_LONG);

		*w = (value >> i) & 1 ? (*w | b) : (*w & ~b);
	}
}
bool bitmap_and(unsigned long *d, const unsigned long *a, const unsigned long *b, unsigned int n);
bool bitmap_andnot(unsigned long *d, const unsigned long *a, const unsigned long *b, unsigned int n);
bool bitmap_intersects(const unsigned long *a, const unsigned long *b, unsigned int n);
bool bitmap_subset(const unsigned long *a, const unsigned long *b, unsigned int n);
bool bitmap_equal(const unsigned long *a, const unsigned long *b, unsigned int n);
void bitmap_shift_right(unsigned long *d, const unsigned long *s, unsigned int sh, unsigned int n);
int bitmap_find_free_region(unsigned long *b, unsigned int bits, int order);
void bitmap_release_region(unsigned long *b, unsigned int pos, int order);
#define guid_gen(g) get_random_bytes(g, sizeof(guid_t))
#define uuid_gen(g) get_random_bytes(g, sizeof(uuid_t))
#ifndef uuid_copy
#define uuid_copy(d, s) memcpy((d), (s), sizeof(uuid_t))
#endif
#ifndef uuid_equal
#define uuid_equal(a, b) (!memcmp((a), (b), sizeof(uuid_t)))
#endif
#define import_guid(d, s) memcpy(d, s, sizeof(guid_t))
#define export_guid(d, s) memcpy(d, s, sizeof(guid_t))
#define uuid_is_valid(s) false
#define cond_resched_lock(l) 0
#define need_resched() 0
#define get_state_synchronize_rcu() 0UL
#define cond_synchronize_rcu(c) do { } while (0)
#define poll_state_synchronize_rcu(c) true
#define init_rcu_head(h) do { } while (0)
#define destroy_rcu_head(h) do { } while (0)
#define synchronize_srcu_expedited(s) barrier()
#define synchronize_hardirq(i) true
#define on_each_cpu(f, i, w) (f)(i)
#define stop_machine(f, d, c) (f)(d)
#define atomic_dec_and_lock_irqsave(a, l, fl) ({ bool _z; spin_lock_irqsave(l, fl); _z = atomic_dec_and_test(a); \
	if (!_z) spin_unlock_irqrestore(l, fl); _z; })
#define refcount_dec_and_lock_irqsave(r, l, fl) ({ bool _z; spin_lock_irqsave(l, *(fl)); _z = refcount_dec_and_test(r); \
	if (!_z) spin_unlock_irqrestore(l, *(fl)); _z; })
#define spin_trylock_irq(l) ({ lkpi_irq_save(); spin_trylock(l); })
#define mutex_lock_nest_lock(m, l) mutex_lock(m)
#define mutex_acquire(m, s, t, i) do { } while (0)
#define mutex_release(m, i) do { } while (0)
#define __mutex_init(m, n, k) mutex_init(m)
#define __init_waitqueue_head(q, n, k) init_waitqueue_head(q)
#define mmap_write_lock_killable(m) 0
/* a new reference on *f, or NULL when there is no file or it is going away */
static inline struct file *get_file_active(struct file **f)
{
	struct file *file = READ_ONCE(*f);

	while (file) {
		long c = atomic_long_read(&file->f_count);

		if (!c)
			return NULL;
		if (atomic_long_cmpxchg(&file->f_count, c, c + 1) == c)
			break;
	}
	return file;
}
#define force_o_largefile() 1
#define kernel_write(f, b, c, p) lkpi_shmem_write(f, b, c, p)
#define anon_inode_getfd(n, f, p, fl) (-ENOSYS)
struct iov_iter { u8 iter_type; size_t count; void __user *ubuf; };
struct kiocb { struct file *ki_filp; loff_t ki_pos; int ki_flags; };
#define iov_iter_ubuf(i, d, b, l) do { (i)->iter_type = (d); (i)->ubuf = (b); (i)->count = (l); } while (0)
#define ITER_SOURCE 1
#define ITER_DEST 0
#define init_sync_kiocb(k, f) do { memset(k, 0, sizeof(*(k))); (k)->ki_filp = (f); } while (0)
#define single_open_size(f, s, d, z) (-ENOSYS)
#define perfmon_capable() false
#define tsc_khz 0U
struct cpufreq_cpuinfo { unsigned int max_freq, min_freq, transition_latency; };
struct cpufreq_policy { struct cpufreq_cpuinfo cpuinfo; unsigned int min, max, cur; };
#define cpufreq_cpu_get(c) ((struct cpufreq_policy *)NULL)
#define cpufreq_cpu_put(p) do { } while (0)
#define cpufreq_quick_get_max(c) 0U
#define dev_get_platdata(d) ((d)->platform_data)
#define dev_notice_ratelimited dev_notice
#define device_set_node(d, f) do { } while (0)
#define debugfs_create_atomic_t(n, m, p, v) do { } while (0)
#define destroy_delayed_work_on_stack(w) do { } while (0)
#define power_group_name "power"
#define add_uevent_var(e, fmt, ...) 0
#define ratelimit_state_get_miss(r) 0
#define queue_work_node(n, wq, w) queue_work(wq, w)
#define acpi_video_unregister() do { } while (0)
#define acpi_video_register() 0
#define pnp_range_reserved(s, e) false
#define request_resource(r, n) 0
#define release_resource(r) 0
#define pcibios_align_resource NULL
#define pcie_find_root_port(p) ((struct pci_dev *)NULL)
#define pci_d3cold_disable(p) do { } while (0)
#define pci_d3cold_enable(p) do { } while (0)
#define pm_runtime_no_callbacks(d) do { } while (0)
#define pm_generic_suspend NULL
#define pm_generic_resume NULL
#define pm_generic_freeze NULL
#define pm_generic_thaw NULL
#define pm_generic_poweroff NULL
#define pm_generic_restore NULL
#define pm_generic_runtime_suspend NULL
#define pm_generic_runtime_resume NULL
#define pwm_is_enabled(p) false
#define of_device_uevent_modalias(d, e) (-ENODEV)
#define of_driver_match_device(d, dr) 0
#define for_each_available_child_of_node(p, c) for ((void)(p), (c) = NULL; (c); )
#define fwnode_device_is_available(f) false
#define fwnode_find_reference(f, n, i) ((struct fwnode_handle *)ERR_PTR(-ENOENT))
#define bus_find_device_by_of_node(b, n) ((struct device *)NULL)
struct kobj_uevent_env { char buf[256]; int buflen; };
#define bus_register(b) 0
#define bus_unregister(b) do { } while (0)
#define bus_unregister(b) do { } while (0)
#define bus_register_notifier(b, n) 0
#define bus_unregister_notifier(b, n) 0
#define BUS_NOTIFY_ADD_DEVICE 0x00000001
#define BUS_NOTIFY_DEL_DEVICE 0x00000002
#define BUS_NOTIFY_BOUND_DRIVER 0x00000005
#define BUS_NOTIFY_UNBIND_DRIVER 0x00000006
#define BUS_NOTIFY_DRIVER_NOT_BOUND 0x00000008
struct bus_type { const char *name; int (*match)(struct device *dev, const struct device_driver *drv);
		  int (*uevent)(const struct device *dev, struct kobj_uevent_env *env);
		  int (*probe)(struct device *dev); void (*remove)(struct device *dev);
		  void (*shutdown)(struct device *dev);
		  const struct attribute_group **dev_groups, **drv_groups;
		  const struct cpumask *(*irq_get_affinity)(struct device *dev, unsigned int vec);
		  int (*num_vf)(struct device *dev);
		  const struct dev_pm_ops *pm; };
/* buses other than PCI (virtio): drivers and devices of a bus meet in
 * device_add and driver_register (LKPIMM.C), as in the Linux driver core */
int driver_register(struct device_driver *drv);
void driver_unregister(struct device_driver *drv);
#define dev_num_vf(d) 0
#define dev_of_node(d) ((struct device_node *)NULL)
#define of_get_available_child_count(n) 0
#define of_get_next_available_child(n, c) ((struct device_node *)NULL)
#define of_device_is_compatible(n, c) 0
/* GPIO, pin control, CEC, auxiliary bus, IRQ domains: none here */
struct gpio_desc;
struct gpiod_lookup { const char *key; u16 chip_hwnum; const char *con_id; unsigned int idx; unsigned long flags; };
struct gpiod_lookup_table { struct list_head list; const char *dev_id; struct gpiod_lookup table[]; };
#define GPIO_ACTIVE_HIGH 0
#define GPIO_ACTIVE_LOW 1
#define GPIO_LOOKUP_IDX(k, h, c, i, f) (struct gpiod_lookup) { .key = (k), .chip_hwnum = (h), .con_id = (c), .idx = (i), .flags = (f) }
#define GPIO_LOOKUP(k, h, c, f) GPIO_LOOKUP_IDX(k, h, c, 0, f)
enum gpiod_flags { GPIOD_ASIS = 0, GPIOD_IN = 1, GPIOD_OUT_LOW = 3, GPIOD_OUT_HIGH = 7 };
#define gpiod_add_lookup_table(t) do { } while (0)
#define gpiod_remove_lookup_table(t) do { } while (0)
#define devm_gpiod_get(d, c, f) ((struct gpio_desc *)ERR_PTR(-ENOENT))
#define devm_gpiod_get_index(d, c, i, f) ((struct gpio_desc *)ERR_PTR(-ENOENT))
#define gpiod_get(d, c, f) ((struct gpio_desc *)ERR_PTR(-ENOENT))
#define gpiod_put(g) do { } while (0)
#define gpiod_set_value(g, v) do { } while (0)
#define gpiod_set_value_cansleep(g, v) do { } while (0)
struct pinctrl_map { const char *dev_name; const char *name; int type; const char *ctrl_dev_name; void *data; };
#define PIN_MAP_MUX_GROUP(d, s, p, g, f) { .dev_name = (d), .name = (s), .ctrl_dev_name = (p) }
#define pinctrl_register_mappings(m, n) 0
#define pinctrl_unregister_mappings(m) do { } while (0)
#define devm_pinctrl_get_select(d, n) ((void *)ERR_PTR(-ENODEV))
struct cec_notifier;
struct cec_connector_info { u32 type; };
#define cec_notifier_conn_register(d, p, i) ((struct cec_notifier *)NULL)
#define cec_notifier_conn_unregister(n) do { } while (0)
#define cec_notifier_phys_addr_invalidate(n) do { } while (0)
#define cec_notifier_set_phys_addr(n, p) do { } while (0)
#define cec_notifier_set_phys_addr_from_edid(n, e) do { } while (0)
#define cec_fill_conn_info_from_drm(i, c) do { } while (0)
struct auxiliary_device { struct device dev; const char *name; u32 id; };
#define to_auxiliary_dev(d) container_of(d, struct auxiliary_device, dev)
#define auxiliary_device_init(a) (-ENODEV)
#define __auxiliary_device_add(a, m) (-ENODEV)
#define auxiliary_device_add(a) (-ENODEV)
#define auxiliary_device_delete(a) do { } while (0)
#define auxiliary_device_uninit(a) do { } while (0)
struct mei_aux_device { struct auxiliary_device aux_dev; int irq; struct resource bar; struct resource ext_op_mem; bool slow_firmware; };
#define auxiliary_dev_to_mei_aux_dev(a) container_of(a, struct mei_aux_device, aux_dev)
struct irq_data { unsigned int irq; void *chip_data; };
struct irq_chip {
	const char *name;
	unsigned int (*irq_startup)(struct irq_data *d);
	void (*irq_shutdown)(struct irq_data *d);
	void (*irq_enable)(struct irq_data *d);
	void (*irq_disable)(struct irq_data *d);
	void (*irq_ack)(struct irq_data *d);
	void (*irq_mask)(struct irq_data *d);
	void (*irq_unmask)(struct irq_data *d);
};
#define irq_alloc_desc(n) (-ENOSYS)
#define irq_free_desc(i) do { } while (0)
#define irq_set_chip_and_handler_name(i, c, h, n) do { } while (0)
#define irq_set_chip_data(i, d) 0
#define irq_data_get_irq_chip_data(d) ((d)->chip_data)
#define handle_simple_irq NULL
#define generic_handle_irq_safe(i) 0
#define generic_handle_irq(i) 0
/* backlight devices: none registered */
enum backlight_type { BACKLIGHT_RAW = 1, BACKLIGHT_PLATFORM, BACKLIGHT_FIRMWARE };
enum backlight_scale { BACKLIGHT_SCALE_UNKNOWN = 0, BACKLIGHT_SCALE_LINEAR, BACKLIGHT_SCALE_NON_LINEAR };
#define BACKLIGHT_POWER_ON 0
#define BACKLIGHT_POWER_OFF 4
struct backlight_properties { int brightness; int max_brightness; int power; enum backlight_type type;
			      unsigned int state; enum backlight_scale scale; };
struct backlight_device;
struct backlight_ops { unsigned int options; int (*update_status)(struct backlight_device *);
		       int (*get_brightness)(struct backlight_device *); };
struct backlight_device { struct backlight_properties props; struct mutex update_lock; struct mutex ops_lock;
			  const struct backlight_ops *ops; struct device dev; };
#define backlight_device_register(n, p, d, o, pr) ((struct backlight_device *)ERR_PTR(-ENODEV))
#define backlight_device_unregister(b) do { } while (0)
#define backlight_device_get_by_name(n) ((struct backlight_device *)NULL)
#define backlight_update_status(b) 0
#define backlight_enable(b) 0
#define backlight_disable(b) 0
#define backlight_force_update(b, r) do { } while (0)
#define bl_get_data(b) dev_get_drvdata(&(b)->dev)
#define put_device_bl(b) do { } while (0)
/* relay channels (GuC logs): none */
struct rchan_buf;
struct rchan { size_t subbuf_size; size_t n_subbufs; size_t alloc_size; struct rchan_buf **buf; void *private_data; };
struct rchan_callbacks {
	int (*subbuf_start)(struct rchan_buf *buf, void *subbuf, void *prev_subbuf);
	struct dentry *(*create_buf_file)(const char *filename, struct dentry *parent, umode_t mode,
					  struct rchan_buf *buf, int *is_global);
	int (*remove_buf_file)(struct dentry *dentry);
};
#define relay_open(n, p, s, ns, c, d) ((struct rchan *)NULL)
#define relay_close(c) do { } while (0)
#define relay_flush(c) do { } while (0)
#define relay_reserve(c, l) ((void *)NULL)
#define relay_buf_full(b) 0
/* x86 CPU models: GPUWIN reports none (the model names: INC/asm/intel-family.h) */
struct x86_cpu_id { u16 vendor, family, model, steppings, feature, flags; u32 vfm; kernel_ulong_t driver_data; };
#define X86_MATCH_VFM(v, d) { .vfm = (v), .driver_data = (kernel_ulong_t)(d) }
#define x86_match_cpu(m) ((const struct x86_cpu_id *)NULL)
/* PCI beyond LKPIDEV.H */
struct pci_bus;
int pci_bus_read_config_byte(struct pci_bus *b, unsigned int devfn, int where, u8 *v);
int pci_bus_read_config_word(struct pci_bus *b, unsigned int devfn, int where, u16 *v);
int pci_bus_read_config_dword(struct pci_bus *b, unsigned int devfn, int where, u32 *v);
int pci_bus_write_config_byte(struct pci_bus *b, unsigned int devfn, int where, u8 v);
int pci_bus_write_config_word(struct pci_bus *b, unsigned int devfn, int where, u16 v);
int pci_bus_write_config_dword(struct pci_bus *b, unsigned int devfn, int where, u32 v);
struct pci_dev *pci_get_class(unsigned int cls, struct pci_dev *from);
#define pci_dev_present(ids) (0)
#define pci_bus_address(p, b) ((dma_addr_t)pci_resource_start(p, b))
#define pci_bus_alloc_resource(b, r, s, a, m, t, f, d) (-ENOSPC)
/* GPUWIN does not walk the root bus's windows: none */
#define pci_bus_for_each_resource(bus, res, i) for ((i) = 0, (res) = NULL; (i) < 0; (i)++)
/* resizable BARs: the BIOS's sizes stay (moving BARs is the OS's business) */
static inline int pci_rebar_bytes_to_size(u64 bytes) { int s = 0; bytes >>= 20; while (bytes > 1) { bytes >>= 1; s++; } return s; }
static inline resource_size_t pci_rebar_size_to_bytes(int size) { return (resource_size_t)1 << (size + 20); }
static inline u64 pci_rebar_get_possible_sizes(struct pci_dev *pdev, int bar) { (void)pdev; (void)bar; return 0; }
static inline bool pci_rebar_size_supported(struct pci_dev *pdev, int bar, int size)
{ (void)pdev; (void)bar; (void)size; return false; }
static inline int pci_rebar_get_max_size(struct pci_dev *pdev, int bar) { (void)pdev; (void)bar; return -ENOTSUPP; }
static inline int pci_resize_resource(struct pci_dev *dev, int i, int size, int exclude_bars)
{ (void)dev; (void)i; (void)size; (void)exclude_bars; return -ENOTSUPP; }
static inline void pci_assign_unassigned_bus_resources(struct pci_bus *bus) { (void)bus; }
void __iomem *pci_iomap_range(struct pci_dev *p, int bar, unsigned long off, unsigned long maxlen);
struct pci_device_id;
const struct pci_device_id *pci_match_id(const struct pci_device_id *ids, struct pci_dev *dev);
/* scatter-gather DMA (LKPIDRM.C) */
struct scatterlist;
int dma_map_sg_attrs(struct device *d, struct scatterlist *sg, int n, enum dma_data_direction dir, unsigned long a);
#define dma_map_sg(d, s, n, dir) dma_map_sg_attrs(d, s, n, dir, 0)
#define dma_unmap_sg(d, s, n, dir) do { } while (0)
#define dma_unmap_sg_attrs(d, s, n, dir, a) do { } while (0)
/* device memory cgroups: no limits */
struct dmem_cgroup_pool_state;
#define dmem_cgroup_try_charge(r, s, p, l) ({ *(p) = NULL; if (l) *(struct dmem_cgroup_pool_state **)(l) = NULL; 0; })
#define dmem_cgroup_uncharge(p, s) do { } while (0)
#define dmem_cgroup_pool_state_put(p) do { } while (0)
#define dmem_cgroup_below_min(r, t) false
#define dmem_cgroup_below_low(r, t) false
#define dmem_cgroup_state_evict_valuable(l, t, i, r) true
#define dmem_cgroup_get_common_ancestor(a, b) ((struct dmem_cgroup_pool_state *)NULL)
/* rcu work */
struct rcu_work { struct work_struct work; struct rcu_head rcu; struct workqueue_struct *wq; };
#define INIT_RCU_WORK(w, f) INIT_WORK(&(w)->work, f)
#define queue_rcu_work(wq, w) queue_work(wq, &(w)->work)
#define to_rcu_work(w) container_of(w, struct rcu_work, work)
#define flush_rcu_work(w) flush_work(&(w)->work)

/* module parameters with callbacks, error injection */
struct kernel_param;
struct kernel_param_ops {
	unsigned int flags;
	int (*set)(const char *val, const struct kernel_param *kp);
	int (*get)(char *buffer, const struct kernel_param *kp);
	void (*free)(void *arg);
};
struct kernel_param { const char *name; struct module *mod; const struct kernel_param_ops *ops; u16 perm;
		      void *arg; };
#define module_param_cb_unsafe(n, o, a, p)
#define ALLOW_ERROR_INJECTION(f, t)
#define DECLARE_FLEX_ARRAY(T, m) struct { struct { } __empty_##m; T m[]; }
typedef struct { unsigned long pte; } pte_t;
typedef struct { unsigned long pmd; } pmd_t;

#define noinline_for_stack noinline
#define symbol_get(s) ((__typeof__(&s))NULL)
#define symbol_put(s) do { } while (0)
#define symbol_put_addr(a) do { } while (0)
#define ___wait_var_event(var, cond, state, excl, ret, cmd) ({ while (!(cond)) lkpi_relax(); 0; })
extern wait_queue_head_t lkpi_var_wq;
#define __var_waitqueue(p) (&lkpi_var_wq)
#define xa_alloc_cyclic_irq xa_alloc_cyclic
#define xa_alloc_cyclic_bh xa_alloc_cyclic
#define set_pte_at(m, a, p, v) (*(p) = (v))
#define pte_mkspecial(p) (p)
#define pfn_pte(p, pr) ((pte_t){ ((unsigned long)(p) << 1) | 1 })
#define pte_present(p) ((p).pte & 1)
#define pte_pfn(p) ((p).pte >> 1)
#define of_property_present(n, p) false
#define module_param_named_unsafe(n, v, t, p)
#define module_param_hw_named(n, v, t, h, p)
#define DEFINE_SHOW_STORE_ATTRIBUTE(__name) \
	static const struct file_operations __name##_fops = { .owner = THIS_MODULE }
typedef void *acpi_handle;
typedef int suspend_state_t;
struct ctl_table { const char *procname; void *data; int maxlen; umode_t mode; void *proc_handler;
		   void *extra1, *extra2; };
struct software_node;
struct property_entry;
struct platform_device_info {
	struct device *parent;
	struct fwnode_handle *fwnode;
	bool of_node_reused;
	const char *name;
	int id;
	const struct resource *res;
	unsigned int num_res;
	const void *data;
	size_t size_data;
	u64 dma_mask;
	const struct software_node *swnode;
	const struct property_entry *properties;
};
#define platform_device_register_full(i) ((struct platform_device *)ERR_PTR(-ENODEV))
#define PLATFORM_DEVID_NONE (-1)
#define PLATFORM_DEVID_AUTO (-2)

/* ---- radeon and amdgpu ------------------------------------------------------- */

/* PCI Express: the capability's registers (pcie_capability_*), the link
 * speed the device supports (from its Link Capabilities), Max Read Request */
static inline bool pci_is_pcie(struct pci_dev *dev) { return pci_find_capability(dev, 0x10) != 0; }
int pcie_capability_read_word(struct pci_dev *dev, int pos, u16 *val);
int pcie_capability_read_dword(struct pci_dev *dev, int pos, u32 *val);
int pcie_capability_write_word(struct pci_dev *dev, int pos, u16 val);
int pcie_capability_clear_and_set_word(struct pci_dev *dev, int pos, u16 clear, u16 set);
#define pcie_capability_set_word(d, p, s) pcie_capability_clear_and_set_word(d, p, 0, s)
#define pcie_capability_clear_word(d, p, c) pcie_capability_clear_and_set_word(d, p, c, 0)
enum pci_bus_speed pcie_get_speed_cap(struct pci_dev *dev);
enum pcie_link_width pcie_get_width_cap(struct pci_dev *dev);
u32 pcie_bandwidth_available(struct pci_dev *dev, struct pci_dev **limiting, enum pci_bus_speed *speed,
			     enum pcie_link_width *width);
int pcie_get_readrq(struct pci_dev *dev);
int pcie_set_readrq(struct pci_dev *dev, int rq);
#define pci_is_thunderbolt_attached(d) false
#define pci_ignore_hotplug(d) do { } while (0)

/* device power domains (vga_switcheroo's): devices stay powered */
struct dev_pm_domain {
	struct dev_pm_ops ops;
	void (*detach)(struct device *dev, bool power_off);
	int (*activate)(struct device *dev);
	void (*sync)(struct device *dev);
	void (*dismiss)(struct device *dev);
};
#define vga_switcheroo_init_domain_pm_ops(d, dom) (-ENODEV)
#define vga_switcheroo_fini_domain_pm_ops(d) do { } while (0)
#define pm_runtime_autosuspend(d) 0

/* hwmon: no hardware monitoring class (the sensors stay unread) */
struct sensor_device_attribute {
	struct device_attribute dev_attr;
	int index;
};
#define to_sensor_dev_attr(a) container_of(a, struct sensor_device_attribute, dev_attr)
#define SENSOR_ATTR(_name, _mode, _show, _store, _index) \
	{ .dev_attr = __ATTR(_name, _mode, _show, _store), .index = _index }
#define SENSOR_DEVICE_ATTR(_name, _mode, _show, _store, _index) \
	struct sensor_device_attribute sensor_dev_attr_##_name = SENSOR_ATTR(_name, _mode, _show, _store, _index)
#define SENSOR_DEVICE_ATTR_RO(_name, _func, _index) \
	SENSOR_DEVICE_ATTR(_name, 0444, _func##_show, NULL, _index)
#define SENSOR_DEVICE_ATTR_RW(_name, _func, _index) \
	SENSOR_DEVICE_ATTR(_name, 0644, _func##_show, _func##_store, _index)
#define hwmon_device_register_with_groups(d, n, p, g) ((struct device *)NULL)
#define hwmon_device_unregister(d) do { } while (0)
#define power_supply_is_system_supplied() 1

/* I2C client devices (thermal chips on the board): none created */
struct i2c_board_info {
	char type[20];
	unsigned short flags;
	unsigned short addr;
	const char *dev_name;
	void *platform_data;
	int irq;
};
#define I2C_BOARD_INFO(t, a) .type = t, .addr = (a)
struct i2c_device_id { char name[20]; unsigned long driver_data; };
struct i2c_client {
	unsigned short flags;
	unsigned short addr;
	char name[20];
	struct i2c_adapter *adapter;
	struct device dev;
	int irq;
};
struct i2c_driver {
	unsigned int class;
	int (*probe)(struct i2c_client *client);
	void (*remove)(struct i2c_client *client);
	void (*shutdown)(struct i2c_client *client);
	int (*detect)(struct i2c_client *client, struct i2c_board_info *info);
	const unsigned short *address_list;
	struct device_driver driver;
	const struct i2c_device_id *id_table;
};
#define to_i2c_driver(d) container_of(d, struct i2c_driver, driver)
#define to_i2c_client(d) container_of(d, struct i2c_client, dev)
#define i2c_get_clientdata(c) dev_get_drvdata(&(c)->dev)
#define i2c_set_clientdata(c, p) dev_set_drvdata(&(c)->dev, p)
#define i2c_client_has_driver(c) ((c) && !IS_ERR(c) && (c)->dev.driver)
#define i2c_unregister_device(c) do { (void)(c); } while (0)
#define i2c_add_driver(d) 0
#define i2c_del_driver(d) do { } while (0)
#define i2c_new_client_device(a, i) ((struct i2c_client *)ERR_PTR(-ENODEV))
#define devm_i2c_add_adapter(d, a) i2c_add_adapter(a)

/* user pages (userptr objects): none can be pinned */
#define FOLL_WRITE 0x01
#define untagged_addr(a) (a)
#define get_user_pages(s, n, f, p) (-EFAULT)
#define release_pages(p, n) do { } while (0)
#define mmu_notifier_synchronize() do { } while (0)

/* memory and the rest */
#define vmalloc_array(n, s) vmalloc((size_t)(n) * (s))
#define vcalloc(n, s) vzalloc((size_t)(n) * (s))
void *kvrealloc(const void *p, size_t size, gfp_t flags);
unsigned long gcd(unsigned long a, unsigned long b);
#define IRQ_NOTCONNECTED (1U << 31)
#define EFI_BOOT 0
#define efi_enabled(f) false
#define dmi_match(f, s) false
#define system_power_efficient_wq system_wq
#define acpi_video_backlight_use_native() true
#define acpi_video_register_backlight() do { } while (0)

/* struct_group(): the members once as an anonymous struct, once named */
#define __struct_group(TAG, NAME, ATTRS, MEMBERS...) \
	union { struct { MEMBERS } ATTRS; struct TAG { MEMBERS } ATTRS NAME; } ATTRS
#define struct_group(NAME, MEMBERS...) __struct_group(, NAME, , MEMBERS)
#define struct_group_attr(NAME, ATTRS, MEMBERS...) __struct_group(, NAME, ATTRS, MEMBERS)
#define struct_group_tagged(TAG, NAME, MEMBERS...) __struct_group(TAG, NAME, , MEMBERS)
#define __struct_size(p) __builtin_object_size(p, 0)
#define __member_size(p) __builtin_object_size(p, 1)
#define DEFINE_RAW_FLEX(type, name, member, count) \
	union { u8 bytes[struct_size_t(type, member, count)]; type obj; } name##_u = { }; \
	type *name = (type *)&name##_u
#define DEFINE_FLEX(type, name, member, counter, count) DEFINE_RAW_FLEX(type, name, member, count)
#define dev_WARN(d, fmt, ...) WARN(1, "WARNING at %s:%d: %s: " fmt, __FILE__, __LINE__, dev_name(d), ##__VA_ARGS__)
#define dev_WARN_ONCE(d, cond, fmt, ...) WARN_ONCE(cond, "%s: " fmt, dev_name(d), ##__VA_ARGS__)

/* maple tree: ranges [index, last] to entries, kept as a sorted list (the
 * few ranges nouveau's VM_BIND regions use); the caller locks */
#define MT_FLAGS_ALLOC_RANGE 0x01
#define MT_FLAGS_LOCK_EXTERN 0x300
struct maple_range { struct list_head link; unsigned long index, last; void *entry; };
struct maple_tree { struct list_head ranges; unsigned int ma_flags; };
struct ma_state {
	struct maple_tree *tree;
	unsigned long index, last;
	struct maple_range *node;	/* NULL: not started */
	bool done;
};
#define MTREE_INIT(name, f) { LIST_HEAD_INIT((name).ranges), (f) }
#define DEFINE_MTREE(name) struct maple_tree name = MTREE_INIT(name, 0)
#define MA_STATE(name, mt, first, end) \
	struct ma_state name = { .tree = (mt), .index = (first), .last = (end) }
#define mas_set(m, i) do { (m)->index = (m)->last = (i); (m)->node = NULL; (m)->done = false; } while (0)
static inline void mt_init_flags(struct maple_tree *mt, unsigned int f) { INIT_LIST_HEAD(&mt->ranges); mt->ma_flags = f; }
#define mt_init(mt) mt_init_flags(mt, 0)
#define mt_set_external_lock(mt, l) do { (void)(mt); (void)(l); } while (0)
#define mtree_empty(mt) list_empty(&(mt)->ranges)
#define mas_lock(m) do { } while (0)
#define mas_unlock(m) do { } while (0)
#define mtree_lock(mt) do { } while (0)
#define mtree_unlock(mt) do { } while (0)
void *mas_walk(struct ma_state *mas);
void *mas_find(struct ma_state *mas, unsigned long max);
void *mas_erase(struct ma_state *mas);
int mas_store_gfp(struct ma_state *mas, void *entry, gfp_t gfp);
void *mtree_load(struct maple_tree *mt, unsigned long index);
int mtree_insert_range(struct maple_tree *mt, unsigned long first, unsigned long last, void *entry, gfp_t gfp);
void *mtree_erase(struct maple_tree *mt, unsigned long index);
void mtree_destroy(struct maple_tree *mt);
#define mas_for_each(m, e, max) while (((e) = mas_find((m), (max))) != NULL)

/* Tegra (gk20a, gp10b): no clocks, regulators or IOMMU on PCs */
struct clk;
struct regulator;
struct reset_control;
#define clk_get_rate(c) 0UL
#define regulator_set_voltage(r, a, b) (-ENODEV)
#define regulator_get_voltage(r) (-ENODEV)
#define IOMMU_READ 0x1
#define IOMMU_WRITE 0x2
#define tegra_dev_iommu_get_stream_id(d, s) false
#define pci_dev_id(p) ((u16)(((p)->bus->number << 8) | (p)->devfn))
#define TASK_SIZE 0xc0000000UL
#define SIGKILL 9
#define PF_EXITING 0x00000004

#define __TRAILING_OVERLAP(TYPE, NAME, FAM, ATTRS, MEMBERS) \
	union { TYPE NAME; struct { unsigned char __offset_to_FAM[offsetof(TYPE, FAM)]; MEMBERS } ATTRS; }
#define TRAILING_OVERLAP(TYPE, NAME, FAM, MEMBERS) __TRAILING_OVERLAP(TYPE, NAME, FAM, , MEMBERS)
#define __mt_destroy(mt) mtree_destroy(mt)

/* device memory cgroups: none */
struct dmem_cgroup_ops { int (*reclaim)(struct dmem_cgroup_pool_state *pool, u64 target_bytes, void *priv); };
struct dmem_cgroup_init { u64 size; const struct dmem_cgroup_ops *ops; void *reclaim_priv; };

/* shared virtual memory (nouveau's SVM, not built): the types its header names */
struct mmu_notifier { const void *ops; struct mm_struct *mm; };
/* LEDs (nouveau's logo LED, not built) */
struct led_classdev { const char *name; unsigned int brightness, max_brightness; struct device *dev; };

#define clk_round_rate(c, r) ((long)(r))
#define clk_set_rate(c, r) (-ENODEV)
#define iommu_map(d, i, p, s, f, g) (-ENODEV)
#define iommu_unmap(d, i, s) 0
/* the thermal shutdown nouveau asks for at its critical temperature */
#define orderly_poweroff(f) (pr_crit("GPUWIN: GPU temperature critical\n"), 0)
int match_string(const char * const *array, size_t n, const char *string);
u32 crc32_le(u32 crc, const void *p, size_t len);
#ifndef crc32
#define crc32(c, p, l) crc32_le(c, p, l)
#endif



/* ---- for amdgpu ----------------------------------------------------------- */

#define __MUTEX_INITIALIZER(n) { __SPIN_LOCK_UNLOCKED(n.lock), NULL }
#define pci_wake_from_d3(d, e) 0
#define pci_wait_for_pending_transaction(d) 1
#define pci_p2pdma_distance(p, c, v) (-1)
#define pci_pcie_type(d) 0                      /* PCI_EXP_TYPE_ENDPOINT */
#define pci_find_ext_capability(d, c) 0
#define pci_is_enabled(d) ((d)->enabled)
#define pcie_get_mps(d) 128
#define dev_is_removable(d) false
#define devm_device_add_group(d, g) 0
#define devm_device_add_groups(d, g) 0
#define min_not_zero(x, y) ({ __typeof__(x) __x = (x); __typeof__(y) __y = (y); \
	__x == 0 ? __y : (__y == 0 ? __x : min(__x, __y)); })
#define umin(a, b) min((u64)(a), (u64)(b))
#define umax(a, b) max((u64)(a), (u64)(b))
#define wrapping_sub(t, a, b) ((t)((t)(a) - (t)(b)))
#define wrapping_add(t, a, b) ((t)((t)(a) + (t)(b)))
#ifndef VM_ACCESS_FLAGS
#define VM_ACCESS_FLAGS (VM_READ | VM_WRITE | VM_EXEC)
#endif
#define xen_initial_domain() 0
#define xen_domain() 0
#define dev_dbg_once dev_dbg
#define num_possible_nodes() 1
#define num_online_nodes() 1
#define pfn_to_nid(p) 0
#define page_is_ram(p) 1
#define topology_num_cores_per_package() 1
#define pci_device_is_present(d) true
#define pci_reset_function(d) (-ENOTTY)
#define pci_restore_msi_state(d) do { } while (0)
#define pm_hibernate_is_recovering() false
#define pm_hibernation_mode_is_suspend() false
typedef void *fl_owner_t;
#define X86_VENDOR_INTEL 0
#define X86_VENDOR_AMD 2
#define X86_FAMILY_ANY 0
#define X86_MATCH_VENDOR_FAM(v, f, d) { .vendor = X86_VENDOR_##v, .family = (f), .driver_data = (kernel_ulong_t)(d) }
#define X86_MATCH_VENDOR_FAM_MODEL(v, f, m, d) { .vendor = X86_VENDOR_##v, .family = (f), .model = (m), \
	.driver_data = (kernel_ulong_t)(d) }
#define kobject_set_name(k, fmt, ...) ({ (k)->name = (fmt); 0; })
#define printk_ratelimited printk
#define mempool_alloc_preallocated(p) kmalloc(((mempool_t *)(p))->size, GFP_ATOMIC)
#define cpu_data(n) boot_cpu_data
#ifndef VFM_MODEL
#define VFM_MODEL(v) ((v) & 0xff)
#define VFM_FAMILY(v) (((v) >> 8) & 0xff)
#endif
struct kernfs_node;
#define kernfs_find_and_get(p, n) ((struct kernfs_node *)NULL)
#define kernfs_put(k) do { } while (0)

/* IRQ domains (amdgpu's, for the ACP): a domain exists, maps nothing */
typedef unsigned long irq_hw_number_t;
struct irq_domain;
struct irq_domain_ops {
	int (*map)(struct irq_domain *d, unsigned int virq, irq_hw_number_t hw);
	void (*unmap)(struct irq_domain *d, unsigned int virq);
};
struct irq_domain { const struct irq_domain_ops *ops; void *host_data; unsigned int size; };
static inline struct irq_domain *irq_domain_create_linear(void *fwnode, unsigned int size,
							  const struct irq_domain_ops *ops, void *host_data)
{
	struct irq_domain *d = kzalloc(sizeof(*d), GFP_KERNEL);

	(void)fwnode;
	if (d) {
		d->ops = ops;
		d->host_data = host_data;
		d->size = size;
	}
	return d;
}
#define irq_domain_add_linear(n, s, o, h) irq_domain_create_linear(n, s, o, h)
#define irq_domain_remove(d) kfree(d)
#define irq_create_mapping(d, hw) 0U
#define irq_find_mapping(d, hw) 0U
#define irq_dispose_mapping(v) do { } while (0)
#define generic_handle_domain_irq(d, hw) 0
#define irq_set_chip_and_handler(i, c, h) do { (void)(c); } while (0)
#define ESTRPIPE 86
#define d_inode(d) ((d)->d_inode)
#define kstrtou64(s, b, r) kstrtoull(s, b, (unsigned long long *)(r))
#define ACPI_COMPANION(d) ((struct acpi_device *)NULL)
#define acpi_video_get_edid(a, t, i, e) (-ENODEV)
#define ACPI_VIDEO_DISPLAY_LCD 4
#ifndef BL_CORE_SUSPENDRESUME
#define BL_CORE_SUSPENDRESUME (1 << 0)
#endif
#define le16_add_cpu(p, v) (*(p) = cpu_to_le16(le16_to_cpu(*(p)) + (v)))
#define le32_add_cpu(p, v) (*(p) = cpu_to_le32(le32_to_cpu(*(p)) + (v)))
#define ratelimit_state_reset_interval(rs, i) do { (rs)->interval = (i); } while (0)
#define __ATTR_RW_MODE(_name, _mode) __ATTR(_name, _mode, _name##_show, _name##_store)

static inline void hlist_move_list(struct hlist_head *old, struct hlist_head *new)
{
	new->first = old->first;
	if (new->first)
		new->first->pprev = &new->first;
	old->first = NULL;
}

static inline void bitmap_complement(unsigned long *d, const unsigned long *s, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < BITS_TO_LONGS(n); i++)
		d[i] = ~s[i];
}

static inline char *strnstr(const char *s1, const char *s2, size_t len)
{
	size_t l2 = strlen(s2);

	if (!l2)
		return (char *)s1;
	while (len >= l2) {
		len--;
		if (!memcmp(s1, s2, l2))
			return (char *)s1;
		s1++;
	}
	return NULL;
}

/* PCI interrupt vectors: one, the line or MSI (LKPI's routes) */
#define PCI_IRQ_INTX (1 << 0)
#define PCI_IRQ_LEGACY PCI_IRQ_INTX
#define PCI_IRQ_MSI (1 << 1)
#define PCI_IRQ_MSIX (1 << 2)
#define PCI_IRQ_AFFINITY (1 << 3)
#define PCI_IRQ_ALL_TYPES (PCI_IRQ_INTX | PCI_IRQ_MSI | PCI_IRQ_MSIX)
static inline int pci_alloc_irq_vectors(struct pci_dev *dev, unsigned int min_vecs, unsigned int max_vecs,
					unsigned int flags)
{
	(void)max_vecs;
	if (min_vecs > 1)
		return -ENOSPC;
	if ((flags & (PCI_IRQ_MSI | PCI_IRQ_MSIX)) && !pci_enable_msi(dev))
		return 1;
	return (flags & PCI_IRQ_INTX) ? 1 : -ENOSPC;
}
#define pci_free_irq_vectors(d) do { if ((d)->msi_enabled) pci_disable_msi(d); } while (0)
/* spreading vectors over processors: one processor, the vectors as above */
struct irq_affinity {
	unsigned int pre_vectors, post_vectors, nr_sets, set_size[4];
	void (*calc_sets)(struct irq_affinity *affd, unsigned int nvecs);
	void *priv;
};
#define pci_alloc_irq_vectors_affinity(d, mn, mx, f, a) pci_alloc_irq_vectors(d, mn, mx, f)
#define pci_irq_get_affinity(d, n) ((const struct cpumask *)NULL)
/* virtual functions (SR-IOV): none */
#define pci_enable_sriov(d, n) (-ENODEV)
#define pci_disable_sriov(d) do { } while (0)
#define pci_vfs_assigned(d) 0
#define pci_num_vf(d) 0
#define pci_iov_vf_id(d) (-EINVAL)
#define pci_iov_get_pf_drvdata(d, drv) ERR_PTR(-EINVAL)
#define pci_irq_vector(d, n) ((n) ? -EINVAL : (d)->irq)

/* delayed work that can be switched off and on (Linux 6.10) */
#define disable_delayed_work_sync(w) cancel_delayed_work_sync(w)
#define disable_delayed_work(w) cancel_delayed_work(w)
#define enable_delayed_work(w) true
#define disable_work_sync(w) cancel_work_sync(w)
#define enable_work(w) true

/* kobject sets: GPUWIN keeps no sysfs */
struct kset_uevent_ops;
struct kset {
	struct list_head list;
	spinlock_t list_lock;
	struct kobject kobj;
	const struct kset_uevent_ops *uevent_ops;
};
#define kset_register(k) ({ INIT_LIST_HEAD(&(k)->list); spin_lock_init(&(k)->list_lock); 0; })
#define kset_unregister(k) do { } while (0)
#define pcie_aspm_enabled(d) false
#define register_pm_notifier(n) 0
#define PM_HIBERNATION_PREPARE 0x0001
#define PM_POST_HIBERNATION 0x0002
#define PM_SUSPEND_PREPARE 0x0003
#define PM_POST_SUSPEND 0x0004
#define PM_RESTORE_PREPARE 0x0005
#define PM_POST_RESTORE 0x0006
#define pm_runtime_autosuspend_expiration(d) 0
#ifndef pm_runtime_suspend
#define pm_runtime_suspend(d) 0
#endif
#define ksys_sync_helper() do { } while (0)
#define emergency_restart() do { } while (0)
#define unregister_pm_notifier(n) 0
#define pci_dev_is_disconnected(d) false
enum system_states { SYSTEM_BOOTING, SYSTEM_SCHEDULING, SYSTEM_FREEING_INITMEM, SYSTEM_RUNNING, SYSTEM_HALT,
		     SYSTEM_POWER_OFF, SYSTEM_RESTART, SYSTEM_SUSPEND };
#define system_state SYSTEM_RUNNING
#define apple_gmux_detect(p, i) false
#define pci_enable_atomic_ops_to_root(d, c) (-EINVAL)
#define pci_pr3_present(d) false
static inline struct kset *kset_create_and_add(const char *name, const struct kset_uevent_ops *u, struct kobject *parent)
{
	struct kset *k = kzalloc(sizeof(*k), GFP_KERNEL);

	if (k) {
		INIT_LIST_HEAD(&k->list);
		spin_lock_init(&k->list_lock);
		k->kobj.name = name;
		k->kobj.parent = parent;
		k->uevent_ops = u;
	}
	return k;
}
#define to_kset(k) container_of(k, struct kset, kobj)

/* i2c adapter limits */
#define I2C_AQ_COMB BIT(0)
#define I2C_AQ_COMB_WRITE_FIRST BIT(1)
#define I2C_AQ_COMB_READ_SECOND BIT(2)
#define I2C_AQ_COMB_SAME_ADDR BIT(3)
#define I2C_AQ_COMB_WRITE_THEN_READ (I2C_AQ_COMB | I2C_AQ_COMB_WRITE_FIRST | I2C_AQ_COMB_READ_SECOND | \
				     I2C_AQ_COMB_SAME_ADDR)
#define I2C_AQ_NO_CLK_STRETCH BIT(4)
#define I2C_AQ_NO_ZERO_LEN_READ BIT(5)
#define I2C_AQ_NO_ZERO_LEN_WRITE BIT(6)
#define I2C_AQ_NO_ZERO_LEN (I2C_AQ_NO_ZERO_LEN_READ | I2C_AQ_NO_ZERO_LEN_WRITE)
#define I2C_AQ_NO_REP_START BIT(7)
struct i2c_adapter_quirks {
	u64 flags;
	int max_num_msgs;
	u16 max_write_len;
	u16 max_read_len;
	u16 max_comb_1st_msg_len;
	u16 max_comb_2nd_msg_len;
};

/* memory pools: kmalloc behind them */
typedef struct mempool { size_t size; } mempool_t;
static inline void *mempool_create_kmalloc_pool(int min_nr, size_t size)
{
	mempool_t *p = kmalloc(sizeof(*p), GFP_KERNEL);

	(void)min_nr;
	if (p)
		p->size = size;
	return p;
}
#define mempool_alloc(p, g) kmalloc(((mempool_t *)(p))->size, g)
#define mempool_free(e, p) kfree(e)
#define mempool_destroy(p) kfree(p)

/* broken-down time */
struct tm {
	int tm_sec, tm_min, tm_hour, tm_mday, tm_mon;
	long tm_year;
	int tm_wday, tm_yday;
};
void time64_to_tm(time64_t t, int offset, struct tm *res);

/* XArray state walks (amdgpu's user queue fences) */
static inline void *xas_find_marked(void *xas_, unsigned long max, xa_mark_t mark)
{
	struct { struct xarray *xa; unsigned long xa_index; } *xas = xas_;

	if (mark == XA_FREE_MARK) {             /* the first free index */
		while (xas->xa_index <= max && xa_load(xas->xa, xas->xa_index))
			xas->xa_index++;
		return NULL;
	}
	return xa_find(xas->xa, &xas->xa_index, max, 0);
}
#define xas_retry(xas, e) false
static inline unsigned int xa_extract(struct xarray *xa, void **dst, unsigned long start, unsigned long max,
				      unsigned int n, xa_mark_t filter)
{
	unsigned int k = 0;
	unsigned long i = start;
	void *e;

	(void)filter;
	for (e = xa_find(xa, &i, max, 0); e && k < n; e = (i == ULONG_MAX ? NULL : xa_find_after(xa, &i, max, 0)))
		dst[k++] = e;
	return k;
}

#endif /* GPUWIN_LKPIEXT_H */
