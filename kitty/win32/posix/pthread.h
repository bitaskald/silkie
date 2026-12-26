/*
 * pthread.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Threads, mutexes and condition variables on Win32 primitives. Mutexes are
 * slim reader/writer locks used exclusively, which like default pthread
 * mutexes are not recursive; condition variables are CONDITION_VARIABLEs.
 * Both are a single pointer that is zero when unlocked/unused, so they are
 * declared here without <windows.h> and can be initialized statically.
 */

#pragma once
#include "_kitty_posix.h"

typedef struct kitty_pthread *pthread_t;
typedef struct {
    void *opaque;
} pthread_mutex_t;
typedef struct {
    void *opaque;
} pthread_cond_t;
typedef struct {
    void *opaque;
} pthread_once_t;
typedef unsigned long pthread_key_t;
typedef struct {
    int detachstate;
    size_t stacksize;
} pthread_attr_t;
typedef struct {
    int type;
} pthread_mutexattr_t;
typedef struct {
    int unused;
} pthread_condattr_t;
struct sched_param {
    int sched_priority;
};

#define PTHREAD_MUTEX_INITIALIZER {0}
#define PTHREAD_COND_INITIALIZER {0}
#define PTHREAD_ONCE_INIT {0}
#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_DEFAULT 0
#define SCHED_OTHER 0
#define SCHED_IDLE 5

KITTY_POSIX_API int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*start)(void *), void *arg);
KITTY_POSIX_API int pthread_join(pthread_t thread, void **retval);
KITTY_POSIX_API int pthread_detach(pthread_t thread);
KITTY_POSIX_API pthread_t pthread_self(void);
KITTY_POSIX_API int pthread_equal(pthread_t a, pthread_t b);
KITTY_POSIX_API int pthread_setname_np(pthread_t thread, const char *name);
KITTY_POSIX_API int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param *param);

KITTY_POSIX_API int pthread_attr_init(pthread_attr_t *attr);
KITTY_POSIX_API int pthread_attr_destroy(pthread_attr_t *attr);
KITTY_POSIX_API int pthread_attr_setdetachstate(pthread_attr_t *attr, int state);
KITTY_POSIX_API int pthread_attr_setstacksize(pthread_attr_t *attr, size_t size);

KITTY_POSIX_API int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr);
KITTY_POSIX_API int pthread_mutex_destroy(pthread_mutex_t *m);
KITTY_POSIX_API int pthread_mutex_lock(pthread_mutex_t *m);
KITTY_POSIX_API int pthread_mutex_trylock(pthread_mutex_t *m);
KITTY_POSIX_API int pthread_mutex_unlock(pthread_mutex_t *m);
KITTY_POSIX_API int pthread_mutexattr_init(pthread_mutexattr_t *a);
KITTY_POSIX_API int pthread_mutexattr_destroy(pthread_mutexattr_t *a);
KITTY_POSIX_API int pthread_mutexattr_settype(pthread_mutexattr_t *a, int type);

KITTY_POSIX_API int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr);
KITTY_POSIX_API int pthread_cond_destroy(pthread_cond_t *c);
KITTY_POSIX_API int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
KITTY_POSIX_API int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abstime);
KITTY_POSIX_API int pthread_cond_signal(pthread_cond_t *c);
KITTY_POSIX_API int pthread_cond_broadcast(pthread_cond_t *c);

KITTY_POSIX_API int pthread_once(pthread_once_t *once, void (*fn)(void));

KITTY_POSIX_API int pthread_key_create(pthread_key_t *key, void (*destructor)(void *));
KITTY_POSIX_API int pthread_key_delete(pthread_key_t key);
KITTY_POSIX_API void *pthread_getspecific(pthread_key_t key);
KITTY_POSIX_API int pthread_setspecific(pthread_key_t key, const void *value);
