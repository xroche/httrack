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
/* File: httrack.c subroutines:                                 */
/*       cache system (index and stores files in cache)         */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSCACHE_DEFH
#define HTSCACHE_DEFH

/* Cache key: url_adr followed by url_fil, each lien_back-sized. Write, index
   load and lookup must hold it whole, or a clipped key aliases another. */
#define CACHE_KEY_SIZE (HTS_URLMAXSIZE * 4)
/* The ZIP entry name is the key behind a "http://" the index load strips. */
#define CACHE_ENTRYNAME_SIZE (CACHE_KEY_SIZE + 8)

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

#include "htsglobal.h"
#include "htszlib.h" /* zipFile */
#include "htsbuf.h"

#include <stdlib.h>

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
typedef struct httrackp httrackp;
#endif
#ifndef HTS_DEF_FWSTRUCT_cache_back
#define HTS_DEF_FWSTRUCT_cache_back
typedef struct cache_back cache_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_htsblk
#define HTS_DEF_FWSTRUCT_htsblk
typedef struct htsblk htsblk;
#endif

/* Writes adr then fil into key, adding no '/'. Returns FALSE and empties key
   if they do not fit. */
HTS_CHECK_RESULT hts_boolean cache_url_key(hts_buf key, const char *adr,
                                           const char *fil);

/* Drop the status cache_mayadd() remembered for adr+fil, so that the next
   request for it goes out. */
void cache_forget_test(cache_back *cache, const char *adr, const char *fil);

// cache
void cache_mayadd(httrackp * opt, cache_back * cache, htsblk * r,
                  const char *url_adr, const char *url_fil,
                  const char *url_save);
void cache_add(httrackp * opt, cache_back * cache, const htsblk * r,
               const char *url_adr, const char *url_fil, const char *url_save,
               int all_in_cache, const char *path_prefix);
/* location, when its p is not NULL, gets the cached Location clipped to fit. */
htsblk cache_read(httrackp *opt, cache_back *cache, const char *adr,
                  const char *fil, const char *save, hts_buf location);
/* Re-store the previous entry of a link this run failed to fetch, so the next
   run keeps its save name (#1421). `url_save` is the copy on disk. */
void cache_keep_previous(httrackp *opt, cache_back *cache, const char *url_adr,
                         const char *url_fil, const char *url_save);
/* May the kept copy saved as PREV in the last mirror take the name TO? Not
   when another link of this run is saved under PREV. */
HTS_CHECK_RESULT hts_boolean hts_kept_may_move(const httrackp *opt,
                                               const char *prev,
                                               const char *to);
/* Move a kept copy from FROM to TO on update, making TO's folder. Call only
   after hts_kept_may_move(). Replaces a file at TO. Did it move? */
HTS_CHECK_RESULT hts_boolean hts_move_kept(httrackp *opt, const char *from,
                                           const char *to);
htsblk cache_read_ro(httrackp *opt, cache_back *cache, const char *adr,
                     const char *fil, const char *save, hts_buf location);
/* Like cache_read, but also yields broken and kept entries (#1421). Optional
   return_save and return_location get the save name and Location. Read
   return_location, not r.location. adr and headers are NULL: nothing to free.
   Both start empty, and a save name too long for return_save fails the read. */
htsblk cache_read_including_broken(httrackp *opt, cache_back *cache,
                                   const char *adr, const char *fil,
                                   hts_buf return_save,
                                   hts_buf return_location);
/* Does the previous run's cache index hold an entry of host, a bare host[:port]
   as jump_identification_const() gives it? With no index entry at all, the
   answer is yes. */
HTS_CHECK_RESULT hts_boolean cache_may_hold_host(cache_back *cache,
                                                 const char *host);
/* Is the body of adr/fil's cache entry a file on disk rather than in the zip?
   return_save gets the file's cached name; a read of the body falls back to
   the target name when that file is gone. */
HTS_CHECK_RESULT hts_boolean cache_body_on_disk(httrackp *opt,
                                                cache_back *cache,
                                                const char *adr,
                                                const char *fil,
                                                hts_buf return_save);
htsblk cache_readex(httrackp *opt, cache_back *cache, const char *adr,
                    const char *fil, const char *save, hts_buf location,
                    hts_buf return_save, int readonly);
/* Read the cache entry of adr/fil into r, saving nothing. Was it there? */
HTS_CHECK_RESULT hts_boolean cache_header(httrackp *opt, cache_back *cache,
                                          const char *adr, const char *fil,
                                          htsblk *r);
void cache_init(cache_back * cache, httrackp * opt);

/* Recover the damaged cache at name into hts-cache/repair.zip and move it over
   name, storing what was recovered in *entries and *bytes. Returns NULL on
   success, else a reason the caller reports: a recovery that is empty or does
   not open never replaces the cache, and neither does one that cannot be moved
   into place (#786, #824). Note: utf-8. */
HTS_CHECK_RESULT const char *cache_repair(httrackp *opt, const char *name,
                                          unsigned long *entries,
                                          unsigned long *bytes);

/* Which hts-cache/ generation (new.* vs old.*) is authoritative. */
typedef enum {
  CACHE_RECONCILE_PROMOTE,     /* no new cache: promote the old generation */
  CACHE_RECONCILE_INTERRUPTED, /* aborted run: keep the larger generation */
  CACHE_RECONCILE_ROLLBACK     /* nothing transferred: restore the old one */
} hts_cache_reconcile_mode;

/* Reconcile the on-disk cache generations according to mode; a no-op when
   the involved files are absent. */
void hts_cache_reconcile(httrackp *opt, hts_cache_reconcile_mode mode);

/* Capacity of the per-entry header block cache_add builds; the self-test
   asserts the writer stays inside it, so both must move together. */
#define CACHE_HEADERS_SIZE 8192

/* Consecutive entry write failures before the cache stream is declared dead. */
#define CACHE_MAX_WRITE_FAILURES 8

/* Fail r with "<what>: <strerror(err)>", clipped into r->msg. */
void cache_read_failed(htsblk *r, const char *what, int err);

/* cache_zip_store_stream() status: the source file read failed, as opposed to
   any zip-side error, which comes back as its own Z_* code. */
#define CACHE_ZIP_READ_ERROR (-1000)
int cache_zip_store_stream(zipFile zf, FILE *fp);

#endif

/* Read a whole file into a freshly malloc'd, NUL-terminated buffer the caller
   frees with freet(), or NULL (readfile_or substitutes defaultdata). Bytes are
   not transcoded, readfile_utf8 only takes a UTF-8 path, and *size, when
   non-NULL, gets the byte count without the NUL. */
HTS_OWNED char *readfile2(const char *fil, LLint *size);

/* readfile2() refusing a body too large for the int indexes downstream, on the
   same stat that sizes the read: a caller checking the size itself would leave
   a window for the file to grow. NULL when it does not fit. "fil" is UTF-8,
   as a mirror path is. */
HTS_OWNED char *readfile2_inmem(const char *fil, LLint *size);

HTS_OWNED char *readfile_utf8(const char *fil);

HTS_OWNED char *readfile2_utf8(const char *fil, LLint *size);

HTS_OWNED char *readfile_or(const char *fil, const char *defaultdata);

#endif
