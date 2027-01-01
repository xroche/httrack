/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 2026 Xavier Roche and other contributors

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
/* File: htsselftest_util.h                                     */
/*       fixtures several self-test files share                 */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSSELFTEST_UTIL_DEFH
#define HTSSELFTEST_UTIL_DEFH

#include "htsglobal.h"
#include "htscore.h"
#include "htsfetch.h"
#include <stdint.h>

#ifdef HTS_INTERNAL_BYTECODE

/* Set var to 1 and print the failing file, line and msg when cond holds no
   more. */
#define ST_CHECK_MSG(var, cond, msg)                                           \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                 \
      (var) = 1;                                                               \
    }                                                                          \
  } while (0)

/* Works like ST_CHECK_MSG, with the condition as its message. */
#define ST_CHECK(var, cond) ST_CHECK_MSG(var, cond, #cond)

/* Same, with the failure condition spelled out. */
#define ST_FAIL_IF(var, bad) ST_CHECK(var, !(bad))
#define ST_FAIL_IF_MSG(var, bad, msg) ST_CHECK_MSG(var, !(bad), msg)

/* Decode arg ("hex:FFD8.." or literal text) into buf, clipped and
   NUL-terminated, and return its length. */
size_t st_decode_body(const char *arg, hts_buf buf);

/* Write data to path, replacing it. Abort when that fails. */
void st_put_file(const char *path, hts_span data);

/* Stamp PATH at SEC plus NSEC, both in the units hts_file_mtime() reports, so
   the caller reads SEC back rather than taking it from a clock. False on
   failure, and NSEC is dropped where this build has no sub-second call. */
HTS_CHECK_RESULT hts_boolean st_stamp_ns(const char *path, int64_t sec,
                                         int32_t nsec);

/* Make path a sparse file of size bytes, replacing it. Return 0, or the errno
   of the failure. */
int st_sparse_file(const char *path, LLint size);

/* Copy the file at path into buf, clipped to fit. buf holds "" when the file
   cannot be read. */
void st_read_file(const char *path, hts_buf buf);

/* Read the whole file at path into a heap buffer, NUL-terminated, and set *len.
   Return NULL when it cannot be read. The caller frees it with freet(). */
HTS_OWNED char *st_slurp(const char *path, size_t *len);

/* Same as st_slurp, but path is in the system charset (not UTF-8 on Windows).
 */
HTS_OWNED char *st_slurp_ansi(const char *path, size_t *len);

/* Set *dest to the Sec-Fetch-Dest named name, "empty" being UNKNOWN. Return
   HTS_FALSE, after complaining, when name is no destination. */
HTS_CHECK_RESULT hts_boolean st_dest_of(const char *name, int *dest);

/* Set *family to the browser family named name ("none", "chrome" or
   "firefox"). Return HTS_FALSE, after complaining, for any other name. */
HTS_CHECK_RESULT hts_boolean st_family_of(const char *name,
                                          hts_browser_family *family);

/* Return the name st_family_of() reads for family. */
const char *st_family_name(hts_browser_family family);

/* The enum name of r, as "BAD_VALUE", for a self-test to print. */
const char *st_live_result_name(hts_live_result r);

// é and 中 in UTF-8: the charset axis of the long-path tests (#630).
#define ST_NONASCII "\xC3\xA9\xE4\xB8\xAD"

// Headroom st_mkdeep keeps for one more segment plus the caller's leaf name,
// the longest of which is direnum's "/\xE4\xB8\xAD-deux.bin".
#define ST_LEAF_ROOM 64

/* The wiring hts_mirror() gives the naming path. */
void st_mirror_wiring(httrackp *opt, struct_back **sback, hash_struct *hash,
                      hts_boolean backing);

/* Frees what st_mirror_wiring took, so a self-test can run under LeakSanitizer.
 */
void st_mirror_wiring_free(httrackp *opt, cache_back *cache,
                           struct_back **sback, hash_struct *hash);

/* Everything a cache_back holds, freed; safe to call twice. */
void st_cache_close(httrackp *opt, cache_back *cache);

/* mkdir `path`, tolerating one that exists; HTS_FALSE after complaining. */
HTS_CHECK_RESULT hts_boolean st_mkdir_at(const char *path, size_t n,
                                         const char *who);

/* Connect sv[0] and sv[1] over loopback, since Windows has no socketpair().
   A non-zero bufsize pins both buffers, the receive one before connect() so
   the window starts small. HTS_FALSE leaves nothing open. */
HTS_CHECK_RESULT hts_boolean st_socketpair_sized(T_SOC sv[2], int bufsize);

/* st_socketpair_sized() with the system's buffer sizes. */
HTS_CHECK_RESULT hts_boolean st_socketpair(T_SOC sv[2]);

/* Print "<label>: FAIL" if err is non-zero, else "<label>: OK", and return err
   as the self-test exit code. */
int st_verdict(const char *label, int err);

/* A sized-output buffer: cap bytes the callee may write, then
   ST_SIZED_GUARD bytes of a non-zero canary. Starts as "". Free with freet().
 */
#define ST_SIZED_GUARD 16
HTS_OWNED char *st_sized_alloc(size_t cap);

/* Is the canary past buf[cap] untouched? */
HTS_CHECK_RESULT hts_boolean st_sized_guard_ok(const char *buf, size_t cap);

/* Does buf hold want clipped to cap - 1 bytes, with the canary untouched? */
HTS_CHECK_RESULT hts_boolean st_sized_clip_ok(const char *buf, size_t cap,
                                              const char *want);

/* UTF-16 units s costs, which is what Windows measures MAX_PATH in. */
size_t st_utf16_units(hts_span s);

/* Print s to stdout with each control byte, high byte and backslash as an
   escape, so Windows text mode cannot rewrite it. */
void st_print_escaped(hts_span s);

/* Build a tree under `dir` whose deepest path clears MAX_PATH; 0 on failure.
 *baselen is where teardown must stop, and is written on every path. */
size_t st_mkdeep(hts_buf buf, const char *dir, const char *nseg,
                 const char *who, size_t *baselen);

/* These are the tallies of a self-test that sweeps a parser over many
   inputs. */
typedef struct {
  unsigned long cases;
  unsigned long failures;
} parsediff_stats;

/* Count a mismatch on IN, and print the first 20 of them. */
void parsediff_fail(parsediff_stats *st, const char *site, const char *in,
                    const char *arg, const char *old, const char *cur);

/* Return a malloct'd run of N copies of C, which the caller frees. */
HTS_OWNED char *parsediff_run(char c, size_t n);

/* Append to OUT up to MAXTOK - 1 tokens drawn from ALPHABET by the LCG SEED. */
void parsediff_random(String *out, uint32_t *seed, const char *const *alphabet,
                      size_t nalpha, int maxtok);

#endif

#endif
