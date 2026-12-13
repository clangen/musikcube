#ifndef MUSIKCORE_EXAMPLE_WAKEUP_H
#define MUSIKCORE_EXAMPLE_WAKEUP_H

#include <musikcore/context.h>

/* remember a wakeup even if it arrives before the main thread starts waiting.
one signal is enough because `mc_context_dispatch()` runs all ready callbacks. */
#ifdef _WIN32
#include <windows.h>

static SRWLOCK wakeup_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE wakeup_condition = CONDITION_VARIABLE_INIT;
static bool wakeup_pending = false;

static void MC_CALL wake_main_thread(void* unused) {
    (void)unused;
    AcquireSRWLockExclusive(&wakeup_lock);
    wakeup_pending = true;
    WakeConditionVariable(&wakeup_condition);
    ReleaseSRWLockExclusive(&wakeup_lock);
}

static void wait_for_work(void) {
    AcquireSRWLockExclusive(&wakeup_lock);
    while (!wakeup_pending) {
        SleepConditionVariableSRW(&wakeup_condition, &wakeup_lock, INFINITE, 0);
    }
    wakeup_pending = false;
    ReleaseSRWLockExclusive(&wakeup_lock);
}

#else
#include <pthread.h>

static pthread_mutex_t wakeup_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wakeup_condition = PTHREAD_COND_INITIALIZER;
static bool wakeup_pending = false;

static void MC_CALL wake_main_thread(void* unused) {
    (void)unused;
    pthread_mutex_lock(&wakeup_lock);
    wakeup_pending = true;
    pthread_cond_signal(&wakeup_condition);
    pthread_mutex_unlock(&wakeup_lock);
}

static void wait_for_work(void) {
    pthread_mutex_lock(&wakeup_lock);
    while (!wakeup_pending) {
        pthread_cond_wait(&wakeup_condition, &wakeup_lock);
    }
    wakeup_pending = false;
    pthread_mutex_unlock(&wakeup_lock);
}
#endif

#endif
