/*
 * GPUWIN LKPI overlay for linux/semaphore.h: counting semaphores on LKPI's
 * cooperative tasks (a waiter yields until the count is above zero).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef GPUWIN_LINUX_SEMAPHORE_H
#define GPUWIN_LINUX_SEMAPHORE_H

struct semaphore {
	volatile int count;
};

#define __SEMAPHORE_INITIALIZER(name, n) { .count = (n) }
#define DEFINE_SEMAPHORE(name, n) struct semaphore name = __SEMAPHORE_INITIALIZER(name, n)

static inline void sema_init(struct semaphore *sem, int val)
{
	sem->count = val;
}

static inline void down(struct semaphore *sem)
{
	while (sem->count <= 0)
		lkpi_yield();
	sem->count--;
}

static inline int down_interruptible(struct semaphore *sem)
{
	down(sem);
	return 0;
}

static inline int down_killable(struct semaphore *sem)
{
	down(sem);
	return 0;
}

static inline int down_trylock(struct semaphore *sem)
{
	if (sem->count <= 0)
		return 1;
	sem->count--;
	return 0;
}

static inline int down_timeout(struct semaphore *sem, long jiffies)
{
	(void)jiffies;
	down(sem);
	return 0;
}

static inline void up(struct semaphore *sem)
{
	sem->count++;
}

#endif
