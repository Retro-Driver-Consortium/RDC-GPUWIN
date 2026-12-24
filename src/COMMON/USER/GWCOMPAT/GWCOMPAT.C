/*
 * GPUWIN GWCOMPAT - Windows APIs newer than the systems GPUWIN runs on,
 * for the user-mode drivers (Mesa) GPUWIN builds: linked into each DLL,
 * it defines the import pointers (__imp_) the compiler calls through, so
 * the DLL imports none of these. Where the running system has the API
 * (Vista and later), the real one is used; otherwise GPUWIN's:
 *
 *   InitOnceExecuteOnce            interlocked state machine
 *   condition variables            queues of waiting threads, an event each
 *   WaitOnAddress / WakeByAddress* the same queues
 *   slim reader/writer locks       the lock word as state, the same queues
 *   NT 4.0 to XP kernel32 calls    for NT 3.x and NT 4.0 (SwitchToThread,
 *                                  TryEnterCriticalSection, GlobalMemoryStatusEx,
 *                                  GetModuleHandleExW and others)
 *   what LLVM and winpthreads want processor groups, jobs, PSAPI, known folders,
 *                                  the C runtime's aligned memory (last part)
 *   _beginthreadex                 always a place for the thread's identifier
 *                                  (64-bit; the 32-bit DLLs have GWCRT.C's)
 *   critical sections              GPUWIN's own on Windows 95, which has no
 *                                  TryEnterCriticalSection
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ---- the real API, when the system has it ---- */

static FARPROC gwc_proc(const char *dll, const char *name)
{
	HMODULE m = GetModuleHandleA(dll);

	FARPROC p;

	if (!m)
		m = LoadLibraryA(dll);
	p = m ? GetProcAddress(m, name) : NULL;
	/* 95, 98 and ME export many functions of NT that only answer "not implemented", all alike
	 * (xor eax, eax; mov cl, n; jmp): as good as not there */
	if (p && (GetVersion() & 0x80000000)) {
		const BYTE *b = (const BYTE *)p;

		if (b[0] == 0x33 && b[1] == 0xc0 && b[2] == 0xb1 && b[4] == 0xe9)
			return NULL;
	}
	return p;
}

/* resolved once; (void *)1 marks "not there" */
#define GWC_REAL(var, dll, name)                                                \
	do {                                                                    \
		if (!var) {                                                     \
			FARPROC p = gwc_proc(dll, name);                        \
			InterlockedExchangePointer((PVOID *)&var, p ? (PVOID)p : (PVOID)1); \
		}                                                               \
	} while (0)
#define GWC_HAVE(var) ((var) && (PVOID)(var) != (PVOID)1)

/* ---- critical sections ----
 * Windows 95 has no TryEnterCriticalSection, that of 98 and ME only answers
 * "not implemented", and their CRITICAL_SECTION points to one of KERNEL32's:
 * there the five functions are these. The fields
 * are used as their names say, LockCount: 0 free, 1 held, 2 held and waited
 * for; LockSemaphore is an event that wakes one waiter. */

typedef VOID(WINAPI *cs_fn)(LPCRITICAL_SECTION);
typedef BOOL(WINAPI *cstry_fn)(LPCRITICAL_SECTION);
static cs_fn gwc_cs_init, gwc_cs_enter, gwc_cs_leave, gwc_cs_delete;
static cstry_fn gwc_cs_try;

static int gwc_own_cs(void)
{
	return (GetVersion() & 0x80000000) != 0;
}

static BOOL gwc_cs_take(LPCRITICAL_SECTION cs)
{
	HANDLE me = (HANDLE)(ULONG_PTR)GetCurrentThreadId();

	if (cs->OwningThread == me) {
		cs->RecursionCount++;
		return TRUE;
	}
	if (InterlockedCompareExchange(&cs->LockCount, 1, 0) != 0)
		return FALSE;
	cs->OwningThread = me;
	cs->RecursionCount = 1;
	return TRUE;
}

static VOID WINAPI gw_InitializeCriticalSection(LPCRITICAL_SECTION cs)
{
	if (!gwc_own_cs()) {
		GWC_REAL(gwc_cs_init, "kernel32.dll", "InitializeCriticalSection");
		gwc_cs_init(cs);
		return;
	}
	cs->DebugInfo = NULL;
	cs->LockCount = 0;
	cs->RecursionCount = 0;
	cs->OwningThread = NULL;
	cs->SpinCount = 0;
	cs->LockSemaphore = CreateEventA(NULL, FALSE, FALSE, NULL);
}

static VOID WINAPI gw_EnterCriticalSection(LPCRITICAL_SECTION cs)
{
	if (!gwc_own_cs()) {
		GWC_REAL(gwc_cs_enter, "kernel32.dll", "EnterCriticalSection");
		gwc_cs_enter(cs);
		return;
	}
	if (gwc_cs_take(cs))
		return;
	while (InterlockedExchange(&cs->LockCount, 2) != 0)
		WaitForSingleObject(cs->LockSemaphore, INFINITE);
	cs->OwningThread = (HANDLE)(ULONG_PTR)GetCurrentThreadId();
	cs->RecursionCount = 1;
}

static VOID WINAPI gw_LeaveCriticalSection(LPCRITICAL_SECTION cs)
{
	if (!gwc_own_cs()) {
		GWC_REAL(gwc_cs_leave, "kernel32.dll", "LeaveCriticalSection");
		gwc_cs_leave(cs);
		return;
	}
	if (--cs->RecursionCount > 0)
		return;
	cs->OwningThread = NULL;
	if (InterlockedExchange(&cs->LockCount, 0) == 2)
		SetEvent(cs->LockSemaphore);
}

static VOID WINAPI gw_DeleteCriticalSection(LPCRITICAL_SECTION cs)
{
	if (!gwc_own_cs()) {
		GWC_REAL(gwc_cs_delete, "kernel32.dll", "DeleteCriticalSection");
		gwc_cs_delete(cs);
		return;
	}
	if (cs->LockSemaphore)
		CloseHandle(cs->LockSemaphore);
	cs->LockSemaphore = NULL;
}

/* NT 3.x: a free section (LockCount -1) is taken as EnterCriticalSection
 * would; one this thread holds is entered again */
static BOOL WINAPI gw_TryEnterCriticalSection(LPCRITICAL_SECTION cs)
{
	if (gwc_own_cs())
		return gwc_cs_take(cs);
	GWC_REAL(gwc_cs_try, "kernel32.dll", "TryEnterCriticalSection");
	if (GWC_HAVE(gwc_cs_try))
		return gwc_cs_try(cs);
	if (InterlockedCompareExchange(&cs->LockCount, 0, -1) == -1) {
		cs->OwningThread = (HANDLE)(ULONG_PTR)GetCurrentThreadId();
		cs->RecursionCount = 1;
		return TRUE;
	}
	if (cs->OwningThread == (HANDLE)(ULONG_PTR)GetCurrentThreadId()) {
		gw_EnterCriticalSection(cs);
		return TRUE;
	}
	return FALSE;
}

/* ---- where a DLL starts ----
 * At the end of a process Windows first ends the other threads wherever they
 * are, also between taking a lock and giving it back, and then calls every
 * DLL once more. Giving memory back then could wait for such a lock for ever
 * (OpenCL's process on Windows 95 and 98 did not go away). The system takes
 * everything back itself, so nothing is done then. */

BOOL WINAPI DllMainCRTStartup(HINSTANCE h, DWORD why, LPVOID p) __attribute__((weak));
BOOL WINAPI gw_dll_entry(HINSTANCE h, DWORD why, LPVOID p);
BOOL WINAPI gw_dll_entry(HINSTANCE h, DWORD why, LPVOID p)
{
	if (why == DLL_PROCESS_DETACH && p)
		return TRUE;
	return DllMainCRTStartup(h, why, p);
}

/* ---- InitOnceExecuteOnce ---- */

typedef BOOL(WINAPI *initonce_fn)(PINIT_ONCE, PINIT_ONCE_FN, PVOID, LPVOID *);
static initonce_fn gwc_initonce;

static BOOL WINAPI gw_InitOnceExecuteOnce(PINIT_ONCE once, PINIT_ONCE_FN fn, PVOID param, LPVOID *ctx)
{
	volatile PVOID *state = (volatile PVOID *)&once->Ptr;   /* 0 new, 1 running, 2 done */

	GWC_REAL(gwc_initonce, "kernel32.dll", "InitOnceExecuteOnce");
	if (GWC_HAVE(gwc_initonce))
		return gwc_initonce(once, fn, param, ctx);
	for (;;) {
		PVOID s = InterlockedCompareExchangePointer((PVOID *)state, (PVOID)1, (PVOID)0);

		if (s == (PVOID)2)
			return TRUE;
		if (s == (PVOID)0) {
			if (fn(once, param, ctx)) {
				InterlockedExchangePointer((PVOID *)state, (PVOID)2);
				return TRUE;
			}
			InterlockedExchangePointer((PVOID *)state, (PVOID)0);
			return FALSE;
		}
		Sleep(0);
	}
}

/* ---- threads that wait ---- */

static int gwc_same(volatile const void *a, const void *b, SIZE_T n)
{
	switch (n) {
	case 1: return *(volatile const BYTE *)a == *(const BYTE *)b;
	case 2: return *(volatile const WORD *)a == *(const WORD *)b;
	case 4: return *(volatile const DWORD *)a == *(const DWORD *)b;
	default: return *(volatile const ULONGLONG *)a == *(const ULONGLONG *)b;
	}
}

/* Threads that wait for an address stand in one of 64 queues, each with an
 * event of its own, and are woken by it at once.  (A sleep of a millisecond
 * takes 10 to 55 on these systems.)  They still look by themselves 20 times a
 * second: another library of the program has other queues than this one. */
struct gwc_wait {
	struct gwc_wait *next;
	const volatile void *addr;
	HANDLE ev;
	int queued;
};

struct gwc_queue {
	volatile LONG lock, n;                  /* n: how many wait or are about to */
	struct gwc_wait *first, *last;
};

static struct gwc_queue gwc_queues[64];
static HANDLE volatile gwc_evs[64];             /* events at rest */

static struct gwc_queue *gwc_queue_of(const volatile void *a)
{
	ULONG_PTR v = (ULONG_PTR)a;

	return &gwc_queues[((v >> 2) ^ (v >> 9) ^ (v >> 17)) & 63];
}

static void gwc_qlock(struct gwc_queue *q)
{
	unsigned int spin = 0;

	while (InterlockedExchange(&q->lock, 1))
		Sleep(++spin < 64 ? 0 : 1);
}

#define gwc_qunlock(q) InterlockedExchange(&(q)->lock, 0)

static HANDLE gwc_event(int *i)
{
	HANDLE ev;

	*i = (int)((GetCurrentThreadId() >> 2) & 63);
	ev = InterlockedExchangePointer((PVOID *)&gwc_evs[*i], NULL);
	return ev ? ev : CreateEventA(NULL, FALSE, FALSE, NULL);
}

static void gwc_event_rests(int i, HANDLE ev)
{
	if (ev)
		ev = InterlockedExchangePointer((PVOID *)&gwc_evs[i], ev);
	if (ev)
		CloseHandle(ev);
}

/* at the end of the queue; q is locked and q->n counted up already */
static void gwc_stand(struct gwc_queue *q, struct gwc_wait *w, const volatile void *addr)
{
	w->next = NULL;
	w->addr = addr;
	w->queued = 1;
	if (q->last)
		q->last->next = w;
	else
		q->first = w;
	q->last = w;
}

/* 1 woken, 0 the time is over; not in the queue any more either way */
static int gwc_waits(struct gwc_queue *q, struct gwc_wait *w, DWORD ms)
{
	struct gwc_wait **p, *l;
	int left = 0;

	if (WaitForSingleObject(w->ev, ms) == WAIT_OBJECT_0)
		return 1;
	gwc_qlock(q);
	if (w->queued) {
		for (p = &q->first, l = NULL; *p != w; p = &(*p)->next)
			l = *p;
		*p = w->next;
		if (q->last == w)
			q->last = l;
		InterlockedDecrement(&q->n);
		left = 1;
	}
	gwc_qunlock(q);
	if (!left)
		WaitForSingleObject(w->ev, INFINITE);   /* its wake is on the way */
	return !left;
}

/* 1 woken or the value is another one by now, 0 the time is over */
static int gwc_park(volatile void *addr, const void *cmp, SIZE_T size, DWORD ms)
{
	struct gwc_queue *q = gwc_queue_of(addr);
	struct gwc_wait w;
	int i, woken = 1;

	w.ev = gwc_event(&i);
	if (!w.ev) {
		Sleep(1);
		return 1;
	}
	gwc_qlock(q);
	InterlockedIncrement(&q->n);            /* before the look at the value: who changes it looks at n after */
	if (gwc_same(addr, cmp, size)) {
		gwc_stand(q, &w, addr);
		gwc_qunlock(q);
		woken = gwc_waits(q, &w, ms);
	} else {
		InterlockedDecrement(&q->n);
		gwc_qunlock(q);
	}
	gwc_event_rests(i, w.ev);
	return woken;
}

/* The events are set after the queue is free again: a woken thread runs at once,
 * and one that needs this queue would find it taken by the waking one, which
 * does not run then - 15 ms each time on XP with one processor. A thread that
 * was taken out of the queue stays until its event is set. */
static void gwc_unpark(const volatile void *addr, int all)
{
	struct gwc_queue *q = gwc_queue_of(addr);
	struct gwc_wait **p, *w, *l, *out = NULL, **end = &out;

	if (!InterlockedCompareExchange(&q->n, 0, 0))
		return;
	gwc_qlock(q);
	for (p = &q->first, l = NULL; (w = *p) != NULL;) {
		if (w->addr != addr) {
			l = w;
			p = &w->next;
			continue;
		}
		*p = w->next;
		if (q->last == w)
			q->last = l;
		w->queued = 0;
		InterlockedDecrement(&q->n);
		w->next = NULL;
		*end = w;
		end = &w->next;
		if (!all)
			break;
	}
	gwc_qunlock(q);
	while ((w = out) != NULL) {
		out = w->next;
		SetEvent(w->ev);                /* from here on w may be gone */
	}
}

/* ---- condition variables ---- */

/* A wake goes to the thread that has waited longest.  (With one semaphore for
 * all, as it was before, a thread that had just woken another and then waited
 * itself could take that wake: Direct3D 12 programs stopped at their end.) */

typedef VOID(WINAPI *cvinit_fn)(PCONDITION_VARIABLE);
typedef BOOL(WINAPI *cvsleep_fn)(PCONDITION_VARIABLE, PCRITICAL_SECTION, DWORD);
typedef VOID(WINAPI *cvwake_fn)(PCONDITION_VARIABLE);
static cvinit_fn gwc_cvinit;
static cvsleep_fn gwc_cvsleep;
static cvwake_fn gwc_cvwake, gwc_cvwakeall;

static int gwc_cv_real(void)
{
	GWC_REAL(gwc_cvinit, "kernel32.dll", "InitializeConditionVariable");
	GWC_REAL(gwc_cvsleep, "kernel32.dll", "SleepConditionVariableCS");
	GWC_REAL(gwc_cvwake, "kernel32.dll", "WakeConditionVariable");
	GWC_REAL(gwc_cvwakeall, "kernel32.dll", "WakeAllConditionVariable");
	return GWC_HAVE(gwc_cvinit) && GWC_HAVE(gwc_cvsleep) && GWC_HAVE(gwc_cvwake) && GWC_HAVE(gwc_cvwakeall);
}

static int gwc_cv_wait(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, PSRWLOCK l, int shared, DWORD ms);

static VOID WINAPI gw_InitializeConditionVariable(PCONDITION_VARIABLE c)
{
	if (gwc_cv_real()) {
		gwc_cvinit(c);
		return;
	}
	c->Ptr = NULL;
}

static BOOL WINAPI gw_SleepConditionVariableCS(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, DWORD ms)
{
	if (gwc_cv_real())
		return gwc_cvsleep(c, cs, ms);
	return gwc_cv_wait(c, cs, NULL, 0, ms);
}

static VOID WINAPI gw_WakeConditionVariable(PCONDITION_VARIABLE c)
{
	if (gwc_cv_real())
		gwc_cvwake(c);
	else
		gwc_unpark(c, 0);
}

static VOID WINAPI gw_WakeAllConditionVariable(PCONDITION_VARIABLE c)
{
	if (gwc_cv_real())
		gwc_cvwakeall(c);
	else
		gwc_unpark(c, 1);
}

/* ---- WaitOnAddress ---- */

typedef BOOL(WINAPI *woa_fn)(volatile VOID *, PVOID, SIZE_T, DWORD);
typedef VOID(WINAPI *wba_fn)(PVOID);
static woa_fn gwc_woa;
static wba_fn gwc_wbas, gwc_wbaa;
static const char gwc_synch[] = "api-ms-win-core-synch-l1-2-0.dll";

static int gwc_woa_real(void)
{
	GWC_REAL(gwc_woa, gwc_synch, "WaitOnAddress");
	GWC_REAL(gwc_wbas, gwc_synch, "WakeByAddressSingle");
	GWC_REAL(gwc_wbaa, gwc_synch, "WakeByAddressAll");
	return GWC_HAVE(gwc_woa) && GWC_HAVE(gwc_wbas) && GWC_HAVE(gwc_wbaa);
}

static BOOL WINAPI gw_WaitOnAddress(volatile VOID *addr, PVOID cmp, SIZE_T size, DWORD ms)
{
	DWORD start, gone;

	if (gwc_woa_real())
		return gwc_woa(addr, cmp, size, ms);
	start = GetTickCount();
	while (gwc_same(addr, cmp, size)) {
		gone = GetTickCount() - start;
		if (ms != INFINITE && gone >= ms) {
			SetLastError(ERROR_TIMEOUT);
			return FALSE;
		}
		if (gwc_park(addr, cmp, size, ms != INFINITE && ms - gone < 50 ? ms - gone : 50))
			return TRUE;            /* like the real one: perhaps for nothing, the caller looks again */
	}
	return TRUE;
}

static VOID WINAPI gw_WakeByAddressSingle(PVOID addr)
{
	if (gwc_woa_real())
		gwc_wbas(addr);
	else
		gwc_unpark(addr, 0);
}

static VOID WINAPI gw_WakeByAddressAll(PVOID addr)
{
	if (gwc_woa_real())
		gwc_wbaa(addr);
	else
		gwc_unpark(addr, 1);
}

/* ---- the import pointers ---- */

#ifdef _WIN64
#define GWC_IMP(name, n) void *__imp_##name = (void *)gw_##name;
#else
#define GWC_IMP(name, n) void *gwc_imp_##name __asm__("__imp__" #name "@" #n) = (void *)gw_##name;
#endif

GWC_IMP(InitOnceExecuteOnce, 16)
GWC_IMP(InitializeConditionVariable, 4)
GWC_IMP(SleepConditionVariableCS, 12)
GWC_IMP(WakeConditionVariable, 4)
GWC_IMP(WakeAllConditionVariable, 4)
GWC_IMP(WaitOnAddress, 16)
GWC_IMP(WakeByAddressSingle, 4)
GWC_IMP(WakeByAddressAll, 4)

/* ---- the direct names too: code that calls without dllimport links to
 * these instead of the import library's thunks ---- */

#ifdef _WIN64
#define GWC_NAME(name, n) #name
#define GWC_CNAME(name) #name
#else
#define GWC_NAME(name, n) "_" #name "@" #n
#define GWC_CNAME(name) "_" #name
#endif

BOOL WINAPI gwc_d_InitOnceExecuteOnce(PINIT_ONCE o, PINIT_ONCE_FN f, PVOID p, LPVOID *c)
	__asm__(GWC_NAME(InitOnceExecuteOnce, 16));
BOOL WINAPI gwc_d_InitOnceExecuteOnce(PINIT_ONCE o, PINIT_ONCE_FN f, PVOID p, LPVOID *c)
{
	return gw_InitOnceExecuteOnce(o, f, p, c);
}

VOID WINAPI gwc_d_InitializeConditionVariable(PCONDITION_VARIABLE c) __asm__(GWC_NAME(InitializeConditionVariable, 4));
VOID WINAPI gwc_d_InitializeConditionVariable(PCONDITION_VARIABLE c)
{
	gw_InitializeConditionVariable(c);
}

BOOL WINAPI gwc_d_SleepConditionVariableCS(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, DWORD ms)
	__asm__(GWC_NAME(SleepConditionVariableCS, 12));
BOOL WINAPI gwc_d_SleepConditionVariableCS(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, DWORD ms)
{
	return gw_SleepConditionVariableCS(c, cs, ms);
}

VOID WINAPI gwc_d_WakeConditionVariable(PCONDITION_VARIABLE c) __asm__(GWC_NAME(WakeConditionVariable, 4));
VOID WINAPI gwc_d_WakeConditionVariable(PCONDITION_VARIABLE c)
{
	gw_WakeConditionVariable(c);
}

VOID WINAPI gwc_d_WakeAllConditionVariable(PCONDITION_VARIABLE c) __asm__(GWC_NAME(WakeAllConditionVariable, 4));
VOID WINAPI gwc_d_WakeAllConditionVariable(PCONDITION_VARIABLE c)
{
	gw_WakeAllConditionVariable(c);
}

BOOL WINAPI gwc_d_WaitOnAddress(volatile VOID *a, PVOID c, SIZE_T s, DWORD ms) __asm__(GWC_NAME(WaitOnAddress, 16));
BOOL WINAPI gwc_d_WaitOnAddress(volatile VOID *a, PVOID c, SIZE_T s, DWORD ms)
{
	return gw_WaitOnAddress(a, c, s, ms);
}

VOID WINAPI gwc_d_WakeByAddressSingle(PVOID a) __asm__(GWC_NAME(WakeByAddressSingle, 4));
VOID WINAPI gwc_d_WakeByAddressSingle(PVOID a)
{
	gw_WakeByAddressSingle(a);
}

VOID WINAPI gwc_d_WakeByAddressAll(PVOID a) __asm__(GWC_NAME(WakeByAddressAll, 4));
VOID WINAPI gwc_d_WakeByAddressAll(PVOID a)
{
	gw_WakeByAddressAll(a);
}

/* ---- msvcrt.dll functions of Vista's C runtime (XP's lacks them) ---- */

static void gwc_swap(char *a, char *b, size_t w)
{
	while (w--) {
		char t = *a;

		*a++ = *b;
		*b++ = t;
	}
}

/* heapsort: no recursion, no allocation */
static void gwc_qsort_s(void *base, size_t n, size_t w, int (*cmp)(void *, const void *, const void *), void *ctx)
{
	char *b = base;
	size_t i, root, child, end;

	if (n < 2)
		return;
	for (i = n / 2; i-- > 0;) {
		for (root = i; (child = 2 * root + 1) < n; root = child) {
			if (child + 1 < n && cmp(ctx, b + child * w, b + (child + 1) * w) < 0)
				child++;
			if (cmp(ctx, b + root * w, b + child * w) >= 0)
				break;
			gwc_swap(b + root * w, b + child * w, w);
		}
	}
	for (end = n - 1; end > 0; end--) {
		gwc_swap(b, b + end * w, w);
		for (root = 0; (child = 2 * root + 1) < end; root = child) {
			if (child + 1 < end && cmp(ctx, b + child * w, b + (child + 1) * w) < 0)
				child++;
			if (cmp(ctx, b + root * w, b + child * w) >= 0)
				break;
			gwc_swap(b + root * w, b + child * w, w);
		}
	}
}

static char *gwc_strtok_s(char *s, const char *delim, char **ctx)
{
	char *start;
	const char *d;

	if (!s)
		s = *ctx;
	if (!s)
		return NULL;
	for (; *s; s++) {               /* leading delimiters */
		for (d = delim; *d && *d != *s; d++)
			;
		if (!*d)
			break;
	}
	if (!*s) {
		*ctx = s;
		return NULL;
	}
	start = s;
	for (; *s; s++) {
		for (d = delim; *d && *d != *s; d++)
			;
		if (*d) {
			*s++ = 0;
			break;
		}
	}
	*ctx = s;
	return start;
}

void gwc_d_qsort_s(void *base, size_t n, size_t w, int (*cmp)(void *, const void *, const void *), void *ctx)
	__asm__(GWC_CNAME(qsort_s));
void gwc_d_qsort_s(void *base, size_t n, size_t w, int (*cmp)(void *, const void *, const void *), void *ctx)
{
	gwc_qsort_s(base, n, w, cmp, ctx);
}

char *gwc_d_strtok_s(char *s, const char *delim, char **ctx) __asm__(GWC_CNAME(strtok_s));
char *gwc_d_strtok_s(char *s, const char *delim, char **ctx)
{
	return gwc_strtok_s(s, delim, ctx);
}

#ifdef _WIN64
void *__imp_qsort_s = (void *)gwc_qsort_s;
void *__imp_strtok_s = (void *)gwc_strtok_s;
#else
void *gwc_imp_qsort_s __asm__("__imp__qsort_s") = (void *)gwc_qsort_s;
void *gwc_imp_strtok_s __asm__("__imp__strtok_s") = (void *)gwc_strtok_s;
#endif

/* ---- kernel32 functions of Vista and Server 2003 ---- */

typedef DWORD(WINAPI *gcpn_fn)(void);
typedef DWORD(WINAPI *gti_fn)(HANDLE);
static gcpn_fn gwc_gcpn;
static gti_fn gwc_gti;

static DWORD WINAPI gw_GetCurrentProcessorNumber(void)
{
	GWC_REAL(gwc_gcpn, "kernel32.dll", "GetCurrentProcessorNumber");
	return GWC_HAVE(gwc_gcpn) ? gwc_gcpn() : 0;
}

static DWORD WINAPI gw_GetThreadId(HANDLE t)
{
	GWC_REAL(gwc_gti, "kernel32.dll", "GetThreadId");
	if (GWC_HAVE(gwc_gti))
		return gwc_gti(t);
	return t == GetCurrentThread() ? GetCurrentThreadId() : 0;
}

GWC_IMP(GetCurrentProcessorNumber, 0)
GWC_IMP(GetThreadId, 4)

DWORD WINAPI gwc_d_GetCurrentProcessorNumber(void) __asm__(GWC_NAME(GetCurrentProcessorNumber, 0));
DWORD WINAPI gwc_d_GetCurrentProcessorNumber(void)
{
	return gw_GetCurrentProcessorNumber();
}

DWORD WINAPI gwc_d_GetThreadId(HANDLE t) __asm__(GWC_NAME(GetThreadId, 4));
DWORD WINAPI gwc_d_GetThreadId(HANDLE t)
{
	return gw_GetThreadId(t);
}

/* ---- slim reader/writer locks (Vista) ----
 * SRWLOCK_INIT is a zero pointer; without the real ones the pointer itself
 * is the state: 0 free, -1 held exclusively, n > 0 held by n readers. A
 * waiter stands in the queue of the lock's address. The real functions
 * are used only when all of them are there, so a lock never sees both. */

typedef VOID(WINAPI *srw_fn)(PSRWLOCK);
typedef BOOLEAN(WINAPI *srwtry_fn)(PSRWLOCK);
typedef BOOL(WINAPI *cvsrw_fn)(PCONDITION_VARIABLE, PSRWLOCK, DWORD, ULONG);
static srw_fn gwc_srw_init, gwc_srw_ax, gwc_srw_as, gwc_srw_rx, gwc_srw_rs;
static srwtry_fn gwc_srw_tx, gwc_srw_ts;
static cvsrw_fn gwc_cvsrw;

static int gwc_srw_real(void)
{
	GWC_REAL(gwc_srw_init, "kernel32.dll", "InitializeSRWLock");
	GWC_REAL(gwc_srw_ax, "kernel32.dll", "AcquireSRWLockExclusive");
	GWC_REAL(gwc_srw_as, "kernel32.dll", "AcquireSRWLockShared");
	GWC_REAL(gwc_srw_rx, "kernel32.dll", "ReleaseSRWLockExclusive");
	GWC_REAL(gwc_srw_rs, "kernel32.dll", "ReleaseSRWLockShared");
	return GWC_HAVE(gwc_srw_init) && GWC_HAVE(gwc_srw_ax) && GWC_HAVE(gwc_srw_as) &&
	       GWC_HAVE(gwc_srw_rx) && GWC_HAVE(gwc_srw_rs);
}

#define GWC_SRW(l) ((PVOID volatile *)&(l)->Ptr)
#define GWC_SRW_GET(l) ((LONG_PTR)*GWC_SRW(l))

static BOOLEAN gwc_srw_try_x(PSRWLOCK l)
{
	return InterlockedCompareExchangePointer((PVOID *)GWC_SRW(l), (PVOID)(LONG_PTR)-1, NULL) == NULL;
}

static BOOLEAN gwc_srw_try_s(PSRWLOCK l)
{
	LONG_PTR v = GWC_SRW_GET(l);

	return v >= 0 && InterlockedCompareExchangePointer((PVOID *)GWC_SRW(l), (PVOID)(v + 1), (PVOID)v) == (PVOID)v;
}

/* wait until the lock is no longer as it was seen */
static void gwc_srw_wait(PSRWLOCK l, int shared)
{
	PVOID v = *GWC_SRW(l);

	if (shared ? (LONG_PTR)v < 0 : v != NULL)
		gwc_park(GWC_SRW(l), &v, sizeof(v), 50);
}

static VOID WINAPI gw_InitializeSRWLock(PSRWLOCK l)
{
	if (gwc_srw_real())
		gwc_srw_init(l);
	else
		l->Ptr = NULL;
}

static VOID WINAPI gw_AcquireSRWLockExclusive(PSRWLOCK l)
{
	if (gwc_srw_real()) {
		gwc_srw_ax(l);
		return;
	}
	while (!gwc_srw_try_x(l))
		gwc_srw_wait(l, 0);
}

static VOID WINAPI gw_AcquireSRWLockShared(PSRWLOCK l)
{
	if (gwc_srw_real()) {
		gwc_srw_as(l);
		return;
	}
	while (!gwc_srw_try_s(l))
		gwc_srw_wait(l, 1);
}

static VOID WINAPI gw_ReleaseSRWLockExclusive(PSRWLOCK l)
{
	if (gwc_srw_real()) {
		gwc_srw_rx(l);
		return;
	}
	InterlockedExchangePointer((PVOID *)GWC_SRW(l), NULL);
	gwc_unpark(GWC_SRW(l), 1);
}

static VOID WINAPI gw_ReleaseSRWLockShared(PSRWLOCK l)
{
	LONG_PTR v;

	if (gwc_srw_real()) {
		gwc_srw_rs(l);
		return;
	}
	do {
		v = GWC_SRW_GET(l);
	} while (InterlockedCompareExchangePointer((PVOID *)GWC_SRW(l), (PVOID)(v - 1), (PVOID)v) != (PVOID)v);
	if (v == 1)
		gwc_unpark(GWC_SRW(l), 1);
}

static BOOLEAN WINAPI gw_TryAcquireSRWLockExclusive(PSRWLOCK l)
{
	if (gwc_srw_real()) {
		GWC_REAL(gwc_srw_tx, "kernel32.dll", "TryAcquireSRWLockExclusive");
		if (GWC_HAVE(gwc_srw_tx))
			return gwc_srw_tx(l);
		/* Vista: no Try; a held lock is only waited for */
		gwc_srw_ax(l);
		return TRUE;
	}
	return gwc_srw_try_x(l);
}

static BOOLEAN WINAPI gw_TryAcquireSRWLockShared(PSRWLOCK l)
{
	if (gwc_srw_real()) {
		GWC_REAL(gwc_srw_ts, "kernel32.dll", "TryAcquireSRWLockShared");
		if (GWC_HAVE(gwc_srw_ts))
			return gwc_srw_ts(l);
		gwc_srw_as(l);
		return TRUE;
	}
	return gwc_srw_try_s(l);
}

/* the condition variable of GPUWIN's fallback, waited on with an SRW lock */
/* in the queue before the lock is given back, so no wake is missed */
static int gwc_cv_wait(PCONDITION_VARIABLE c, PCRITICAL_SECTION cs, PSRWLOCK l, int shared, DWORD ms)
{
	struct gwc_queue *q = gwc_queue_of(c);
	struct gwc_wait w;
	int i, woken = 1;

	w.ev = gwc_event(&i);
	if (w.ev) {
		gwc_qlock(q);
		InterlockedIncrement(&q->n);
		gwc_stand(q, &w, c);
		gwc_qunlock(q);
	}
	if (cs)
		gw_LeaveCriticalSection(cs);
	else if (shared)
		gw_ReleaseSRWLockShared(l);
	else
		gw_ReleaseSRWLockExclusive(l);
	if (w.ev)
		woken = gwc_waits(q, &w, ms);
	else
		Sleep(1);
	gwc_event_rests(i, w.ev);
	if (cs)
		gw_EnterCriticalSection(cs);
	else if (shared)
		gw_AcquireSRWLockShared(l);
	else
		gw_AcquireSRWLockExclusive(l);
	if (!woken)
		SetLastError(ERROR_TIMEOUT);
	return woken;
}

static BOOL WINAPI gw_SleepConditionVariableSRW(PCONDITION_VARIABLE c, PSRWLOCK l, DWORD ms, ULONG flags)
{
	if (gwc_cv_real() && gwc_srw_real()) {
		GWC_REAL(gwc_cvsrw, "kernel32.dll", "SleepConditionVariableSRW");
		return gwc_cvsrw(c, l, ms, flags);
	}
	return gwc_cv_wait(c, NULL, l, (flags & CONDITION_VARIABLE_LOCKMODE_SHARED) != 0, ms);
}

/* ---- kernel32 functions of NT 4.0, 2000 and XP, for NT 3.x and NT 4.0 ---- */

typedef BOOL(WINAPI *stt_fn)(void);
typedef BOOL(WINAPI *idp_fn)(void);
typedef HWND(WINAPI *gcw_fn)(void);
typedef BOOL(WINAPI *gmsx_fn)(LPMEMORYSTATUSEX);
typedef BOOL(WINAPI *gmhx_fn)(DWORD, LPCWSTR, HMODULE *);
static stt_fn gwc_stt;
static idp_fn gwc_idp;
static gcw_fn gwc_gcw;
static gmsx_fn gwc_gmsx;
static gmhx_fn gwc_gmhx;

static BOOL WINAPI gw_SwitchToThread(void)
{
	GWC_REAL(gwc_stt, "kernel32.dll", "SwitchToThread");
	if (GWC_HAVE(gwc_stt))
		return gwc_stt();
	Sleep(0);
	return TRUE;
}

static BOOL WINAPI gw_IsDebuggerPresent(void)
{
	GWC_REAL(gwc_idp, "kernel32.dll", "IsDebuggerPresent");
	return GWC_HAVE(gwc_idp) ? gwc_idp() : FALSE;
}

static HWND WINAPI gw_GetConsoleWindow(void)
{
	GWC_REAL(gwc_gcw, "kernel32.dll", "GetConsoleWindow");
	return GWC_HAVE(gwc_gcw) ? gwc_gcw() : NULL;
}

static BOOL WINAPI gw_GlobalMemoryStatusEx(LPMEMORYSTATUSEX m)
{
	MEMORYSTATUS s;

	GWC_REAL(gwc_gmsx, "kernel32.dll", "GlobalMemoryStatusEx");
	if (GWC_HAVE(gwc_gmsx))
		return gwc_gmsx(m);
	s.dwLength = sizeof(s);
	GlobalMemoryStatus(&s);
	m->dwMemoryLoad = s.dwMemoryLoad;
	m->ullTotalPhys = s.dwTotalPhys;
	m->ullAvailPhys = s.dwAvailPhys;
	m->ullTotalPageFile = s.dwTotalPageFile;
	m->ullAvailPageFile = s.dwAvailPageFile;
	m->ullTotalVirtual = s.dwTotalVirtual;
	m->ullAvailVirtual = s.dwAvailVirtual;
	m->ullAvailExtendedVirtual = 0;
	return TRUE;
}

/* the module by name, or (FROM_ADDRESS) the one holding an address; a
 * reference is taken unless UNCHANGED_REFCOUNT.  Windows XP (5.1) counts only
 * the module there and not the libraries it needs, but FreeLibrary() takes one
 * from all of them: after a few rounds the C runtime was gone under a program
 * that was still running.  So its own function is used from 5.2 on. */
static BOOL WINAPI gw_GetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE *out)
{
	HMODULE m = NULL;
	DWORD ver = GetVersion();

	GWC_REAL(gwc_gmhx, "kernel32.dll", "GetModuleHandleExW");
	if (GWC_HAVE(gwc_gmhx) && ((flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT) ||
	    LOBYTE(ver) > 5 || (LOBYTE(ver) == 5 && HIBYTE(LOWORD(ver)) >= 2)))
		return gwc_gmhx(flags, name, out);
	if (flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) {
		MEMORY_BASIC_INFORMATION mbi;

		if (VirtualQuery(name, &mbi, sizeof(mbi)))
			m = (HMODULE)mbi.AllocationBase;
	} else {
		m = GetModuleHandleW(name);
	}
	if (m && !(flags & GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT)) {
		WCHAR path[MAX_PATH];
		char pa[MAX_PATH];

		if (!GetModuleFileNameW(m, path, MAX_PATH) || !LoadLibraryW(path))
			if (GetModuleFileNameA(m, pa, MAX_PATH))        /* 95, 98, ME */
				LoadLibraryA(pa);
	}
	*out = m;
	if (!m)
		SetLastError(ERROR_MOD_NOT_FOUND);
	return m != NULL;
}

GWC_IMP(InitializeSRWLock, 4)
GWC_IMP(AcquireSRWLockExclusive, 4)
GWC_IMP(AcquireSRWLockShared, 4)
GWC_IMP(ReleaseSRWLockExclusive, 4)
GWC_IMP(ReleaseSRWLockShared, 4)
GWC_IMP(TryAcquireSRWLockExclusive, 4)
GWC_IMP(TryAcquireSRWLockShared, 4)
GWC_IMP(SleepConditionVariableSRW, 16)
GWC_IMP(SwitchToThread, 0)
GWC_IMP(InitializeCriticalSection, 4)
GWC_IMP(EnterCriticalSection, 4)
GWC_IMP(LeaveCriticalSection, 4)
GWC_IMP(DeleteCriticalSection, 4)
GWC_IMP(TryEnterCriticalSection, 4)
GWC_IMP(IsDebuggerPresent, 0)
GWC_IMP(GetConsoleWindow, 0)
GWC_IMP(GlobalMemoryStatusEx, 4)
GWC_IMP(GetModuleHandleExW, 12)

/* direct names, as above */
#define GWC_DIRECT(ret, name, n, params, args)                                  \
	ret WINAPI gwc_d_##name params __asm__(GWC_NAME(name, n));              \
	ret WINAPI gwc_d_##name params { return gw_##name args; }
#define GWC_DIRECT_V(name, n, params, args)                                     \
	VOID WINAPI gwc_d_##name params __asm__(GWC_NAME(name, n));             \
	VOID WINAPI gwc_d_##name params { gw_##name args; }

GWC_DIRECT_V(InitializeSRWLock, 4, (PSRWLOCK l), (l))
GWC_DIRECT_V(AcquireSRWLockExclusive, 4, (PSRWLOCK l), (l))
GWC_DIRECT_V(AcquireSRWLockShared, 4, (PSRWLOCK l), (l))
GWC_DIRECT_V(ReleaseSRWLockExclusive, 4, (PSRWLOCK l), (l))
GWC_DIRECT_V(ReleaseSRWLockShared, 4, (PSRWLOCK l), (l))
GWC_DIRECT(BOOLEAN, TryAcquireSRWLockExclusive, 4, (PSRWLOCK l), (l))
GWC_DIRECT(BOOLEAN, TryAcquireSRWLockShared, 4, (PSRWLOCK l), (l))
GWC_DIRECT(BOOL, SleepConditionVariableSRW, 16, (PCONDITION_VARIABLE c, PSRWLOCK l, DWORD ms, ULONG f), (c, l, ms, f))
GWC_DIRECT(BOOL, SwitchToThread, 0, (void), ())
GWC_DIRECT_V(InitializeCriticalSection, 4, (LPCRITICAL_SECTION cs), (cs))
GWC_DIRECT_V(EnterCriticalSection, 4, (LPCRITICAL_SECTION cs), (cs))
GWC_DIRECT_V(LeaveCriticalSection, 4, (LPCRITICAL_SECTION cs), (cs))
GWC_DIRECT_V(DeleteCriticalSection, 4, (LPCRITICAL_SECTION cs), (cs))
GWC_DIRECT(BOOL, TryEnterCriticalSection, 4, (LPCRITICAL_SECTION cs), (cs))
GWC_DIRECT(BOOL, IsDebuggerPresent, 0, (void), ())
GWC_DIRECT(HWND, GetConsoleWindow, 0, (void), ())
GWC_DIRECT(BOOL, GlobalMemoryStatusEx, 4, (LPMEMORYSTATUSEX m), (m))
GWC_DIRECT(BOOL, GetModuleHandleExW, 12, (DWORD f, LPCWSTR n, HMODULE *o), (f, n, o))

/* ---- everything else LLVM, winpthreads and Mesa import that some Windows
 * does not have: the real function where it is there, else the nearest that
 * is, or the error a program expects ---- */

#define GWC_FN(ret, name, n, params, args)                                      \
	typedef ret(WINAPI *gwc_t_##name) params;                               \
	static gwc_t_##name gwc_p_##name;                                       \
	static ret WINAPI gw_##name params;                                     \
	GWC_IMP(name, n)                                                        \
	GWC_DIRECT(ret, name, n, params, args)                                  \
	static ret WINAPI gw_##name params
#define GWC_TRY(dll, name, args)                                                \
	GWC_REAL(gwc_p_##name, dll, #name);                                     \
	if (GWC_HAVE(gwc_p_##name))                                             \
		return gwc_p_##name args
#define GWC_NONE(value)                                                         \
	do {                                                                    \
		SetLastError(ERROR_CALL_NOT_IMPLEMENTED);                       \
		return value;                                                   \
	} while (0)
#define K32 "kernel32.dll"

/* XP: exceptions before every handler. winpthreads only wants the one that
 * names threads for a debugger swallowed, LLVM reports crashes with it */
GWC_FN(PVOID, AddVectoredExceptionHandler, 8, (ULONG first, PVECTORED_EXCEPTION_HANDLER h), (first, h))
{
	GWC_TRY(K32, AddVectoredExceptionHandler, (first, h));
	return (PVOID)1;
}

GWC_FN(ULONG, RemoveVectoredExceptionHandler, 4, (PVOID h), (h))
{
	GWC_TRY(K32, RemoveVectoredExceptionHandler, (h));
	return 1;
}

GWC_FN(HANDLE, CreateJobObjectW, 8, (LPSECURITY_ATTRIBUTES a, LPCWSTR n), (a, n))
{
	GWC_TRY(K32, CreateJobObjectW, (a, n));
	GWC_NONE(NULL);
}

GWC_FN(BOOL, AssignProcessToJobObject, 8, (HANDLE j, HANDLE p), (j, p))
{
	GWC_TRY(K32, AssignProcessToJobObject, (j, p));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, SetInformationJobObject, 16, (HANDLE j, JOBOBJECTINFOCLASS c, LPVOID i, DWORD n), (j, c, i, n))
{
	GWC_TRY(K32, SetInformationJobObject, (j, c, i, n));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, CreateHardLinkW, 12, (LPCWSTR a, LPCWSTR b, LPSECURITY_ATTRIBUTES s), (a, b, s))
{
	GWC_TRY(K32, CreateHardLinkW, (a, b, s));
	GWC_NONE(FALSE);
}

/* 95 and 2000 have the list of threads, NT 4.0 and older do not */
GWC_FN(HANDLE, CreateToolhelp32Snapshot, 8, (DWORD f, DWORD p), (f, p))
{
	GWC_TRY(K32, CreateToolhelp32Snapshot, (f, p));
	GWC_NONE(INVALID_HANDLE_VALUE);
}

GWC_FN(BOOL, Thread32First, 8, (HANDLE s, LPVOID e), (s, e))
{
	GWC_TRY(K32, Thread32First, (s, e));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, Thread32Next, 8, (HANDLE s, LPVOID e), (s, e))
{
	GWC_TRY(K32, Thread32Next, (s, e));
	GWC_NONE(FALSE);
}

/* UTF-8, which NT 3.x and 95 do not know and 98 to 2000 only without flags */
GWC_FN(int, MultiByteToWideChar, 24, (UINT cp, DWORD f, LPCSTR s, int n, LPWSTR w, int m), (cp, f, s, n, w, m))
{
	const BYTE *p = (const BYTE *)s, *e;
	DWORD c, k, i, low;
	int o = 0;

	if (cp != CP_UTF8 || (BYTE)GetVersion() >= 6) {
		GWC_TRY(K32, MultiByteToWideChar, (cp, f, s, n, w, m));
		return 0;
	}
	if (n < 0)
		for (n = 0; s[n++]; )
			;
	for (e = p + n; p < e; ) {
		c = *p++;
		k = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : 9;
		if (k && k < 9) {
			low = k == 1 ? 0x80 : k == 2 ? 0x800 : 0x10000;
			c &= 0x3f >> k;
			for (i = 0; i < k && p + i < e && (p[i] & 0xc0) == 0x80; i++)
				c = c << 6 | (p[i] & 0x3f);
			p += i;
			if (i < k || c < low || c > 0x10ffff || (c >= 0xd800 && c < 0xe000))
				k = 9;
		}
		if (k == 9) {
			if (f & MB_ERR_INVALID_CHARS) {
				SetLastError(ERROR_NO_UNICODE_TRANSLATION);
				return 0;
			}
			c = 0xfffd;
		}
		i = c > 0xffff ? 2 : 1;
		if (m) {
			if (o + (int)i > m) {
				SetLastError(ERROR_INSUFFICIENT_BUFFER);
				return 0;
			}
			if (i == 2) {
				w[o] = (WCHAR)(0xd7c0 + (c >> 10));
				w[o + 1] = (WCHAR)(0xdc00 | (c & 0x3ff));
			} else {
				w[o] = (WCHAR)c;
			}
		}
		o += i;
	}
	return o;
}

GWC_FN(int, WideCharToMultiByte, 32, (UINT cp, DWORD f, LPCWSTR w, int n, LPSTR s, int m, LPCCH d, LPBOOL u), (cp, f, w, n, s, m, d, u))
{
	DWORD c;
	int i, k, o = 0;

	if (cp != CP_UTF8 || (BYTE)GetVersion() >= 6) {
		GWC_TRY(K32, WideCharToMultiByte, (cp, f, w, n, s, m, d, u));
		return 0;
	}
	if (n < 0)
		for (n = 0; w[n++]; )
			;
	for (i = 0; i < n; ) {
		c = w[i++];
		if (c >= 0xd800 && c < 0xdc00 && i < n && (w[i] & 0xfc00) == 0xdc00)
			c = 0x10000 + ((c & 0x3ff) << 10) + (w[i++] & 0x3ff);
		else if (c >= 0xd800 && c < 0xe000)
			c = 0xfffd;
		k = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
		if (m) {
			if (o + k > m) {
				SetLastError(ERROR_INSUFFICIENT_BUFFER);
				return 0;
			}
			if (k == 1) {
				s[o] = (char)c;
			} else {
				int j;

				for (j = k - 1; j > 0; j--, c >>= 6)
					s[o + j] = (char)(0x80 | (c & 0x3f));
				s[o] = (char)((0xf00 >> k) | c);
			}
		}
		o += k;
	}
	return o;
}

GWC_FN(HANDLE, FindFirstFileExW, 24, (LPCWSTR n, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD x),
       (n, l, d, o, f, x))
{
	/* XP's knows neither FindExInfoBasic nor the large fetch */
	if (l > FindExInfoStandard && (BYTE)GetVersion() < 6)
		l = FindExInfoStandard;
	if ((BYTE)GetVersion() < 6)
		x &= ~2u;
	GWC_TRY(K32, FindFirstFileExW, (n, l, d, o, f, x));
	return FindFirstFileW(n, d);
}

GWC_FN(BOOL, GetDiskFreeSpaceExA, 16, (LPCSTR d, PULARGE_INTEGER a, PULARGE_INTEGER t, PULARGE_INTEGER f), (d, a, t, f))
{
	DWORD s, b, nf, nt;

	GWC_TRY(K32, GetDiskFreeSpaceExA, (d, a, t, f));
	if (!GetDiskFreeSpaceA(d, &s, &b, &nf, &nt))
		return FALSE;
	if (a)
		a->QuadPart = (ULONGLONG)s * b * nf;
	if (t)
		t->QuadPart = (ULONGLONG)s * b * nt;
	if (f)
		f->QuadPart = (ULONGLONG)s * b * nf;
	return TRUE;
}

GWC_FN(DWORD, GetFinalPathNameByHandleW, 16, (HANDLE h, LPWSTR p, DWORD n, DWORD f), (h, p, n, f))
{
	GWC_TRY(K32, GetFinalPathNameByHandleW, (h, p, n, f));
	GWC_NONE(0);
}

GWC_FN(BOOL, SetFileInformationByHandle, 16, (HANDLE h, FILE_INFO_BY_HANDLE_CLASS c, LPVOID i, DWORD n), (h, c, i, n))
{
	GWC_TRY(K32, SetFileInformationByHandle, (h, c, i, n));
	GWC_NONE(FALSE);
}

GWC_FN(DWORD, GetLongPathNameW, 12, (LPCWSTR s, LPWSTR l, DWORD n), (s, l, n))
{
	DWORD k = 0;

	GWC_TRY(K32, GetLongPathNameW, (s, l, n));
	while (s[k])
		k++;
	if (k + 1 > n)
		return k + 1;
	for (k = 0; (l[k] = s[k]) != 0; k++)
		;
	return k;
}

GWC_FN(BOOL, GetVolumePathNameW, 12, (LPCWSTR f, LPWSTR v, DWORD n), (f, v, n))
{
	GWC_TRY(K32, GetVolumePathNameW, (f, v, n));
	if (n < 4 || !f[0] || f[1] != ':')
		GWC_NONE(FALSE);
	v[0] = f[0];
	v[1] = ':';
	v[2] = '\\';
	v[3] = 0;
	return TRUE;
}

GWC_FN(SIZE_T, GetLargePageMinimum, 0, (void), ())
{
	GWC_TRY(K32, GetLargePageMinimum, ());
	return 0;
}

/* processors: one group, as every Windows before 7 */
GWC_FN(BOOL, GetProcessAffinityMask, 12, (HANDLE p, PDWORD_PTR a, PDWORD_PTR s), (p, a, s))
{
	SYSTEM_INFO si;

	GWC_TRY(K32, GetProcessAffinityMask, (p, a, s));
	GetSystemInfo(&si);
	*a = *s = si.dwNumberOfProcessors >= 32 ? ~(DWORD_PTR)0 : ((DWORD_PTR)1 << si.dwNumberOfProcessors) - 1;
	return TRUE;
}

GWC_FN(BOOL, SetProcessAffinityMask, 8, (HANDLE p, DWORD_PTR a), (p, a))
{
	GWC_TRY(K32, SetProcessAffinityMask, (p, a));
	GWC_NONE(FALSE);
}

GWC_FN(DWORD_PTR, SetThreadAffinityMask, 8, (HANDLE t, DWORD_PTR a), (t, a))
{
	GWC_TRY(K32, SetThreadAffinityMask, (t, a));
	GWC_NONE(0);
}

GWC_FN(BOOL, GetLogicalProcessorInformationEx, 12, (LOGICAL_PROCESSOR_RELATIONSHIP r, PVOID b, PDWORD n), (r, b, n))
{
	SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *e = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *)b;
	const DWORD core = (sizeof(LOGICAL_PROCESSOR_RELATIONSHIP) + sizeof(DWORD) + sizeof(PROCESSOR_RELATIONSHIP) + 7) & ~7u;
	const DWORD group = (sizeof(LOGICAL_PROCESSOR_RELATIONSHIP) + sizeof(DWORD) + sizeof(GROUP_RELATIONSHIP) + 7) & ~7u;
	SYSTEM_INFO si;
	DWORD need = 0, i;

	GWC_TRY(K32, GetLogicalProcessorInformationEx, (r, b, n));
	/* before Windows 7: one group, a core for each processor (LLVM's threads count on both) */
	GetSystemInfo(&si);
	if (si.dwNumberOfProcessors < 1 || si.dwNumberOfProcessors > 8 * sizeof(KAFFINITY))
		si.dwNumberOfProcessors = 1;
	if (r == RelationProcessorCore || r == RelationAll)
		need += core * si.dwNumberOfProcessors;
	if (r == RelationGroup || r == RelationAll)
		need += group;
	if (!need || !b || *n < need) {
		*n = need;
		SetLastError(need ? ERROR_INSUFFICIENT_BUFFER : ERROR_CALL_NOT_IMPLEMENTED);
		return FALSE;
	}
	*n = need;
	for (i = 0; i < need; i++)
		((BYTE *)b)[i] = 0;
	if (r != RelationGroup)
		for (i = 0; i < si.dwNumberOfProcessors; i++) {
			e->Relationship = RelationProcessorCore;
			e->Size = core;
			e->Processor.GroupCount = 1;
			e->Processor.GroupMask[0].Mask = (KAFFINITY)1 << i;
			e = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *)((BYTE *)e + core);
		}
	if (r != RelationProcessorCore) {
		e->Relationship = RelationGroup;
		e->Size = group;
		e->Group.MaximumGroupCount = e->Group.ActiveGroupCount = 1;
		e->Group.GroupInfo[0].MaximumProcessorCount = e->Group.GroupInfo[0].ActiveProcessorCount = (BYTE)si.dwNumberOfProcessors;
		e->Group.GroupInfo[0].ActiveProcessorMask = si.dwActiveProcessorMask;
	}
	return TRUE;
}

GWC_FN(BOOL, GetProcessGroupAffinity, 12, (HANDLE p, PUSHORT n, PUSHORT g), (p, n, g))
{
	GWC_TRY(K32, GetProcessGroupAffinity, (p, n, g));
	if (*n < 1) {
		*n = 1;
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return FALSE;
	}
	*n = 1;
	g[0] = 0;
	return TRUE;
}

GWC_FN(BOOL, GetThreadGroupAffinity, 8, (HANDLE t, PGROUP_AFFINITY g), (t, g))
{
	DWORD_PTR s;

	GWC_TRY(K32, GetThreadGroupAffinity, (t, g));
	g->Group = 0;
	g->Reserved[0] = g->Reserved[1] = g->Reserved[2] = 0;
	return gw_GetProcessAffinityMask(GetCurrentProcess(), &g->Mask, &s);
}

GWC_FN(BOOL, SetThreadGroupAffinity, 12, (HANDLE t, const GROUP_AFFINITY *g, PGROUP_AFFINITY o), (t, g, o))
{
	GWC_TRY(K32, SetThreadGroupAffinity, (t, g, o));
	if (o)
		gw_GetThreadGroupAffinity(t, o);
	return g->Group == 0 && gw_SetThreadAffinityMask(t, g->Mask) != 0;
}

typedef VOID(WINAPI *gwc_gnsi_fn)(LPSYSTEM_INFO);
static gwc_gnsi_fn gwc_gnsi;
static VOID WINAPI gw_GetNativeSystemInfo(LPSYSTEM_INFO si)
{
	GWC_REAL(gwc_gnsi, K32, "GetNativeSystemInfo");
	GWC_HAVE(gwc_gnsi) ? gwc_gnsi(si) : GetSystemInfo(si);
}
GWC_IMP(GetNativeSystemInfo, 4)
GWC_DIRECT_V(GetNativeSystemInfo, 4, (LPSYSTEM_INFO si), (si))

typedef VOID(WINAPI *gwc_gstaft_fn)(LPFILETIME);
static gwc_gstaft_fn gwc_gstaft;
static VOID WINAPI gw_GetSystemTimeAsFileTime(LPFILETIME ft)
{
	SYSTEMTIME st;

	GWC_REAL(gwc_gstaft, K32, "GetSystemTimeAsFileTime");
	if (GWC_HAVE(gwc_gstaft)) {
		gwc_gstaft(ft);
		return;
	}
	GetSystemTime(&st);
	SystemTimeToFileTime(&st, ft);
}
GWC_IMP(GetSystemTimeAsFileTime, 4)
GWC_DIRECT_V(GetSystemTimeAsFileTime, 4, (LPFILETIME ft), (ft))

/* where a crash report starts: without it, no stack trace */
typedef VOID(WINAPI *gwc_rcc_fn)(PCONTEXT);
static gwc_rcc_fn gwc_rcc;
static VOID WINAPI gw_RtlCaptureContext(PCONTEXT c)
{
	char *p = (char *)c;
	size_t n;

	GWC_REAL(gwc_rcc, K32, "RtlCaptureContext");
	if (GWC_HAVE(gwc_rcc)) {
		gwc_rcc(c);
		return;
	}
	for (n = sizeof(*c); n--;)
		*p++ = 0;
}
GWC_IMP(RtlCaptureContext, 4)
GWC_DIRECT_V(RtlCaptureContext, 4, (PCONTEXT c), (c))

/* 64 bits of the 32-bit counter: called at least once in 49 days */
GWC_FN(ULONGLONG, GetTickCount64, 0, (void), ())
{
	static volatile LONG last, high;
	DWORD t;

	GWC_TRY(K32, GetTickCount64, ());
	t = GetTickCount();
	if (t < (DWORD)InterlockedExchange(&last, (LONG)t) && t < 0x10000000)
		InterlockedIncrement(&high);
	return ((ULONGLONG)(DWORD)high << 32) | t;
}

GWC_FN(BOOL, IsDBCSLeadByteEx, 8, (UINT cp, BYTE c), (cp, c))
{
	CPINFO ci;
	int i;

	GWC_TRY(K32, IsDBCSLeadByteEx, (cp, c));
	if (GetCPInfo(cp, &ci))
		for (i = 0; i < MAX_LEADBYTES - 1 && ci.LeadByte[i]; i += 2)
			if (c >= ci.LeadByte[i] && c <= ci.LeadByte[i + 1])
				return TRUE;
	return FALSE;
}

/* PSAPI.DLL until Windows 7 */
GWC_FN(BOOL, K32EnumProcessModules, 16, (HANDLE p, HMODULE *m, DWORD n, LPDWORD need), (p, m, n, need))
{
	GWC_REAL(gwc_p_K32EnumProcessModules, "psapi.dll", "EnumProcessModules");
	if (GWC_HAVE(gwc_p_K32EnumProcessModules))
		return gwc_p_K32EnumProcessModules(p, m, n, need);
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, K32EnumProcessModulesEx, 20, (HANDLE p, HMODULE *m, DWORD n, LPDWORD need, DWORD f), (p, m, n, need, f))
{
	GWC_TRY(K32, K32EnumProcessModulesEx, (p, m, n, need, f));
	return gw_K32EnumProcessModules(p, m, n, need);
}

GWC_FN(BOOL, K32GetProcessMemoryInfo, 12, (HANDLE p, PVOID c, DWORD n), (p, c, n))
{
	GWC_REAL(gwc_p_K32GetProcessMemoryInfo, "psapi.dll", "GetProcessMemoryInfo");
	if (GWC_HAVE(gwc_p_K32GetProcessMemoryInfo))
		return gwc_p_K32GetProcessMemoryInfo(p, c, n);
	GWC_NONE(FALSE);
}

/* NT 3.1 */
GWC_FN(BOOL, GetHandleInformation, 8, (HANDLE h, LPDWORD f), (h, f))
{
	DWORD x;

	GWC_TRY(K32, GetHandleInformation, (h, f));
	/* pthread_join asks whether the thread's handle is one; FALSE ends std::thread::join
	 * with "No such process". Any thread's has an exit code there */
	if (f)
		*f = 0;
	return h && h != INVALID_HANDLE_VALUE && (GetExitCodeThread(h, &x) || GetLastError() != ERROR_INVALID_HANDLE);
}

GWC_FN(BOOL, GetSystemTimeAdjustment, 12, (PDWORD a, PDWORD i, PBOOL off), (a, i, off))
{
	GWC_TRY(K32, GetSystemTimeAdjustment, (a, i, off));
	*a = *i = 100000;               /* the clock's steps: 10 ms */
	*off = TRUE;
	return TRUE;
}

/* ---- advapi32, shell32, ole32, user32, gdi32 ---- */

/* what SHGetKnownFolderPath made; without OLE32.DLL there is nothing */
typedef VOID(WINAPI *gwc_ctmf_fn)(LPVOID);
static gwc_ctmf_fn gwc_ctmf;
static VOID WINAPI gw_CoTaskMemFree(LPVOID p)
{
	if (!p)
		return;
	GWC_REAL(gwc_ctmf, "ole32.dll", "CoTaskMemFree");
	if (GWC_HAVE(gwc_ctmf))
		gwc_ctmf(p);
}
GWC_IMP(CoTaskMemFree, 4)
GWC_DIRECT_V(CoTaskMemFree, 4, (LPVOID p), (p))

/* NT 3.1 has none: Mesa's Vulkan windows then keep the picture in memory */
GWC_FN(HBITMAP, CreateDIBSection, 24, (HDC dc, const BITMAPINFO *i, UINT use, VOID **bits, HANDLE s, DWORD off),
       (dc, i, use, bits, s, off))
{
	GWC_TRY("gdi32.dll", CreateDIBSection, (dc, i, use, bits, s, off));
	*bits = NULL;
	GWC_NONE(NULL);
}

GWC_FN(BOOL, CryptAcquireContextA, 20, (ULONG_PTR *h, LPCSTR c, LPCSTR p, DWORD t, DWORD f), (h, c, p, t, f))
{
	GWC_TRY("advapi32.dll", CryptAcquireContextA, (h, c, p, t, f));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, CryptAcquireContextW, 20, (ULONG_PTR *h, LPCWSTR c, LPCWSTR p, DWORD t, DWORD f), (h, c, p, t, f))
{
	GWC_TRY("advapi32.dll", CryptAcquireContextW, (h, c, p, t, f));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, CryptGenRandom, 12, (ULONG_PTR h, DWORD n, BYTE *b), (h, n, b))
{
	GWC_TRY("advapi32.dll", CryptGenRandom, (h, n, b));
	GWC_NONE(FALSE);
}

GWC_FN(BOOL, CryptReleaseContext, 8, (ULONG_PTR h, DWORD f), (h, f))
{
	GWC_TRY("advapi32.dll", CryptReleaseContext, (h, f));
	GWC_NONE(FALSE);
}

/* strings (RRF_RT_REG_SZ and EXPAND_SZ) and numbers, always terminated */
GWC_FN(LONG, RegGetValueW, 28, (HKEY k, LPCWSTR sub, LPCWSTR val, DWORD f, LPDWORD type, PVOID d, LPDWORD n),
       (k, sub, val, f, type, d, n))
{
	HKEY h = k;
	DWORD t = 0, size = n ? *n : 0, got = size;
	LONG r;

	GWC_TRY("advapi32.dll", RegGetValueW, (k, sub, val, f, type, d, n));
	if (sub && sub[0]) {
		r = RegOpenKeyExW(k, sub, 0, KEY_QUERY_VALUE, &h);
		if (r)
			return r;
	}
	r = RegQueryValueExW(h, val, NULL, &t, d, n ? &got : NULL);
	if (h != k)
		RegCloseKey(h);
	if (!r && !((t == REG_SZ && (f & 2)) || (t == REG_EXPAND_SZ && (f & 6)) || (t == REG_BINARY && (f & 8)) ||
		    (t == REG_DWORD && (f & 16)) || (t == REG_MULTI_SZ && (f & 32)) || (t == REG_QWORD && (f & 64))))
		r = ERROR_UNSUPPORTED_TYPE;
	if (!r && d && (t == REG_SZ || t == REG_EXPAND_SZ)) {
		WCHAR *w = d;

		if (!got || w[got / 2 - 1]) {
			if (got + 2 > size)
				r = ERROR_MORE_DATA;
			else
				w[got / 2] = 0;
			got += 2;
		}
	}
	if (type)
		*type = t;
	if (n)
		*n = got;
	return r;
}

GWC_FN(LONG, SHGetKnownFolderPath, 16, (const GUID *id, DWORD f, HANDLE t, PWSTR *p), (id, f, t, p))
{
	GWC_TRY("shell32.dll", SHGetKnownFolderPath, (id, f, t, p));
	*p = NULL;
	return (LONG)0x80004001;        /* E_NOTIMPL */
}

GWC_FN(int, SHFileOperationW, 4, (LPVOID op), (op))
{
	GWC_TRY("shell32.dll", SHFileOperationW, (op));
	return ERROR_CALL_NOT_IMPLEMENTED;
}

GWC_FN(BOOL, EnumDisplaySettingsA, 12, (LPCSTR d, DWORD i, DEVMODEA *m), (d, i, m))
{
	GWC_TRY("user32.dll", EnumDisplaySettingsA, (d, i, m));
	return FALSE;
}

/* NT 3.1: no OpenGL in Windows, so no pixel formats of its windows either */
GWC_FN(int, GetPixelFormat, 4, (HDC dc), (dc))
{
	GWC_TRY("gdi32.dll", GetPixelFormat, (dc));
	return 0;
}

GWC_FN(int, DescribePixelFormat, 16, (HDC dc, int i, UINT n, LPPIXELFORMATDESCRIPTOR p), (dc, i, n, p))
{
	GWC_TRY("gdi32.dll", DescribePixelFormat, (dc, i, n, p));
	return 0;
}

GWC_FN(BOOL, SetPixelFormat, 12, (HDC dc, int i, const PIXELFORMATDESCRIPTOR *p), (dc, i, p))
{
	GWC_TRY("gdi32.dll", SetPixelFormat, (dc, i, p));
	return FALSE;
}

/* ---- msvcrt.dll: what Windows 2000's and older lack ----
 * a block of malloc with the address it gave in front of the aligned one,
 * always these: what one of them made, the others free */

void *malloc(size_t);
void free(void *);
void *memcpy(void *, const void *, size_t);
size_t _msize(void *);

static void *gwc_aligned_malloc(size_t n, size_t a)
{
	char *p, *q;

	if (a < sizeof(void *))
		a = sizeof(void *);
	if (n + a + sizeof(void *) < n)
		return NULL;
	p = malloc(n + a - 1 + sizeof(void *));
	if (!p)
		return NULL;
	q = (char *)(((ULONG_PTR)p + sizeof(void *) + a - 1) & ~(ULONG_PTR)(a - 1));
	((void **)q)[-1] = p;
	return q;
}

static void gwc_aligned_free(void *p)
{
	if (p)
		free(((void **)p)[-1]);
}

static void *gwc_aligned_realloc(void *p, size_t n, size_t a)
{
	void *q;
	size_t old;

	if (!p)
		return gwc_aligned_malloc(n, a);
	if (!n) {
		gwc_aligned_free(p);
		return NULL;
	}
	q = gwc_aligned_malloc(n, a);
	if (!q)
		return NULL;
	old = _msize(((void **)p)[-1]) - (size_t)((char *)p - (char *)((void **)p)[-1]);
	memcpy(q, p, old < n ? old : n);
	gwc_aligned_free(p);
	return q;
}

static unsigned long long gwc_strtou64(const char *s, char **end, int base)
{
	const char *p = s, *first;
	unsigned long long v = 0;
	int neg = 0, d;

	while (*p == ' ' || (*p >= '\t' && *p <= '\r'))
		p++;
	if (*p == '-' || *p == '+')
		neg = *p++ == '-';
	if ((!base || base == 16) && p[0] == '0' && (p[1] | 32) == 'x' &&
	    ((p[2] >= '0' && p[2] <= '9') || ((p[2] | 32) >= 'a' && (p[2] | 32) <= 'f'))) {
		p += 2;
		base = 16;
	}
	if (!base)
		base = *p == '0' ? 8 : 10;
	for (first = p;; p++) {
		d = *p >= '0' && *p <= '9' ? *p - '0' : (*p | 32) >= 'a' && (*p | 32) <= 'z' ? (*p | 32) - 'a' + 10 : 99;
		if (d >= base)
			break;
		v = v * (unsigned)base + (unsigned)d;
	}
	if (end)
		*end = (char *)(p == first ? s : p);
	return neg ? 0 - v : v;
}

static long long gwc_strtoi64(const char *s, char **end, int base)
{
	return (long long)gwc_strtou64(s, end, base);
}

#ifdef _WIN64
#define GWC_CRT(ret, name, fn, params, args)                                    \
	void *__imp_##name = (void *)fn;                                        \
	ret gwc_d_##name params __asm__(#name);                                 \
	ret gwc_d_##name params { return fn args; }
#else
#define GWC_CRT(ret, name, fn, params, args)                                    \
	void *gwc_imp_##name __asm__("__imp__" #name) = (void *)fn;             \
	ret gwc_d_##name params __asm__("_" #name);                             \
	ret gwc_d_##name params { return fn args; }
#endif
GWC_CRT(void *, _aligned_malloc, gwc_aligned_malloc, (size_t n, size_t a), (n, a))
GWC_CRT(void *, _aligned_realloc, gwc_aligned_realloc, (void *p, size_t n, size_t a), (p, n, a))
GWC_CRT(void, _aligned_free, gwc_aligned_free, (void *p), (p))
GWC_CRT(unsigned long long, _strtoui64, gwc_strtou64, (const char *s, char **e, int b), (s, e, b))
GWC_CRT(long long, _strtoi64, gwc_strtoi64, (const char *s, char **e, int b), (s, e, b))
/* what mingw-w64 calls strtoll and strtoull are these two under msvcrt's names */
GWC_CRT(unsigned long long, strtoull, gwc_strtou64, (const char *s, char **e, int b), (s, e, b))
GWC_CRT(long long, strtoll, gwc_strtoi64, (const char *s, char **e, int b), (s, e, b))

#ifdef _WIN64
/* ---- threads ----
 * Windows NT 3.x and 95 to ME want a place for the identifier of a new
 * thread; msvcrt.dll hands on the NULL that threads.h, winpthreads and LLVM
 * give it, and CreateThread writes there (NT 3.51) or fails (9x). */
typedef uintptr_t(__cdecl *beginthreadex_fn)(void *, unsigned, unsigned(__stdcall *)(void *), void *, unsigned, unsigned *);
static beginthreadex_fn gwc_real_beginthreadex;

static uintptr_t __cdecl gwc_beginthreadex(void *sec, unsigned stack, unsigned(__stdcall *fn)(void *), void *arg,
					    unsigned flags, unsigned *id)
{
	unsigned none;

	GWC_REAL(gwc_real_beginthreadex, "msvcrt.dll", "_beginthreadex");
	return GWC_HAVE(gwc_real_beginthreadex) ? gwc_real_beginthreadex(sec, stack, fn, arg, flags, id ? id : &none) : 0;
}

GWC_CRT(uintptr_t, _beginthreadex, gwc_beginthreadex,
	(void *sec, unsigned stack, unsigned(__stdcall *fn)(void *), void *arg, unsigned flags, unsigned *id),
	(sec, stack, fn, arg, flags, id))
#endif
