/*
 * GPUWIN LKPI - tasks, work queues and timers.
 *
 * The drivers GPUWIN carries expect kernel threads: work queue workers that
 * sleep on mutexes and wait queues, delayed work, timers. LKPI runs them as
 * cooperative tasks on stacks of their own, all on the one thread that
 * calls into GPUWIN (the bare-metal bench, the NT miniport's caller, the
 * VxD's caller). A task gives the processor away only where Linux code
 * may sleep: wait_event and friends, completions, msleep and
 * schedule_timeout, a mutex held by another task, flush and cancel. While
 * one task waits, the others run, armed timers whose time has come fire
 * and polled interrupt handlers run. Nothing preempts a task.
 *
 * On Windows NT several threads may be in ioctls: one that waits, at the
 * outermost level, with nothing else to run, lets the others in meanwhile
 * (lkpi_breathe). It holds Linux's locks at most, never GPUWIN's own, and
 * what it waits for is looked at again afterwards, as after any wake-up.
 *
 * GWCORE drains the queues before it returns to its caller, so work a call
 * queued without a delay has run when the call returns, as it had in the
 * synchronous LKPI before.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "../GWOS/GWOS.H"

/* ---- contexts --------------------------------------------------------------- */

#define LKPI_STACK (64 * 1024)

struct lkpi_ctx {
	struct lkpi_ctx *next;          /* all contexts, a ring */
	void *sp;
	void *stack;
	int done;
	int stop;                       /* kthread_stop */
	void (*fn)(void *);
	void *arg;
	struct work_struct *work;       /* the work running in this context */
	struct task_struct *task;
	struct task_struct own;
};

extern struct task_struct lkpi_task;
static struct lkpi_ctx lkpi_main = { .next = &lkpi_main, .task = &lkpi_task };
static struct lkpi_ctx *lkpi_cur = &lkpi_main;
static int lkpi_ntasks;

/* lkpi_ctx_switch(&save_sp, new_sp): the callee-saved registers go on the
 * stack being left, its pointer into save_sp; the new stack gives them back
 * and returns into the other context */
void lkpi_ctx_switch(void **save_sp, void *new_sp) __asm__("lkpi_ctx_switch_asm");

#if defined(__x86_64__)
/* Microsoft x64 convention (GPUWIN builds its x64 code with -mabi=ms): RBX,
 * RBP, RDI, RSI, R12-R15 and XMM6-XMM15 belong to the caller */
__asm__(".text\n"
	".globl lkpi_ctx_switch_asm\n"
	"lkpi_ctx_switch_asm:\n"
	"\tpushq %rbp\n\tpushq %rbx\n\tpushq %rdi\n\tpushq %rsi\n"
	"\tpushq %r12\n\tpushq %r13\n\tpushq %r14\n\tpushq %r15\n"
	"\tsubq $168, %rsp\n"
	"\tmovdqu %xmm6, 0(%rsp)\n\tmovdqu %xmm7, 16(%rsp)\n\tmovdqu %xmm8, 32(%rsp)\n"
	"\tmovdqu %xmm9, 48(%rsp)\n\tmovdqu %xmm10, 64(%rsp)\n\tmovdqu %xmm11, 80(%rsp)\n"
	"\tmovdqu %xmm12, 96(%rsp)\n\tmovdqu %xmm13, 112(%rsp)\n\tmovdqu %xmm14, 128(%rsp)\n"
	"\tmovdqu %xmm15, 144(%rsp)\n"
	"\tmovq %rsp, (%rcx)\n"
	"\tmovq %rdx, %rsp\n"
	"\tmovdqu 0(%rsp), %xmm6\n\tmovdqu 16(%rsp), %xmm7\n\tmovdqu 32(%rsp), %xmm8\n"
	"\tmovdqu 48(%rsp), %xmm9\n\tmovdqu 64(%rsp), %xmm10\n\tmovdqu 80(%rsp), %xmm11\n"
	"\tmovdqu 96(%rsp), %xmm12\n\tmovdqu 112(%rsp), %xmm13\n\tmovdqu 128(%rsp), %xmm14\n"
	"\tmovdqu 144(%rsp), %xmm15\n"
	"\taddq $168, %rsp\n"
	"\tpopq %r15\n\tpopq %r14\n\tpopq %r13\n\tpopq %r12\n"
	"\tpopq %rsi\n\tpopq %rdi\n\tpopq %rbx\n\tpopq %rbp\n"
	"\tret\n");
#define LKPI_SAVED (8 * 8 + 168)
#else
/* i386 cdecl: EBX, EBP, ESI, EDI belong to the caller */
__asm__(".text\n"
	".globl lkpi_ctx_switch_asm\n"
	"lkpi_ctx_switch_asm:\n"
	"\tmovl 4(%esp), %eax\n\tmovl 8(%esp), %edx\n"
	"\tpushl %ebp\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n"
	"\tmovl %esp, (%eax)\n"
	"\tmovl %edx, %esp\n"
	"\tpopl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %ebp\n"
	"\tret\n");
#define LKPI_SAVED (4 * 4)
#endif

/* lkpi_call_on_stack(fn, arg, sp): fn(arg) with the stack pointer at sp */
void lkpi_call_on_stack(void (*fn)(void *), void *arg, void *sp) __asm__("lkpi_call_on_stack_asm");

#if defined(__x86_64__)
__asm__(".text\n"
	".globl lkpi_call_on_stack_asm\n"
	"lkpi_call_on_stack_asm:\n"
	"\tpushq %rbp\n\tmovq %rsp, %rbp\n"
	"\tmovq %rcx, %rax\n\tmovq %rdx, %rcx\n"
	"\tmovq %r8, %rsp\n\tsubq $32, %rsp\n"
	"\tcall *%rax\n"
	"\tmovq %rbp, %rsp\n\tpopq %rbp\n"
	"\tret\n");
#else
__asm__(".text\n"
	".globl lkpi_call_on_stack_asm\n"
	"lkpi_call_on_stack_asm:\n"
	"\tpushl %ebp\n\tmovl %esp, %ebp\n"
	"\tmovl 8(%ebp), %eax\n\tmovl 12(%ebp), %ecx\n\tmovl 16(%ebp), %esp\n"
	"\tsubl $12, %esp\n\tpushl %ecx\n"
	"\tcall *%eax\n"
	"\tmovl %ebp, %esp\n\tpopl %ebp\n"
	"\tret\n");
#endif

/*
 * Runs fn(arg) on the operating system thread's own stack. LKPI's tasks
 * (kthreads, workers) run on stacks from the pool, and some system code
 * looks at the thread's stack limits: Windows NT file systems tell their
 * stack buffers from pool buffers by them (FAT frees a "pool" string that
 * is on the stack), and exception handling checks frames against them.
 * The main context is stopped in lkpi_ctx_switch while a task runs, so the
 * stack below its saved pointer is free to use.
 */
void lkpi_on_os_stack(void (*fn)(void *), void *arg)
{
	if (lkpi_cur == &lkpi_main) {
		fn(arg);
		return;
	}
	lkpi_call_on_stack(fn, arg, (void *)(((gw_size)lkpi_main.sp - 512) & ~(gw_size)15));
}

static void lkpi_ctx_entry(void);

struct task_struct *lkpi_current(void)
{
	return lkpi_cur->task;
}

/* the next context after c that has not finished */
static struct lkpi_ctx *lkpi_next(struct lkpi_ctx *c)
{
	struct lkpi_ctx *n;

	for (n = c->next; n != c; n = n->next)
		if (!n->done)
			return n;
	return c;
}

static void lkpi_switch_to(struct lkpi_ctx *n)
{
	struct lkpi_ctx *prev = lkpi_cur;

	if (n == prev)
		return;
	lkpi_cur = n;
	lkpi_ctx_switch(&prev->sp, n->sp);
}

static struct lkpi_ctx *lkpi_ctx_new(void (*fn)(void *), void *arg, const char *name)
{
	struct lkpi_ctx *c = kzalloc(sizeof(*c), GFP_KERNEL);
	gw_size top;
	void **sp;

	if (!c)
		return NULL;
	c->stack = gwos_alloc(LKPI_STACK);
	if (!c->stack) {
		kfree(c);
		return NULL;
	}
	c->fn = fn;
	c->arg = arg;
	c->task = &c->own;
	strscpy(c->own.comm, name ? name : "kworker", sizeof(c->own.comm));
	c->own.pid = ++lkpi_ntasks + 1;
	c->own.tgid = 1;
	c->own.flags = PF_KTHREAD;
	c->own.group_leader = &c->own;
	/* the stack as lkpi_ctx_switch leaves it: the saved registers, then
	 * the entry point to return to (and, below it, the room a called
	 * function finds: a return address, on x64 the home space too) */
	top = ((gw_size)c->stack + LKPI_STACK) & ~(gw_size)15;
#if defined(__x86_64__)
	sp = (void **)(top - 48);               /* 32 bytes of home space, a return address */
#else
	sp = (void **)(top - 16);
#endif
	*--sp = NULL;                           /* the entry point's return address */
	sp[0] = NULL;
	*--sp = (void *)lkpi_ctx_entry;
	sp = (void **)((u8 *)sp - LKPI_SAVED);
	memset(sp, 0, LKPI_SAVED);
	c->sp = sp;
	c->next = lkpi_main.next;
	lkpi_main.next = c;
	return c;
}

/* a finished context is never chosen again; kthread_stop frees it */
static void lkpi_ctx_entry(void)
{
	struct lkpi_ctx *c = lkpi_cur;

	c->fn(c->arg);
	c->done = 1;
	for (;;)
		lkpi_switch_to(lkpi_next(c));
}

static int lkpi_queued, lkpi_running, lkpi_workers;

/* the system's thread may sleep and others come in; returns 0 if it cannot
 * now (set by the NT back end) */
int (*lkpi_breathe)(void);

/* once a round of a loop that waits; n: its rounds so far */
static int lkpi_idle(unsigned int *n)
{
	if (lkpi_cur != &lkpi_main || !lkpi_breathe)
		return 0;
	if ((lkpi_queued || lkpi_running) && ++*n % 64)
		return 0;                       /* the others still have work */
	return lkpi_breathe();
}

static void lkpi_timer_poll(void);
static void lkpi_softirq_run(void);
static void lkpi_more_workers(void);

/* the place where a task waits: the timers whose time has come, the
 * high-resolution timers and the polled interrupts run, then the next
 * task */
void lkpi_yield(void)
{
	lkpi_hrtimer_poll();
	lkpi_timer_poll();
	lkpi_irq_poll();
	lkpi_softirq_run();
	lkpi_more_workers();
	lkpi_switch_to(lkpi_next(lkpi_cur));
}

/* ---- irq_work and tasklets: after the code that queued them -------------------- */

#define LKPI_IW_PENDING 1
#define LKPI_IW_BUSY 2
#define LKPI_TL_QUEUED 31                   /* tasklet state bit: on the list */

static struct irq_work *lkpi_iw_head, *lkpi_iw_tail;
static struct tasklet_struct *lkpi_tl_head;
static int lkpi_bh_off;

bool irq_work_queue(struct irq_work *w)
{
	if (w->node.u_flags & LKPI_IW_PENDING)
		return false;
	w->node.u_flags |= LKPI_IW_PENDING;
	w->qnext = NULL;
	if (lkpi_iw_tail)
		lkpi_iw_tail->qnext = w;
	else
		lkpi_iw_head = w;
	lkpi_iw_tail = w;
	return true;
}

void irq_work_sync(struct irq_work *w)
{
	while (w->node.u_flags & (LKPI_IW_PENDING | LKPI_IW_BUSY))
		lkpi_yield();
}

void tasklet_schedule(struct tasklet_struct *t)
{
	set_bit(TASKLET_STATE_SCHED, &t->state);
	if (test_and_set_bit(LKPI_TL_QUEUED, &t->state))
		return;
	t->next = lkpi_tl_head;
	lkpi_tl_head = t;
}

static void lkpi_tasklet_unlink(struct tasklet_struct *t)
{
	struct tasklet_struct **pp;

	for (pp = &lkpi_tl_head; *pp; pp = &(*pp)->next)
		if (*pp == t) {
			*pp = t->next;
			break;
		}
	clear_bit(LKPI_TL_QUEUED, &t->state);
}

void tasklet_kill(struct tasklet_struct *t)
{
	while (test_bit(TASKLET_STATE_RUN, &t->state))
		lkpi_yield();
	lkpi_tasklet_unlink(t);
	clear_bit(TASKLET_STATE_SCHED, &t->state);
}

static void lkpi_softirq_run(void)
{
	static int busy;
	int again;

	if (busy || lkpi_bh_off)
		return;
	busy = 1;
	do {
		struct tasklet_struct *t, *n;

		again = 0;
		while (lkpi_iw_head) {
			struct irq_work *w = lkpi_iw_head;

			lkpi_iw_head = w->qnext;
			if (!lkpi_iw_head)
				lkpi_iw_tail = NULL;
			w->node.u_flags = (w->node.u_flags & ~LKPI_IW_PENDING) | LKPI_IW_BUSY;
			w->func(w);
			w->node.u_flags &= ~LKPI_IW_BUSY;
		}
		for (t = lkpi_tl_head; t; t = n) {
			n = t->next;
			if (atomic_read(&t->count) || !test_bit(TASKLET_STATE_SCHED, &t->state))
				continue;   /* disabled: stays until it is enabled */
			if (test_and_set_bit(TASKLET_STATE_RUN, &t->state))
				continue;
			lkpi_tasklet_unlink(t);
			clear_bit(TASKLET_STATE_SCHED, &t->state);
			if (t->use_callback)
				t->callback(t);
			else
				t->func(t->data);
			clear_bit(TASKLET_STATE_RUN, &t->state);
			again = 1;
			break;              /* the list may have changed */
		}
	} while (again || lkpi_iw_head);
	busy = 0;
}

/* irq_work queued, or a tasklet that may run */
static int lkpi_softirq_pending(void)
{
	struct tasklet_struct *t;

	if (lkpi_iw_head)
		return 1;
	for (t = lkpi_tl_head; t; t = t->next)
		if (!atomic_read(&t->count) && test_bit(TASKLET_STATE_SCHED, &t->state))
			return 1;
	return 0;
}

void lkpi_bh_disable(void)
{
	lkpi_bh_off++;
}

void lkpi_bh_enable(void)
{
	if (lkpi_bh_off > 0 && !--lkpi_bh_off)
		lkpi_softirq_run();
}

/* ---- timers ----------------------------------------------------------------- */

static struct timer_list *lkpi_timers;

void timer_setup(struct timer_list *t, void (*fn)(struct timer_list *), unsigned int flags)
{
	(void)flags;
	t->function = fn;
	t->gw = NULL;
	t->tnext = NULL;
}

static void lkpi_timer_unlink(struct timer_list *t)
{
	struct timer_list **pp;

	for (pp = &lkpi_timers; *pp; pp = &(*pp)->tnext)
		if (*pp == t) {
			*pp = t->tnext;
			break;
		}
	t->tnext = NULL;
	t->gw = NULL;
}

int mod_timer(struct timer_list *t, unsigned long expires)
{
	int was = t->gw != NULL;

	if (was)
		lkpi_timer_unlink(t);
	t->expires = expires;
	t->gw = t;
	t->tnext = lkpi_timers;
	lkpi_timers = t;
	return was;
}

void add_timer(struct timer_list *t)
{
	mod_timer(t, t->expires);
}

int timer_delete(struct timer_list *t)
{
	int was = t->gw != NULL;

	if (was)
		lkpi_timer_unlink(t);
	return was;
}

int timer_delete_sync(struct timer_list *t)
{
	return timer_delete(t);
}

static void lkpi_timer_poll(void)
{
	static int busy;
	struct timer_list *t;
	unsigned long now;

	if (busy || !lkpi_timers)
		return;
	busy = 1;
	now = lkpi_jiffies();
again:
	for (t = lkpi_timers; t; t = t->tnext)
		if (time_after_eq(now, t->expires)) {
			lkpi_timer_unlink(t);
			if (t->function)
				t->function(t);
			goto again;         /* the list changed */
		}
	busy = 0;
}

/* ---- work queues ------------------------------------------------------------ */

#define LKPI_WORKERS 4                  /* for work that does not wait */
#define LKPI_WORKERS_MAX 48             /* when it does (64 KB of stack each) */

static struct workqueue_struct lkpi_wq_system = { "events", 0, 256, 0 };
static struct workqueue_struct lkpi_wq_ordered = { "events_ordered", 0, 1, 0 };
struct workqueue_struct *system_wq = &lkpi_wq_system, *system_unbound_wq = &lkpi_wq_system,
	*system_highpri_wq = &lkpi_wq_system, *system_long_wq = &lkpi_wq_system,
	*system_percpu_wq = &lkpi_wq_system, *system_dfl_wq = &lkpi_wq_system,
	*system_freezable_wq = &lkpi_wq_system;

static LIST_HEAD(lkpi_works);           /* queued work, oldest first */
static void lkpi_worker(void *arg);
static struct work_struct *lkpi_pick(void);

struct workqueue_struct *alloc_workqueue(const char *fmt, unsigned int flags, int max, ...)
{
	struct workqueue_struct *wq = kzalloc(sizeof(*wq), GFP_KERNEL);

	(void)flags;
	if (!wq)
		return NULL;
	wq->name = fmt;
	wq->max_active = max > 0 ? max : 256;
	return wq;
}

void destroy_workqueue(struct workqueue_struct *wq)
{
	if (!wq || wq == &lkpi_wq_system || wq == &lkpi_wq_ordered)
		return;
	flush_workqueue(wq);
	kfree(wq);
}

static void lkpi_wake_workers(void)
{
	while (lkpi_workers < LKPI_WORKERS && lkpi_workers < lkpi_queued + lkpi_running) {
		if (!lkpi_ctx_new(lkpi_worker, NULL, "kworker"))
			break;
		lkpi_workers++;
	}
}

/* every worker waits in the middle of its work and more is queued: one more.
 * What they wait for may be in the queue - when a 3D program ends, TTM frees
 * its buffers in works that wait for the GPU, and the work that hands the GPU
 * its last jobs comes after them */
static void lkpi_more_workers(void)
{
	static int busy;

	if (busy || !lkpi_queued || lkpi_running < lkpi_workers || lkpi_workers >= LKPI_WORKERS_MAX || !lkpi_pick())
		return;
	busy = 1;
	if (lkpi_ctx_new(lkpi_worker, NULL, "kworker"))
		lkpi_workers++;
	busy = 0;
}

static void lkpi_enqueue(struct workqueue_struct *wq, struct work_struct *w)
{
	w->wq = wq ? wq : system_wq;
	w->queued = 1;
	list_add_tail(&w->entry, &lkpi_works);
	lkpi_queued++;
	w->wq->queued++;
	lkpi_wake_workers();
}

static void lkpi_dequeue(struct work_struct *w)
{
	list_del(&w->entry);
	w->queued = 0;
	lkpi_queued--;
	w->wq->queued--;
}

bool queue_work(struct workqueue_struct *wq, struct work_struct *w)
{
	if (w->pending)
		return false;
	w->pending = 1;
	lkpi_enqueue(wq, w);
	return true;
}

static void lkpi_dwork_timer(struct timer_list *t)
{
	struct delayed_work *dw = container_of(t, struct delayed_work, timer);

	lkpi_enqueue(dw->work.wq, &dw->work);
}

static void lkpi_dwork_arm(struct workqueue_struct *wq, struct delayed_work *dw, unsigned long delay)
{
	dw->work.wq = wq ? wq : system_wq;
	if (!delay) {
		lkpi_enqueue(dw->work.wq, &dw->work);
		return;
	}
	dw->timer.function = lkpi_dwork_timer;
	mod_timer(&dw->timer, lkpi_jiffies() + delay);
}

bool queue_delayed_work(struct workqueue_struct *wq, struct delayed_work *dw, unsigned long delay)
{
	if (dw->work.pending)
		return false;
	dw->work.pending = 1;
	lkpi_dwork_arm(wq, dw, delay);
	return true;
}

/* takes back work not yet started: true if it was pending */
static bool lkpi_grab(struct work_struct *w)
{
	if (!w->pending)
		return false;
	if (w->queued)
		lkpi_dequeue(w);
	w->pending = 0;
	return true;
}

bool mod_delayed_work(struct workqueue_struct *wq, struct delayed_work *dw, unsigned long delay)
{
	bool was = false;

	if (dw->timer.gw) {
		timer_delete(&dw->timer);
		was = true;
	}
	was |= lkpi_grab(&dw->work);
	dw->work.pending = 1;
	lkpi_dwork_arm(wq, dw, delay);
	return was;
}

/* a work runs while a worker has it as its current work (the work itself
 * may be freed by its function, so nothing is counted in it) */
static int lkpi_work_running(struct work_struct *w)
{
	struct lkpi_ctx *c = &lkpi_main;

	do {
		if (c->work == w && c != lkpi_cur)
			return 1;
		c = c->next;
	} while (c != &lkpi_main);
	return 0;
}

static void lkpi_wait_idle(struct work_struct *w)
{
	unsigned int n = 0;

	while (lkpi_work_running(w)) {
		lkpi_yield();
		if (lkpi_work_running(w))
			lkpi_idle(&n);
	}
}

bool cancel_work(struct work_struct *w)
{
	return lkpi_grab(w);
}

bool cancel_work_sync(struct work_struct *w)
{
	bool was = lkpi_grab(w);

	lkpi_wait_idle(w);
	return was;
}

bool cancel_delayed_work(struct delayed_work *dw)
{
	if (dw->timer.gw) {
		timer_delete(&dw->timer);
		dw->work.pending = 0;
		return true;
	}
	return lkpi_grab(&dw->work);
}

bool cancel_delayed_work_sync(struct delayed_work *dw)
{
	bool was = cancel_delayed_work(dw);

	lkpi_wait_idle(&dw->work);
	return was;
}

bool flush_work(struct work_struct *w)
{
	bool busy = w->pending || lkpi_work_running(w);
	unsigned int n = 0;

	while (w->queued || lkpi_work_running(w)) {
		lkpi_yield();
		if (w->queued || lkpi_work_running(w))
			lkpi_idle(&n);
	}
	return busy;
}

bool flush_delayed_work(struct delayed_work *dw)
{
	if (dw->timer.gw) {                     /* not due yet: now */
		timer_delete(&dw->timer);
		lkpi_enqueue(dw->work.wq, &dw->work);
	}
	return flush_work(&dw->work);
}

void flush_workqueue(struct workqueue_struct *wq)
{
	int guard = 0;
	unsigned int n = 0;

	while (wq && (wq->queued || wq->running) && guard++ < 1000000) {
		if (current_work() && current_work()->wq == wq && wq->running == 1 && !wq->queued)
			break;                      /* the caller is the queue's last work */
		lkpi_yield();
		if (wq->queued || wq->running)
			lkpi_idle(&n);
	}
}

struct work_struct *current_work(void)
{
	return lkpi_cur->work;
}

/* the oldest queued work whose queue may start one more */
static struct work_struct *lkpi_pick(void)
{
	struct work_struct *w;

	list_for_each_entry(w, &lkpi_works, entry)
		if (w->wq->running < w->wq->max_active)
			return w;
	return NULL;
}

static void lkpi_worker(void *arg)
{
	struct lkpi_ctx *self = lkpi_cur;

	(void)arg;
	for (;;) {
		struct work_struct *w = lkpi_pick();
		struct workqueue_struct *wq;

		if (!w) {
			lkpi_yield();
			continue;
		}
		lkpi_dequeue(w);
		w->pending = 0;
		wq = w->wq;
		wq->running++;
		lkpi_running++;
		self->work = w;
		w->func(w);
		self->work = NULL;
		lkpi_running--;
		wq->running--;
		/* the work may have been freed by its function: no access to w */
	}
}

/* runs queued work (and timers due now) until nothing is left to start,
 * the running work has finished or makes no more progress */
void lkpi_sched_drain(void)
{
	/* work found to wait for something that does not come: the next calls
	 * do not wait for it again (every front-end call drains) */
	static int stuck;
	int idle = 0, guard = 0;

	if (lkpi_cur != &lkpi_main)
		return;
	while (guard++ < 200000) {
		int busy = lkpi_queued || lkpi_running || lkpi_softirq_pending();

		lkpi_yield();
		if (!busy && !(lkpi_queued || lkpi_running || lkpi_softirq_pending()))
			break;
		/* work waiting for something that never comes (a timeout far
		 * away): give it a while, then return to the caller */
		if (lkpi_running < stuck)
			stuck = lkpi_running;
		if (!lkpi_queued && lkpi_running && ++idle > (lkpi_running > stuck ? 20000 : 20)) {
			stuck = lkpi_running;
			break;
		}
	}
}

/* ---- kernel threads and kthread workers ---------------------------------------- */

struct lkpi_kthread {
	int (*fn)(void *);
	void *data;
	int ret;
};

static void lkpi_kthread_entry(void *arg)
{
	struct lkpi_kthread *k = arg;

	k->ret = k->fn(k->data);
}

struct task_struct *lkpi_kthread_create(int (*fn)(void *), void *data, const char *name)
{
	struct lkpi_kthread *k = kzalloc(sizeof(*k), GFP_KERNEL);
	struct lkpi_ctx *c;

	if (!k)
		return ERR_PTR(-ENOMEM);
	k->fn = fn;
	k->data = data;
	c = lkpi_ctx_new(lkpi_kthread_entry, k, name);
	if (!c) {
		kfree(k);
		return ERR_PTR(-ENOMEM);
	}
	c->own.gw = c;
	return &c->own;
}

int kthread_should_stop(void)
{
	return lkpi_cur->stop;
}

int kthread_stop(struct task_struct *t)
{
	struct lkpi_ctx *c = t ? t->gw : NULL;

	if (!c)
		return 0;
	struct lkpi_ctx *p;
	int ret;

	c->stop = 1;
	while (!c->done)
		lkpi_yield();
	ret = ((struct lkpi_kthread *)c->arg)->ret;
	for (p = &lkpi_main; p->next != c; p = p->next)
		;
	p->next = c->next;
	kfree(c->arg);
	gwos_free(c->stack);
	kfree(c);
	return ret;
}

static void lkpi_kthread_run(struct work_struct *w)
{
	struct kthread_work *k = container_of(w, struct kthread_work, w);

	k->func(k);
}

void kthread_init_work(struct kthread_work *w, kthread_work_func_t fn)
{
	INIT_WORK(&w->w, lkpi_kthread_run);
	w->func = fn;
	w->worker = NULL;
}

bool kthread_queue_work(struct kthread_worker *k, struct kthread_work *w)
{
	w->worker = k;
	return queue_work(k ? k->wq : system_wq, &w->w);
}

void kthread_flush_work(struct kthread_work *w)
{
	flush_work(&w->w);
}

bool kthread_cancel_work_sync(struct kthread_work *w)
{
	return cancel_work_sync(&w->w);
}

void kthread_flush_worker(struct kthread_worker *k)
{
	if (k)
		flush_workqueue(k->wq);
}

struct kthread_worker *kthread_run_worker(unsigned int flags, const char *fmt, ...)
{
	struct kthread_worker *k = kzalloc(sizeof(*k), GFP_KERNEL);

	if (!k)
		return ERR_PTR(-ENOMEM);
	k->flags = flags;
	k->task = current;
	k->wq = alloc_workqueue(fmt, 0, 1);  /* a kthread worker runs its work in order */
	if (!k->wq) {
		kfree(k);
		return ERR_PTR(-ENOMEM);
	}
	return k;
}

void kthread_destroy_worker(struct kthread_worker *k)
{
	if (!k)
		return;
	destroy_workqueue(k->wq);
	kfree(k);
}

/* ---- sleeping locks ----------------------------------------------------------------- */

void mutex_lock(struct mutex *m)
{
	unsigned int n = 0;

	while (__sync_lock_test_and_set(&m->lock.locked, 1)) {
		lkpi_yield();
		if (m->lock.locked)
			lkpi_idle(&n);
	}
	m->owner = current;
}

int mutex_trylock(struct mutex *m)
{
	if (__sync_lock_test_and_set(&m->lock.locked, 1))
		return 0;
	m->owner = current;
	return 1;
}

void mutex_unlock(struct mutex *m)
{
	m->owner = NULL;
	__sync_lock_release(&m->lock.locked);
}

/* wound/wait: a lock held by another acquire context is waited for, unless
 * the caller (holding locks already) is the younger: -EDEADLK, it backs off */
int lkpi_ww_mutex_lock(struct ww_mutex *l, struct ww_acquire_ctx *c)
{
	unsigned int n = 0;

	if (c && l->ctx == c)
		return -EALREADY;
	while (!mutex_trylock(&l->base)) {
		struct ww_acquire_ctx *o = l->ctx;

		if (c && o && o != c && c->acquired && (long)(c->stamp - o->stamp) > 0)
			return -EDEADLK;
		lkpi_yield();
		if (l->base.lock.locked)
			lkpi_idle(&n);
	}
	l->ctx = c;
	if (c)
		c->acquired++;
	return 0;
}

/* ---- sleeping -------------------------------------------------------------------- */

void lkpi_usleep(unsigned long us)
{
	lkpi_yield();
	udelay(us);
}

/* called once when a front-end's call waits for more than three seconds for
 * something without a time limit: a report for the log */
void (*lkpi_on_stuck)(void);

/* until a wake-up or the timeout: the jiffies left (at least 1 when woken
 * in time), 0 at the timeout */
long lkpi_schedule_timeout(long t)
{
	struct task_struct *me = lkpi_current();
	unsigned long start = lkpi_jiffies(), end = start + (t == MAX_SCHEDULE_TIMEOUT ? 0 : (unsigned long)t);
	unsigned int n = 0;

	for (;;) {
		if (me->woken) {
			long left = t == MAX_SCHEDULE_TIMEOUT ? t : (long)(end - lkpi_jiffies());

			return left > 0 ? left : 1;
		}
		if (t != MAX_SCHEDULE_TIMEOUT && !time_before(lkpi_jiffies(), end))
			return 0;
		if (lkpi_on_stuck && t == MAX_SCHEDULE_TIMEOUT && lkpi_cur == &lkpi_main &&
		    time_after(lkpi_jiffies(), start + 3 * HZ)) {
			void (*fn)(void) = lkpi_on_stuck;

			lkpi_on_stuck = NULL;
			fn();
		}
		lkpi_yield();
		if (me->woken)
			continue;
		if (lkpi_idle(&n)) {
			/* another thread was here, as the same task: a wake-up may have been
			 * for either. Back to the caller, who looks again */
			long left = t == MAX_SCHEDULE_TIMEOUT ? t : (long)(end - lkpi_jiffies());

			return left > 0 ? left : t == MAX_SCHEDULE_TIMEOUT ? t : 0;
		}
		if (!lkpi_queued && !lkpi_running)
			gwos_msleep(1);         /* nothing else to run: give the processor away */
	}
}

void msleep(unsigned int ms)
{
	unsigned long end = lkpi_jiffies() + msecs_to_jiffies(ms) + 1;
	unsigned int n = 0;

	while (time_before(lkpi_jiffies(), end)) {
		lkpi_yield();
		if (!lkpi_idle(&n) && !lkpi_queued && !lkpi_running)
			gwos_msleep(1);         /* nothing else to run: give the processor away */
	}
}
