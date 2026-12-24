/*
 * GPUWIN LKPI overlay for linux/kfifo.h: fixed-size FIFOs of one element
 * type (DECLARE_KFIFO, INIT_KFIFO, put/get/peek, length and state), as
 * amdgpu keeps its page fault FIFO. Sizes are powers of two.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LINUX_KFIFO_H
#define GPUWIN_LINUX_KFIFO_H

#define DECLARE_KFIFO(fifo, type, size) \
	struct { unsigned int in, out; type buf[size]; } fifo
#define DEFINE_KFIFO(fifo, type, size) DECLARE_KFIFO(fifo, type, size) = { 0, 0 }
#define INIT_KFIFO(fifo) do { (fifo).in = (fifo).out = 0; } while (0)
#define kfifo_size(fifo) ((unsigned int)ARRAY_SIZE((fifo)->buf))
#define kfifo_len(fifo) ((fifo)->in - (fifo)->out)
#define kfifo_is_empty(fifo) ((fifo)->in == (fifo)->out)
#define kfifo_is_full(fifo) (kfifo_len(fifo) >= kfifo_size(fifo))
#define kfifo_reset(fifo) do { (fifo)->in = (fifo)->out = 0; } while (0)
#define kfifo_put(fifo, val) ({ int __ok = !kfifo_is_full(fifo); \
	if (__ok) (fifo)->buf[(fifo)->in++ & (kfifo_size(fifo) - 1)] = (val); __ok; })
#define kfifo_get(fifo, p) ({ int __ok = !kfifo_is_empty(fifo); \
	if (__ok) *(p) = (fifo)->buf[(fifo)->out++ & (kfifo_size(fifo) - 1)]; __ok; })
#define kfifo_peek(fifo, p) ({ int __ok = !kfifo_is_empty(fifo); \
	if (__ok) *(p) = (fifo)->buf[(fifo)->out & (kfifo_size(fifo) - 1)]; __ok; })
#define kfifo_skip(fifo) do { (fifo)->out++; } while (0)

/* struct kfifo: a byte FIFO (power-of-two size) */
struct kfifo {
	unsigned int in, out, mask;
	unsigned char *data;
};

static inline int kfifo_alloc(struct kfifo *f, unsigned int size, gfp_t gfp)
{
	unsigned int n = size < 2 ? 2 : (unsigned int)roundup_pow_of_two(size);

	f->in = f->out = 0;
	f->data = kmalloc(n, gfp);
	f->mask = f->data ? n - 1 : 0;
	return f->data ? 0 : -ENOMEM;
}

static inline void kfifo_free(struct kfifo *f)
{
	kfree(f->data);
	f->data = NULL;
	f->in = f->out = f->mask = 0;
}

static inline unsigned int kfifo_in(struct kfifo *f, const void *buf, unsigned int n)
{
	unsigned int room = f->mask + 1 - (f->in - f->out), i;

	if (n > room)
		n = room;
	for (i = 0; i < n; i++)
		f->data[(f->in + i) & f->mask] = ((const unsigned char *)buf)[i];
	f->in += n;
	return n;
}

static inline unsigned int kfifo_out_peek(struct kfifo *f, void *buf, unsigned int n)
{
	unsigned int i;

	if (n > f->in - f->out)
		n = f->in - f->out;
	for (i = 0; i < n; i++)
		((unsigned char *)buf)[i] = f->data[(f->out + i) & f->mask];
	return n;
}

static inline unsigned int kfifo_out(struct kfifo *f, void *buf, unsigned int n)
{
	n = kfifo_out_peek(f, buf, n);
	f->out += n;
	return n;
}

#define kfifo_in_spinlocked(f, b, n, l) ({ unsigned long __fl; unsigned int __r; \
	spin_lock_irqsave(l, __fl); __r = kfifo_in(f, b, n); spin_unlock_irqrestore(l, __fl); __r; })
#define kfifo_out_spinlocked(f, b, n, l) ({ unsigned long __fl; unsigned int __r; \
	spin_lock_irqsave(l, __fl); __r = kfifo_out(f, b, n); spin_unlock_irqrestore(l, __fl); __r; })

#endif
