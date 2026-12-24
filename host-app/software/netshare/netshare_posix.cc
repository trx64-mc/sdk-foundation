#include "netshare_posix.h"
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include <stdlib.h>

namespace netshare {
namespace {
class PosixOs : public Os {
public:
    uint32_t now_ms()
    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
    }
    void *mutex_new() { pthread_mutex_t *m = new pthread_mutex_t; pthread_mutex_init(m, 0); return m; }
    void mutex_free(void *m) { pthread_mutex_destroy((pthread_mutex_t *)m); delete (pthread_mutex_t *)m; }
    void lock(void *m) { pthread_mutex_lock((pthread_mutex_t *)m); }
    void unlock(void *m) { pthread_mutex_unlock((pthread_mutex_t *)m); }
    void *cond_new()
    {
        pthread_cond_t *c = new pthread_cond_t;
        pthread_condattr_t a;
        pthread_condattr_init(&a);
#ifndef __APPLE__
        pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
#endif
        pthread_cond_init(c, &a);
        return c;
    }
    void cond_free(void *c) { pthread_cond_destroy((pthread_cond_t *)c); delete (pthread_cond_t *)c; }
    bool cond_wait(void *c, void *m, uint32_t ms)
    {
        struct timespec ts;
#ifdef __APPLE__
        struct timespec rel;
        rel.tv_sec = ms / 1000;
        rel.tv_nsec = (ms % 1000) * 1000000L;
        return pthread_cond_timedwait_relative_np((pthread_cond_t *)c, (pthread_mutex_t *)m, &rel) == 0;
#else
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ts.tv_sec += ms / 1000;
        ts.tv_nsec += (ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        return pthread_cond_timedwait((pthread_cond_t *)c, (pthread_mutex_t *)m, &ts) == 0;
#endif
    }
    void cond_broadcast(void *c) { pthread_cond_broadcast((pthread_cond_t *)c); }
    bool thread_start(void (*fn)(void *), void *arg, uint32_t)
    {
        struct A { void (*fn)(void *); void *arg; };
        A *a = new A{ fn, arg };
        pthread_t t;
        if (pthread_create(&t, 0, [](void *p) -> void * { A *a = (A *)p; void (*f)(void *) = a->fn; void *ar = a->arg; delete a; f(ar); return 0; }, a)) {
            delete a;
            return false;
        }
        pthread_detach(t);
        return true;
    }
};
}   // namespace

Os *posix_os()
{
    static PosixOs os;
    return &os;
}
}   // namespace netshare
