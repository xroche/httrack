/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 1998 Xavier Roche and other contributors

SPDX-License-Identifier: GPL-3.0-or-later

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <http://www.gnu.org/licenses/>.

Ethical use: we kindly ask that you NOT use this software to harvest email
addresses or to collect any other private information about people. Doing so
would dishonor our work and waste the many hours we have spent on it.

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: Threads                                                */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTS_DEFTHREAD
#define HTS_DEFTHREAD

#include "htsglobal.h"
#include "httrack-library.h"
#ifndef _WIN32
#include <pthread.h>
#endif
#include "htswin32.h"

#ifdef _WIN32
struct htsmutex_s {
  HANDLE handle;
};
#else /* #ifdef _WIN32 */
struct htsmutex_s {
  pthread_mutex_t handle;
};
#endif /* #ifdef _WIN32 */

/* Gives a static variable one copy per thread. */
#if defined(_MSC_VER)
#define HTS_THREAD_LOCAL __declspec(thread)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define HTS_THREAD_LOCAL _Thread_local
#else
#define HTS_THREAD_LOCAL __thread
#endif

/* Publish an int another thread polls, and observe one. A plain store and load
   carry no ordering. The compiler, or arm64 hardware, may move the payload
   after the flag and leave a reader with stale data. An aligned 32-bit access
   never tears, so only the ordering needs saying. */
static inline HTS_UNUSED void hts_store_release_int(volatile int *dst,
                                                    int value) {
#ifdef _MSC_VER
  MemoryBarrier();
  *(volatile int *) dst = value;
#else
  __atomic_store_n(dst, value, __ATOMIC_RELEASE);
#endif
}

static inline HTS_UNUSED int hts_load_acquire_int(const volatile int *src) {
#ifdef _MSC_VER
  const int value = *(const volatile int *) src;

  MemoryBarrier();
  return value;
#else
  return __atomic_load_n(src, __ATOMIC_ACQUIRE);
#endif
}

/* Set *dst to desired if it holds expected, and return whether it did. It takes
   no lock, so a signal handler may call it. */
static inline HTS_UNUSED hts_boolean hts_cas_int(volatile int *dst,
                                                 int expected, int desired) {
#ifdef _MSC_VER
  return InterlockedCompareExchange((volatile LONG *) dst, desired, expected) ==
         expected;
#else
  return __atomic_compare_exchange_n(dst, &expected, desired, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
#endif
}

/* Record a stop in exit_xh, unless a fault already set -1 there. A signal
   handler may call it. */
static inline HTS_UNUSED void hts_note_stop(volatile int *exit_xh) {
  (void) hts_cas_int(exit_xh, 0, 1);
}

/* Raise *dst to at least value, never lowering it, and return what it held
   before. It takes no lock, so a signal handler may call it. */
static inline HTS_UNUSED int hts_raise_int(volatile int *dst, int value) {
  int cur;

  do {
    cur = hts_load_acquire_int(dst);
  } while (cur < value && !hts_cas_int(dst, cur, value));
  return cur;
}

/* Add one to a counter other threads also update, and return its new value. */
static inline HTS_UNUSED int hts_increment_int(volatile int *dst) {
#ifdef _MSC_VER
  return (int) InterlockedIncrement((volatile LONG *) dst);
#else
  return __atomic_add_fetch(dst, 1, __ATOMIC_RELAXED);
#endif
}

/* Add delta to a counter other threads also update, and return its new value.
 */
static inline HTS_UNUSED int hts_add_int(volatile int *dst, int delta) {
#ifdef _MSC_VER
  return (int) InterlockedExchangeAdd((volatile LONG *) dst, delta) + delta;
#else
  return __atomic_add_fetch(dst, delta, __ATOMIC_RELAXED);
#endif
}

/* Relaxed atomic access to a 64-bit counter that another thread updates, such
   as an FTP slot's byte count. 32-bit non-MSVC hosts get a plain access, which
   can tear, because a 64-bit atomic there may need libatomic. */
#if defined(_MSC_VER) ||                                                       \
    (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8)
#define HTS_LLINT_ATOMIC 1
#endif

static inline HTS_UNUSED LLint
hts_load_relaxed_llint(const volatile LLint *src) {
#ifdef _MSC_VER
  return InterlockedCompareExchange64((volatile LONG64 *) src, 0, 0);
#elif defined(HTS_LLINT_ATOMIC)
  return __atomic_load_n(src, __ATOMIC_RELAXED);
#else
  return *src;
#endif
}

static inline HTS_UNUSED void hts_store_relaxed_llint(volatile LLint *dst,
                                                      LLint value) {
#ifdef _MSC_VER
  InterlockedExchange64((volatile LONG64 *) dst, value);
#elif defined(HTS_LLINT_ATOMIC)
  __atomic_store_n(dst, value, __ATOMIC_RELAXED);
#else
  *dst = value;
#endif
}

/* Read a lock hts_mutexlock() may be publishing, as the acquire matching its
   release compare-and-swap. arm64 reorders such loads. */
static inline HTS_UNUSED htsmutex hts_load_acquire_mutex(htsmutex *src) {
#ifdef _MSC_VER
  /* Every lock runs this, so use a plain volatile read, with a fence only on
     ARM. On x86 the dependent read of the lock body keeps the order. */
  htsmutex const value = *(htsmutex volatile *) src;

#if defined(_M_ARM) || defined(_M_ARM64)
  MemoryBarrier();
#endif
  return value;
#else
  return __atomic_load_n(src, __ATOMIC_ACQUIRE);
#endif
}

/* Also runs 'tail(arg)' on the worker once the body is over, and only when this
   returns 0. A thread runner (see hts_set_thread_runner()) that recovers from a
   fault returns without running the rest of the body, so cleanup the engine
   needs goes here. Not exported, because no caller outside the library spawns a
   worker. */
HTS_CHECK_RESULT int hts_newthread_tail(void (*fun)(void *arg), void *arg,
                                        void (*tail)(void *arg));

/* HTS_TRUE where a thread runner recovered from a fault, so a worker stopped
   halfway through its body. Read on the crawl thread, which turns it into a
   stop in back_check_worker_fault(). */
hts_boolean hts_worker_faulted(void);
/* Forget any fault, and take the next round so that a worker an earlier mirror
   abandoned cannot abort this one. Called by a mirror as it starts. */
void hts_worker_fault_clear(void);

#ifdef HTS_INTERNAL_BYTECODE
/* Thread initialization */
void htsthread_init(void);
void htsthread_uninit(void);
/* Does the thread-count lock exist? It is built on first use. */
hts_boolean htsthread_lock_live(void);
#endif

#endif
