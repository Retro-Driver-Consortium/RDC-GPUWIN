/*
 * GPUWIN GWONCE - std::call_once for code built with either of MinGW's C++
 * libraries. The static LLVM comes from a compiler whose std::call_once
 * passes the function in std::__once_functor under a mutex; the compiler
 * that builds Mesa passes it in thread-local variables. Each library has
 * only its own half, so both are here, with one __once_proxy for the two.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <functional>
#include <mutex>

namespace std {

/* the thread-local way */
__thread void *__once_callable;
__thread void (*__once_call)();

/* the way with the mutex */
function<void()> __once_functor;

static __thread unique_lock<mutex> *gw_once_lock;       /* set: this thread's call is of that kind */

mutex &__get_once_mutex()
{
    static mutex m;

    return m;
}

void __set_once_functor_lock_ptr(unique_lock<mutex> *l)
{
    gw_once_lock = l;
}

extern "C" void __once_proxy()
{
    unique_lock<mutex> *l = gw_once_lock;

    if (l) {
        function<void()> f = std::move(__once_functor);

        gw_once_lock = nullptr;
        l->unlock();
        f();
    } else {
        __once_call();
    }
}

}
