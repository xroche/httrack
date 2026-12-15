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
/* File: Basic definitions                                      */
/*       Used in .c files for basic (malloc() ..) definitions   */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTS_BASICH
#define HTS_BASICH

#ifdef __cplusplus
extern "C" {
#endif

#include "htsglobal.h"
#include "htsstrings.h"
#include "htssafe.h"
#include "htsctype.h"

#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <unistd.h>
#endif
#include <sys/types.h>
#include <sys/stat.h>

#ifndef _WIN32
#include <dlfcn.h>
#endif

#include <errno.h>

#ifdef _WIN32
#else
#include <fcntl.h>
#endif
#include <assert.h>

/* Marks a function whose unsigned arithmetic wraps modulo 2^N on purpose, such
   as a hash. gcc has no unsigned-overflow check and warns on the name, so this
   asks clang only. */
#if defined(__clang__)
#define HTS_WRAPS __attribute__((no_sanitize("unsigned-integer-overflow")))
#else
#define HTS_WRAPS
#endif

/* Typed min/max: each argument is evaluated once, at the named type. */
static HTS_INLINE HTS_UNUSED int hts_min_int(int a, int b) {
  return a < b ? a : b;
}

static HTS_INLINE HTS_UNUSED int hts_max_int(int a, int b) {
  return a > b ? a : b;
}

static HTS_INLINE HTS_UNUSED size_t hts_min_size(size_t a, size_t b) {
  return a < b ? a : b;
}

static HTS_INLINE HTS_UNUSED size_t hts_max_size(size_t a, size_t b) {
  return a > b ? a : b;
}

static HTS_INLINE HTS_UNUSED int64_t hts_min_i64(int64_t a, int64_t b) {
  return a < b ? a : b;
}

static HTS_INLINE HTS_UNUSED int64_t hts_max_i64(int64_t a, int64_t b) {
  return a > b ? a : b;
}

#ifndef _WIN32
#undef Sleep

/* Win32 Sleep() for POSIX, in milliseconds. */
static HTS_INLINE HTS_UNUSED void Sleep(int ms) {
  if (ms % 1000 != 0)
    usleep((ms % 1000) * 1000);
  if (ms / 1000 != 0)
    sleep(ms / 1000);
}
#endif

/* Older names for the htsctype.h helpers. streql: case-insensitive equality of
   two chars. */
#define hichar(a) hts_toupper(a)
#define lochar(a) hts_tolower(a)

#define streql(a,b) (hichar(a)==hichar(b))

#define isUpperLetter(a) hts_isupper(a)

/* Created in the output directory to ask a running engine to stop and keep
   its work; Windows, which has no cross-process SIGTERM, has no other way. */
#define HTS_ABORT_LOCKNAME "hts-abort.lock"

/* Created in the output directory to ask a running engine to pause. The engine
   answers with hts-paused.lock, and deleting that one resumes the mirror. */
#define HTS_PAUSE_LOCKNAME "hts-stop.lock"

/* Library-internal only (engine translation units that define
   HTS_INTERNAL_BYTECODE); not part of the consumer surface. */
#ifdef HTS_INTERNAL_BYTECODE

/* Resolve a symbol in an already-loaded dynamic module. */
#ifdef _WIN32
#define DynamicGet(handle, sym) GetProcAddress(handle, sym)
#else
#define DynamicGet(handle, sym) dlsym(handle, sym)
#endif

#endif

#ifdef __cplusplus
}
#endif

#endif
