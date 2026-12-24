/*
 * GPUWIN GWLIBDRM - the pthread mutexes libdrm uses, on Win32 calls every
 * NT version has (winpthreads imports GetTickCount64 and other Vista
 * functions, so its programs do not start on NT 3.1 to XP).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GPUWIN_PTHREAD_H
#define GPUWIN_PTHREAD_H

#ifdef __cplusplus
extern "C" {
#endif

/* a spin lock guards the lazy set-up, so PTHREAD_MUTEX_INITIALIZER works */
typedef struct {
	volatile long init;             /* 0 none, 1 setting up, 2 ready */
	void *cs;                       /* CRITICAL_SECTION */
} pthread_mutex_t;
typedef int pthread_mutexattr_t;
#define PTHREAD_MUTEX_INITIALIZER { 0, 0 }

int gw_pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a);
int gw_pthread_mutex_destroy(pthread_mutex_t *m);
int gw_pthread_mutex_lock(pthread_mutex_t *m);
int gw_pthread_mutex_unlock(pthread_mutex_t *m);
#define pthread_mutex_init gw_pthread_mutex_init
#define pthread_mutex_destroy gw_pthread_mutex_destroy
#define pthread_mutex_lock gw_pthread_mutex_lock
#define pthread_mutex_unlock gw_pthread_mutex_unlock

/* threads (CreateThread) */
typedef void *pthread_t;
typedef int pthread_attr_t;
int gw_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int gw_pthread_join(pthread_t t, void **ret);
#define pthread_create gw_pthread_create
#define pthread_join gw_pthread_join

#ifdef __cplusplus
}
#endif

#endif /* GPUWIN_PTHREAD_H */
