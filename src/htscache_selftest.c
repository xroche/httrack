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
/* File: htscache_selftest.c subroutines:                       */
/*       in-process self-test for the (ZIP) cache subsystem      */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* Drives the public cache API (cache_init / cache_add / cache_readex)
   through a create -> read -> update cycle on a real on-disk ZIP cache,
   asserting every header field and the (binary-safe) body round-trips.
   Besides a few hand-crafted edge cases it stores a few thousand entries
   (index/lookup scale) and a handful of large compressible/incompressible
   bodies (zlib deflate/inflate). Reached via `httrack -#A <dir>`. */

#include "htsselftest_int.h"
#include "htscachecodec.h"

#include <errno.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <limits.h>
#include <stdio.h>
#include <string.h>
#ifdef __GLIBC__
#include <malloc.h> /* mallopt, to pin the mmap threshold */
#endif

#define SELFTEST_VOLUME 3000 /* number of small entries in the scale pass */

/* prefix on assertion failures; set per entry point (-#A vs -#B) */
static const char *selftest_tag = "cache-selftest";

/* Open a cache session. A write session (ro=0) rotates new.zip -> old.zip and
   opens a fresh new.zip; a read session (ro=1) opens new.zip in place. */
static void selftest_open(cache_back *cache, httrackp *opt, int ro) {
  memset(cache, 0, sizeof(*cache));
  cache->type = 1;
  cache->log = stderr;
  cache->errlog = stderr;
  cache->hashtable = coucal_new(0);
  cache->ro = ro;
  cache_init(cache, opt);
}

static void selftest_open_for_write(cache_back *cache, httrackp *opt) {
  selftest_open(cache, opt, 0);
}

static void selftest_open_for_read(cache_back *cache, httrackp *opt) {
  selftest_open(cache, opt, 1);
}

static void selftest_close(cache_back *cache) {
  if (cache->zipOutput != NULL) {
    zipClose(cache->zipOutput,
             "Created by HTTrack Website Copier (cache self-test)");
    cache->zipOutput = NULL;
  }
  if (cache->zipInput != NULL) {
    unzClose(cache->zipInput);
    cache->zipInput = NULL;
  }
  /* coucal_delete() logs its stats at info level, hidden unless HTS_LOG */
  coucal_delete(&cache->hashtable);
  coucal_delete(&cache->cached_tests);
  coucal_delete(&cache->kept);
}

/* Store one entry; the body is copied so callers may pass const data. */
static void store_entry(httrackp *opt, cache_back *cache, const char *adr,
                        const char *fil, const char *save, int statuscode,
                        const char *msg, const char *contenttype,
                        const char *charset, const char *lastmodified,
                        const char *etag, const char *location,
                        const char *cdispo, hts_span body) {
  htsblk r;
  char locbuf[HTS_LOCATION_SIZE];
  char *bodycopy = NULL;

  hts_init_htsblk(&r);
  r.statuscode = statuscode;
  r.size = (LLint) body.len;
  strcpybuff(r.msg, msg);
  strcpybuff(r.contenttype, contenttype);
  strcpybuff(r.charset, charset);
  strcpybuff(r.lastmodified, lastmodified);
  strcpybuff(r.etag, etag);
  strcpybuff(r.cdispo, cdispo);
  strcpybuff(locbuf, location);
  r.location = locbuf;
  r.is_write = 0;
  /* an empty body must be NULL: cache_add rejects non-NULL with size 0 */
  if (body.len != 0) {
    bodycopy = malloct(body.len);
    memcpy(bodycopy, body.p, body.len);
    r.adr = bodycopy;
  }
  /* all_in_cache=1: body stays in the ZIP, so reads never need a disk file */
  cache_add(opt, cache, &r, adr, fil, save, 1, NULL);
  if (bodycopy != NULL) {
    freet(bodycopy);
  }
}

/* Report a read-back field that differs from `want`. Returns 1 if so. */
static int field_differs(const char *adr, const char *fil, const char *name,
                         const char *got, const char *want) {
  if (strcmp(got, want) == 0)
    return 0;
  fprintf(stderr, "%s: %s%s: %s is '%s', expected '%s'\n", selftest_tag, adr,
          fil, name, got, want);
  return 1;
}

/* Read one entry back and check every field. Returns the mismatch count. */
static int check_entry(httrackp *opt, cache_back *cache, const char *adr,
                       const char *fil, int statuscode, const char *msg,
                       const char *contenttype, const char *charset,
                       const char *lastmodified, const char *etag,
                       const char *location, const char *cdispo,
                       hts_span body) {
  int fail = 0;
  char *locbuf = malloct(HTS_LOCATION_SIZE);
  htsblk r;

  locbuf[0] = '\0';
  /* readonly=1: pure read, no rename/disk-write decision logic */
  r = cache_read_ro(opt, cache, adr, fil, "",
                    hts_buf_at(locbuf, HTS_LOCATION_SIZE));

  if (r.statuscode != statuscode) {
    fprintf(stderr, "%s: %s%s: statuscode is %d, expected %d\n", selftest_tag,
            adr, fil, r.statuscode, statuscode);
    fail++;
  }
  fail += field_differs(adr, fil, "r.msg", r.msg, msg);
  fail += field_differs(adr, fil, "r.contenttype", r.contenttype, contenttype);
  fail += field_differs(adr, fil, "r.charset", r.charset, charset);
  fail +=
      field_differs(adr, fil, "r.lastmodified", r.lastmodified, lastmodified);
  fail += field_differs(adr, fil, "r.etag", r.etag, etag);
  fail += field_differs(adr, fil, "locbuf", locbuf, location);
  fail += field_differs(adr, fil, "r.cdispo", r.cdispo, cdispo);

  if (r.size != (LLint) body.len) {
    fprintf(stderr, "%s: %s%s: size is " LLintP ", expected %d\n", selftest_tag,
            adr, fil, (LLint) r.size, (int) body.len);
    fail++;
  } else if (body.len != 0 &&
             (r.adr == NULL || memcmp(r.adr, body.p, body.len) != 0)) {
    fprintf(stderr, "%s: %s%s: body mismatch\n", selftest_tag, adr, fil);
    fail++;
  }

  /* loaded body must be NUL-terminated at [size] for cache_readex's strlen()
     consumers; buffer holds size + slack bytes so [size] is in bounds */
  if (r.adr != NULL && r.adr[r.size] != '\0') {
    fprintf(stderr, "%s: %s%s: body not NUL-terminated at [size]\n",
            selftest_tag, adr, fil);
    fail++;
  }

  if (r.adr != NULL) {
    freet(r.adr);
  }
  freet(locbuf);
  return fail;
}

/* Fill a body of the requested size. kind 0 is highly compressible (a short
   repeating pattern), kind 1 is incompressible (a deterministic PRNG), kind 2
   alternates the two -- together they exercise both deflate outcomes. */
static void gen_body(hts_buf buf, int kind) {
  unsigned int seed = 0x9e3779b1u ^ (unsigned int) buf.size;
  size_t j;

  for (j = 0; j < buf.size; j++) {
    if (kind == 0 || (kind == 2 && (j & 1) == 0)) {
      buf.p[j] = (char) ('A' + (j % 26));
    } else {
      seed = seed * 1103515245u + 12345u;
      buf.p[j] = (char) (seed >> 16);
    }
  }
}

/* cache_readex must load an X-In-Cache: 0 body from disk. */
static int disk_fallback_selftest(httrackp *opt) {
  int fail = 0;
  cache_back cache;
  htsblk r;
  char catbuff[HTS_URLMAXSIZE * 2];
  char *path;
  char *locbuf;
  FILE *fp;
  const char *const adr = "example.com";
  const char *const fil = "/blob.bin";
  char save[HTS_URLMAXSIZE * 2];
  /* no embedded NUL: were the read to leave this un-terminated, a later
     strlen() would run off the end (the bug this guards) */
  static const char body[] = "BINARY-on-disk-body-0123456789-no-trailing-nul";
  const size_t body_len = sizeof(body) - 1;

  /* a DOS-ified X-Save loses the path_html_utf8 prefix the reader matches on,
     and gets re-rooted as a pre-3.40 relative path; fconv() only on access */
  assertf(hts_path_join(HTS_BUF(save), StringBuff(opt->path_html_utf8),
                        "example.com/blob.bin"));

  /* write only the header (X-In-Cache: 0); the body stays on disk */
  selftest_open_for_write(&cache, opt);
  {
    htsblk w;
    char locw[4];
    char *bodycopy = malloct(body_len);

    hts_init_htsblk(&w);
    w.statuscode = 200;
    w.size = (LLint) body_len;
    strcpybuff(w.msg, "OK");
    strcpybuff(w.contenttype, "application/octet-stream");
    locw[0] = '\0';
    w.location = locw;
    w.is_write = 0;
    memcpy(bodycopy, body, body_len);
    w.adr = bodycopy;
    cache_add(opt, &cache, &w, adr, fil, save, 0 /* all_in_cache */, NULL);
    freet(bodycopy);
  }
  selftest_close(&cache);

  /* create the on-disk body where the reader will look for it */
  path = fconv(catbuff, sizeof(catbuff), save);
  (void) structcheck(path);
  fp = FOPEN(path, "wb");
  if (fp == NULL) {
    fprintf(stderr, "cache-selftest: disk-fallback: cannot create '%s'\n",
            path);
    return 1;
  }
  if (!hts_fwrite_exact(body, body_len, fp)) {
    fprintf(stderr, "cache-selftest: disk-fallback: short write to '%s'\n",
            path);
    fail++;
  }
  fclose(fp);

  /* read it back: takes the X-In-Cache: 0 disk-fallback branch */
  selftest_open_for_read(&cache, opt);
  locbuf = malloct(HTS_LOCATION_SIZE);
  locbuf[0] = '\0';
  r = cache_read_ro(opt, &cache, adr, fil, "",
                    hts_buf_at(locbuf, HTS_LOCATION_SIZE));
  if (r.statuscode != 200) {
    fprintf(stderr,
            "cache-selftest: disk-fallback: statuscode %d, expected 200"
            " (path not taken or read failed)\n",
            r.statuscode);
    fail++;
  }
  if (r.size != (LLint) body_len) {
    fprintf(stderr,
            "cache-selftest: disk-fallback: size " LLintP ", expected %d\n",
            (LLint) r.size, (int) body_len);
    fail++;
  } else if (r.adr == NULL || memcmp(r.adr, body, body_len) != 0) {
    fprintf(stderr, "cache-selftest: disk-fallback: body mismatch\n");
    fail++;
  }
  /* the loaded body must be NUL-terminated at [size] */
  if (r.adr != NULL && r.adr[r.size] != '\0') {
    fprintf(stderr, "cache-selftest: disk-fallback: body not NUL-terminated\n");
    fail++;
  }
  if (r.adr != NULL) {
    freet(r.adr);
  }
  freet(locbuf);
  selftest_close(&cache);
  return fail;
}

/* A cache miss sends cache_read_including_broken() to the serialized reference
   of an interrupted transfer, whose entry it then frees: what it returns must
   not point into that entry (#826). */
static int broken_ref_selftest(httrackp *opt) {
  int fail = 0;
  cache_back cache;
  lien_back *entry;
  htsblk r;
  char save[HTS_URLMAXSIZE * 2];
  const char *const adr = "example.com";
  const char *const fil = "/interrupted.html";
  static const char body[] = "<html><body>half a p";
  static const char headers[] =
      "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n";

  entry = calloct(1, sizeof(lien_back));
  strcpybuff(entry->url_adr, adr);
  strcpybuff(entry->url_fil, fil);
  assertf(hts_path_join(HTS_BUF(entry->url_sav),
                        StringBuff(opt->path_html_utf8),
                        "example.com/interrupted.html"));
  hts_init_htsblk(&entry->r);
  entry->r.statuscode = 200;
  entry->r.size = (LLint) (sizeof(body) - 1);
  strcpybuff(entry->r.msg, "OK");
  strcpybuff(entry->r.contenttype, "text/html");
  entry->r.location = entry->location_buffer;
  entry->r.adr = strdupt(body);
  entry->r.headers = strdupt(headers);
  if (back_serialize_ref(opt, entry) != 0) {
    fprintf(stderr, "%s: broken-ref: cannot write the reference\n",
            selftest_tag);
    fail++;
  }
  freet(entry->r.adr);
  freet(entry->r.headers);
  freet(entry);

  selftest_open_for_read(&cache, opt);
  save[0] = '\0';
  r = cache_read_including_broken(opt, &cache, adr, fil, HTS_BUF(save),
                                  hts_buf_none());
  selftest_close(&cache);

  if (r.statuscode != 200 || strcmp(r.contenttype, "text/html") != 0) {
    fprintf(stderr,
            "%s: broken-ref: statuscode %d type '%s', want 200/text/html"
            " (reference not read back)\n",
            selftest_tag, r.statuscode, r.contenttype);
    fail++;
  }
  if (strstr(save, "interrupted.html") == NULL) {
    fprintf(stderr, "%s: broken-ref: save name '%s' lost\n", selftest_tag,
            save);
    fail++;
  }
  /* the entry owned all three and is gone, so a non-NULL one is dangling */
  if (r.adr != NULL || r.headers != NULL || r.location != NULL) {
    fprintf(stderr,
            "%s: broken-ref: returned freed adr/headers/location"
            " (%p/%p/%p)\n",
            selftest_tag, (void *) r.adr, (void *) r.headers,
            (void *) r.location);
    fail++;
  }
  return fail;
}

typedef struct {
  size_t budget;  /**< bytes allowed through before writes start failing */
  int fail_errno; /**< errno set on the failing write (ENOSPC, EIO, ...) */
  int writes;     /**< zwrite call count, to detect re-entry into the stream */
  int fail_once;  /**< recover (unlimited budget) after the first failure */
  int truncates;  /**< ztruncate call count, to prove the rollback truncates */
  truncate64_file_func truncate; /**< the backend's own, NULL if it has none */
} writefail_inject;

/* zwrite that copies until the budget runs out, then fails with inj->fail_errno
   (the #174/#219 condition). Counts calls so the test can prove a flagged cache
   never re-enters the stream. */
static uLong selftest_failing_zwrite(voidpf opaque, voidpf stream,
                                     const void *buf, uLong size) {
  writefail_inject *inj = (writefail_inject *) opaque;

  inj->writes++;
  if (inj->budget >= (size_t) size) {
    inj->budget -= (size_t) size;
    return (uLong) fwrite(buf, 1, (size_t) size, (FILE *) stream);
  }
  if (inj->fail_once)
    inj->budget = (size_t) -1; /* the backend recovers after this failure */
  errno = inj->fail_errno;
  return 0; /* short write -> the minizip op returns an error */
}

/* Count the truncate the rolled-back entry goes through, then run it. */
static int ZCALLBACK selftest_counting_ztruncate(voidpf opaque, voidpf stream,
                                                 ZPOS64_T size) {
  writefail_inject *inj = (writefail_inject *) opaque;

  inj->truncates++;
  if (inj->truncate == NULL)
    return -1;
  return inj->truncate(opaque, stream, size);
}

/* Open a ZIP whose writes fail past inj->budget, so cache_add() hits an error.
   Without a truncate entry, a rollback can only rewind (#1402). */
static zipFile selftest_open_failing_zip(const char *path,
                                         writefail_inject *inj,
                                         hts_boolean truncatable) {
  zlib_filefunc64_def ff;

  hts_zip_filefunc64(&ff); /* real fopen/read/seek/close; ignores opaque */
  inj->truncate = truncatable ? ff.ztruncate64_file : NULL;
  ff.ztruncate64_file = truncatable ? selftest_counting_ztruncate : NULL;
  ff.zwrite_file = selftest_failing_zwrite;
  ff.opaque = inj;
  return zipOpen2_64(path, APPEND_STATUS_CREATE, NULL, &ff);
}

/* Store one octet-stream body into `cache` (all-in-cache, body in the ZIP). */
static void writefail_store(httrackp *opt, cache_back *cache, const char *fil,
                            hts_span body) {
  htsblk r;
  char locbuf[4];
  char *bodycopy = malloct(body.len);

  hts_init_htsblk(&r);
  r.statuscode = 200;
  r.size = (LLint) body.len;
  strcpybuff(r.msg, "OK");
  strcpybuff(r.contenttype, "application/octet-stream");
  locbuf[0] = '\0';
  r.location = locbuf;
  r.is_write = 0;
  memcpy(bodycopy, body.p, body.len);
  r.adr = bodycopy;
  cache_add(opt, cache, &r, "example.com", fil, "example.com/blob.bin", 1,
            NULL);
  freet(bodycopy);
}

/* Store an entry claiming a >2GB body; the degrade path never reads data. */
static void writefail_store_oversized(httrackp *opt, cache_back *cache,
                                      const char *fil, int is_write) {
  htsblk r;
  char locbuf[4];

  hts_init_htsblk(&r);
  r.statuscode = 200;
  r.size = (LLint) INT_MAX + 1;
  strcpybuff(r.msg, "OK");
  strcpybuff(r.contenttype, "application/octet-stream");
  locbuf[0] = '\0';
  r.location = locbuf;
  r.is_write = (short int) is_write;
  cache_add(opt, cache, &r, "example.com", fil, "example.com/big.bin", 1, NULL);
}

/* Read back `entryname`: extra field (cached headers) and body. Returns the
   body length, or -1 if the entry is absent or unreadable. */
static int writefail_read_entry(const char *path, const char *entryname,
                                hts_buf extra, hts_buf body) {
  unzFile z = unzOpen(path);
  int n = -1;

  if (z == NULL)
    return -1;
  if (unzLocateFile(z, entryname, 1) == UNZ_OK &&
      unzOpenCurrentFile(z) == UNZ_OK) {
    const int elen =
        unzGetLocalExtrafield(z, extra.p, (unsigned) (extra.size - 1));

    if (elen >= 0) {
      extra.p[elen] = '\0';
      n = unzReadCurrentFile(z, body.p, (unsigned) body.size);
    }
    unzCloseCurrentFile(z);
  }
  unzClose(z);
  return n;
}

/* A fatal errno or a failure streak stops the mirror with exit_xh=-1. An
   isolated or oversized failure drops the entry (#174, #219). */
static int cache_write_failure_selftest(httrackp *opt, const char *dir) {
  int fail = 0;
  char path[HTS_URLMAXSIZE];
  /* incompressible + big, so deflate flushes (and fails) mid-write, before
   * close */
  static const size_t body_len = 256 * 1024;
  char *body = malloct(body_len);
  int phase;

  gen_body(hts_buf_at(body, body_len), 1 /* incompressible */);
  assertf(hts_fpath_join(HTS_BUF(path), dir, "/wfail.zip"));

  /* phase 0: fatal errno (ENOSPC) aborts at once; phase 1: persistent EIO
     drops entries until the streak caps out, then aborts. */
  for (phase = 0; phase < 2; phase++) {
    cache_back cache;
    writefail_inject inj;
    int writes_after_fail;

    inj.budget = (phase == 0) ? 4096 : 0;
    inj.fail_errno = (phase == 0) ? ENOSPC : EIO;
    inj.writes = 0;
    inj.truncates = 0;
    inj.fail_once = 0;
    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = stderr;
    cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.zipOutput = selftest_open_failing_zip(path, &inj, HTS_TRUE);
    if (cache.zipOutput == NULL) {
      fprintf(stderr, "cache-writefail: could not open injected ZIP\n");
      fail++;
      continue;
    }

    opt->state.exit_xh = 0; /* clear; the failing write must set it to -1 */
    if (phase == 0) {
      writefail_store(opt, &cache, "/blob.bin", hts_span_at(body, body_len));
    } else {
      /* the abort must land on the 8th consecutive failure */
      int i;

      for (i = 0; i < 7; i++) {
        char fil[32];

        snprintf(fil, sizeof(fil), "/b%d.bin", i);
        writefail_store(opt, &cache, fil, hts_span_at(body, 16));
      }
      if (cache.zipWriteFailed) {
        fprintf(stderr, "cache-writefail: phase 1: aborted before the "
                        "8th consecutive failure\n");
        fail++;
      }
      writefail_store(opt, &cache, "/b7.bin", hts_span_at(body, 16));
    }
    if (!cache.zipWriteFailed) {
      fprintf(stderr, "cache-writefail: phase %d: write error not caught\n",
              phase);
      fail++;
    }
    if (opt->state.exit_xh != -1) {
      fprintf(stderr,
              "cache-writefail: phase %d: mirror not aborted (exit_xh=%d)\n",
              phase, opt->state.exit_xh);
      fail++;
    }

    /* a flagged cache must no-op a sibling write: no further backend write */
    writes_after_fail = inj.writes;
    writefail_store(opt, &cache, "/blob2.bin", hts_span_at(body, 16));
    if (inj.writes != writes_after_fail) {
      fprintf(stderr,
              "cache-writefail: phase %d: sibling write re-entered the broken "
              "stream (%d extra backend writes)\n",
              phase, inj.writes - writes_after_fail);
      fail++;
    }

    if (cache.zipOutput != NULL) {
      zipClose(cache.zipOutput,
               NULL); /* best-effort; may fail on the backend */
      cache.zipOutput = NULL;
    }
    coucal_delete(&cache.hashtable);
  }

  /* failures with successes in between reset the streak: never aborts */
  {
    cache_back cache;
    writefail_inject inj;
    int i;

    inj.budget = (size_t) -1;
    inj.fail_errno = EIO;
    inj.writes = 0;
    inj.truncates = 0;
    inj.fail_once = 0;
    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = stderr;
    cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.zipOutput = selftest_open_failing_zip(path, &inj, HTS_TRUE);
    opt->state.exit_xh = 0;

    for (i = 0; i < 10; i++) {
      char fil[32];

      inj.budget = 0; /* this store fails */
      snprintf(fil, sizeof(fil), "/s%d.bin", i);
      writefail_store(opt, &cache, fil, hts_span_at(body, 16));
      inj.budget = (size_t) -1; /* this one succeeds and resets the streak */
      snprintf(fil, sizeof(fil), "/ok%d.bin", i);
      writefail_store(opt, &cache, fil, hts_span_at(body, 16));
    }
    if (cache.zipWriteFailed || opt->state.exit_xh != 0) {
      fprintf(stderr,
              "cache-writefail: scattered: non-consecutive failures aborted "
              "the mirror (flagged=%d, exit_xh=%d)\n",
              (int) cache.zipWriteFailed, opt->state.exit_xh);
      fail++;
    }
    zipClose(cache.zipOutput, NULL);
    cache.zipOutput = NULL;
    coucal_delete(&cache.hashtable);
  }

  /* isolated failure: only that entry drops; a later sibling round-trips */
  {
    cache_back cache;
    writefail_inject inj;
    char extra[8192];
    char rbody[64];
    int n;

    inj.budget = 4096;
    inj.fail_errno = EIO;
    inj.writes = 0;
    inj.truncates = 0;
    inj.fail_once = 1;
    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = stderr;
    cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.zipOutput = selftest_open_failing_zip(path, &inj, HTS_TRUE);
    opt->state.exit_xh = 0;

    writefail_store(opt, &cache, "/blob.bin", hts_span_at(body, body_len));
    if (cache.zipWriteFailed || opt->state.exit_xh != 0) {
      fprintf(stderr,
              "cache-writefail: skip: isolated failure aborted the mirror "
              "(flagged=%d, exit_xh=%d)\n",
              (int) cache.zipWriteFailed, opt->state.exit_xh);
      fail++;
    }
    /* the rollback truncates the entry away (#1402) */
    if (inj.truncate == NULL) {
      fprintf(stderr, "cache-writefail: skip: the table the cache opens with "
                      "carries no truncate, so the rollback only rewound\n");
      fail++;
    } else if (inj.truncates != 1) {
      fprintf(stderr,
              "cache-writefail: skip: abandoned entry truncated %d time(s), "
              "want 1\n",
              inj.truncates);
      fail++;
    }
    writefail_store(opt, &cache, "/blob2.bin", hts_span_at(body, 16));
    zipClose(cache.zipOutput, NULL);
    cache.zipOutput = NULL;
    n = writefail_read_entry(path, "http://example.com/blob2.bin",
                             HTS_BUF(extra), HTS_BUF(rbody));
    if (n != 16 || memcmp(rbody, body, 16) != 0) {
      fprintf(stderr,
              "cache-writefail: skip: sibling entry lost after a skipped "
              "entry (%d)\n",
              n);
      fail++;
    }
    coucal_delete(&cache.hashtable);
  }

  /* a backend with no truncate rolls back by rewinding: the entry still drops
     and the mirror still lives, and the incomplete rollback is warned about */
  {
    cache_back cache;
    writefail_inject inj;
    char extra[8192];
    char rbody[64];
    int n;

    inj.budget = 4096;
    inj.fail_errno = EIO;
    inj.writes = 0;
    inj.truncates = 0;
    inj.fail_once = 1;
    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = stderr;
    cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.zipOutput = selftest_open_failing_zip(path, &inj, HTS_FALSE);
    opt->state.exit_xh = 0;

    writefail_store(opt, &cache, "/blob.bin", hts_span_at(body, body_len));
    if (cache.zipWriteFailed || opt->state.exit_xh != 0) {
      fprintf(stderr,
              "cache-writefail: notrunc: a rewind-only rollback aborted the "
              "mirror (flagged=%d, exit_xh=%d)\n",
              (int) cache.zipWriteFailed, opt->state.exit_xh);
      fail++;
    }
    if (inj.truncates != 0) {
      fprintf(stderr,
              "cache-writefail: notrunc: %d truncate call(s) on a table that "
              "has none\n",
              inj.truncates);
      fail++;
    }
    writefail_store(opt, &cache, "/blob2.bin", hts_span_at(body, 16));
    zipClose(cache.zipOutput, NULL);
    cache.zipOutput = NULL;
    n = writefail_read_entry(path, "http://example.com/blob2.bin",
                             HTS_BUF(extra), HTS_BUF(rbody));
    if (n != 16 || memcmp(rbody, body, 16) != 0) {
      fprintf(stderr,
              "cache-writefail: notrunc: sibling entry lost after a rewind "
              "(%d)\n",
              n);
      fail++;
    }
    coucal_delete(&cache.hashtable);
  }

  /* >2GB bodies: in-memory drops the entry, on-disk degrades to headers-only */
  {
    cache_back cache;
    writefail_inject inj;
    char extra[8192];
    char rbody[64];
    int n;

    inj.budget = (size_t) -1; /* no injected failure */
    inj.fail_errno = 0;
    inj.writes = 0;
    inj.truncates = 0;
    inj.fail_once = 0;
    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = stderr;
    cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.zipOutput = selftest_open_failing_zip(path, &inj, HTS_TRUE);
    opt->state.exit_xh = 0;

    writefail_store_oversized(opt, &cache, "/bigmem.bin", 0 /* in-memory */);
    writefail_store_oversized(opt, &cache, "/bigdisk.bin", 1 /* on-disk */);
    zipClose(cache.zipOutput, NULL);
    cache.zipOutput = NULL;

    if (cache.zipWriteFailed || opt->state.exit_xh != 0) {
      fprintf(stderr,
              "cache-writefail: oversize: mirror aborted (flagged=%d, "
              "exit_xh=%d)\n",
              (int) cache.zipWriteFailed, opt->state.exit_xh);
      fail++;
    }
    if (writefail_read_entry(path, "http://example.com/bigmem.bin",
                             HTS_BUF(extra), HTS_BUF(rbody)) >= 0) {
      fprintf(stderr,
              "cache-writefail: oversize: in-memory entry was stored\n");
      fail++;
    }
    n = writefail_read_entry(path, "http://example.com/bigdisk.bin",
                             HTS_BUF(extra), HTS_BUF(rbody));
    if (n != 0 || strstr(extra, "X-In-Cache: 0") == NULL) {
      fprintf(stderr,
              "cache-writefail: oversize: on-disk entry not stored "
              "headers-only (%d)\n",
              n);
      fail++;
    }
    coucal_delete(&cache.hashtable);
  }

  freet(body);
  return fail;
}

/* cache_mayadd()'s shortcut for a 3xx with no save name records "<code>\n<url>"
   in cached_tests so the same URL is not re-tested. Its scratch must hold a
   location at the full contract; too small and the mirror aborts on a long
   redirect rather than storing it. */
static int fast_header_selftest(httrackp *opt, const char *location) {
  const char *const adr = "example.com";
  const char *const fil = "/moved-fast";
  cache_back cache;
  char key[64];
  htsblk r;
  char *locbuf = malloct(HTS_LOCATION_SIZE);
  char *want = malloct(HTS_LOCATION_SIZE + 32);
  intptr_t stored = 0;
  int fail = 0;

  selftest_open_for_write(&cache, opt);
  cache.cached_tests = coucal_new(0);
  assertf(cache.cached_tests != NULL);
  coucal_value_is_malloc(cache.cached_tests, 1);

  hts_init_htsblk(&r);
  r.statuscode = 301;
  r.size = 0;
  strcpybuff(r.msg, "Moved Permanently");
  strcpybuff(r.contenttype, "text/html");
  strlcpybuff(locbuf, location, HTS_LOCATION_SIZE);
  r.location = locbuf;
  r.is_write = 0;
  cache_mayadd(opt, &cache, &r, adr, fil, NULL);

  snprintf(want, HTS_LOCATION_SIZE + 32, "%d\n%s", (int) r.statuscode,
           location);
  assertf(cache_url_key(HTS_BUF(key), adr, fil));
  if (!coucal_read(cache.cached_tests, key, &stored)) {
    fprintf(stderr, "%s: fast-header: nothing recorded for %s%s\n",
            selftest_tag, adr, fil);
    fail++;
  } else if (strcmp((const char *) stored, want) != 0) {
    fprintf(stderr, "%s: fast-header: recorded %d bytes, expected %d\n",
            selftest_tag, (int) strlen((const char *) stored),
            (int) strlen(want));
    fail++;
  }

  selftest_close(&cache);
  freet(locbuf);
  freet(want);
  return fail;
}

/* cache_url_key() adds no '/' and fails instead of truncating. */
static int url_key_selftest(void) {
  static const struct {
    const char *adr, *fil, *want;
  } ok[] = {{"example.com", "/a?b=c", "example.com/a?b=c"},
            {"example.com", "a", "example.coma"},
            {"example.com", "", "example.com"},
            {"example.com/", "/x", "example.com//x"},
            {"", "/x", "/x"}};

  char key[32];
  size_t i;
  int fail = 0;

  for (i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
    memset(key, 'X', sizeof(key));
    if (!cache_url_key(HTS_BUF(key), ok[i].adr, ok[i].fil) ||
        strcmp(key, ok[i].want) != 0) {
      fprintf(stderr, "%s: url-key: %s + %s gave '%s', want '%s'\n",
              selftest_tag, ok[i].adr, ok[i].fil, key, ok[i].want);
      fail++;
    }
  }
  /* 15 bytes fill 16 exactly. One more must fail. */
  memset(key, 'X', sizeof(key));
  if (!cache_url_key(HTS_BUF_N(key, 16), "example.com", "/abc") ||
      strcmp(key, "example.com/abc") != 0) {
    fprintf(stderr, "%s: url-key: exact fit refused\n", selftest_tag);
    fail++;
  }
  memset(key, 'X', sizeof(key));
  if (cache_url_key(HTS_BUF_N(key, 16), "example.com", "/abcd") ||
      key[0] != '\0') {
    fprintf(stderr, "%s: url-key: long fil not refused\n", selftest_tag);
    fail++;
  }
  memset(key, 'X', sizeof(key));
  if (cache_url_key(HTS_BUF_N(key, 16), "example.com.longer", "/") ||
      key[0] != '\0') {
    fprintf(stderr, "%s: url-key: long adr not refused\n", selftest_tag);
    fail++;
  }
  return fail;
}

/* A CR or LF in a stored value must not add fields to the entry's header
   block: the forged ones below would point the read at another file. */
static int header_injection_selftest(httrackp *opt) {
  int fail = 0;
  cache_back cache;
  char path[HTS_URLMAXSIZE * 2];
  char catbuff[HTS_URLMAXSIZE * 2];
  FILE *fp;
  const char *const adr = "example.com";
  const char *const fil =
      "/p\nX-Save: secret.txt\nX-Size: 6\nX-In-Cache: 0\nx.m3u";
  const char *const body = "#EXTM3U\n";
  FILE *const log = opt->log;

  /* the file the forged X-Save names, with the forged size */
  assertf(hts_path_join(HTS_BUF(path), StringBuff(opt->path_html_utf8),
                        "secret.txt"));
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), path), "wb");
  if (fp == NULL) {
    fprintf(stderr, "cache-selftest: injection: cannot create '%s'\n", path);
    return 1;
  }
  if (!hts_fwrite_exact("SECRET", 6, fp))
    fail++;
  fclose(fp);

  /* the dropped-field warning stays out of the graded output */
  opt->log = stderr;
  selftest_open_for_write(&cache, opt);
  store_entry(opt, &cache, adr, fil, "example.com/p.m3u", 200, "OK",
              "text/html", "", "", "\"v1\"\r\nX-Size: 6", "", "",
              hts_span_of(body));
  selftest_close(&cache);
  opt->log = log;

  selftest_open_for_read(&cache, opt);
  fail += check_entry(opt, &cache, adr, fil, 200, "OK", "text/html", "", "", "",
                      "", "", hts_span_of(body));
  selftest_close(&cache);
  return fail;
}

/* Run the cache create/read/update self-test against a working directory.
   Returns the number of failed checks (0 == success). */
static int cache_selftests(httrackp *opt, const char *dir) {
  int failures = 0;
  cache_back cache;
  int i;

  /* These sit at the etag and location size limits. */
  static char etag_long[251];
  static char location_long[HTS_LOCATION_SIZE];

  /* a body with embedded NUL and high bytes, to prove binary safety */
  static const char binary_body[] = {
      'P',  'N',  'G', '\0', '\r', '\n',        (char) 0xFF, (char) 0x80,
      '\0', '\0', 'e', 'n',  'd',  (char) 0xCA, (char) 0xFE, '\n'};

  /* large bodies for the compression pass; kept alive across the write and
     read passes so the read can compare against them */
  static const size_t large_size[] = {200000, 200000, 50000};
  const int large_count = (int) (sizeof(large_size) / sizeof(large_size[0]));
  char *large_body[3];

  /* edge-case bodies, named so store and read assert the exact same bytes */
  const char *const body_index = "<html><body>hello</body></html>";
  const char *const body_api = "{\"k\":\"v\"}";
  const char *const body_updated = "<html><body>UPDATED CONTENT</body></html>";
  const char *const body_404 = "<html><body>404 Not Found</body></html>";

  memset(etag_long, 'E', sizeof(etag_long) - 1);
  etag_long[sizeof(etag_long) - 1] = '\0';
  memset(location_long, 'L', sizeof(location_long) - 1);
  location_long[sizeof(location_long) - 1] = '\0';

  for (i = 0; i < large_count; i++) {
    large_body[i] = malloct(large_size[i]);
    gen_body(hts_buf_at(large_body[i], large_size[i]), i);
  }

  /* set up an isolated cache directory */
  {
    char base[HTS_URLMAXSIZE];

    strcpybuff(base, dir);
    if (base[0] != '\0' && hts_lastchar(base) != '/') {
      strcatbuff(base, "/");
    }
    StringCopy(opt->path_log, base);
    /* fconv() resolves body paths from path_html, so keep it in the test dir */
    StringCopy(opt->path_html, base);
    StringCopy(opt->path_html_utf8, base);
  }
  opt->cache = HTS_CACHE_PRIORITY;

  /* pass 1: create everything in a single write session */
  selftest_open_for_write(&cache, opt);

  /* edge cases (cdispo "" except where noted): normal HTML page */
  store_entry(opt, &cache, "example.com", "/", "example.com/index.html", 200,
              "OK", "text/html", "utf-8", "Mon, 01 Jan 2024 00:00:00 GMT",
              "etag-normal", "", "", hts_span_of(body_index));
  /* redirect: empty body, empty optional fields, near-limit location */
  store_entry(opt, &cache, "example.com", "/moved", "example.com/moved.html",
              301, "Moved Permanently", "text/html", "", "", "", location_long,
              "", hts_span_at(NULL, 0));
  /* non-HTML content-type, near-limit etag */
  store_entry(opt, &cache, "example.com", "/api", "example.com/api.json", 200,
              "OK", "application/json", "utf-8",
              "Tue, 02 Jan 2024 12:00:00 GMT", etag_long, "", "",
              hts_span_of(body_api));
  /* binary body, with a Content-Disposition */
  store_entry(opt, &cache, "example.com", "/logo", "example.com/logo.png", 200,
              "OK", "image/png", "", "", "etag-bin", "",
              "attachment; filename=\"logo.png\"",
              hts_span_at(binary_body, sizeof(binary_body)));
  /* error status with a body and a location */
  store_entry(opt, &cache, "example.com", "/gone", "example.com/gone.html", 404,
              "Not Found", "text/html", "utf-8", "", "etag-404",
              "https://example.com/where-it-went", "", hts_span_of(body_404));

  /* scale: a few thousand small entries */
  for (i = 0; i < SELFTEST_VOLUME; i++) {
    char fil[64], save[128], body[64];

    hts_buf_printf_clip(HTS_BUF(fil), "/v/%05d", i);
    hts_buf_printf_clip(HTS_BUF(save), "example.com/v/%05d.html", i);
    hts_buf_printf_clip(HTS_BUF(body), "<html>volume entry %d</html>", i);
    store_entry(opt, &cache, "example.com", fil, save, 200, "OK", "text/html",
                "utf-8", "", "", "", "", hts_span_of(body));
  }

  /* compression: a few large bodies */
  for (i = 0; i < large_count; i++) {
    char fil[64], save[128];

    hts_buf_printf_clip(HTS_BUF(fil), "/big/%d.bin", i);
    hts_buf_printf_clip(HTS_BUF(save), "example.com/big/%d.bin", i);
    store_entry(opt, &cache, "example.com", fil, save, 200, "OK",
                "application/octet-stream", "", "", "", "", "",
                hts_span_at(large_body[i], large_size[i]));
  }

  selftest_close(&cache);

  /* pass 2: read back and verify everything round-tripped */
  selftest_open_for_read(&cache, opt);

  failures += check_entry(opt, &cache, "example.com", "/", 200, "OK",
                          "text/html", "utf-8", "Mon, 01 Jan 2024 00:00:00 GMT",
                          "etag-normal", "", "", hts_span_of(body_index));
  failures += check_entry(opt, &cache, "example.com", "/moved", 301,
                          "Moved Permanently", "text/html", "", "", "",
                          location_long, "", hts_span_at(NULL, 0));
  failures +=
      check_entry(opt, &cache, "example.com", "/api", 200, "OK",
                  "application/json", "utf-8", "Tue, 02 Jan 2024 12:00:00 GMT",
                  etag_long, "", "", hts_span_of(body_api));
  failures +=
      check_entry(opt, &cache, "example.com", "/logo", 200, "OK", "image/png",
                  "", "", "etag-bin", "", "attachment; filename=\"logo.png\"",
                  hts_span_at(binary_body, sizeof(binary_body)));
  failures += check_entry(opt, &cache, "example.com", "/gone", 404, "Not Found",
                          "text/html", "utf-8", "", "etag-404",
                          "https://example.com/where-it-went", "",
                          hts_span_of(body_404));

  for (i = 0; i < SELFTEST_VOLUME; i++) {
    char fil[64], body[64];

    hts_buf_printf_clip(HTS_BUF(fil), "/v/%05d", i);
    hts_buf_printf_clip(HTS_BUF(body), "<html>volume entry %d</html>", i);
    failures +=
        check_entry(opt, &cache, "example.com", fil, 200, "OK", "text/html",
                    "utf-8", "", "", "", "", hts_span_of(body));
  }

  for (i = 0; i < large_count; i++) {
    char fil[64];

    hts_buf_printf_clip(HTS_BUF(fil), "/big/%d.bin", i);
    failures += check_entry(opt, &cache, "example.com", fil, 200, "OK",
                            "application/octet-stream", "", "", "", "", "",
                            hts_span_at(large_body[i], large_size[i]));
  }

  selftest_close(&cache);

  /* pass 3: update one edge entry with new body and headers */
  selftest_open_for_write(&cache, opt);
  store_entry(opt, &cache, "example.com", "/", "example.com/index.html", 200,
              "OK", "text/html", "iso-8859-1", "Wed, 03 Jan 2024 09:30:00 GMT",
              "etag-updated", "", "", hts_span_of(body_updated));
  selftest_close(&cache);

  /* pass 4: re-read and confirm the updated value, not the old one */
  selftest_open_for_read(&cache, opt);
  failures +=
      check_entry(opt, &cache, "example.com", "/", 200, "OK", "text/html",
                  "iso-8859-1", "Wed, 03 Jan 2024 09:30:00 GMT", "etag-updated",
                  "", "", hts_span_of(body_updated));
  selftest_close(&cache);

  /* pass 5: the disk-fallback read path (X-In-Cache: 0, body on disk) */
  failures += disk_fallback_selftest(opt);

  /* pass 6: the broken-transfer reference fallback */
  failures += broken_ref_selftest(opt);

  /* pass 7: the save-less 3xx shortcut, whose scratch holds code + location */
  failures += fast_header_selftest(opt, location_long);

  /* pass 8: the URL key */
  failures += url_key_selftest();

  /* pass 9: a line break in a value forges no header field */
  failures += header_injection_selftest(opt);

  for (i = 0; i < large_count; i++) {
    freet(large_body[i]);
  }

  return failures;
}

/* Golden fixture: a small frozen cache read back to guard the read path and ZIP
   format. The table is the contract; tests/fixtures/cache-golden/.../new.zip is
   a witness written once via `httrack -#B <dir> regen`. Bodies stay in the ZIP
   (all_in_cache=1), so a read needs only new.zip -- fully portable. */

/* embedded NUL + high bytes: the binary-safe read path */
static const char golden_binary[] = {
    'P',  'N',  'G', '\0', '\r', '\n',        (char) 0xFF, (char) 0x80,
    '\0', '\0', 'e', 'n',  'd',  (char) 0xCA, (char) 0xFE, '\n'};

typedef struct {
  const char *adr, *fil, *save, *msg, *contenttype, *charset, *lastmodified,
      *etag, *location, *cdispo, *body;
  size_t body_len;
  int statuscode;
} golden_entry;

/* GBODY passes a literal body and its length without the NUL. */
#define GBODY(s) (s), (sizeof(s) - 1)

static const golden_entry golden_entries[] = {
    /* normal HTML page */
    {"example.com", "/", "example.com/index.html", "OK", "text/html", "utf-8",
     "Mon, 01 Jan 2024 00:00:00 GMT", "etag-normal", "", "",
     GBODY("<html><body>hello</body></html>"), 200},
    /* redirect: empty body and optionals, a Location */
    {"example.com", "/moved", "example.com/moved.html", "Moved Permanently",
     "text/html", "", "", "", "https://example.com/new-home", "", NULL, 0, 301},
    /* non-HTML content */
    {"example.com", "/api", "example.com/api.json", "OK", "application/json",
     "utf-8", "Tue, 02 Jan 2024 12:00:00 GMT", "etag-api", "", "",
     GBODY("{\"k\":\"v\"}"), 200},
    /* binary body with a Content-Disposition */
    {"example.com", "/logo", "example.com/logo.png", "OK", "image/png", "", "",
     "etag-bin", "", "attachment; filename=\"logo.png\"", golden_binary,
     sizeof(golden_binary), 200},
    /* error status with a body and a Location */
    {"example.com", "/gone", "example.com/gone.html", "Not Found", "text/html",
     "utf-8", "", "etag-404", "https://example.com/where-it-went", "",
     GBODY("<html><body>404 Not Found</body></html>"), 404},
};

#define GOLDEN_COUNT (sizeof(golden_entries) / sizeof(golden_entries[0]))

static void selftest_setup_dir(httrackp *opt, const char *dir) {
  char base[HTS_URLMAXSIZE];

  strcpybuff(base, dir);
  if (base[0] != '\0' && hts_lastchar(base) != '/') {
    strcatbuff(base, "/");
  }
  StringCopy(opt->path_log, base);
  StringCopy(opt->path_html, base);
  StringCopy(opt->path_html_utf8, base);
  opt->cache = HTS_CACHE_PRIORITY;
}

/* Checks each entry of the committed <dir>/hts-cache/new.zip for format drift.
   regen!=0 rewrites it first. Returns the failed-check count. */
static int cache_golden_selftest(httrackp *opt, const char *dir, int regen) {
  int failures = 0;
  size_t k;
  cache_back cache;

  selftest_tag = "cache-golden";
  selftest_setup_dir(opt, dir);

  /* The test never passes regen, so it reads bytes a previous build wrote. */
  if (regen) {
    selftest_open_for_write(&cache, opt);
    for (k = 0; k < GOLDEN_COUNT; k++) {
      const golden_entry *e = &golden_entries[k];

      store_entry(opt, &cache, e->adr, e->fil, e->save, e->statuscode, e->msg,
                  e->contenttype, e->charset, e->lastmodified, e->etag,
                  e->location, e->cdispo, hts_span_at(e->body, e->body_len));
    }
    selftest_close(&cache);
  }

  selftest_open_for_read(&cache, opt);
  for (k = 0; k < GOLDEN_COUNT; k++) {
    const golden_entry *e = &golden_entries[k];

    failures +=
        check_entry(opt, &cache, e->adr, e->fil, e->statuscode, e->msg,
                    e->contenttype, e->charset, e->lastmodified, e->etag,
                    e->location, e->cdispo, hts_span_at(e->body, e->body_len));
  }
  selftest_close(&cache);

  return failures;
}

/* --- hts_cache_reconcile() policies -------------------------------------- */

/* All reconcile inputs/outputs, wiped between cases. */
static const char *const reconcile_files[] = {
    "hts-cache/new.zip",     "hts-cache/old.zip",      "hts-cache/new.dat",
    "hts-cache/old.dat",     "hts-cache/new.ndx",      "hts-cache/old.ndx",
    "hts-cache/new.lst",     "hts-cache/old.lst",      "hts-cache/new.txt",
    "hts-cache/old.txt",     "hts-in_progress.lock",   "hts-cache/damaged.zip",
    "hts-cache/damaged.lst", "hts-cache/damaged.txt",  "hts-cache/repair.zip",
    "hts-cache/repair.tmp",  "hts-cache/reconcile.zip"};

static HTS_RING char *reconcile_st_path(httrackp *opt, const char *name) {
  return hts_logpath(opt, name);
}

static void reconcile_wipe(httrackp *opt) {
  size_t i;

  for (i = 0; i < sizeof(reconcile_files) / sizeof(reconcile_files[0]); i++)
    remove(reconcile_st_path(opt, reconcile_files[i]));
}

/* Create a filler file of exactly `size` bytes. */
/* LLint, not size_t: the callers hold file sizes, which they also hand to
   reconcile_expect() and to fsize(). */
static void reconcile_put(httrackp *opt, const char *name, LLint size) {
  FILE *const fp = fopen(reconcile_st_path(opt, name), "wb");
  static const char filler[1024] = {'x'};

  assertf(fp != NULL);
  while (size > 0) {
    /* Narrowing is safe: the ternary bounds n by sizeof(filler) first. */
    const size_t n =
        size > (LLint) sizeof(filler) ? sizeof(filler) : (size_t) size;

    assertf(hts_fwrite_exact(filler, n, fp));
    size -= n;
  }
  fclose(fp);
}

/* Write a cache generation of `entries` stored files of `body` bytes. */
static void reconcile_put_zip(httrackp *opt, const char *name, LLint entries,
                              size_t body) {
  zipFile zf = hts_zipOpen_utf8(reconcile_st_path(opt, name), 0);
  zip_fileinfo fi;
  char chunk[4096];
  LLint i;

  assertf(zf != NULL);
  memset(&fi, 0, sizeof(fi));
  memset(chunk, 'e', sizeof(chunk));
  for (i = 0; i < entries; i++) {
    char entry[64];
    size_t left;

    snprintf(entry, sizeof(entry), "entry%03d.dat", (int) i);
    assertf(zipOpenNewFileInZip(zf, entry, &fi, NULL, 0, NULL, 0, NULL, 0,
                                Z_NO_COMPRESSION) == ZIP_OK);
    for (left = body; left != 0;) {
      const size_t n = left < sizeof(chunk) ? left : sizeof(chunk);

      assertf(zipWriteInFileInZip(zf, chunk, (unsigned) n) == ZIP_OK);
      left -= n;
    }
    assertf(zipCloseFileInZip(zf) == ZIP_OK);
  }
  assertf(zipClose(zf, NULL) == ZIP_OK);
}

/* Cut `cut` bytes off `name`, which is how a hard kill leaves new.zip: local
   headers on disk, no central directory. */
static void reconcile_truncate(httrackp *opt, const char *name, LLint cut) {
  const LLint size = fsize(reconcile_st_path(opt, name));
  const size_t left = (size_t) (size - cut);
  char *buf;
  FILE *fp;

  assertf(size > cut);
  buf = (char *) malloct(left);
  assertf(buf != NULL);
  fp = FOPEN(reconcile_st_path(opt, name), "rb");
  assertf(fp != NULL);
  assertf(hts_fread_exact(buf, left, fp));
  fclose(fp);
  fp = FOPEN(reconcile_st_path(opt, name), "wb");
  assertf(fp != NULL);
  assertf(hts_fwrite_exact(buf, left, fp));
  fclose(fp);
  freet(buf);
}

/* Expect `name` to hold `entries` entries, or -1 if absent or unreadable. */
static int reconcile_expect_zip(httrackp *opt, const char *name, LLint entries,
                                const char *what) {
  unz_global_info64 gi;
  unzFile zip = hts_unzOpen_utf8(reconcile_st_path(opt, name));
  LLint got = -1;

  if (zip != NULL) {
    if (unzGetGlobalInfo64(zip, &gi) == UNZ_OK)
      got = (LLint) gi.number_entry;
    unzClose(zip);
  }
  if (got != entries) {
    fprintf(stderr, "cache-reconcile: %s: %s holds %d entries, expected %d\n",
            what, name, (int) got, (int) entries);
    return 1;
  }
  return 0;
}

/* Expect `name` to weigh `size` bytes, or be absent when size == -1. */
static int reconcile_expect(httrackp *opt, const char *name, LLint size,
                            const char *what) {
  const LLint got = fsize(reconcile_st_path(opt, name));

  if (got != size) {
    fprintf(stderr, "cache-reconcile: %s: %s is %d bytes, expected %d\n", what,
            name, (int) got, (int) size);
    return 1;
  }
  return 0;
}

/* Run cache_init's rotation for write, then release what it opened. */
static void reconcile_rotate(httrackp *opt) {
  cache_back cache;
  const int was_cache = opt->cache;
  const hts_log_type was_debug = opt->debug;

  opt->cache = 1;
  opt->debug = LOG_ERROR; /* the expected repair warnings would reach stdout */
  selftest_open_for_write(&cache, opt);
  if (cache.lst != NULL)
    fclose(cache.lst);
  if (cache.txt != NULL)
    fclose(cache.txt);
  selftest_close(&cache);
  opt->cache = was_cache;
  opt->debug = was_debug;
}

/* cache_init must never rotate an unrepairable new.zip over a good old.zip,
   and old.zip, old.lst and old.txt must stay one generation. */
static int reconcile_rotation_cases(httrackp *opt, LLint partial,
                                    LLint complete, LLint damaged, LLint small,
                                    LLint medium, LLint directory_end) {
  int failures = 0;

  /* unrepairable new.zip: the old generation survives whole */
  reconcile_wipe(opt);
  reconcile_put_zip(opt, "hts-cache/old.zip", complete, 0);
  reconcile_put(opt, "hts-cache/old.lst", small);
  reconcile_put(opt, "hts-cache/old.txt", small);
  reconcile_put(opt, "hts-cache/new.zip", damaged);
  reconcile_put(opt, "hts-cache/new.lst", medium);
  reconcile_put(opt, "hts-cache/new.txt", medium);
  reconcile_rotate(opt);
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", complete,
                                   "rotate-damaged");
  failures +=
      reconcile_expect(opt, "hts-cache/old.lst", small, "rotate-damaged");
  failures +=
      reconcile_expect(opt, "hts-cache/old.txt", small, "rotate-damaged");
  failures +=
      reconcile_expect(opt, "hts-cache/damaged.zip", damaged, "rotate-damaged");
  failures +=
      reconcile_expect(opt, "hts-cache/damaged.lst", medium, "rotate-damaged");
  failures +=
      reconcile_expect(opt, "hts-cache/damaged.txt", medium, "rotate-damaged");

  /* a set-aside that fails must still leave old.lst alone */
  reconcile_wipe(opt);
#ifdef _WIN32
  mkdir(reconcile_st_path(opt, "hts-cache/damaged.lst"));
#else
  mkdir(reconcile_st_path(opt, "hts-cache/damaged.lst"), HTS_PROTECT_FOLDER);
#endif
  reconcile_put(opt, "hts-cache/damaged.lst/blocker", small);
  reconcile_put_zip(opt, "hts-cache/old.zip", complete, 0);
  reconcile_put(opt, "hts-cache/old.lst", small);
  reconcile_put(opt, "hts-cache/new.zip", damaged);
  reconcile_put(opt, "hts-cache/new.lst", medium);
  reconcile_rotate(opt);
  failures +=
      reconcile_expect(opt, "hts-cache/old.lst", small, "rotate-asidefail");
  remove(reconcile_st_path(opt, "hts-cache/damaged.lst/blocker"));
  (void) RMDIR(reconcile_st_path(opt, "hts-cache/damaged.lst"));

  /* repairable new.zip: repaired, then rotated as usual */
  reconcile_wipe(opt);
  reconcile_put_zip(opt, "hts-cache/old.zip", complete, 0);
  reconcile_put(opt, "hts-cache/old.lst", small);
  reconcile_put(opt, "hts-cache/old.txt", small);
  reconcile_put_zip(opt, "hts-cache/new.zip", partial, 0);
  reconcile_truncate(opt, "hts-cache/new.zip", directory_end);
  reconcile_put(opt, "hts-cache/new.lst", medium);
  reconcile_put(opt, "hts-cache/new.txt", medium);
  reconcile_rotate(opt);
  failures +=
      reconcile_expect(opt, "hts-cache/old.txt", medium, "rotate-repairable");
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", partial,
                                   "rotate-repairable");
  failures +=
      reconcile_expect(opt, "hts-cache/old.lst", medium, "rotate-repairable");
  failures +=
      reconcile_expect(opt, "hts-cache/damaged.zip", -1, "rotate-repairable");

  /* unrepairable new.zip and no old.zip: nothing to protect, rotate */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-cache/new.zip", damaged);
  reconcile_rotate(opt);
  failures +=
      reconcile_expect(opt, "hts-cache/old.zip", damaged, "rotate-noold");
  failures +=
      reconcile_expect(opt, "hts-cache/damaged.zip", -1, "rotate-noold");

  /* an empty old.zip holds no generation either */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-cache/old.zip", 0);
  reconcile_put(opt, "hts-cache/new.zip", damaged);
  reconcile_rotate(opt);
  failures +=
      reconcile_expect(opt, "hts-cache/old.zip", damaged, "rotate-emptyold");
  failures +=
      reconcile_expect(opt, "hts-cache/damaged.zip", -1, "rotate-emptyold");
  return failures;
}

/* Exercise the hts_cache_reconcile() generation policies on file fixtures
   under <dir>. Returns the failed-check count. */
static int cache_reconcile_selftest(httrackp *opt, const char *dir) {
  int failures = 0;

  /* Sidecar byte sizes; only their ordering matters. */
  static const LLint SMALL = 1024, MEDIUM = 40000, LARGE = 131072;
  /* Cache generations, in entries: what the reconcile actually compares. */
  static const LLint EMPTY = 0, PARTIAL = 2, COMPLETE = 9;
  /* Bytes again, not entries: filler under a .zip name will not open. */
  static const LLint DAMAGED = 131072;
  /* reconcile_put_zip() body size; only interrupted-fatnew wants one. */
  static const size_t NO_BODY = 0;
  /* An end-of-central-directory record carrying no comment field. */
  static const LLint ZIP_DIRECTORY_END = 22;

  selftest_setup_dir(opt, dir);
#ifdef _WIN32
  mkdir(reconcile_st_path(opt, "hts-cache"));
#else
  mkdir(reconcile_st_path(opt, "hts-cache"), HTS_PROTECT_FOLDER);
#endif

  /* PROMOTE: a zip old generation replaces a missing new one */
  reconcile_wipe(opt);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_PROMOTE);
  failures +=
      reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE, "promote-zip");
  failures += reconcile_expect(opt, "hts-cache/old.zip", -1, "promote-zip");

  /* PROMOTE: an existing new.zip is left alone */
  reconcile_wipe(opt);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_PROMOTE);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", PARTIAL,
                                   "promote-zip-noop");
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", COMPLETE,
                                   "promote-zip-noop");

  /* PROMOTE: the removed pre-3.31 legacy pair is left alone */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-cache/old.dat", LARGE);
  reconcile_put(opt, "hts-cache/old.ndx", SMALL);
  hts_cache_reconcile(opt, CACHE_RECONCILE_PROMOTE);
  failures += reconcile_expect(opt, "hts-cache/new.dat", -1, "promote-dat");
  failures += reconcile_expect(opt, "hts-cache/new.ndx", -1, "promote-dat");
  failures += reconcile_expect(opt, "hts-cache/old.dat", LARGE, "promote-dat");
  failures += reconcile_expect(opt, "hts-cache/old.ndx", SMALL, "promote-dat");

  /* INTERRUPTED: no lock file, no action */
  reconcile_wipe(opt);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", PARTIAL,
                                   "interrupted-nolock");

  /* INTERRUPTED: caching off, no action */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  {
    const hts_cachemode saved = opt->cache;

    opt->cache = 0;
    hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
    opt->cache = saved;
  }
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", PARTIAL,
                                   "interrupted-nocache");
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", COMPLETE,
                                   "interrupted-nocache");

  /* INTERRUPTED: an absent new.zip must NOT promote old.zip; that generation
     belongs to PROMOTE */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures +=
      reconcile_expect(opt, "hts-cache/new.zip", -1, "interrupted-nonew");
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", COMPLETE,
                                   "interrupted-nonew");

  /* INTERRUPTED: the shallower generation loses whole, sidecars included, and
     the old names are gone rather than copied */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put(opt, "hts-cache/new.lst", SMALL);
  reconcile_put(opt, "hts-cache/new.txt", SMALL);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  reconcile_put(opt, "hts-cache/old.lst", MEDIUM);
  reconcile_put(opt, "hts-cache/old.txt", MEDIUM);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE,
                                   "interrupted-oldwins-sidecars");
  failures += reconcile_expect(opt, "hts-cache/new.lst", MEDIUM,
                               "interrupted-oldwins-sidecars");
  failures += reconcile_expect(opt, "hts-cache/new.txt", MEDIUM,
                               "interrupted-oldwins-sidecars");
  failures += reconcile_expect(opt, "hts-cache/old.zip", -1,
                               "interrupted-oldwins-sidecars");
  failures += reconcile_expect(opt, "hts-cache/old.lst", -1,
                               "interrupted-oldwins-sidecars");
  failures += reconcile_expect(opt, "hts-cache/old.txt", -1,
                               "interrupted-oldwins-sidecars");

  /* INTERRUPTED: a sidecar the old generation lacks is dropped, so the losing
     run's file list cannot outlive it */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put(opt, "hts-cache/new.lst", SMALL);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE,
                                   "interrupted-orphan-sidecar");
  failures += reconcile_expect(opt, "hts-cache/new.lst", -1,
                               "interrupted-orphan-sidecar");

  /* INTERRUPTED: the entry count decides, even when new.zip is larger. */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, 65536);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  if (fsize(reconcile_st_path(opt, "hts-cache/new.zip")) <=
      fsize(reconcile_st_path(opt, "hts-cache/old.zip"))) {
    fprintf(stderr, "cache-reconcile: interrupted-fatnew: new.zip is not the "
                    "larger file, so the case tests nothing\n");
    failures++;
  }
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE,
                                   "interrupted-fatnew");

  /* INTERRUPTED: a generation that will not open counts as no reach, so a
     damaged old.zip never displaces a readable new one */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put(opt, "hts-cache/old.zip", DAMAGED);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", PARTIAL,
                                   "interrupted-damaged-old");
  failures += reconcile_expect(opt, "hts-cache/old.zip", DAMAGED,
                               "interrupted-damaged-old");

  /* INTERRUPTED: a new.zip that will not open is left alone, even against a
     readable old one: cache_init() rotates it and cache_repair() recovers it */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put(opt, "hts-cache/new.zip", DAMAGED);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect(opt, "hts-cache/new.zip", DAMAGED,
                               "interrupted-damaged-new");
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", COMPLETE,
                                   "interrupted-damaged-new");

  /* INTERRUPTED: a hard kill leaves new.zip with no central directory, so a
     promote would delete entries cache_repair() could still recover. */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", COMPLETE, NO_BODY);
  reconcile_truncate(opt, "hts-cache/new.zip", ZIP_DIRECTORY_END);
  reconcile_put_zip(opt, "hts-cache/old.zip", EMPTY, NO_BODY);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", -1,
                                   "interrupted-truncated-new fixture");
  {
    const LLint before = fsize(reconcile_st_path(opt, "hts-cache/new.zip"));

    hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
    failures += reconcile_expect(opt, "hts-cache/new.zip", before,
                                 "interrupted-truncated-new");
  }
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", EMPTY,
                                   "interrupted-truncated-new");

  /* INTERRUPTED: a stop that cached nothing still restores what came before it,
     so reaching zero and failing to open must not count alike */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", EMPTY, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE,
                                   "interrupted-emptynew");

  /* INTERRUPTED: the aborted run reached further than the previous one, keep it
   */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", COMPLETE, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", PARTIAL, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE,
                                   "interrupted-newwins");
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", PARTIAL,
                                   "interrupted-newwins");

  /* INTERRUPTED: equal reach does not promote, so nothing moves at all */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", PARTIAL, NO_BODY);
  reconcile_put(opt, "hts-cache/new.lst", SMALL);
  reconcile_put(opt, "hts-cache/old.lst", LARGE);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures += reconcile_expect_zip(opt, "hts-cache/old.zip", PARTIAL,
                                   "interrupted-tie");
  failures +=
      reconcile_expect(opt, "hts-cache/new.lst", SMALL, "interrupted-tie");
  failures +=
      reconcile_expect(opt, "hts-cache/old.lst", LARGE, "interrupted-tie");

  /* INTERRUPTED: the removed pre-3.31 legacy pair is left alone */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-in_progress.lock", 0);
  reconcile_put(opt, "hts-cache/new.dat", SMALL);
  reconcile_put(opt, "hts-cache/new.ndx", SMALL);
  reconcile_put(opt, "hts-cache/old.dat", LARGE);
  reconcile_put(opt, "hts-cache/old.ndx", MEDIUM);
  hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
  failures +=
      reconcile_expect(opt, "hts-cache/new.dat", SMALL, "interrupted-dat");
  failures +=
      reconcile_expect(opt, "hts-cache/new.ndx", SMALL, "interrupted-dat");
  failures +=
      reconcile_expect(opt, "hts-cache/old.dat", LARGE, "interrupted-dat");
  failures +=
      reconcile_expect(opt, "hts-cache/old.ndx", MEDIUM, "interrupted-dat");

  /* ROLLBACK: the old zip generation is restored */
  reconcile_wipe(opt);
  reconcile_put_zip(opt, "hts-cache/new.zip", PARTIAL, NO_BODY);
  reconcile_put_zip(opt, "hts-cache/old.zip", COMPLETE, NO_BODY);
  hts_cache_reconcile(opt, CACHE_RECONCILE_ROLLBACK);
  failures +=
      reconcile_expect_zip(opt, "hts-cache/new.zip", COMPLETE, "rollback-zip");
  failures += reconcile_expect(opt, "hts-cache/old.zip", -1, "rollback-zip");

  /* ROLLBACK: sidecars are restored regardless of format */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-cache/new.lst", SMALL);
  reconcile_put(opt, "hts-cache/old.lst", MEDIUM);
  reconcile_put(opt, "hts-cache/old.txt", MEDIUM);
  hts_cache_reconcile(opt, CACHE_RECONCILE_ROLLBACK);
  failures +=
      reconcile_expect(opt, "hts-cache/new.lst", MEDIUM, "rollback-lst");
  failures +=
      reconcile_expect(opt, "hts-cache/new.txt", MEDIUM, "rollback-txt");
  failures += reconcile_expect(opt, "hts-cache/old.lst", -1, "rollback-lst");
  failures += reconcile_expect(opt, "hts-cache/old.txt", -1, "rollback-txt");

  /* ROLLBACK: sidecars restored, the removed pre-3.31 pair left alone */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-cache/new.dat", SMALL);
  reconcile_put(opt, "hts-cache/old.dat", LARGE);
  reconcile_put(opt, "hts-cache/old.ndx", MEDIUM);
  reconcile_put(opt, "hts-cache/old.lst", MEDIUM);
  reconcile_put(opt, "hts-cache/old.txt", MEDIUM);
  hts_cache_reconcile(opt, CACHE_RECONCILE_ROLLBACK);
  failures += reconcile_expect(opt, "hts-cache/new.dat", SMALL, "rollback-dat");
  failures += reconcile_expect(opt, "hts-cache/new.ndx", -1, "rollback-dat");
  failures += reconcile_expect(opt, "hts-cache/old.dat", LARGE, "rollback-dat");
  failures +=
      reconcile_expect(opt, "hts-cache/old.ndx", MEDIUM, "rollback-dat");
  failures +=
      reconcile_expect(opt, "hts-cache/new.lst", MEDIUM, "rollback-dat");
  failures +=
      reconcile_expect(opt, "hts-cache/new.txt", MEDIUM, "rollback-dat");

  /* ROLLBACK: nothing to restore, the new generation stays */
  reconcile_wipe(opt);
  reconcile_put(opt, "hts-cache/new.zip", SMALL);
  hts_cache_reconcile(opt, CACHE_RECONCILE_ROLLBACK);
  failures +=
      reconcile_expect(opt, "hts-cache/new.zip", SMALL, "rollback-noop");

  failures += reconcile_rotation_cases(opt, PARTIAL, COMPLETE, DAMAGED, SMALL,
                                       MEDIUM, ZIP_DIRECTORY_END);
  reconcile_wipe(opt);
  return failures;
}

/* One cache entry for reconcile_put_entries(): its URL, X-In-Cache, X-Save
   and stored body. */
typedef struct reconcile_st_entry {
  const char *url;
  int in_zip;
  const char *save;
  const char *body;
} reconcile_st_entry;

static void reconcile_put_entries(httrackp *opt, const char *name,
                                  const reconcile_st_entry *e, size_t count) {
  zipFile zf = hts_zipOpen_utf8(reconcile_st_path(opt, name), 0);
  size_t i;

  assertf(zf != NULL);
  for (i = 0; i < count; i++) {
    char headers[512];
    zip_fileinfo fi;

    memset(&fi, 0, sizeof(fi));
    snprintf(headers, sizeof(headers),
             "X-In-Cache: %d\r\nX-Statuscode: 200\r\nX-Save: %s\r\n",
             e[i].in_zip, e[i].save);
    assertf(zipOpenNewFileInZip(zf, e[i].url, &fi, headers,
                                (uInt) strlen(headers), NULL, 0, NULL,
                                Z_DEFLATED, Z_DEFAULT_COMPRESSION) == ZIP_OK);
    assertf(zipWriteInFileInZip(zf, e[i].body, (unsigned) strlen(e[i].body)) ==
            ZIP_OK);
    assertf(zipCloseFileInZip(zf) == ZIP_OK);
  }
  assertf(zipClose(zf, "cache comment") == ZIP_OK);
}

/* Expect new.zip to carry the fixtures' archive comment. */
static int reconcile_expect_comment(httrackp *opt, const char *what) {
  unzFile zip = hts_unzOpen_utf8(reconcile_st_path(opt, "hts-cache/new.zip"));
  char comment[64];
  int len;

  assertf(zip != NULL);
  len = unzGetGlobalComment(zip, comment, sizeof(comment) - 1);
  unzClose(zip);
  comment[len > 0 ? len : 0] = '\0';
  if (strcmp(comment, "cache comment") == 0)
    return 0;
  fprintf(stderr, "cache-reconcile-save: %s: archive comment lost\n", what);
  return 1;
}

/* Expect new.zip to hold url with body (and its headers naming save), or
   no such entry when body is NULL. */
static int reconcile_expect_entry(httrackp *opt, const char *url,
                                  const char *save, const char *body,
                                  const char *what) {
  unzFile zip = hts_unzOpen_utf8(reconcile_st_path(opt, "hts-cache/new.zip"));
  char got[256];
  char extra[512];
  int n = -1;
  int extra_len = -1;

  assertf(zip != NULL);
  if (unzLocateFile(zip, url, 1) == UNZ_OK &&
      unzOpenCurrentFile(zip) == UNZ_OK) {
    extra_len = unzGetLocalExtrafield(zip, extra, sizeof(extra) - 1);
    n = unzReadCurrentFile(zip, got, sizeof(got) - 1);
    /* a bad CRC fails the close */
    if (unzCloseCurrentFile(zip) != UNZ_OK)
      n = -2;
  }
  unzClose(zip);
  if (body == NULL) {
    if (n == -1)
      return 0;
    fprintf(stderr, "cache-reconcile-save: %s: %s was kept\n", what, url);
    return 1;
  }
  if (n >= 0)
    got[n] = '\0';
  if (extra_len >= 0)
    extra[extra_len] = '\0';
  if (n < 0 || strcmp(got, body) != 0 || extra_len < 0 ||
      strstr(extra, save) == NULL) {
    fprintf(stderr, "cache-reconcile-save: %s: %s lost or damaged (%d)\n", what,
            url, n);
    return 1;
  }
  return 0;
}

/* An interrupted run that saved another URL under an old entry's file name:
   the promoted old.zip must not name that file for its own URL. */
typedef enum reconcile_st_blocker {
  RECONCILE_ST_NONE,
  RECONCILE_ST_DIR,
  RECONCILE_ST_SYMLINK
} reconcile_st_blocker;

/* Break the second central directory header of a two-entry zip. */
static void reconcile_break_second_entry(httrackp *opt, const char *name) {
  FILE *const fp = fopen(reconcile_st_path(opt, name), "r+b");
  long pos = 0;
  int seen = 0;
  char sig[4];

  assertf(fp != NULL);
  while (fseek(fp, pos, SEEK_SET) == 0 && fread(sig, 1, 4, fp) == 4) {
    if (memcmp(sig, "PK\001\002", 4) == 0 && ++seen == 2) {
      assertf(fseek(fp, pos, SEEK_SET) == 0 && fputc('X', fp) == 'X');
      break;
    }
    pos++;
  }
  assertf(seen == 2);
  fclose(fp);
}

/* Did the log say the filter was skipped? */
static hts_boolean reconcile_logged_fallback(FILE *log) {
  char line[512];

  rewind(log);
  while (fgets(line, sizeof(line), log) != NULL)
    if (strstr(line, "could not check the previous cache") != NULL)
      return HTS_TRUE;
  return HTS_FALSE;
}

static int cache_reconcile_save_selftest(httrackp *opt, const char *dir) {
  static const char *const RELEASE = "http://site/files/setup_1.zip";
  static const char *const UPLOAD = "http://site/files/setup~1.zip";
  static const char *const PAGE = "http://site/index.html";
  static const char *const MANUAL = "http://site/manual.pdf";
  char BIGSTK carried[HTS_URLMAXSIZE * 2];
  char BIGSTK outside[HTS_URLMAXSIZE * 2];
  const hts_log_type was_debug = opt->debug;
  FILE *const was_log = opt->log;
  int failures = 0;

  struct {
    const char *what;
    reconcile_st_entry fresh; /* the stopped run's only entry */
    int release_in_zip;
    const char *release_save;
    hts_boolean release_kept;
    reconcile_st_blocker blocker; /* what sits at reconcile.zip */
    hts_boolean damaged;          /* new.zip's directory breaks mid-walk */
  } cases[] = {
      {"taken",
       {UPLOAD, 0, "files/setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_FALSE},
      {"taken-by-page",
       {UPLOAD, 1, "files/setup_1.zip", "<html>"},
       0,
       "files/setup_1.zip",
       HTS_FALSE},
      {"taken-case",
       {UPLOAD, 0, "FILES/Setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_FALSE},
      {"taken-carried",
       {UPLOAD, 0, "files/setup_1.zip", ""},
       0,
       NULL,
       HTS_FALSE},
      {"same-url",
       {RELEASE, 0, "files/setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_TRUE},
      {"body-in-zip",
       {UPLOAD, 0, "files/setup_1.zip", ""},
       1,
       "files/setup_1.zip",
       HTS_TRUE},
      {"other-name",
       {UPLOAD, 0, "files/setup_1-2.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_TRUE},
      {"url-case",
       {"http://site/FILES/setup_1.zip", 0, "files/setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_FALSE},
      /* a failed copy puts old.zip back whole, as before the filter */
      {"copy-fails",
       {UPLOAD, 0, "files/setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_TRUE,
       RECONCILE_ST_DIR},
#ifndef _WIN32
      {"copy-fails-symlink",
       {UPLOAD, 0, "files/setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_TRUE,
       RECONCILE_ST_SYMLINK},
#endif
      /* an unreadable index promotes old.zip whole */
      {"damaged-new",
       {UPLOAD, 0, "files/setup_1.zip", ""},
       0,
       "files/setup_1.zip",
       HTS_TRUE,
       RECONCILE_ST_NONE,
       HTS_TRUE},
  };

  size_t i;

  selftest_setup_dir(opt, dir);
#ifdef _WIN32
  mkdir(reconcile_st_path(opt, "hts-cache"));
#else
  mkdir(reconcile_st_path(opt, "hts-cache"), HTS_PROTECT_FOLDER);
#endif
  opt->debug = LOG_WARNING; /* below the expected drop notices */
  strcpybuff(outside, reconcile_st_path(opt, "outside.txt"));
  strcpybuff(carried, StringBuff(opt->path_html_utf8));
  strcatbuff(carried, "files/setup_1.zip");
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *const save =
        cases[i].release_save != NULL ? cases[i].release_save : carried;
    const reconcile_st_entry old[] = {
        {PAGE, 1, "index.html", "<a href=files/setup_1.zip>"},
        {RELEASE, cases[i].release_in_zip, save,
         cases[i].release_in_zip ? "release" : ""},
        {MANUAL, 0, "manual.pdf", ""},
    };

    reconcile_wipe(opt);
    reconcile_put(opt, "hts-in_progress.lock", 0);
    reconcile_put_entries(opt, "hts-cache/old.zip", old, 3);
    if (cases[i].damaged) {
      const reconcile_st_entry fresh[] = {
          cases[i].fresh, {"http://site/other.html", 0, "other.html", ""}};

      reconcile_put_entries(opt, "hts-cache/new.zip", fresh, 2);
      reconcile_break_second_entry(opt, "hts-cache/new.zip");
    } else {
      reconcile_put_entries(opt, "hts-cache/new.zip", &cases[i].fresh, 1);
    }
    switch (cases[i].blocker) {
    case RECONCILE_ST_NONE:
      break;
    case RECONCILE_ST_DIR:
#ifdef _WIN32
      mkdir(reconcile_st_path(opt, "hts-cache/reconcile.zip"));
#else
      mkdir(reconcile_st_path(opt, "hts-cache/reconcile.zip"),
            HTS_PROTECT_FOLDER);
#endif
      break;
    case RECONCILE_ST_SYMLINK:
#ifndef _WIN32
      reconcile_put(opt, "outside.txt", 64);
      assertf(symlink(outside,
                      reconcile_st_path(opt, "hts-cache/reconcile.zip")) == 0);
#endif
      break;
    }
    opt->log = tmpfile();
    assertf(opt->log != NULL);
    hts_cache_reconcile(opt, CACHE_RECONCILE_INTERRUPTED);
    if (reconcile_logged_fallback(opt->log) !=
        (cases[i].blocker != RECONCILE_ST_NONE || cases[i].damaged)) {
      fprintf(stderr, "cache-reconcile-save: %s: wrong fallback warning\n",
              cases[i].what);
      failures++;
    }
    fclose(opt->log);
    opt->log = was_log;
    /* what sits at reconcile.zip is not ours to remove */
    switch (cases[i].blocker) {
    case RECONCILE_ST_NONE:
      break;
    case RECONCILE_ST_DIR:
      if (RMDIR(reconcile_st_path(opt, "hts-cache/reconcile.zip")) != 0) {
        fprintf(stderr, "cache-reconcile-save: %s: reconcile.zip removed\n",
                cases[i].what);
        failures++;
      }
      break;
    case RECONCILE_ST_SYMLINK:
#ifndef _WIN32
    {
      char target[HTS_URLMAXSIZE * 2];
      const ssize_t n =
          readlink(reconcile_st_path(opt, "hts-cache/reconcile.zip"), target,
                   sizeof(target) - 1);

      if (n < 0 || (size_t) n != strlen(outside) ||
          strncmp(target, outside, (size_t) n) != 0 || fsize(outside) != 64) {
        fprintf(stderr,
                "cache-reconcile-save: %s: reconcile.zip link or target "
                "touched\n",
                cases[i].what);
        failures++;
      }
      UNLINK(reconcile_st_path(opt, "hts-cache/reconcile.zip"));
      UNLINK(outside);
    }
#endif
    break;
    }
    failures += reconcile_expect_comment(opt, cases[i].what);
    failures += reconcile_expect_zip(
        opt, "hts-cache/new.zip", cases[i].release_kept ? 3 : 2, cases[i].what);
    failures += reconcile_expect(opt, "hts-cache/old.zip", -1, cases[i].what);
    failures +=
        reconcile_expect(opt, "hts-cache/reconcile.zip", -1, cases[i].what);
    failures += reconcile_expect_entry(opt, PAGE, "index.html", old[0].body,
                                       cases[i].what);
    failures += reconcile_expect_entry(
        opt, RELEASE, save, cases[i].release_kept ? old[1].body : NULL,
        cases[i].what);
    failures +=
        reconcile_expect_entry(opt, MANUAL, "manual.pdf", "", cases[i].what);
  }
  reconcile_wipe(opt);
  opt->debug = was_debug;
  return failures;
}

/* The pre-3.31 .dat/.ndx import was removed: cache_init must refuse the
   legacy pair, leave the files in place, and not flag an update run. */
static int cache_legacy_refused_selftest(httrackp *opt, const char *dir) {
  int failures = 0;
  int variant;

  selftest_tag = "cache-legacy";
  selftest_setup_dir(opt, dir);
#ifdef _WIN32
  mkdir(reconcile_st_path(opt, "hts-cache"));
#else
  mkdir(reconcile_st_path(opt, "hts-cache"), HTS_PROTECT_FOLDER);
#endif

  /* variant 0: old.dat/old.ndx (--update layout); 1: new.dat/new.ndx (ro) */
  for (variant = 0; variant < 2; variant++) {
    cache_back cache;
    const char *const dat =
        variant == 0 ? "hts-cache/old.dat" : "hts-cache/new.dat";
    const char *const ndx =
        variant == 0 ? "hts-cache/old.ndx" : "hts-cache/new.ndx";

    reconcile_wipe(opt);
    reconcile_put(opt, dat, 4096);
    reconcile_put(opt, ndx, 4096);
    opt->is_update = 0;
    selftest_open(&cache, opt, /*ro*/ variant == 1);
    if (cache_readable(&cache)) {
      printf("cache-legacy: variant %d imported a removed format\n", variant);
      failures++;
    }
    if (coucal_nitems(cache.hashtable) != 0) { /* no phantom index entries */
      printf("cache-legacy: variant %d imported index entries\n", variant);
      failures++;
    }
    if (opt->is_update) {
      printf("cache-legacy: variant %d flagged an update\n", variant);
      failures++;
    }
    if (fsize(reconcile_st_path(opt, dat)) != 4096 ||
        fsize(reconcile_st_path(opt, ndx)) != 4096) {
      printf("cache-legacy: variant %d touched the legacy files\n", variant);
      failures++;
    }
    if (cache.lst != NULL) {
      fclose(cache.lst);
      cache.lst = NULL;
    }
    if (cache.txt != NULL) {
      fclose(cache.txt);
      cache.txt = NULL;
    }
    selftest_close(&cache);
  }

  /* a healthy zip must win over stray legacy files, with no refusal */
  {
    cache_back cache;
    const char *const body = "<html>zip wins</html>";

    reconcile_wipe(opt);
    selftest_open_for_write(&cache, opt);
    store_entry(opt, &cache, "example.com", "/", "example.com/index.html", 200,
                "OK", "text/html", "utf-8", "", "", "", "", hts_span_of(body));
    selftest_close(&cache);
    reconcile_put(opt, "hts-cache/old.ndx", 4096);
    reconcile_put(opt, "hts-cache/old.dat", 4096);
    selftest_open_for_read(&cache, opt);
    if (!cache_readable(&cache)) {
      printf("cache-legacy: stray legacy files shadowed the zip cache\n");
      failures++;
    }
    failures +=
        check_entry(opt, &cache, "example.com", "/", 200, "OK", "text/html",
                    "utf-8", "", "", "", "", hts_span_of(body));
    if (fsize(reconcile_st_path(opt, "hts-cache/old.ndx")) != 4096 ||
        fsize(reconcile_st_path(opt, "hts-cache/old.dat")) != 4096) {
      printf("cache-legacy: zip-wins pass touched the legacy files\n");
      failures++;
    }
    if (cache.lst != NULL) {
      fclose(cache.lst);
      cache.lst = NULL;
    }
    if (cache.txt != NULL) {
      fclose(cache.txt);
      cache.txt = NULL;
    }
    selftest_close(&cache);
  }

  reconcile_wipe(opt);
  return failures;
}

/* --- read-side corruption injection --------------------------------------- */

/* 100 'A's: a placeholder header line long enough to be overwritten by a
   forged, over-long X-StatusMessage of the same byte length. */
#define CORRUPT_LONG_ETAG                                                      \
  "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"                         \
  "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"

/* Each case corrupts the victim and reads the canary back intact. */
#define CORRUPT_ADR "corrupt.example.com"
static char corrupt_body_a[33 + 1];
static char corrupt_body_b[44 + 1];

/* Write a fresh two-entry cache: /canary.html then the victim, fil with
   contenttype ctype. The victim carries `etag`, whose byte length is what a
   forged same-length header line overwriting it must match. */
static void corrupt_build_as(httrackp *opt, const char *etag, const char *fil,
                             const char *ctype) {
  cache_back cache;

  memset(corrupt_body_a, 'a', sizeof(corrupt_body_a) - 1);
  memset(corrupt_body_b, 'b', sizeof(corrupt_body_b) - 1);
  remove(reconcile_st_path(opt, "hts-cache/new.zip"));
  remove(reconcile_st_path(opt, "hts-cache/old.zip"));
  selftest_open_for_write(&cache, opt);
  store_entry(opt, &cache, CORRUPT_ADR, "/canary.html", "canary.html", 200,
              "OK", "text/html", "utf-8", "", "", "", "",
              hts_span_of(corrupt_body_a));
  store_entry(opt, &cache, CORRUPT_ADR, fil, fil + 1, 200, "OK", ctype, "utf-8",
              "", etag, "", "", hts_span_of(corrupt_body_b));
  selftest_close(&cache);
}

static void corrupt_build(httrackp *opt, const char *etag) {
  corrupt_build_as(opt, etag, "/victim.html", "text/html");
}

/* Like corrupt_build with a 20-char Etag, but the victim is headers-only
   (X-In-Cache: 0, body on disk): the shape every non-html file is stored
   with. */
static void corrupt_build_disk(httrackp *opt) {
  cache_back cache;
  htsblk w;
  char locw[4];
  char BIGSTK save[HTS_URLMAXSIZE * 2];
  char BIGSTK catbuff[HTS_URLMAXSIZE * 2];
  char *path;

  memset(corrupt_body_a, 'a', sizeof(corrupt_body_a) - 1);
  remove(reconcile_st_path(opt, "hts-cache/new.zip"));
  remove(reconcile_st_path(opt, "hts-cache/old.zip"));
  /* X-Save stored verbatim: see disk_fallback_selftest */
  assertf(hts_path_join(HTS_BUF(save), StringBuff(opt->path_html_utf8),
                        CORRUPT_ADR "/victim.bin"));
  selftest_open_for_write(&cache, opt);
  store_entry(opt, &cache, CORRUPT_ADR, "/canary.html", "canary.html", 200,
              "OK", "text/html", "utf-8", "", "", "", "",
              hts_span_of(corrupt_body_a));
  hts_init_htsblk(&w);
  w.statuscode = 200;
  w.size = (LLint) sizeof(corrupt_body_b) - 1;
  strcpybuff(w.msg, "OK");
  strcpybuff(w.contenttype, "application/octet-stream");
  strcpybuff(w.etag, "AAAAAAAAAAAAAAAAAAAA");
  locw[0] = '\0';
  w.location = locw;
  w.is_write = 0;
  cache_add(opt, &cache, &w, CORRUPT_ADR, "/victim.bin", save,
            0 /* all_in_cache */, NULL);
  selftest_close(&cache);
  /* a header probe compares this file's size with X-Size */
  path = fconv(catbuff, sizeof(catbuff), save);
  (void) structcheck(path);
  assertf(st_sparse_file(path, w.size) == 0);
}

/* Patch the nth of total occurrences of pat in new.zip. `line` demands the
   match span a whole header line, so a placeholder longer than the forged
   replacement cannot leave its tail on the value. */
static void corrupt_patch_bytes(httrackp *opt, hts_span pat, const char *rep,
                                size_t nth, size_t total, hts_boolean line) {
  LLint fsz = 0;
  char *data = readfile2(reconcile_st_path(opt, "hts-cache/new.zip"), &fsz);
  const size_t n = (size_t) fsz;
  size_t k, hits = 0, at = 0;
  FILE *fp;

  assertf(data != NULL);
  for (k = 0; k + pat.len <= n; k++) {
    if (memcmp(data + k, pat.p, pat.len) == 0) {
      hits++;
      if (hits == nth)
        at = k;
    }
  }
  assertf(hits == total);
  /* a shorter replacement would be read past its end */
  assertf(strlen(rep) == pat.len);
  if (line) {
    assertf(at > 0 && data[at - 1] == '\n');
    assertf(at + pat.len + 2 <= n);
    assertf(memcmp(data + at + pat.len, "\r\n", 2) == 0);
  }
  memcpy(data + at, rep, pat.len);
  fp = fopen(reconcile_st_path(opt, "hts-cache/new.zip"), "wb");
  assertf(fp != NULL);
  assertf(hts_fwrite_exact(data, n, fp));
  fclose(fp);
  freet(data);
}

/* Forge one whole header line, same byte length, so the zip offsets hold. */
static void corrupt_patch(httrackp *opt, hts_span pat, const char *rep,
                          size_t nth, size_t total) {
  corrupt_patch_bytes(opt, pat, rep, nth, total, HTS_TRUE);
}

/* Garbage the first bytes of the victim's deflated data (2nd local header). */
static void corrupt_victim_body(httrackp *opt) {
  LLint fsz = 0;
  char *data = readfile2(reconcile_st_path(opt, "hts-cache/new.zip"), &fsz);
  const size_t n = (size_t) fsz;
  size_t k, hits = 0, off = 0;
  FILE *fp;

  assertf(data != NULL);
  for (k = 0; k + 4 <= n; k++) {
    if (memcmp(data + k, "PK\x03\x04", 4) == 0 && ++hits == 2) {
      const size_t namelen =
          (unsigned char) data[k + 26] | ((unsigned char) data[k + 27] << 8);
      const size_t extralen =
          (unsigned char) data[k + 28] | ((unsigned char) data[k + 29] << 8);

      off = k + 30 + namelen + extralen;
    }
  }
  assertf(hits == 2);
  assertf(off != 0 && off + 4 <= n);
  memset(data + off, 0xFF, 4);
  fp = fopen(reconcile_st_path(opt, "hts-cache/new.zip"), "wb");
  assertf(fp != NULL);
  assertf(hts_fwrite_exact(data, n, fp));
  fclose(fp);
  freet(data);
}

/* Flip the victim's stored CRC in both headers, which must agree or the open
   fails before anything inflates. */
static void corrupt_victim_crc(httrackp *opt) {
  LLint fsz = 0;
  char *data = readfile2(reconcile_st_path(opt, "hts-cache/new.zip"), &fsz);
  const size_t n = (size_t) fsz;
  size_t k, local = 0, central = 0, hits = 0;
  FILE *fp;

  assertf(data != NULL);
  for (k = 0; k + 4 <= n; k++) {
    if (memcmp(data + k, "PK\x03\x04", 4) == 0 && ++hits == 2)
      local = k + 14;
  }
  assertf(hits == 2);
  hits = 0;
  for (k = 0; k + 4 <= n; k++) {
    if (memcmp(data + k, "PK\x01\x02", 4) == 0 && ++hits == 2)
      central = k + 16;
  }
  assertf(hits == 2);
  assertf(local != 0 && local + 4 <= n && central != 0 && central + 4 <= n);
  /* An empty member's real CRC is 0, which could match by luck. */
  memset(data + local, 0x5A, 4);
  memset(data + central, 0x5A, 4);
  fp = fopen(reconcile_st_path(opt, "hts-cache/new.zip"), "wb");
  assertf(fp != NULL);
  assertf(hts_fwrite_exact(data, n, fp));
  fclose(fp);
  freet(data);
}

/* The victim must be rejected with wantmsg and the canary decode intact. */
static int corrupt_expect_victim_fil(httrackp *opt, const char *fil,
                                     const char *wantmsg, const char *what) {
  cache_back cache;
  htsblk v, c;
  char BIGSTK lv[HTS_URLMAXSIZE * 2];
  char BIGSTK lc[HTS_URLMAXSIZE * 2];
  int fail = 0;

  selftest_open_for_read(&cache, opt);
  lv[0] = lc[0] = '\0';
  v = cache_read_ro(opt, &cache, CORRUPT_ADR, fil, "", HTS_BUF(lv));
  if (v.statuscode != STATUSCODE_INVALID) {
    fprintf(stderr, "%s: %s: victim: statuscode is %d, expected %d\n",
            selftest_tag, what, v.statuscode, STATUSCODE_INVALID);
    fail++;
  }
  if (wantmsg != NULL && strcmp(v.msg, wantmsg) != 0) {
    fprintf(stderr, "%s: %s: victim: msg is '%s', expected '%s'\n",
            selftest_tag, what, v.msg, wantmsg);
    fail++;
  }
  /* a rejected read must not hand back a body sized for another file */
  if (v.adr != NULL) {
    fprintf(stderr, "%s: %s: victim: rejected read kept a body\n", selftest_tag,
            what);
    fail++;
  }
  c = cache_read_ro(opt, &cache, CORRUPT_ADR, "/canary.html", "", HTS_BUF(lc));
  if (c.statuscode != 200 || c.adr == NULL ||
      c.size != (LLint) strlen(corrupt_body_a) ||
      memcmp(c.adr, corrupt_body_a, strlen(corrupt_body_a)) != 0) {
    fprintf(stderr, "%s: %s: canary tainted (status %d)\n", selftest_tag, what,
            c.statuscode);
    fail++;
  }
  if (v.adr != NULL)
    freet(v.adr);
  if (c.adr != NULL)
    freet(c.adr);
  selftest_close(&cache);
  return fail;
}

static int corrupt_expect_victim(httrackp *opt, const char *wantmsg,
                                 const char *what) {
  return corrupt_expect_victim_fil(opt, "/victim.html", wantmsg, what);
}

/* Read the /victim.bin body straight to a file, as a non-html update does. */
static int corrupt_expect_victim_to_disk(httrackp *opt, const char *wantmsg,
                                         const char *what) {
  cache_back cache;
  htsblk v;
  char BIGSTK save[HTS_URLMAXSIZE * 2];
  char BIGSTK loc[HTS_URLMAXSIZE * 2];
  int fail = 0;

  assertf(hts_path_join(HTS_BUF(save), StringBuff(opt->path_html_utf8),
                        CORRUPT_ADR "/victim.bin"));
  selftest_open_for_read(&cache, opt);
  loc[0] = '\0';
  v = cache_readex(opt, &cache, CORRUPT_ADR, "/victim.bin", save, HTS_BUF(loc),
                   hts_buf_none(), 0);
  if (v.statuscode != STATUSCODE_INVALID || strcmp(v.msg, wantmsg) != 0) {
    fprintf(stderr, "%s: %s: victim: %d '%s', expected %d '%s'\n", selftest_tag,
            what, v.statuscode, v.msg, STATUSCODE_INVALID, wantmsg);
    fail++;
  }
  freet(v.adr);
  selftest_close(&cache);
  return fail;
}

/* Headers-only probe of the disk victim. */
static htsblk corrupt_probe_disk(httrackp *opt) {
  cache_back cache;
  htsblk v;
  char BIGSTK lv[HTS_URLMAXSIZE * 2];

  selftest_open_for_read(&cache, opt);
  lv[0] = '\0';
  v = cache_read_ro(opt, &cache, CORRUPT_ADR, "/victim.bin", NULL, HTS_BUF(lv));
  if (v.adr != NULL)
    freet(v.adr);
  selftest_close(&cache);
  return v;
}

/* The header probe must parse OK with the size kept. */
static int corrupt_expect_disk_header(httrackp *opt, LLint wantsize,
                                      const char *what) {
  const htsblk v = corrupt_probe_disk(opt);

  if (v.statuscode == 200 && v.size == wantsize)
    return 0;
  fprintf(stderr,
          "%s: %s: statuscode %d size " LLintP ", expected 200/" LLintP "\n",
          selftest_tag, what, v.statuscode, (LLint) v.size, wantsize);
  return 1;
}

/* The header probe must refuse a file whose size is not X-Size. */
static int corrupt_expect_disk_resized(httrackp *opt, const char *what) {
  static const char wantmsg[] = "Previous cache file has another size";
  const htsblk v = corrupt_probe_disk(opt);

  if (v.statuscode == STATUSCODE_INVALID && strcmp(v.msg, wantmsg) == 0)
    return 0;
  fprintf(stderr, "%s: %s: statuscode %d '%s', expected %d '%s'\n",
          selftest_tag, what, v.statuscode, v.msg, STATUSCODE_INVALID, wantmsg);
  return 1;
}

/* Resize the disk victim to size bytes, and return 0 or the errno. */
static int corrupt_resize_disk(httrackp *opt, LLint size) {
  char BIGSTK save[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];

  assertf(hts_path_join(HTS_BUF(save), StringBuff(opt->path_html_utf8),
                        CORRUPT_ADR "/victim.bin"));
  return st_sparse_file(fconv(catbuff, sizeof(catbuff), save), size);
}

/* An over-long field from a foreign cache must clip, not abort: the entry
   still reads, clipped to capacity, and the canary survives. */
static int corrupt_expect_victim_clipped(httrackp *opt, size_t wantmsg,
                                         size_t wantlastmod, const char *what) {
  cache_back cache;
  htsblk v, c;
  char BIGSTK lv[HTS_URLMAXSIZE * 2];
  char BIGSTK lc[HTS_URLMAXSIZE * 2];
  int fail = 0;

  selftest_open_for_read(&cache, opt);
  lv[0] = lc[0] = '\0';
  v = cache_read_ro(opt, &cache, CORRUPT_ADR, "/victim.html", "", HTS_BUF(lv));
  if (v.statuscode != 200) {
    fprintf(stderr, "%s: %s: status %d, expected 200\n", selftest_tag, what,
            v.statuscode);
    fail++;
  }
  if (wantmsg != (size_t) -1 && strlen(v.msg) != wantmsg) {
    fprintf(stderr, "%s: %s: msg len %u, expected %u\n", selftest_tag, what,
            (unsigned) strlen(v.msg), (unsigned) wantmsg);
    fail++;
  }
  if (wantlastmod != (size_t) -1 && strlen(v.lastmodified) != wantlastmod) {
    fprintf(stderr, "%s: %s: lastmodified len %u, expected %u\n", selftest_tag,
            what, (unsigned) strlen(v.lastmodified), (unsigned) wantlastmod);
    fail++;
  }
  c = cache_read_ro(opt, &cache, CORRUPT_ADR, "/canary.html", "", HTS_BUF(lc));
  if (c.statuscode != 200 || c.adr == NULL ||
      c.size != (LLint) strlen(corrupt_body_a) ||
      memcmp(c.adr, corrupt_body_a, strlen(corrupt_body_a)) != 0) {
    fprintf(stderr, "%s: %s: canary tainted (status %d)\n", selftest_tag, what,
            c.statuscode);
    fail++;
  }
  if (v.adr != NULL)
    freet(v.adr);
  if (c.adr != NULL)
    freet(c.adr);
  selftest_close(&cache);
  return fail;
}

/* One zip corruption case: build, patch, then check victim+canary in-session.
 */
static int corrupt_case_zip(httrackp *opt, const char *pat, const char *rep,
                            size_t nth, size_t total, const char *wantmsg,
                            const char *what) {
  corrupt_build(opt, "");
  corrupt_patch(opt, hts_span_of(pat), rep, nth, total);
  return corrupt_expect_victim(opt, wantmsg, what);
}

/* Inject read-side corruption (zip byte surgery: bad size, header, deflate)
   under <dir> and assert every case degrades to STATUSCODE_INVALID without
   tainting a sibling entry. */
static int cache_corruption_selftest(httrackp *opt, const char *dir) {
  int failures = 0;

  selftest_tag = "cache-corrupt";
  selftest_setup_dir(opt, dir);

  failures +=
      corrupt_case_zip(opt, "X-Size: 44", "X-Size: 99", 1, 1,
                       "Cache Read Error : Read Data", "oversized X-Size");
  failures +=
      corrupt_case_zip(opt, "X-Size: 44", "X-Size: -4", 1, 1,
                       "Cache Read Error : Bad Size", "negative X-Size");
  /* both entries carry the line; the victim's is the second */
  failures += corrupt_case_zip(opt, "X-In-Cache: 1", "X-In-Cache: 0", 2, 2,
                               "Previous cache file not found (empty filename)",
                               "blanked X-In-Cache");
  /* X-Save is a filename the reader opens and renames, so a ".." in it would
     reach outside the mirror. Same length, as corrupt_patch requires. */
  failures += corrupt_case_zip(
      opt, "X-Save: victim.html", "X-Save: ../vic.html", 1, 1,
      "Cache Read Error : Bad Filename", "X-Save escaping the mirror");
  /* With no -O the root is "", so an absolute name must be refused too.
     Both names are 11 bytes, for corrupt_patch. */
  failures += corrupt_case_zip(
      opt, "X-Save: victim.html", "X-Save: /etc/passwd", 1, 1,
      "Cache Read Error : Bad Filename", "X-Save naming an absolute path");
  /* smashed local file header: the entry is dropped at index load */
  corrupt_build(opt, "");
  corrupt_patch_bytes(opt, hts_span_of("PK\x03\x04"), "XK\x03\x04", 2, 2,
                      HTS_FALSE);
  failures += corrupt_expect_victim(opt, "File Cache Entry Not Found",
                                    "smashed local header");

  corrupt_build(opt, "");
  corrupt_victim_body(opt);
  failures += corrupt_expect_victim(opt, "Cache Read Error : Read Data",
                                    "garbled deflate stream");

  /* the chunked copy to disk must stop on zlib's negative error code */
  corrupt_build_as(opt, "", "/victim.bin", "application/octet-stream");
  corrupt_victim_body(opt);
  failures += corrupt_expect_victim_to_disk(opt, "Cache Read Error : Read Data",
                                            "garbled deflate stream to disk");

  corrupt_build(opt, "");
  corrupt_victim_crc(opt);
  failures += corrupt_expect_victim(opt, "Cache Read Error : CRC",
                                    "body inflates, CRC does not match");

  /* A corrupt cache can hold a field wider than ours. Clipping keeps the
     entry; aborting would take the crawl down. Overwrite the placeholder Etag
     line in place, same byte length, so the zip offsets stay intact. */
  corrupt_build(opt, CORRUPT_LONG_ETAG);
  corrupt_patch(opt, hts_span_of("Etag: " CORRUPT_LONG_ETAG),
                "X-StatusMessage: " /* 17 + 89 = 106 */
                "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
                "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
                1, 1);
  failures +=
      corrupt_expect_victim_clipped(opt, sizeof(((htsblk *) 0)->msg) - 1,
                                    (size_t) -1, "over-long X-StatusMessage");

  /* lastmodified[64] is narrower than msg[80], so a single hardcoded clip
     length cannot fit both. */
  corrupt_build(opt, CORRUPT_LONG_ETAG);
  corrupt_patch(opt, hts_span_of("Etag: " CORRUPT_LONG_ETAG),
                "Last-Modified: " /* 15 + 91 = 106 */
                "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
                "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
                1, 1);
  failures += corrupt_expect_victim_clipped(
      opt, (size_t) -1, sizeof(((htsblk *) 0)->lastmodified) - 1,
      "over-long Last-Modified");

  /* An X-Size above INT_MAX goes negative in the (int) cast for malloc.
     A same-length X-Size line replaces the long Etag. */
  corrupt_build(opt, "AAAAAAAAAAAAAAAAAAAA");
  corrupt_patch(opt, hts_span_of("Etag: AAAAAAAAAAAAAAAAAAAA"),
                "X-Size: 2147483648AAAAAAAA", 1, 1);
  failures += corrupt_expect_victim(opt, "Cache Read Error : Bad Size",
                                    "X-Size above INT_MAX");

  /* A headers-only entry (X-In-Cache: 0) may carry an X-Size >= INT_MAX: that
     is how every >2GB non-html file is stored. It must survive a header probe
     (or every update re-fetches the file); an in-memory read still rejects. */
  corrupt_build_disk(opt);
  failures +=
      corrupt_expect_disk_header(opt, (LLint) sizeof(corrupt_body_b) - 1,
                                 "headers-only, file of the cached size");
  /* a 304 would validate a file of another size, then delete it */
  assertf(corrupt_resize_disk(opt, (LLint) sizeof(corrupt_body_b)) == 0);
  failures += corrupt_expect_disk_resized(opt, "file larger than X-Size");
  corrupt_patch(opt, hts_span_of("Etag: AAAAAAAAAAAAAAAAAAAA"),
                "X-Size: 2147483648AAAAAAAA", 1, 1);
  failures += corrupt_expect_disk_resized(opt, "file smaller than X-Size");
  {
    const int err = corrupt_resize_disk(opt, (LLint) 2147483648LL);

    if (err == 0)
      failures += corrupt_expect_disk_header(
          opt, (LLint) 2147483648LL, "headers-only X-Size above INT_MAX");
    else /* EFBIG on a file system capped below 2GB; the .test reports it */
      printf("%s: SKIP headers-only X-Size above INT_MAX: no 2GB file (%s)\n",
             selftest_tag, strerror(err));
    /* shrink the file: the next read only needs it present */
    (void) corrupt_resize_disk(opt, 1);
  }
  failures += corrupt_expect_victim_fil(opt, "/victim.bin",
                                        "Cache Read Error : Bad Size",
                                        "in-memory X-Size above INT_MAX");

  /* exactly INT_MAX pins the >= boundary: (int) r.size + 1 would overflow */
  corrupt_build_disk(opt);
  corrupt_patch(opt, hts_span_of("Etag: AAAAAAAAAAAAAAAAAAAA"),
                "X-Size: 2147483647AAAAAAAA", 1, 1);
  failures += corrupt_expect_victim_fil(opt, "/victim.bin",
                                        "Cache Read Error : Bad Size",
                                        "in-memory X-Size at INT_MAX");

  /* a body file shorter than X-Size, whose message holds an errno */
  corrupt_build_disk(opt);
  assertf(corrupt_resize_disk(opt, (LLint) sizeof(corrupt_body_b) - 2) == 0);
  failures += corrupt_expect_victim_fil(opt, "/victim.bin", NULL,
                                        "in-memory body file cut short");

  /* the negative check must stay global, headers-only included */
  corrupt_build_disk(opt);
  corrupt_patch(opt, hts_span_of("Etag: AAAAAAAAAAAAAAAAAAAA"),
                "X-Size: -2147483648AAAAAAA", 1, 1);
  failures += corrupt_expect_victim_fil(opt, "/victim.bin",
                                        "Cache Read Error : Bad Size",
                                        "headers-only negative X-Size");

  return failures;
}

/* Header block of the ZIP's first entry, from its local extra field. By
   position, not name: unzLocateFile compares through a 256-byte buffer and
   cannot find the multi-KB entry name this test writes. */
static int read_first_entry_extra(const char *path, hts_buf extra) {
  unzFile z = unzOpen(path);
  int elen = -1;

  if (z == NULL)
    return -1;
  if (unzGoToFirstFile(z) == UNZ_OK && unzOpenCurrentFile(z) == UNZ_OK) {
    elen = unzGetLocalExtrafield(z, extra.p, (unsigned) (extra.size - 1));
    if (elen >= 0) {
      extra.p[elen] = '\0';
    }
    unzCloseCurrentFile(z);
  }
  unzClose(z);
  return elen;
}

static void fill_str(hts_buf s, size_t len, char c) {
  assertf(len < s.size);
  memset(s.p, c, len);
  s.p[len] = '\0';
}

/* The reader may only clip, so a value must read back as a prefix of
   the written one, at least `least` bytes long. */
static int check_prefix(const char *what, const char *got, const char *want,
                        size_t least) {
  const size_t len = strlen(got);

  if (len < least || strncmp(got, want, len) != 0) {
    fprintf(stderr,
            "cache-hdrbounds: %s reads back '%.32s...' (%d bytes), expected a "
            "prefix of the %d written, at least %d long\n",
            what, got, (int) len, (int) strlen(want), (int) least);
    return 1;
  }
  return 0;
}

/* With every field at its cap, the writer must drop whole fields and
   round-trip the rest. Returns the failed-check count. */
static int cache_header_bounds_selftest(httrackp *opt, const char *dir) {
  int failures = 0;
  cache_back cache;
  /* every htsblk field at the cap its declaration allows */
  static char msg[80], ctype[HTS_MIMETYPE_SIZE], charset[HTS_MIMETYPE_SIZE];
  static char etag[256], cdispo[256], location[HTS_LOCATION_SIZE];
  /* url_adr/url_fil/save are all lien_back-sized, so the three alone reach
     6 KB, past the header block the writer builds them in */
  static char big_adr[HTS_URLMAXSIZE * 2], big_fil[HTS_URLMAXSIZE * 2];
  static char big_save[HTS_URLMAXSIZE * 2];
  /* the control: same maxed fields, but a URL short enough to leave the header
     block room, so nothing is dropped and the round-trip must be exact */
  static char ok_fil[HTS_URLMAXSIZE];
  const char *const ok_adr = "example.com";
  const char *const ok_save = "example.com/big.html";
  const char *const body = "<html><body>maxed</body></html>";

  fill_str(HTS_BUF(msg), sizeof(msg) - 1, 'M');
  fill_str(HTS_BUF(ctype), sizeof(ctype) - 1, 'C');
  fill_str(HTS_BUF(charset), sizeof(charset) - 1, 'H');
  fill_str(HTS_BUF(etag), sizeof(etag) - 1, 'E');
  fill_str(HTS_BUF(cdispo), sizeof(cdispo) - 1, 'D');
  fill_str(HTS_BUF(location), sizeof(location) - 1, 'L');
  fill_str(HTS_BUF(big_adr), sizeof(big_adr) - 1, 'a');
  big_fil[0] = '/';
  fill_str(hts_buf_skip(HTS_BUF(big_fil), 1), 2046, 'f');
  fill_str(HTS_BUF(big_save), sizeof(big_save) - 1, 'S');
  ok_fil[0] = '/';
  fill_str(hts_buf_skip(HTS_BUF(ok_fil), 1), sizeof(ok_fil) - 2, 'k');

  {
    char base[HTS_URLMAXSIZE];

    strcpybuff(base, dir);
    if (base[0] != '\0' && hts_lastchar(base) != '/') {
      strcatbuff(base, "/");
    }
    StringCopy(opt->path_log, base);
    StringCopy(opt->path_html, base);
    StringCopy(opt->path_html_utf8, base);
  }
  opt->cache = HTS_CACHE_PRIORITY;

  selftest_open_for_write(&cache, opt);
  store_entry(opt, &cache, big_adr, big_fil, big_save, 200, msg, ctype, charset,
              "Mon, 01 Jan 2024 00:00:00 GMT", etag, location, cdispo,
              hts_span_of(body));
  store_entry(opt, &cache, ok_adr, ok_fil, ok_save, 200, msg, ctype, charset,
              "Mon, 01 Jan 2024 00:00:00 GMT", etag, location, cdispo,
              hts_span_of(body));
  selftest_close(&cache);

  /* Read the header straight from the ZIP, not through cache_readex: a runtime
     that does not trap the overrun would store the block and still pass. */
  {
    char zippath[HTS_URLMAXSIZE];
    static char extra[CACHE_HEADERS_SIZE * 4];
    size_t elen;

    slprintfbuff_clip(zippath, sizeof(zippath), "%shts-cache/new.zip",
                      StringBuff(opt->path_log));
    if (read_first_entry_extra(zippath, HTS_BUF(extra)) < 0) {
      fprintf(stderr, "cache-hdrbounds: maxed entry missing from the ZIP\n");
      failures++;
    } else if (strstr(extra, cdispo) == NULL) {
      /* an early-out writer would leave the control entry first, and every
         check below would then pass on the wrong block */
      fprintf(stderr,
              "cache-hdrbounds: first ZIP entry is not the maxed one\n");
      failures++;
    } else {
      elen = strlen(extra);
      if (elen >= CACHE_HEADERS_SIZE) {
        fprintf(stderr,
                "cache-hdrbounds: header block is %d bytes, past the writer's "
                "%d-byte buffer\n",
                (int) elen, (int) CACHE_HEADERS_SIZE);
        failures++;
      }
      if (elen < 2 || strcmp(extra + elen - 2, "\r\n") != 0) {
        fprintf(stderr, "cache-hdrbounds: header block ends mid-line\n");
        failures++;
      }
      /* X-Fil is written last, so its absence proves the block filled. */
      if (strstr(extra, "X-Fil: ") != NULL) {
        fprintf(stderr,
                "cache-hdrbounds: the maxed entry no longer fills the %d-byte "
                "block (%d bytes); this case has stopped testing the bound\n",
                (int) CACHE_HEADERS_SIZE, (int) elen);
        failures++;
      }
      /* X-Save is the only one of the three a reader acts on, so a full block
         must not be what drops it */
      if (strstr(extra, "X-Save: ") == NULL) {
        fprintf(stderr, "cache-hdrbounds: X-Save was dropped from a full "
                        "block; it must be written before X-Addr/X-Fil\n");
        failures++;
      }
    }
  }

  selftest_open_for_read(&cache, opt);
  {
    char *locbuf = malloct(HTS_LOCATION_SIZE);
    htsblk r;

    locbuf[0] = '\0';
    r = cache_read_ro(opt, &cache, ok_adr, ok_fil, "",
                      hts_buf_at(locbuf, HTS_LOCATION_SIZE));
    if (r.statuscode != 200) {
      fprintf(stderr,
              "cache-hdrbounds: entry after the overflowing one reads "
              "statuscode %d, expected 200\n",
              r.statuscode);
      failures++;
    }
    /* a header block that fits loses nothing */
    if (strcmp(r.msg, msg) != 0 || strcmp(r.contenttype, ctype) != 0 ||
        strcmp(r.charset, charset) != 0 || strcmp(r.etag, etag) != 0 ||
        strcmp(r.cdispo, cdispo) != 0) {
      fprintf(stderr, "cache-hdrbounds: a maxed field did not round-trip\n");
      failures++;
    }
    /* the reader clips this to its line buffer (1014 of the 2047 bytes at the
       current HTS_URLMAXSIZE); the floor only has to rule out a real loss */
    failures += check_prefix("location", locbuf, location, 1000);
    if (r.adr == NULL || r.size != (LLint) strlen(body) ||
        memcmp(r.adr, body, strlen(body)) != 0) {
      fprintf(stderr, "cache-hdrbounds: body did not round-trip\n");
      failures++;
    }
    if (r.adr != NULL) {
      freet(r.adr);
    }
    freet(locbuf);
  }
  selftest_close(&cache);

  return failures;
}

/* A URL the cache cannot hold must read as a miss, never abort. */
static int expect_miss(httrackp *opt, cache_back *cache, const char *adr,
                       const char *fil) {
  htsblk r = cache_read_ro(opt, cache, adr, fil, "", hts_buf_none());
  int failures = 0;

  if (r.statuscode != STATUSCODE_INVALID) {
    fprintf(stderr,
            "%s: an unstorable URL reads statuscode %d, expected a "
            "miss\n",
            selftest_tag, r.statuscode);
    failures++;
  }
  /* no caller buffer, so no pointer into the reader's stack */
  if (r.location != NULL) {
    fprintf(stderr, "%s: a read with no location buffer returned one\n",
            selftest_tag);
    failures++;
  }
  if (r.adr != NULL) {
    freet(r.adr);
  }
  return failures;
}

/* A cache ZIP whose first entry name is longer than the writer can emit,
   followed by a sane one; minizip hands such a name back unterminated. */
static int urlbounds_write_foreign_zip(const char *zippath, size_t namelen) {
  static const char hdr[] = "HTTP/1.1 200 OK\r\nX-In-Cache: 1\r\n"
                            "X-StatusCode: 200\r\nX-Size: 4\r\n"
                            "X-StatusMessage: OK\r\n"
                            "Content-Type: text/html\r\nX-Charset: utf-8\r\n";
  static char longname[CACHE_ENTRYNAME_SIZE * 2];
  const char *const body = "okay";
  zip_fileinfo fi;
  zipFile z = zipOpen(zippath, APPEND_STATUS_CREATE);
  int err = 0;
  int i;

  if (z == NULL) {
    return -1;
  }
  memset(&fi, 0, sizeof(fi));
  fill_str(HTS_BUF(longname), namelen, 'z');
  memcpy(longname, "http://", 7);
  for (i = 0; i < 2; i++) {
    const char *const name = i == 0 ? longname : "http://example.com/sane.html";

    err |= zipOpenNewFileInZip(z, name, &fi, hdr, (uInt) strlen(hdr), NULL, 0,
                               NULL, Z_DEFLATED, Z_DEFAULT_COMPRESSION);
    err |= zipWriteInFileInZip(z, body, (int) strlen(body));
    err |= zipCloseFileInZip(z);
  }
  err |= zipClose(z, NULL);
  return err;
}

/* URLs at (and past) the cache API's length cap: store and lookup must neither
   abort nor alias two keys. Returns the failed-check count. */
static int cache_url_bounds_selftest(httrackp *opt, const char *dir) {
  int failures = 0;
  cache_back cache;
  /* the largest pair lien_back can hold, and a twin differing only in its last
     byte: a key clipped anywhere on the path aliases the two together */
  static char big_adr[HTS_URLMAXSIZE * 2], big_fil[HTS_URLMAXSIZE * 2];
  static char twin_fil[HTS_URLMAXSIZE * 2];
  /* These exceed every buffer on the path, so the cache must drop them. */
  static char huge_fil[CACHE_ENTRYNAME_SIZE * 2];
  static char huge_adr[CACHE_ENTRYNAME_SIZE * 2];
  /* the key a writer that clipped huge_fil would have stored it under */
  static char decoy_fil[HTS_URLMAXSIZE * 2];
  const char *const short_adr = "example.com";
  const char *const short_fil = "/after.html";
  const char *const big_body = "<html><body>maxed</body></html>";
  const char *const twin_body = "<html><body>twin</body></html>";
  const char *const short_body = "<html><body>after</body></html>";
  const char *const decoy_body = "<html><body>decoy</body></html>";
  const char *const lm = "Mon, 01 Jan 2024 00:00:00 GMT";

  fill_str(HTS_BUF(big_adr), sizeof(big_adr) - 1, 'a');
  big_fil[0] = '/';
  fill_str(hts_buf_skip(HTS_BUF(big_fil), 1), sizeof(big_fil) - 2, 'f');
  memcpy(twin_fil, big_fil, sizeof(twin_fil));
  twin_fil[sizeof(twin_fil) - 2] = 'g';
  huge_fil[0] = '/';
  fill_str(hts_buf_skip(HTS_BUF(huge_fil), 1), sizeof(huge_fil) - 2, 'h');
  fill_str(HTS_BUF(huge_adr), sizeof(huge_adr) - 1, 'A');
  decoy_fil[0] = '/';
  fill_str(hts_buf_skip(HTS_BUF(decoy_fil), 1), sizeof(decoy_fil) - 2, 'h');

  selftest_tag = "cache-urlbounds";
  selftest_setup_dir(opt, dir);

  selftest_open_for_write(&cache, opt);
  store_entry(opt, &cache, big_adr, big_fil, "example.com/big.html", 200, "OK",
              "text/html", "utf-8", lm, "", "", "", hts_span_of(big_body));
  store_entry(opt, &cache, big_adr, twin_fil, "example.com/twin.html", 200,
              "OK", "text/html", "utf-8", lm, "", "", "",
              hts_span_of(twin_body));
  /* stored first, so a writer that clipped rather than dropped would overwrite
     it under its own key */
  store_entry(opt, &cache, big_adr, decoy_fil, "example.com/decoy.html", 200,
              "OK", "text/html", "utf-8", lm, "", "", "",
              hts_span_of(decoy_body));
  store_entry(opt, &cache, big_adr, huge_fil, "example.com/huge.html", 200,
              "OK", "text/html", "utf-8", lm, "", "", "",
              hts_span_of("dropped"));
  store_entry(opt, &cache, huge_adr, "/short.html", "example.com/wide.html",
              200, "OK", "text/html", "utf-8", lm, "", "", "",
              hts_span_of("dropped"));
  /* written after the dropped one: the drop must cost nothing but itself */
  store_entry(opt, &cache, short_adr, short_fil, "example.com/after.html", 200,
              "OK", "text/html", "utf-8", lm, "", "", "",
              hts_span_of(short_body));
  selftest_close(&cache);

  selftest_open_for_read(&cache, opt);
  /* the twin differs from the maxed entry only in its last byte: a key clipped
     anywhere on the path serves one for the other */
  failures += check_entry(opt, &cache, big_adr, big_fil, 200, "OK", "text/html",
                          "utf-8", lm, "", "", "", hts_span_of(big_body));
  failures +=
      check_entry(opt, &cache, big_adr, twin_fil, 200, "OK", "text/html",
                  "utf-8", lm, "", "", "", hts_span_of(twin_body));
  failures +=
      check_entry(opt, &cache, short_adr, short_fil, 200, "OK", "text/html",
                  "utf-8", lm, "", "", "", hts_span_of(short_body));
  failures +=
      check_entry(opt, &cache, big_adr, decoy_fil, 200, "OK", "text/html",
                  "utf-8", lm, "", "", "", hts_span_of(decoy_body));
  failures += expect_miss(opt, &cache, big_adr, huge_fil);
  failures += expect_miss(opt, &cache, huge_adr, "/short.html");
  selftest_close(&cache);

  /* An entry name past every buffer on the path must be skipped. */
  {
    char zippath[HTS_URLMAXSIZE];
    /* no pair of lien_back fields reaches this key, so look it up as one */
    static char foreign_fil[CACHE_KEY_SIZE];

    slprintfbuff_clip(zippath, sizeof(zippath), "%shts-cache/new.zip",
                      StringBuff(opt->path_log));
    if (urlbounds_write_foreign_zip(zippath, CACHE_ENTRYNAME_SIZE - 2) != 0) {
      fprintf(stderr, "cache-urlbounds: could not write the foreign cache\n");
      failures++;
    } else {
      /* the name the loader saw, minus the "http://" the index load strips */
      fill_str(HTS_BUF(foreign_fil), CACHE_ENTRYNAME_SIZE - 2 - 7, 'z');
      selftest_open_for_read(&cache, opt);
      failures += check_entry(opt, &cache, "example.com", "/sane.html", 200,
                              "OK", "text/html", "utf-8", "", "", "", "",
                              hts_span_of("okay"));
      failures += expect_miss(opt, &cache, "", foreign_fil);
      selftest_close(&cache);
    }
  }

  return failures;
}

/* Buffer the reader rebuilds the save name into, so the longest name that fits
   is one byte less. */
#define SAVEBOUNDS_CAP (HTS_URLMAXSIZE * 2)
/* X-Save length used here, well inside the header line the reader can hold. */
#define SAVEBOUNDS_REL_LEN 1000

/* A path of exactly len bytes, slash-bounded like an -O directory. */
static void savebounds_path(hts_buf s, size_t len) {
  assertf(len >= 2);
  fill_str(s, len, 'd');
  s.p[0] = s.p[len - 1] = '/';
}

/* Read the entry back with path_html_utf8 set to `path`, and check what the
   reader rebuilt. want/body are the save name and body it must return, or NULL
   for an entry whose rebuilt name cannot fit and must be refused. */
static int savebounds_expect(httrackp *opt, const char *path, const char *adr,
                             const char *fil, const char *want,
                             const char *body) {
  int failures = 0;
  cache_back cache;
  htsblk r;
  char *got = st_sized_alloc(SAVEBOUNDS_CAP);

  StringCopy(opt->path_html_utf8, path);
  selftest_open_for_read(&cache, opt);
  r = cache_readex(opt, &cache, adr, fil, "", hts_buf_none(),
                   hts_buf_at(got, SAVEBOUNDS_CAP), 1);
  selftest_close(&cache);

  if (want != NULL) {
    if (r.statuscode != 200) {
      fprintf(stderr,
              "%s: html path of %d bytes: statuscode %d, expected 200 (%s)\n",
              selftest_tag, (int) strlen(path), r.statuscode, r.msg);
      failures++;
    }
    if (strcmp(got, want) != 0) {
      fprintf(stderr,
              "%s: html path of %d bytes: save name is %d bytes '%.48s...',"
              " expected %d bytes '%.48s...'\n",
              selftest_tag, (int) strlen(path), (int) strlen(got), got,
              (int) strlen(want), want);
      failures++;
    }
    if (r.adr == NULL || (size_t) r.size != strlen(body) ||
        memcmp(r.adr, body, strlen(body)) != 0) {
      fprintf(stderr, "%s: html path of %d bytes: body mismatch\n",
              selftest_tag, (int) strlen(path));
      failures++;
    }
  } else {
    if (r.statuscode != STATUSCODE_INVALID) {
      fprintf(stderr,
              "%s: html path of %d bytes: statuscode %d, expected the entry to"
              " be refused\n",
              selftest_tag, (int) strlen(path), r.statuscode);
      failures++;
    }
    /* a clipped name would name another file */
    if (got[0] != '\0') {
      fprintf(stderr,
              "%s: html path of %d bytes: refused entry still returns a %d-byte"
              " save name '%.48s...'\n",
              selftest_tag, (int) strlen(path), (int) strlen(got), got);
      failures++;
    }
    if (r.adr != NULL) {
      fprintf(stderr,
              "%s: html path of %d bytes: refused entry returns a body\n",
              selftest_tag, (int) strlen(path));
      failures++;
    }
  }
  if (!st_sized_guard_ok(got, SAVEBOUNDS_CAP)) {
    fprintf(stderr, "%s: html path of %d bytes: guard overwritten\n",
            selftest_tag, (int) strlen(path));
    failures++;
  }

  if (r.adr != NULL) {
    freet(r.adr);
  }
  freet(got);
  return failures;
}

/* The rebuilt name cannot fit under `path`: the entry must come back refused,
   with neither a save name nor a body. */
static int savebounds_expect_refused(httrackp *opt, const char *path,
                                     const char *adr, const char *fil) {
  return savebounds_expect(opt, path, adr, fil, NULL, NULL);
}

/* Store one entry. A NULL path_prefix leaves X-Save absolute. */
static void savebounds_store(httrackp *opt, cache_back *cache, const char *adr,
                             const char *fil, const char *save,
                             const char *path_prefix, const char *body) {
  htsblk w;
  char locw[4];
  char *bodycopy = strdupt(body);

  hts_init_htsblk(&w);
  w.statuscode = 200;
  w.size = (LLint) strlen(body);
  strcpybuff(w.msg, "OK");
  strcpybuff(w.contenttype, "text/html");
  strcpybuff(w.charset, "utf-8");
  locw[0] = '\0';
  w.location = locw;
  w.is_write = 0;
  w.adr = bodycopy;
  cache_add(opt, cache, &w, adr, fil, save, 1, path_prefix);
  freet(bodycopy);
}

/* X-Save is stored relative to path_html_utf8; a name rebuilt under a deeper
   path must fit or the entry be refused, never clipped into a name pointing at
   another file (#1278). Returns the failed-check count. */
static int cache_savename_bounds_selftest(httrackp *opt, const char *dir) {
  int failures = 0;
  cache_back cache;
  static const char rel_head[] = "example.com/";
  static const char rel_tail[] = ".html";
  const char *const adr = "example.com";
  const char *const fil = "/deep.html";
  /* second entry, stored with an absolute X-Save: exercises the branch that
     copies the stored name verbatim instead of prepending */
  const char *const flat_fil = "/flat.html";
  static const char body[] = "<html><body>deep</body></html>";
  static const char flat_body[] = "<html><body>flat</body></html>";
  static char rel[SAVEBOUNDS_REL_LEN + 1];
  /* the rebuilt name ends on the last byte that fits, then one byte past it */
  static char path_fit[SAVEBOUNDS_CAP], path_over[SAVEBOUNDS_CAP];
  /* the html path the issue reported against */
  static char path_huge[SAVEBOUNDS_CAP];
  char BIGSTK writepath[HTS_URLMAXSIZE * 2];
  char BIGSTK save[HTS_URLMAXSIZE * 2];
  char BIGSTK flat_save[HTS_URLMAXSIZE * 2];
  /* The longest expected name is SAVEBOUNDS_CAP - 1 bytes. */
  char BIGSTK expected[SAVEBOUNDS_CAP + 8];

  selftest_tag = "cache-savebounds";
  selftest_setup_dir(opt, dir);
  strcpybuff(writepath, StringBuff(opt->path_html_utf8));

  memset(rel, 'p', SAVEBOUNDS_REL_LEN);
  rel[SAVEBOUNDS_REL_LEN] = '\0';
  memcpy(rel, rel_head, sizeof(rel_head) - 1);
  memcpy(rel + SAVEBOUNDS_REL_LEN - (sizeof(rel_tail) - 1), rel_tail,
         sizeof(rel_tail) - 1);
  savebounds_path(HTS_BUF(path_fit), SAVEBOUNDS_CAP - 1 - SAVEBOUNDS_REL_LEN);
  savebounds_path(HTS_BUF(path_over), SAVEBOUNDS_CAP - SAVEBOUNDS_REL_LEN);
  savebounds_path(HTS_BUF(path_huge), 1500);
  assertf(hts_path_join(HTS_BUF(save), writepath, rel));
  assertf(
      hts_path_join(HTS_BUF(flat_save), writepath, "example.com/flat.html"));

  selftest_open_for_write(&cache, opt);
  savebounds_store(opt, &cache, adr, fil, save, writepath, body);
  savebounds_store(opt, &cache, adr, flat_fil, flat_save, NULL, flat_body);
  selftest_close(&cache);

  /* same html path as the write: the stripped prefix goes back on unchanged */
  failures += savebounds_expect(opt, writepath, adr, fil, save, body);
  /* an absolute stored name is used as-is, not prefixed a second time */
  failures +=
      savebounds_expect(opt, writepath, adr, flat_fil, flat_save, flat_body);

  /* a relative path named after the host begins the stored name too */
  assertf(hts_path_join(HTS_BUF(expected), rel_head, rel));
  failures += savebounds_expect(opt, rel_head, adr, fil, expected, body);

  /* deeper path, rebuilt name still fits to the last byte */
  assertf(hts_path_join(HTS_BUF(expected), path_fit, rel));
  failures += savebounds_expect(opt, path_fit, adr, fil, expected, body);

  /* one byte past: refuse and re-fetch rather than name another file */
  failures += savebounds_expect_refused(opt, path_over, adr, fil);
  failures += savebounds_expect_refused(opt, path_huge, adr, fil);

  return failures;
}

/* Both fills are non-zero, so a stray NUL shows up. */
#define READFAIL_CANARY 'C'
#define READFAIL_FILL 'W'

/* Store one entry through cache_zip_store_stream, committing it only when the
   store succeeded (what cache_add does). Hands back the bytes the ZIP holds for
   it, or -1 when the entry is absent. */
static int readfail_roundtrip(const char *path, FILE *src, int want_status,
                              hts_buf out) {
  zipFile zf = hts_zipOpen_utf8(path, APPEND_STATUS_CREATE);
  zip_fileinfo fi;
  unzFile uf;
  int got, n;

  if (zf == NULL)
    return -1;
  memset(&fi, 0, sizeof(fi));
  if (zipOpenNewFileInZip(zf, "entry.bin", &fi, NULL, 0, NULL, 0, NULL,
                          Z_DEFLATED, Z_DEFAULT_COMPRESSION) != ZIP_OK) {
    zipClose(zf, NULL);
    return -1;
  }
  got = cache_zip_store_stream(zf, src);
  if (got == Z_OK)
    zipCloseFileInZip(zf);
  else
    zipAbandonFileInZip(zf);
  zipClose(zf, NULL);
  if (got != want_status) {
    fprintf(stderr, "cache-readfail: status %d, want %d\n", got, want_status);
    return -1;
  }
  uf = hts_unzOpen_utf8(path);
  if (uf == NULL || unzLocateFile(uf, "entry.bin", 1) != UNZ_OK ||
      unzOpenCurrentFile(uf) != UNZ_OK) {
    if (uf != NULL)
      unzClose(uf);
    return -1;
  }
  n = unzReadCurrentFile(uf, out.p, (unsigned) out.size);
  unzCloseCurrentFile(uf);
  unzClose(uf);
  return n;
}

/* Store one is_write entry: cache_add re-reads the body from `save` itself. */
static void readfail_store_file(httrackp *opt, cache_back *cache,
                                const char *fil, const char *save,
                                LLint declared) {
  htsblk r;
  char locbuf[4];

  hts_init_htsblk(&r);
  r.statuscode = 200;
  r.size = declared;
  strcpybuff(r.msg, "OK");
  strcpybuff(r.contenttype, "application/octet-stream");
  locbuf[0] = '\0';
  r.location = locbuf;
  r.is_write = 1;
  cache_add(opt, cache, &r, "example.com", fil, save, 1, NULL);
}

/* Write `len` bytes of body at the fconv()-resolved `save`. */
static int readfail_write_source(const char *save, hts_span body) {
  char catbuff[HTS_URLMAXSIZE * 2];
  char *path = fconv(catbuff, sizeof(catbuff), save);
  FILE *fp;

  (void) structcheck(path);
  fp = FOPEN(path, "wb");
  if (fp == NULL)
    return -1;
  if (!hts_fwrite_span(body, fp)) {
    fclose(fp);
    return -1;
  }
  fclose(fp);
  return 0;
}

/* Returns /proc/self/mem on Linux, which opens but reads EIO, else NULL. */
static const char *readfail_unreadable_source(void) {
  static const char path[] = "/proc/self/mem";
  char catbuff[HTS_URLMAXSIZE * 2];
  char probe[1];
  FILE *fp;
  int usable;

  if (fsize_utf8(fconv(catbuff, sizeof(catbuff), path)) < 0)
    return NULL;
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), path), "rb");
  if (fp == NULL)
    return NULL;
  usable = fread(probe, 1, sizeof(probe), fp) == 0 && ferror(fp) != 0;
  fclose(fp);
  return usable ? path : NULL;
}

/* A short read is indistinguishable from EOF, so a failed read must abandon the
   entry: committing it would leave a truncated body under the X-Size the local
   header already declares, which the reader then has to catch. */
static int cache_readfail_selftest(httrackp *opt, const char *dir) {
  static const char body[] = "cache-readfail body\x00\x01\x02 payload";
  const size_t body_len = sizeof(body) - 1;
  char zippath[HTS_URLMAXSIZE], srcpath[HTS_URLMAXSIZE];
  char catbuff[CATBUFF_SIZE];
  char out[256];
  const char *unreadable = readfail_unreadable_source();
  FILE *fp;
  int fail = 0, n;

  assertf(hts_fpath_join(HTS_BUF(zippath), dir, "readfail.zip"));
  assertf(hts_fpath_join(HTS_BUF(srcpath), dir, "readfail-src.bin"));

  /* control: a readable source still copies byte for byte */
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), srcpath), "wb");
  assertf(fp != NULL);
  assertf(fwrite(body, 1, body_len, fp) == body_len);
  fclose(fp);
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), srcpath), "rb");
  assertf(fp != NULL);
  n = readfail_roundtrip(zippath, fp, Z_OK, HTS_BUF(out));
  fclose(fp);
  if (n != (int) body_len || memcmp(out, body, body_len) != 0) {
    fprintf(stderr, "cache-readfail: readable source stored %d/%d byte(s)\n", n,
            (int) body_len);
    fail++;
  }

  /* control: an empty source is not an error */
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), srcpath), "wb");
  assertf(fp != NULL);
  fclose(fp);
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), srcpath), "rb");
  assertf(fp != NULL);
  n = readfail_roundtrip(zippath, fp, Z_OK, HTS_BUF(out));
  fclose(fp);
  if (n != 0) {
    fprintf(stderr, "cache-readfail: empty source stored %d byte(s)\n", n);
    fail++;
  }

  /* a write-only stream fails every read: the entry must not reach the ZIP */
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), srcpath), "wb");
  assertf(fp != NULL);
  n = readfail_roundtrip(zippath, fp, CACHE_ZIP_READ_ERROR, HTS_BUF(out));
  fclose(fp);
  if (n != -1) {
    fprintf(stderr, "cache-readfail: unreadable source left an entry (%d)\n",
            n);
    fail++;
  }

  /* an unreadable body drops the entry and counts once in the streak */
  if (unreadable == NULL) {
    fprintf(stderr,
            "cache-readfail: no unreadable source here, case skipped\n");
  } else {
    cache_back cache;
    char extra[8192];
    char rbody[256];
    int i;

    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = stderr;
    cache.errlog = stderr;
    cache.hashtable = coucal_new(0);
    cache.zipOutput = hts_zipOpen_utf8(zippath, APPEND_STATUS_CREATE);
    assertf(cache.zipOutput != NULL);
    opt->state.exit_xh = 0;

    if (readfail_write_source(srcpath, hts_span_at(body, body_len)) != 0) {
      fprintf(stderr, "cache-readfail: cannot create '%s'\n", srcpath);
      return fail + 1;
    }
    readfail_store_file(opt, &cache, "/good.bin", srcpath, (LLint) body_len);
    readfail_store_file(opt, &cache, "/unreadable.bin", unreadable,
                        (LLint) body_len);
    /* the rolled-back member must leave the stream usable */
    readfail_store_file(opt, &cache, "/good2.bin", srcpath, (LLint) body_len);
    /* CACHE_MAX_WRITE_FAILURES consecutive drops abort the mirror; charging
       one failed entry twice would trip it after half as many */
    for (i = 1; i <= CACHE_MAX_WRITE_FAILURES; i++) {
      char fil[32];

      if (cache.zipWriteFailed) {
        fprintf(stderr,
                "cache-readfail: aborted after %d dropped entr(ies), expected "
                "%d\n",
                i - 1, CACHE_MAX_WRITE_FAILURES);
        fail++;
        break;
      }
      snprintf(fil, sizeof(fil), "/u%d.bin", i);
      readfail_store_file(opt, &cache, fil, unreadable, (LLint) body_len);
    }
    if (!cache.zipWriteFailed || opt->state.exit_xh != -1) {
      fprintf(stderr,
              "cache-readfail: %d dropped entries did not abort the mirror "
              "(flagged=%d, exit_xh=%d)\n",
              CACHE_MAX_WRITE_FAILURES, (int) cache.zipWriteFailed,
              opt->state.exit_xh);
      fail++;
    }
    opt->state.exit_xh = 0; /* the test expected this abort */
    zipClose(cache.zipOutput, NULL);
    cache.zipOutput = NULL;

    if (writefail_read_entry(zippath, "http://example.com/unreadable.bin",
                             HTS_BUF(extra), HTS_BUF(rbody)) >= 0) {
      fprintf(stderr, "cache-readfail: the unreadable entry was cached\n");
      fail++;
    }
    for (i = 0; i < 2; i++) {
      const char *const sibling = i == 0 ? "http://example.com/good.bin"
                                         : "http://example.com/good2.bin";

      n = writefail_read_entry(zippath, sibling, HTS_BUF(extra),
                               HTS_BUF(rbody));
      if (n != (int) body_len || memcmp(rbody, body, body_len) != 0) {
        fprintf(stderr, "cache-readfail: '%s' stored %d byte(s)\n", sibling, n);
        fail++;
      }
    }
    coucal_delete(&cache.hashtable);
  }

  /* a truncated entry must not read back as a complete file */
  {
    cache_back cache;
    char save[HTS_URLMAXSIZE * 2];
    char *locbuf = malloct(HTS_LOCATION_SIZE);
    htsblk r;
    const LLint stored = (LLint) body_len;
    const LLint declared = stored + 4096;

    assertf(hts_path_join(HTS_BUF(save), StringBuff(opt->path_html_utf8),
                          "example.com/trunc.bin"));
    if (readfail_write_source(save, hts_span_at(body, body_len)) != 0) {
      fprintf(stderr, "cache-readfail: cannot create '%s'\n", save);
      freet(locbuf);
      return fail + 1;
    }
    selftest_open_for_write(&cache, opt);
    /* the source is shorter than the headers declare */
    readfail_store_file(opt, &cache, "/trunc.bin", save, declared);
    readfail_store_file(opt, &cache, "/whole.bin", save, stored);
    selftest_close(&cache);

    selftest_open_for_read(&cache, opt);
    locbuf[0] = '\0';
    /* readonly=0: the direct-disk branch, which writes the body out again */
    r = cache_readex(opt, &cache, "example.com", "/trunc.bin", save,
                     hts_buf_at(locbuf, HTS_LOCATION_SIZE), hts_buf_none(), 0);
    if (r.statuscode != STATUSCODE_INVALID) {
      fprintf(stderr,
              "cache-readfail: truncated entry read back as %d ('%s')\n",
              r.statuscode, r.msg);
      fail++;
    }
    freet(r.adr);
    /* control: the same read on a whole entry succeeds */
    locbuf[0] = '\0';
    r = cache_readex(opt, &cache, "example.com", "/whole.bin", save,
                     hts_buf_at(locbuf, HTS_LOCATION_SIZE), hts_buf_none(), 0);
    if (r.statuscode != HTTP_OK) {
      fprintf(stderr, "cache-readfail: whole entry read back as %d ('%s')\n",
              r.statuscode, r.msg);
      fail++;
    } else if (fsize_utf8(fconv(catbuff, sizeof(catbuff), save)) != stored) {
      fprintf(stderr,
              "cache-readfail: whole entry restored " LLintP
              " byte(s), expected " LLintP "\n",
              (LLint) fsize_utf8(fconv(catbuff, sizeof(catbuff), save)),
              stored);
      fail++;
    }
    freet(r.adr);
#ifndef _WIN32
    /* /dev/full takes the buffered body, so only the final flush fails */
    {
      struct stat st;

      if (stat("/dev/full", &st) == 0 && S_ISCHR(st.st_mode)) {
        const char *const path = fconv(catbuff, sizeof(catbuff), save);

        if (unlink(path) != 0 || symlink("/dev/full", path) != 0) {
          fprintf(stderr, "cache-readfail: cannot link '%s' to /dev/full\n",
                  path);
          fail++;
        } else {
          locbuf[0] = '\0';
          r = cache_readex(opt, &cache, "example.com", "/whole.bin", save,
                           hts_buf_at(locbuf, HTS_LOCATION_SIZE),
                           hts_buf_none(), 0);
          if (r.statuscode != STATUSCODE_INVALID) {
            fprintf(stderr,
                    "cache-readfail: restore onto /dev/full read back as %d "
                    "('%s')\n",
                    r.statuscode, r.msg);
            fail++;
          }
          freet(r.adr);
          if (lstat(fconv(catbuff, sizeof(catbuff), save), &st) == 0) {
            fprintf(stderr, "cache-readfail: failed restore left '%s'\n", save);
            fail++;
          }
          (void) unlink(fconv(catbuff, sizeof(catbuff), save));
        }
      } else {
        fprintf(stderr, "cache-readfail: no /dev/full, flush leg skipped\n");
      }
    }
#endif
    freet(locbuf);
    selftest_close(&cache);
  }

  /* r.msg is 80 bytes in an installed struct, so the message must clip. */
  {
    static const int errs[] = {0, ENOENT, EIO, EACCES};
    char what[512];
    size_t i;

    memset(what, READFAIL_FILL, sizeof(what) - 1);
    what[sizeof(what) - 1] = '\0';
    for (i = 0; i < sizeof(errs) / sizeof(errs[0]); i++) {
      htsblk r;

      hts_init_htsblk(&r);
      memset(r.contenttype, READFAIL_CANARY, sizeof(r.contenttype));
      r.statuscode = HTTP_OK; /* poisoned: the failure must overwrite it */
      cache_read_failed(&r, what, errs[i]);
      if (r.msg[sizeof(r.msg) - 1] != '\0' || strlen(r.msg) >= sizeof(r.msg)) {
        fprintf(stderr, "cache-readfail: msg not terminated in %d bytes\n",
                (int) sizeof(r.msg));
        fail++;
      }
      if (memchr(r.contenttype, READFAIL_CANARY, sizeof(r.contenttype)) ==
              NULL ||
          r.contenttype[0] != READFAIL_CANARY) {
        fprintf(stderr,
                "cache-readfail: the message overran msg into "
                "contenttype (errno %d)\n",
                errs[i]);
        fail++;
      }
      if (r.statuscode != STATUSCODE_INVALID) {
        fprintf(stderr, "cache-readfail: statuscode left at %d\n",
                r.statuscode);
        fail++;
      }
    }
  }

  UNLINK(fconv(catbuff, sizeof(catbuff), srcpath));
  UNLINK(fconv(catbuff, sizeof(catbuff), zippath));
  return fail;
}

/* --- the portable resume reference (.ref) --------------------------------- */

/* Each row is one field of the ref_put_record() record, in write order.
   Keep every value distinct and every multi-byte number's bytes all different,
   so a swap or byte-order error shows. */
typedef enum {
  REF_F_RAW, /* verbatim bytes, no length prefix (the magic) */
  REF_F_U32, /* 4 bytes, little-endian */
  REF_F_I32, /* 4 bytes, little-endian, two's complement */
  REF_F_I64, /* 8 bytes, little-endian, two's complement */
  REF_F_STR, /* u32 length, then that many bytes */
  REF_F_BLOB /* u64 length, then that many bytes */
} ref_field_kind;

typedef struct {
  const char *name;
  ref_field_kind kind;
  int64_t num;      /* value, for the numeric kinds */
  const char *text; /* bytes, for REF_F_RAW / STR / BLOB */
} ref_field;

#define REF_ST_ADR "example.com"
#define REF_ST_FIL "/partial.bin"
#define REF_ST_SAV "example.com/partial.bin"
#define REF_ST_BODY "twenty-three bytes here"
#define REF_ST_HEADERS "HTTP/1.1 206 Partial Content\r\n\r\n"
#define REF_ST_STATUS 0x11121314
#define REF_ST_NOTMODIFIED 0x0102
#define REF_ST_COMPRESSED 0x0304
#define REF_ST_EMPTY 0x0506
#define REF_ST_TOTALSIZE ((int64_t) 0x0102030405060708LL)
#define REF_ST_CRANGE ((int64_t) 0x1112131415161718LL)
#define REF_ST_CRANGE_START ((int64_t) -0x0e0d0c0b0a090808LL)
#define REF_ST_CRANGE_END ((int64_t) 0x2122232425262728LL)

static const ref_field ref_fields[] = {
    {"magic", REF_F_RAW, 0, HTS_REF_MAGIC},
    {"version", REF_F_U32, HTS_REF_VERSION, NULL},
    {"url_adr", REF_F_STR, 0, REF_ST_ADR},
    {"url_fil", REF_F_STR, 0, REF_ST_FIL},
    {"url_sav", REF_F_STR, 0, REF_ST_SAV},
    {"referer_adr", REF_F_STR, 0, "ref.example"},
    {"referer_fil", REF_F_STR, 0, "/from.html"},
    {"location", REF_F_STR, 0, "http://moved.example/elsewhere"},
    {"statuscode", REF_F_I32, REF_ST_STATUS, NULL},
    {"notmodified", REF_F_I32, REF_ST_NOTMODIFIED, NULL},
    {"compressed", REF_F_I32, REF_ST_COMPRESSED, NULL},
    {"empty", REF_F_I32, REF_ST_EMPTY, NULL},
    {"size", REF_F_I64, sizeof(REF_ST_BODY) - 1, NULL},
    {"totalsize", REF_F_I64, REF_ST_TOTALSIZE, NULL},
    {"crange", REF_F_I64, REF_ST_CRANGE, NULL},
    {"crange_start", REF_F_I64, REF_ST_CRANGE_START, NULL},
    {"crange_end", REF_F_I64, REF_ST_CRANGE_END, NULL},
    {"msg", REF_F_STR, 0, "Partial Content"},
    {"contenttype", REF_F_STR, 0, "application/octet-stream"},
    {"charset", REF_F_STR, 0, "utf-8"},
    {"contentencoding", REF_F_STR, 0, "gzip"},
    {"lastmodified", REF_F_STR, 0, "Wed, 03 Sep 2026 10:11:12 GMT"},
    {"etag", REF_F_STR, 0, "\"abc-123\""},
    {"cdispo", REF_F_STR, 0, "attachment; filename=partial.bin"},
    {"body", REF_F_BLOB, 0, REF_ST_BODY},
    {"headers", REF_F_STR, 0, REF_ST_HEADERS}};

#define REF_FIELD_COUNT (sizeof(ref_fields) / sizeof(ref_fields[0]))

/* Where each field's payload begins, filled by ref_st_build(): the length
   prefix for STR and BLOB, the number itself otherwise. */
static size_t ref_off[REF_FIELD_COUNT];
static unsigned char *ref_golden;
static size_t ref_golden_size;

/* Field index by name, so a reordered table moves the offsets with it. */
static size_t ref_st_field(const char *name) {
  size_t i;

  for (i = 0; i < REF_FIELD_COUNT; i++)
    if (strcmp(ref_fields[i].name, name) == 0)
      return i;
  assertf(!"no such field");
  return 0;
}

/* Low byte first, spelled out, so the fixture states the byte order rather
   than inheriting the host's. */
static size_t ref_st_num(unsigned char *dst, uint64_t v, size_t width) {
  size_t i;

  for (i = 0; i < width; i++)
    dst[i] = (unsigned char) ((v >> (8 * i)) & 0xff);
  return width;
}

/* Assemble the table into dst (NULL to measure), recording field offsets. */
static size_t ref_st_build(unsigned char *dst) {
  size_t off = 0;
  size_t i;

  for (i = 0; i < REF_FIELD_COUNT; i++) {
    const ref_field *const f = &ref_fields[i];
    const size_t len = f->text != NULL ? strlen(f->text) : 0;

    ref_off[i] = off;
    switch (f->kind) {
    case REF_F_RAW:
      if (dst != NULL)
        memcpy(dst + off, f->text, len);
      off += len;
      break;
    case REF_F_U32:
    case REF_F_I32:
      if (dst != NULL)
        ref_st_num(dst + off, (uint64_t) (uint32_t) f->num, 4);
      off += 4;
      break;
    case REF_F_I64:
      if (dst != NULL)
        ref_st_num(dst + off, (uint64_t) f->num, 8);
      off += 8;
      break;
    case REF_F_STR:
    case REF_F_BLOB: {
      const size_t width = f->kind == REF_F_STR ? 4 : 8;

      if (dst != NULL) {
        ref_st_num(dst + off, (uint64_t) len, width);
        memcpy(dst + off + width, f->text, len);
      }
      off += width + len;
      break;
    }
    }
  }
  return off;
}

/* Copy the reference's path out of the option scratch buffer, which the very
   next call reuses. */
static void ref_st_refpath(httrackp *opt, hts_buf dst) {
  strlcpybuff(dst.p, url_savename_refname_fullpath(opt, REF_ST_ADR, REF_ST_FIL),
              dst.size);
}

static int ref_st_str(const char *got, const char *want, const char *field) {
  if (strcmp(got, want) != 0) {
    fprintf(stderr, "%s: %s is '%s', expected '%s'\n", selftest_tag, field, got,
            want);
    return 1;
  }
  return 0;
}

static int ref_st_int(LLint got, LLint want, const char *field) {
  if (got != want) {
    fprintf(stderr, "%s: %s is " LLintP ", expected " LLintP "\n", selftest_tag,
            field, got, want);
    return 1;
  }
  return 0;
}

/* The bytes a field must occupy on disk, spelled out rather than derived, so
   the check is independent of how the table was assembled. */
static int ref_st_bytes(const unsigned char *file, const char *field,
                        hts_span want) {
  const size_t off = ref_off[ref_st_field(field)];

  if (memcmp(file + off, want.p, want.len) != 0) {
    size_t i;

    fprintf(stderr, "%s: %s at offset %d reads", selftest_tag, field,
            (int) off);
    for (i = 0; i < want.len; i++)
      fprintf(stderr, " %02x", file[off + i]);
    fprintf(stderr, ", expected");
    for (i = 0; i < want.len; i++)
      fprintf(stderr, " %02x", (unsigned char) want.p[i]);
    fprintf(stderr, "\n");
    return 1;
  }
  return 0;
}

/* Every field against the table, never against what the reader produced. */
static int ref_st_check(const lien_back *back) {
  int fail = 0;

  fail += ref_st_str(back->url_adr, REF_ST_ADR, "url_adr");
  fail += ref_st_str(back->url_fil, REF_ST_FIL, "url_fil");
  fail += ref_st_str(back->url_sav, REF_ST_SAV, "url_sav");
  fail += ref_st_str(back->referer_adr, "ref.example", "referer_adr");
  fail += ref_st_str(back->referer_fil, "/from.html", "referer_fil");
  fail += ref_st_str(back->r.location, "http://moved.example/elsewhere",
                     "location");
  fail += ref_st_int(back->r.statuscode, REF_ST_STATUS, "statuscode");
  fail += ref_st_int(back->r.notmodified, REF_ST_NOTMODIFIED, "notmodified");
  fail += ref_st_int(back->r.compressed, REF_ST_COMPRESSED, "compressed");
  fail += ref_st_int(back->r.empty, REF_ST_EMPTY, "empty");
  fail += ref_st_int(back->r.size, (LLint) (sizeof(REF_ST_BODY) - 1), "size");
  fail += ref_st_int(back->r.totalsize, REF_ST_TOTALSIZE, "totalsize");
  fail += ref_st_int(back->r.crange, REF_ST_CRANGE, "crange");
  fail += ref_st_int(back->r.crange_start, REF_ST_CRANGE_START, "crange_start");
  fail += ref_st_int(back->r.crange_end, REF_ST_CRANGE_END, "crange_end");
  fail += ref_st_str(back->r.msg, "Partial Content", "msg");
  fail += ref_st_str(back->r.contenttype, "application/octet-stream",
                     "contenttype");
  fail += ref_st_str(back->r.charset, "utf-8", "charset");
  fail += ref_st_str(back->r.contentencoding, "gzip", "contentencoding");
  fail += ref_st_str(back->r.lastmodified, "Wed, 03 Sep 2026 10:11:12 GMT",
                     "lastmodified");
  fail += ref_st_str(back->r.etag, "\"abc-123\"", "etag");
  fail +=
      ref_st_str(back->r.cdispo, "attachment; filename=partial.bin", "cdispo");
  if (back->r.location != back->location_buffer) {
    fprintf(stderr, "%s: location not restored into the entry's own buffer\n",
            selftest_tag);
    fail++;
  }
  if (back->r.adr == NULL ||
      memcmp(back->r.adr, REF_ST_BODY, sizeof(REF_ST_BODY)) != 0) {
    fprintf(stderr, "%s: body not restored\n", selftest_tag);
    fail++;
  }
  if (back->r.headers == NULL || strcmp(back->r.headers, REF_ST_HEADERS) != 0) {
    fprintf(stderr, "%s: headers not restored\n", selftest_tag);
    fail++;
  }
  /* nothing that only means something inside the writing process */
  if (back->r.soc != INVALID_SOCKET || back->r.out != NULL ||
      back->r.fp != NULL || back->tmpfile != NULL ||
      back->r.req.user_agent != NULL || back->send_too[0] != '\0') {
    fprintf(stderr, "%s: a live handle or option pointer came off the file\n",
            selftest_tag);
    fail++;
  }
  return fail;
}

/* A reference the reader must turn down: no entry comes back, and none is
   left half-built. */
static int ref_st_refuse(httrackp *opt, const char *path, hts_span data,
                         const char *what) {
  lien_back *back = NULL;

  st_put_file(path, data);
  if (back_unserialize_ref(opt, REF_ST_ADR, REF_ST_FIL, &back) == 0) {
    fprintf(stderr, "%s: %s was accepted\n", selftest_tag, what);
    back_clear_entry(back);
    freet(back);
    return 1;
  }
  if (back != NULL) {
    fprintf(stderr, "%s: %s left an entry behind\n", selftest_tag, what);
    return 1;
  }
  return 0;
}

/* Read the reference back, or count a failure and return NULL. */
static lien_back *ref_st_accept(httrackp *opt, const char *what, int *fail) {
  lien_back *back = NULL;

  if (back_unserialize_ref(opt, REF_ST_ADR, REF_ST_FIL, &back) != 0) {
    fprintf(stderr, "%s: %s was refused\n", selftest_tag, what);
    (*fail)++;
    return NULL;
  }
  return back;
}

/* Rebuild the record with one string field's declared length raised to len,
   padded with 'A'. The caller frees. */
static unsigned char *ref_st_oversize(const char *field, size_t len,
                                      size_t *size) {
  const size_t i = ref_st_field(field);
  const size_t off = ref_off[i];
  const size_t tail = off + 4 + strlen(ref_fields[i].text);
  unsigned char *out;

  assertf(ref_fields[i].kind == REF_F_STR);

  *size = off + 4 + len + (ref_golden_size - tail);
  out = malloct(*size);
  memcpy(out, ref_golden, off);
  ref_st_num(out + off, (uint64_t) len, 4);
  memset(out + off + 4, 'A', len);
  memcpy(out + off + 4 + len, ref_golden + tail, ref_golden_size - tail);
  return out;
}

/* The span runs from r.cdispo to r.req, so it also covers the padding that
   32-bit hppa, armhf and powerpc add after cdispo.
   A stray write past cdispo survives there, as crange is filled earlier. */
#define REF_TAIL_FROM                                                          \
  (offsetof(htsblk, cdispo) + sizeof(((htsblk *) 0)->cdispo))
#define REF_TAIL_TO offsetof(htsblk, req)

/* The image is built, because a second read would hide a stray write. */
static int ref_st_tail(const lien_back *back) {
  const size_t len = REF_TAIL_TO - REF_TAIL_FROM;
  const char *const got = (const char *) &back->r + REF_TAIL_FROM;
  const LLint value[] = {REF_ST_CRANGE, REF_ST_CRANGE_START, REF_ST_CRANGE_END};
  const size_t at[] = {offsetof(htsblk, crange) - REF_TAIL_FROM,
                       offsetof(htsblk, crange_start) - REF_TAIL_FROM,
                       offsetof(htsblk, crange_end) - REF_TAIL_FROM};
  char *want = calloct(1, len);
  int fail = 0;
  size_t i;

  for (i = 0; i < sizeof(at) / sizeof(at[0]); i++)
    memcpy(want + at[i], &value[i], sizeof(value[i]));
  for (i = 0; i < len; i++) {
    if (got[i] != want[i]) {
      fprintf(stderr,
              "%s: byte %d past r.cdispo reads 0x%02x, expected 0x%02x\n",
              selftest_tag, (int) (REF_TAIL_FROM + i), (unsigned char) got[i],
              (unsigned char) want[i]);
      fail = 1;
      break;
    }
  }
  freet(want);
  return fail;
}

/* Creates the ref directory under dir and assembles the golden record. */
static int ref_st_setup(httrackp *opt, const char *dir, hts_buf path) {
  selftest_setup_dir(opt, dir);
#ifdef _WIN32
  mkdir(reconcile_st_path(opt, "hts-cache"));
  mkdir(reconcile_st_path(opt, CACHE_REFNAME));
#else
  mkdir(reconcile_st_path(opt, "hts-cache"), HTS_PROTECT_FOLDER);
  mkdir(reconcile_st_path(opt, CACHE_REFNAME), HTS_PROTECT_FOLDER);
#endif
  ref_st_refpath(opt, path);

  ref_golden_size = ref_st_build(NULL);
  ref_golden = malloct(ref_golden_size);
  return ref_st_int((LLint) ref_st_build(ref_golden), (LLint) ref_golden_size,
                    "assembled record size");
}

/* The .ref resume state must decode identically on every host: pins the bytes
   in both directions against a literal record, and proves a legacy, truncated
   or byte-swapped one is refused rather than misread. */
static int ref_portable_selftest(httrackp *opt, const char *dir) {
  int fail = 0;
  char path[HTS_URLMAXSIZE * 2];
  lien_back *back;

  selftest_tag = "ref-portable";
  fail += ref_st_setup(opt, dir, HTS_BUF(path));

  /* the writer emits the table, byte for byte */
  {
    lien_back *entry = calloct(1, sizeof(lien_back));
    unsigned char *got;
    LLint got_size;
    FILE *fp;

    hts_init_htsblk(&entry->r);
    entry->r.location = entry->location_buffer;
    strcpybuff(entry->url_adr, REF_ST_ADR);
    strcpybuff(entry->url_fil, REF_ST_FIL);
    strcpybuff(entry->url_sav, REF_ST_SAV);
    strcpybuff(entry->referer_adr, "ref.example");
    strcpybuff(entry->referer_fil, "/from.html");
    strcpybuff(entry->location_buffer, "http://moved.example/elsewhere");
    entry->r.statuscode = REF_ST_STATUS;
    entry->r.notmodified = REF_ST_NOTMODIFIED;
    entry->r.compressed = REF_ST_COMPRESSED;
    entry->r.empty = REF_ST_EMPTY;
    entry->r.size = (LLint) (sizeof(REF_ST_BODY) - 1);
    entry->r.totalsize = REF_ST_TOTALSIZE;
    entry->r.crange = REF_ST_CRANGE;
    entry->r.crange_start = REF_ST_CRANGE_START;
    entry->r.crange_end = REF_ST_CRANGE_END;
    strcpybuff(entry->r.msg, "Partial Content");
    strcpybuff(entry->r.contenttype, "application/octet-stream");
    strcpybuff(entry->r.charset, "utf-8");
    strcpybuff(entry->r.contentencoding, "gzip");
    strcpybuff(entry->r.lastmodified, "Wed, 03 Sep 2026 10:11:12 GMT");
    strcpybuff(entry->r.etag, "\"abc-123\"");
    strcpybuff(entry->r.cdispo, "attachment; filename=partial.bin");
    entry->r.adr = strdupt(REF_ST_BODY);
    entry->r.headers = strdupt(REF_ST_HEADERS);
    /* scaffolding that must not reach the file */
    entry->status = STATUS_TRANSFER;
    entry->r.soc = (T_SOC) 7;
    entry->r.req.user_agent = "must-not-be-serialized";
    strcpybuff(entry->send_too, "Range: bytes=11-\r\n");
    if (back_serialize_ref(opt, entry) != 0) {
      fprintf(stderr, "%s: cannot write the reference\n", selftest_tag);
      fail++;
    }
    freet(entry->r.adr);
    freet(entry->r.headers);
    freet(entry);

    got_size = fsize(path);
    got = malloct(ref_golden_size + 1);
    fp = fopen(path, "rb");
    assertf(fp != NULL);
    if (got_size != (LLint) ref_golden_size ||
        !hts_fread_exact(got, ref_golden_size, fp)) {
      fprintf(stderr, "%s: wrote " LLintP " bytes, expected %d\n", selftest_tag,
              got_size, (int) ref_golden_size);
      fail++;
    } else if (memcmp(got, ref_golden, ref_golden_size) != 0) {
      size_t i;

      for (i = 0; i < ref_golden_size && got[i] == ref_golden[i]; i++)
        ;
      fprintf(stderr, "%s: byte %d is 0x%02x, expected 0x%02x\n", selftest_tag,
              (int) i, got[i], ref_golden[i]);
      fail++;
    } else {
      /* the order those bytes go out in, one field per width and sign */
      static const unsigned char u32_le[4] = {0x14, 0x13, 0x12, 0x11};
      static const unsigned char i64_le[8] = {0x08, 0x07, 0x06, 0x05,
                                              0x04, 0x03, 0x02, 0x01};
      static const unsigned char neg_le[8] = {0xf8, 0xf7, 0xf6, 0xf5,
                                              0xf4, 0xf3, 0xf2, 0xf1};

      fail += ref_st_bytes(got, "statuscode",
                           hts_span_at((const char *) u32_le, sizeof(u32_le)));
      fail += ref_st_bytes(got, "totalsize",
                           hts_span_at((const char *) i64_le, sizeof(i64_le)));
      fail += ref_st_bytes(got, "crange_start",
                           hts_span_at((const char *) neg_le, sizeof(neg_le)));
    }
    fclose(fp);
    freet(got);
  }

  /* and the reader takes them back, whatever host laid them down */
  st_put_file(path, hts_span_at((const char *) ref_golden, ref_golden_size));
  back = ref_st_accept(opt, "the golden reference", &fail);
  if (back != NULL) {
    fail += ref_st_check(back);
    back_clear_entry(back);
    freet(back);
  }

  /* exactly what 3.50.1 wrote: a host-native size_t, the raw structure, then
     the two data blocks, here both empty */
  {
    const size_t blit = sizeof(lien_back);
    const size_t size = sizeof(blit) * 3 + blit;
    unsigned char *legacy = calloct(1, size);
    /* blitted from its own allocation: the record is not struct-aligned here */
    lien_back *old = calloct(1, sizeof(lien_back));

    memcpy(legacy, &blit, sizeof(blit));
    strcpybuff(old->url_adr, REF_ST_ADR);
    strcpybuff(old->url_fil, REF_ST_FIL);
    strcpybuff(old->url_sav, REF_ST_SAV);
    old->r.statuscode = 206;
    memcpy(legacy + sizeof(blit), old, sizeof(lien_back));
    freet(old);
    fail += ref_st_refuse(opt, path, hts_span_at((const char *) legacy, size),
                          "a legacy host-native record");
    freet(legacy);
  }

  /* a wrong magic, a future version, and every truncation */
  {
    unsigned char *bad = malloct(ref_golden_size);
    const size_t cut[] = {0,
                          4,
                          8,
                          12,
                          ref_off[ref_st_field("statuscode")] + 2,
                          ref_off[ref_st_field("crange")] + 4,
                          ref_off[ref_st_field("body")] + 6,
                          ref_golden_size - 1};
    size_t i;

    memcpy(bad, ref_golden, ref_golden_size);
    memset(bad, 'X', HTS_REF_MAGIC_SIZE);
    fail += ref_st_refuse(opt, path,
                          hts_span_at((const char *) bad, ref_golden_size),
                          "a wrong magic");

    memcpy(bad, ref_golden, ref_golden_size);
    bad[ref_off[ref_st_field("version")]] = HTS_REF_VERSION + 1;
    fail += ref_st_refuse(opt, path,
                          hts_span_at((const char *) bad, ref_golden_size),
                          "an unknown version");

    for (i = 0; i < sizeof(cut) / sizeof(cut[0]); i++)
      fail += ref_st_refuse(opt, path,
                            hts_span_at((const char *) ref_golden, cut[i]),
                            "a truncated record");
    freet(bad);
  }

  /* the string cap, at its two boundary values, each file long enough that
     only the cap can decide it */
  {
    size_t size;
    unsigned char *at = ref_st_oversize("url_sav", HTS_REF_MAX_STR, &size);

    st_put_file(path, hts_span_at((const char *) at, size));
    freet(at);
    back = ref_st_accept(opt, "a name declaring exactly the cap", &fail);
    if (back != NULL) {
      fail += ref_st_int((LLint) strlen(back->url_sav),
                         (LLint) sizeof(back->url_sav) - 1, "clipped url_sav");
      fail += ref_st_int(back->r.statuscode, REF_ST_STATUS, "statuscode");
      back_clear_entry(back);
      freet(back);
    }
  }
  {
    size_t size;
    unsigned char *over =
        ref_st_oversize("url_sav", HTS_REF_MAX_STR + 1, &size);

    fail += ref_st_refuse(opt, path, hts_span_at((const char *) over, size),
                          "a name one byte past the cap");
    freet(over);
  }

  /* a length past its destination clips, the reader stays in step with the
     stream, and nothing beyond the destination moves */
  {
    size_t size;
    unsigned char *bad = ref_st_oversize("cdispo", 3000, &size);

    st_put_file(path, hts_span_at((const char *) bad, size));
    freet(bad);
    back = ref_st_accept(opt, "an over-long content-disposition", &fail);
    if (back != NULL) {
      const size_t want = sizeof(back->r.cdispo) - 1;

      if (strlen(back->r.cdispo) != want ||
          strspn(back->r.cdispo, "A") != want) {
        fprintf(stderr, "%s: cdispo clipped to %d bytes of '%s'\n",
                selftest_tag, (int) strlen(back->r.cdispo), back->r.cdispo);
        fail++;
      }
      fail += ref_st_tail(back);
      if (back->r.headers == NULL ||
          strcmp(back->r.headers, REF_ST_HEADERS) != 0) {
        fprintf(stderr, "%s: the clip lost the reader's place in the stream\n",
                selftest_tag);
        fail++;
      }
    }
    if (back != NULL) {
      back_clear_entry(back);
      freet(back);
    }
  }

  freet(ref_golden);
  UNLINK(path);
  return fail;
}

/* Returns the golden record cut at field, whose length claims declared bytes
   and is followed by held bytes. */
static unsigned char *ref_st_short(const char *field, uint64_t declared,
                                   size_t held, size_t *size) {
  const size_t i = ref_st_field(field);
  const size_t off = ref_off[i];
  const size_t width = ref_fields[i].kind == REF_F_BLOB ? 8 : 4;
  unsigned char *out;

  *size = off + width + held;
  out = malloct(*size);
  assertf(out != NULL);
  memcpy(out, ref_golden, off);
  ref_st_num(out + off, declared, width);
  memset(out + off + width, 'Q', held);
  return out;
}

#ifdef __linux__
/* Caps the address space at its current size plus headroom. Did it apply? */
static hts_boolean ref_st_cap(size_t headroom, struct rlimit *saved) {
  struct rlimit tight;
  unsigned long pages = 0;
  FILE *fp = fopen("/proc/self/statm", "r");

  if (fp == NULL)
    return HTS_FALSE;
  if (fscanf(fp, "%lu", &pages) != 1)
    pages = 0;
  fclose(fp);
  if (pages == 0 || getrlimit(RLIMIT_AS, saved) != 0)
    return HTS_FALSE;
  tight = *saved;
  tight.rlim_cur =
      (rlim_t) pages * (rlim_t) sysconf(_SC_PAGESIZE) + (rlim_t) headroom;
  return tight.rlim_cur <= saved->rlim_cur && setrlimit(RLIMIT_AS, &tight) == 0
             ? HTS_TRUE
             : HTS_FALSE;
}
#endif

/* A heap field longer than the file is refused before it is allocated. */
static int ref_blobcap_selftest(httrackp *opt, const char *dir) {
  static const struct {
    const char *what;
    const char *field;
    uint64_t declared;
    size_t keep; /* a body that fits, so the headers test the remainder left */
  } cases[4] = {{"a body at the cap", "body", HTS_REF_MAX_BLOB, 0},
                {"a body just over the probe", "body", HTS_REF_MAX_STR + 1, 0},
                {"headers at the cap", "headers", HTS_REF_MAX_STR, 0},
                {"headers after a body that fits", "body", 2 * HTS_REF_MAX_STR,
                 2 * HTS_REF_MAX_STR}};

  int fail = 0;
  int bit = 0;
  char path[HTS_URLMAXSIZE * 2];
  unsigned char *bad[4];
  size_t bad_size[4];
  size_t i;

  selftest_tag = "ref-blob-cap";
#ifdef __GLIBC__
  /* a freed large block would raise both, and the probes would hit the heap */
  (void) mallopt(M_MMAP_THRESHOLD, 128 * 1024);
  (void) mallopt(M_TRIM_THRESHOLD, 128 * 1024);
#endif
  fail += ref_st_setup(opt, dir, HTS_BUF(path));
  for (i = 0; i < 4; i++) {
    const size_t held = cases[i].keep != 0 ? cases[i].keep + 4 + 16 : 16;

    bad[i] =
        ref_st_short(cases[i].field, cases[i].declared, held, &bad_size[i]);
    if (cases[i].keep != 0) /* the headers that follow claim the cap */
      ref_st_num(bad[i] + bad_size[i] - 20, HTS_REF_MAX_STR, 4);
    fail += ref_st_refuse(opt, path,
                          hts_span_at((const char *) bad[i], bad_size[i]),
                          cases[i].what);
  }
#ifdef __linux__
  {
    lien_back *back;

    /* warm the allocator, so a record under the cap reuses its chunks */
    st_put_file(path, hts_span_at((const char *) ref_golden, ref_golden_size));
    back = ref_st_accept(opt, "the golden reference", &fail);
    if (back != NULL) {
      back_clear_entry(back);
      freet(back);
    }
    for (i = 0; i < 4; i++) {
      struct rlimit saved;
      hts_boolean ok = HTS_FALSE;

      back = NULL;
      if (!ref_st_cap(cases[i].keep + 256 * 1024, &saved))
        continue;
      /* Run the case only if keep bytes fit and a header-sized block does not
       */
      {
        char *hold = cases[i].keep != 0 ? malloct(cases[i].keep + 1) : NULL;
        char *probe = malloct((size_t) HTS_REF_MAX_STR + 1);

        ok = (cases[i].keep == 0 || hold != NULL) && probe == NULL;
        freet(probe);
        freet(hold);
      }
      if (ok) {
        st_put_file(path,
                    hts_span_at((const char *) ref_golden, ref_golden_size));
        ok = back_unserialize_ref(opt, REF_ST_ADR, REF_ST_FIL, &back) == 0;
        if (back != NULL) {
          back_clear_entry(back);
          freet(back);
        }
      }
      if (ok) {
        bit++;
        st_put_file(path, hts_span_at((const char *) bad[i], bad_size[i]));
        if (back_unserialize_ref(opt, REF_ST_ADR, REF_ST_FIL, &back) == 0 ||
            errno == ENOMEM) {
          fprintf(stderr, "%s: %s was allocated before it was refused\n",
                  selftest_tag, cases[i].what);
          fail++;
        }
        if (back != NULL) {
          back_clear_entry(back);
          freet(back);
        }
      }
      (void) setrlimit(RLIMIT_AS, &saved);
    }
  }
#endif
  if (bit != 4)
    printf("%s: cap did not bite for %d of 4 cases, skipped\n", selftest_tag,
           4 - bit);
  for (i = 0; i < 4; i++)
    freet(bad[i]);
  freet(ref_golden);
  UNLINK(path);
  return fail;
}

static int st_ref_blobcap(httrackp *opt, int argc, char **argv) {
  return st_verdict("ref-blob-cap", ref_blobcap_selftest(opt, argv[0]));
}

static int st_cache(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_selftests(opt, argv[0]);
  return st_verdict("cache-selftest", err);
}

/* Two entries whose headers differ by one byte: a NUL in the first, a space in
   the control. The fields past it would change the status code to 203. A third
   holds a nameless line, and fields past a blank line that must not be read. */
static int nul_write_zip(const char *zippath) {
  static const char hdr[] = "X-In-Cache: 1\r\nX-StatusCode: 200\r\n"
                            "X-StatusMessage: OK\r\nX-Size: 4\r\n"
                            "Content-Type: text/html\r\nX-Note: a"
                            "\0X-StatusCode: 203\r\n";
  static const char blank[] = "X-In-Cache: 1\r\nX-StatusCode: 200\r\n"
                              "X-StatusMessage: OK\r\nX-Size: 4\r\n"
                              "Content-Type: text/html\r\n: nameless\r\n"
                              "\r\nX-StatusCode: 203\r\nX-Late: 1\r\n";
  static const char *const names[] = {"http://example.com/nul.html",
                                      "http://example.com/clean.html",
                                      "http://example.com/blank.html"};
  char buf[sizeof(hdr)];
  zip_fileinfo fi;
  zipFile z = zipOpen(zippath, APPEND_STATUS_CREATE);
  int err = 0;
  int i;

  if (z == NULL) {
    return -1;
  }
  memset(&fi, 0, sizeof(fi));
  for (i = 0; i < 3; i++) {
    const char *extra = buf;
    uInt len = (uInt) (sizeof(buf) - 1);

    memcpy(buf, hdr, sizeof(hdr));
    if (i == 1) {
      *(char *) memchr(buf, '\0', sizeof(buf)) = ' ';
    } else if (i == 2) {
      extra = blank;
      len = (uInt) (sizeof(blank) - 1);
    }
    err |= zipOpenNewFileInZip(z, names[i], &fi, extra, len, NULL, 0, NULL,
                               Z_DEFLATED, Z_DEFAULT_COMPRESSION);
    err |= zipWriteInFileInZip(z, "okay", 4);
    err |= zipCloseFileInZip(z);
  }
  err |= zipClose(z, NULL);
  return err;
}

/* A NUL in an entry's header block makes it corrupt. The zip stays in
   <dir>/hts-cache/new.zip for the ProxyTrack half. */
static int st_cache_nul(httrackp *opt, int argc, char **argv) {
  char zippath[HTS_URLMAXSIZE];
  cache_back cache;
  htsblk r;
  int fail = 0;

  if (argc < 1) {
    fprintf(stderr, "cache-nul: needs a directory\n");
    return 1;
  }
  selftest_setup_dir(opt, argv[0]);
  slprintfbuff_clip(zippath, sizeof(zippath), "%shts-cache/new.zip",
                    StringBuff(opt->path_log));
  if (nul_write_zip(zippath) != 0) {
    fprintf(stderr, "cache-nul: could not write the cache\n");
    return 1;
  }
  selftest_open_for_read(&cache, opt);
  r = cache_read_ro(opt, &cache, "example.com", "/nul.html", "",
                    hts_buf_none());
  if (r.statuscode != STATUSCODE_INVALID) {
    fprintf(stderr, "cache-nul: NUL entry read as %d (%s)\n", r.statuscode,
            r.msg);
    fail = 1;
  }
  freet(r.adr);
  r = cache_read_ro(opt, &cache, "example.com", "/clean.html", "",
                    hts_buf_none());
  if (r.statuscode != 200 || r.adr == NULL || r.size != 4 ||
      memcmp(r.adr, "okay", 4) != 0 || r.location != NULL) {
    fprintf(stderr, "cache-nul: control entry read as %d (%s)\n", r.statuscode,
            r.msg);
    fail = 1;
  }
  freet(r.adr);
  r = cache_read_ro(opt, &cache, "example.com", "/blank.html", "",
                    hts_buf_none());
  if (r.statuscode != 200 || r.adr == NULL || r.size != 4 ||
      r.location != NULL) {
    fprintf(stderr, "cache-nul: a field past the blank line read as %d (%s)\n",
            r.statuscode, r.msg);
    fail = 1;
  }
  freet(r.adr);
  selftest_close(&cache);
  printf("cache-nul: %s\n", fail ? "FAIL" : "OK");
  return fail;
}

/* Index walk cases: the key each entry indexes under, and whether its data is
   in the zip (1), not (-1). */
static const struct {
  const char *name;
  const char *key;
  const char *hdr;
  size_t hdrlen;
  int sign;
} walk_cases[] = {

#define WALK_HDR(s) s, sizeof(s) - 1
    /* first in the zip, so ProxyTrack must skip it for its start URL */
    {"http://example.com/robots.txt", "example.com/robots.txt",
     WALK_HDR("HTTP/1.1 200 OK\r\nX-In-Cache: 1\r\n"), 1},
    /* ProxyTrack's start URL: no http:// added to it */
    {"https://example.com/s.html", "https://example.com/s.html",
     WALK_HDR("HTTP/1.1 200 OK\r\nX-In-Cache: 1\r\n"), 1},
    {"HTTP://example.com/upper.html", "example.com/upper.html",
     WALK_HDR("HTTP/1.1 200 OK\r\nX-In-Cache: 1\r\n"), 1},
    {"http://example.com/lower.html", "example.com/lower.html",
     WALK_HDR("HTTP/1.1 200 OK\r\nx-in-cache: 1\r\n"), 1},
    {"http://example.com/zero.html", "example.com/zero.html",
     WALK_HDR("HTTP/1.1 200 OK\r\nX-In-Cache: 0\r\n"), -1},
    /* the line after a NUL is never read */
    {"http://example.com/nul.html", "example.com/nul.html",
     WALK_HDR("S\0X-In-Cache: 1\r\n"), -1},
    {"http://example.com/third.html", "example.com/third.html",
     WALK_HDR("A: 1\r\nB: 2\r\nX-In-Cache: 1\r\n"), -1},
#undef WALK_HDR
};

/* The index walk keys each entry and reads its X-In-Cache line. */
static int st_cache_walk(httrackp *opt, int argc, char **argv) {
  char zippath[HTS_URLMAXSIZE];
  cache_back cache;
  zip_fileinfo fi;
  zipFile z;
  size_t i;
  int fail = 0;

  if (argc < 1) {
    fprintf(stderr, "cache-walk: needs a directory\n");
    return 1;
  }
  selftest_setup_dir(opt, argv[0]);
  slprintfbuff_clip(zippath, sizeof(zippath), "%shts-cache/new.zip",
                    StringBuff(opt->path_log));
  if ((z = zipOpen(zippath, APPEND_STATUS_CREATE)) == NULL) {
    fprintf(stderr, "cache-walk: could not write the cache\n");
    return 1;
  }
  memset(&fi, 0, sizeof(fi));
  for (i = 0; i < sizeof(walk_cases) / sizeof(walk_cases[0]); i++) {
    fail |= zipOpenNewFileInZip(z, walk_cases[i].name, &fi, walk_cases[i].hdr,
                                (uInt) walk_cases[i].hdrlen, NULL, 0, NULL,
                                Z_DEFLATED, Z_DEFAULT_COMPRESSION) != ZIP_OK;
    fail |= zipWriteInFileInZip(z, "okay", 4) != ZIP_OK;
    fail |= zipCloseFileInZip(z) != ZIP_OK;
  }
  fail |= zipClose(z, NULL) != ZIP_OK;
  if (fail) {
    fprintf(stderr, "cache-walk: could not write the cache\n");
    return 1;
  }
  selftest_open_for_read(&cache, opt);
  for (i = 0; i < sizeof(walk_cases) / sizeof(walk_cases[0]); i++) {
    intptr_t pos = 0;

    if (!coucal_read(cache.hashtable, walk_cases[i].key, &pos)) {
      fprintf(stderr, "cache-walk: %s is not indexed\n", walk_cases[i].key);
      fail = 1;
    } else if ((pos > 0 ? 1 : -1) != walk_cases[i].sign) {
      fprintf(stderr, "cache-walk: %s indexed as %s\n", walk_cases[i].key,
              pos > 0 ? "in the zip" : "not in the zip");
      fail = 1;
    }
  }
  selftest_close(&cache);
  printf("cache-walk: %s\n", fail ? "FAIL" : "OK");
  return fail;
}

/* binput_line must stay inside the buffer it is given. */
static int st_cacheindex(httrackp *opt, int argc, char **argv) {
  int fail = 0;

  /* binput_line reads a field while in bounds, but refuses one starting at
     or past end-of-buffer. */
  {
    char buf[8] = "ab\ncd";
    const char *const end = buf + 5;
    char s[16];
    int adv;

    if (binput_line(buf, end, HTS_BUF(s), &adv) || adv != 3 ||
        strcmp(s, "ab") != 0)
      fail = 1; /* normal read: "ab" then the '\n', 3 bytes consumed */
    if (binput_line(end, end, HTS_BUF(s), &adv) || adv != 0 || s[0] != '\0')
      fail = 1;
  }

  return st_verdict("cacheindex", fail);
}

static int st_cache_golden(httrackp *opt, int argc, char **argv) {
  int regen, err;

  regen = (argc >= 2 && strcmp(argv[1], "regen") == 0);
  err = cache_golden_selftest(opt, argv[0], regen);
  return st_verdict("cache-golden", err);
}

static int st_cache_writefail(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_write_failure_selftest(opt, argv[0]);
  return st_verdict("cache-writefail", err);
}

static int st_cache_hdrbounds(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_header_bounds_selftest(opt, argv[0]);
  return st_verdict("cache-hdrbounds", err);
}

static int st_cache_urlbounds(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_url_bounds_selftest(opt, argv[0]);
  return st_verdict("cache-urlbounds", err);
}

static int st_cache_savebounds(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_savename_bounds_selftest(opt, argv[0]);
  return st_verdict("cache-savebounds", err);
}

static int st_cache_corrupt(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_corruption_selftest(opt, argv[0]);
  return st_verdict("cache-corrupt", err);
}

static int st_cache_readfail(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_readfail_selftest(opt, argv[0]);
  return st_verdict("cache-readfail", err);
}

/* unzRepair must recover an entry whose CRC has bit 31 set, with no UB. */
static int st_zip_repair_shift(httrackp *opt, int argc, char **argv) {
  static const unsigned char zip[] = {
      0x50, 0x4b, 0x03, 0x04, /* local file header signature */
      0x14, 0x00,             /* version needed */
      0x00, 0x00,             /* general purpose flag */
      0x00, 0x00,             /* method */
      0x00, 0x00,             /* time */
      0x00, 0x00,             /* date */
      0x00, 0x00, 0xe8, 0x8a, /* crc: high word 0x8ae8, bit 15 set */
      0x00, 0x00, 0x00, 0x00, /* compressed size */
      0x00, 0x00, 0x00, 0x00, /* uncompressed size */
      0x01, 0x00,             /* filename length */
      0x00, 0x00,             /* extra field length */
      0x61                    /* filename "a" */
  };
  char in[HTS_URLMAXSIZE], out[HTS_URLMAXSIZE], tmp[HTS_URLMAXSIZE];
  uLong nrec = 0, bytes = 0;
  FILE *fp;
  int err;

  snprintf(in, sizeof(in), "%s/damaged.zip", argv[0]);
  snprintf(out, sizeof(out), "%s/repair.zip", argv[0]);
  snprintf(tmp, sizeof(tmp), "%s/repair.tmp", argv[0]);
  fp = fopen(in, "wb");
  if (fp == NULL || !hts_fwrite_exact(zip, sizeof(zip), fp)) {
    if (fp != NULL)
      fclose(fp);
    fprintf(stderr, "zip-repair-shift: cannot write %s\n", in);
    return 1;
  }
  fclose(fp);
  err = unzRepair(in, out, tmp, &nrec, &bytes);
  printf("zip-repair-shift: %s (recovered %lu entr%s)\n",
         (err == Z_OK && nrec == 1) ? "OK" : "FAIL", (unsigned long) nrec,
         nrec == 1 ? "y" : "ies");
  return (err == Z_OK && nrec == 1) ? 0 : 1;
}

/* Writes a stored member NAME whose header claims CPSIZE, or UNCPSIZE when
   CPSIZE is 0, carrying EXTRA if not NULL, then PAYLOAD bytes of 'x'. */
static hts_boolean zip_write_member(FILE *fp, char name, const char *extra,
                                    uLong cpsize, uLong uncpsize,
                                    size_t payload) {
  unsigned char header[31] = {0x50, 0x4b, 0x03, 0x04, 0x14};
  hts_boolean ok;
  size_t i;

  for (i = 0; i < 4; i++) {
    header[18 + i] = (unsigned char) (cpsize >> (8 * i)); /* compressed size */
    header[22 + i] = (unsigned char) (uncpsize >> (8 * i)); /* uncompressed */
  }
  header[26] = 1; /* filename length */
  header[28] = (unsigned char) (extra != NULL ? strlen(extra) : 0);
  header[30] = (unsigned char) name;
  ok = hts_fwrite_exact(header, sizeof(header), fp) &&
       (extra == NULL || hts_fwrite_exact(extra, strlen(extra), fp));
  for (i = 0; ok && i < payload; i++)
    ok = fputc('x', fp) != EOF;
  return ok;
}

/* Repairs one member "a" built by zip_write_member, writing to OUT_OVERRIDE if
   not NULL. */
static int zip_repair_size_case(const char *dir, const char *out_override,
                                const char *extra, uLong cpsize, uLong uncpsize,
                                size_t payload, uLong *nrec, uLong *bytes) {
  char in[HTS_URLMAXSIZE], out[HTS_URLMAXSIZE], tmp[HTS_URLMAXSIZE];
  hts_boolean ok;
  FILE *fp;

  snprintf(in, sizeof(in), "%s/damaged.zip", dir);
  snprintf(out, sizeof(out), "%s/repair.zip", dir);
  snprintf(tmp, sizeof(tmp), "%s/repair.tmp", dir);
  fp = fopen(in, "wb");
  if (fp == NULL)
    return Z_ERRNO;
  ok = zip_write_member(fp, 'a', extra, cpsize, uncpsize, payload);
  fclose(fp);
  if (!ok)
    return Z_ERRNO;
  /* unzRepair removes its output when the temp file fails to open. */
  if ((fp = fopen(tmp, "wb")) == NULL)
    return Z_ERRNO;
  fclose(fp);
  *nrec = 0;
  *bytes = 0;
  return unzRepair(in, out_override != NULL ? out_override : out, tmp, nrec,
                   bytes);
}

/* A truncated entry fails with Z_ERRNO whatever size its header claims. */
static int st_zip_repair_size(httrackp *opt, int argc, char **argv) {
  static const struct {
    uLong cpsize, uncpsize;
    size_t payload;
    int err;
    uLong bytes;
  } cases[] = {
      {20000, 0, 20000, Z_OK, 20000},    /* more than one copy chunk */
      {0, 20000, 20000, Z_OK, 20000},    /* size taken from uncpsize */
      {0x7fffffffUL, 0, 16, Z_ERRNO, 0}, /* INT_MAX */
      {0x80000010UL, 0, 16, Z_ERRNO, 0}, /* negative as an int */
  };

  size_t i;
  int fails = 0;
  FILE *fp;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    uLong nrec = 0, bytes = 0; /* printed on failure, even an early one */
    const int err = zip_repair_size_case(argv[0], NULL, NULL, cases[i].cpsize,
                                         cases[i].uncpsize, cases[i].payload,
                                         &nrec, &bytes);

    if (err != cases[i].err ||
        (err == Z_OK && (nrec != 1 || bytes != cases[i].bytes))) {
      printf("zip-repair-size: FAIL row %lu err=%d nrec=%lu bytes=%lu\n",
             (unsigned long) i, err, (unsigned long) nrec,
             (unsigned long) bytes);
      fails++;
    }
  }
  /* A write that fails only at close (/dev/full) must fail the repair. */
  if ((fp = fopen("/dev/full", "wb")) != NULL) {
    uLong nrec, bytes;

    fclose(fp);
    if (zip_repair_size_case(argv[0], "/dev/full", NULL, 16, 0, 16, &nrec,
                             &bytes) != Z_ERRNO) {
      printf("zip-repair-size: FAIL a close error was not reported\n");
      fails++;
    }
  }
  /* A repaired entry reads back with raw header text in its extra field. */
  {
    char out[HTS_URLMAXSIZE];
    uLong nrec, bytes;
    unzFile zf;

    snprintf(out, sizeof(out), "%s/repair.zip", argv[0]);
    if (zip_repair_size_case(argv[0], NULL, "X-In-Cache: 1\r\n", 16, 0, 16,
                             &nrec, &bytes) != Z_OK ||
        (zf = unzOpen(out)) == NULL) {
      printf("zip-repair-size: FAIL the header-text repair\n");
      fails++;
    } else {
      if (unzGoToFirstFile(zf) != UNZ_OK) {
        printf("zip-repair-size: FAIL a repaired entry does not read\n");
        fails++;
      }
      unzClose(zf);
    }
  }
  /* The longest name and extra field a header can state are repaired too. */
  {
    enum { FIELD_MAX = 0xffff };

    unsigned char header[30] = {0x50, 0x4b, 0x03, 0x04, 0x14};
    char in[HTS_URLMAXSIZE], out[HTS_URLMAXSIZE], tmp[HTS_URLMAXSIZE];
    char *fields = malloct(2 * FIELD_MAX); /* name first, extra field next */
    char *back = calloct(2, FIELD_MAX);
    unz_file_info64 info;
    uLong nrec = 0, bytes = 0;
    unzFile zf = NULL;
    hts_boolean ok = HTS_FALSE;

    header[26] = header[27] = 0xff; /* filename length */
    header[28] = header[29] = 0xff; /* extra field length */
    snprintf(in, sizeof(in), "%s/damaged.zip", argv[0]);
    snprintf(out, sizeof(out), "%s/repair.zip", argv[0]);
    snprintf(tmp, sizeof(tmp), "%s/repair.tmp", argv[0]);
    if (fields != NULL && back != NULL && (fp = fopen(in, "wb")) != NULL) {
      memset(fields, 'n', FIELD_MAX);
      memset(fields + FIELD_MAX, 'e', FIELD_MAX);
      ok = hts_fwrite_exact(header, sizeof(header), fp) &&
           hts_fwrite_exact(fields, 2 * FIELD_MAX, fp);
      ok = fclose(fp) == 0 && ok;
    }
    fp = NULL;
    if (!ok || unzRepair(in, out, tmp, &nrec, &bytes) != Z_OK || nrec != 1 ||
        (zf = unzOpen(out)) == NULL || unzGoToFirstFile(zf) != UNZ_OK ||
        unzGetCurrentFileInfo64(zf, &info, back, FIELD_MAX, back + FIELD_MAX,
                                FIELD_MAX, NULL, 0) != UNZ_OK ||
        info.size_filename != FIELD_MAX || info.size_file_extra != FIELD_MAX ||
        memcmp(back, fields, 2 * FIELD_MAX) != 0 ||
        /* the local header, which unzip never reads back */
        (fp = fopen(out, "rb")) == NULL || fseek(fp, 30, SEEK_SET) != 0 ||
        !hts_fread_exact(back, 2 * FIELD_MAX, fp) ||
        memcmp(back, fields, 2 * FIELD_MAX) != 0) {
      printf("zip-repair-size: FAIL a 65535-byte name and extra field\n");
      fails++;
    }
    if (fp != NULL)
      fclose(fp);
    if (zf != NULL)
      unzClose(zf);
    freet(back);
    freet(fields);
  }
  /* A ZIP64 entry still takes its sizes from the central extra field. */
  {
    static const unsigned char z64[] = {
        /* local header, sizes in the ZIP64 extra field */
        0x50, 0x4b, 0x03, 0x04, 45, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x86, 0xa6, 0x10,
        0x36, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 1, 0, 20, 0, 'a',
        1, 0, 16, 0, 5, 0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0, 'h', 'e',
        'l', 'l', 'o',
        /* central directory entry, offset 56 */
        0x50, 0x4b, 0x01, 0x02, 45, 0, 45, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x86,
        0xa6, 0x10, 0x36, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 1, 0,
        20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 'a', 1, 0, 16, 0, 5, 0,
        0, 0, 0, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0,
        /* end of central directory: 67 bytes at offset 56 */
        0x50, 0x4b, 0x05, 0x06, 0, 0, 0, 0, 1, 0, 1, 0, 67, 0, 0, 0, 56, 0, 0,
        0, 0, 0};
    char in[HTS_URLMAXSIZE];
    unz_file_info64 info;
    unzFile zf = NULL;

    snprintf(in, sizeof(in), "%s/zip64.zip", argv[0]);
    if ((fp = fopen(in, "wb")) != NULL) {
      const hts_boolean ok = hts_fwrite_exact(z64, sizeof(z64), fp);

      fclose(fp);
      zf = ok ? unzOpen(in) : NULL;
    }
    if (zf == NULL || unzGoToFirstFile(zf) != UNZ_OK ||
        unzGetCurrentFileInfo64(zf, &info, NULL, 0, NULL, 0, NULL, 0) !=
            UNZ_OK ||
        info.uncompressed_size != 5 || info.compressed_size != 5) {
      printf("zip-repair-size: FAIL a ZIP64 entry lost its sizes\n");
      fails++;
    }
    if (zf != NULL)
      unzClose(zf);
  }
#ifndef _WIN32
  /* A temp file that cannot be read back must fail the repair. */
  {
    char tmp[HTS_URLMAXSIZE];
    uLong nrec, bytes;
    FILE *wfp;

    snprintf(tmp, sizeof(tmp), "%s/repair.tmp", argv[0]);
    if ((wfp = fopen(tmp, "wb")) != NULL) {
      if (fchmod(fileno(wfp), 0200) == 0 && (fp = fopen(tmp, "rb")) == NULL &&
          zip_repair_size_case(argv[0], NULL, NULL, 16, 0, 16, &nrec, &bytes) !=
              Z_ERRNO) {
        printf("zip-repair-size: FAIL a failed reopen was not reported\n");
        fails++;
      }
      if (fp != NULL) /* root can read it anyway */
        fclose(fp);
      (void) fchmod(fileno(wfp), 0600);
      fclose(wfp);
    }
  }
#endif
  if (fails == 0)
    printf("zip-repair-size: OK\n");
  return fails != 0;
}

/* A repair must end before the member that would wrap a 32-bit offset or put
   0xffffffff (the ZIP64 marker) in the directory, keeping the ones before. */
static int st_zip_repair_4gb(httrackp *opt, int argc, char **argv) {
  /* 78 bytes come before the data of "b": 31 + 16 of "a", 31 of its header,
     and 82 with a 4-byte extra field */
  static const struct {
    const char *extra;
    uLong cpsize, uncpsize;
    int err;
  } cases[] = {
      /* fits: copied, and found truncated */
      {NULL, 0xfffffffeUL - 78, 0xfffffffeUL - 78, Z_ERRNO},
      /* would end on the ZIP64 marker */
      {NULL, 0xffffffffUL - 78, 0xffffffffUL - 78, Z_OK},
      /* would end past 4GB */
      {NULL, 0xffffffffUL, 0xffffffffUL, Z_OK},
      /* the size comes from uncpsize */
      {NULL, 0, 0xffffffffUL - 78, Z_OK},
      /* the extra field counts */
      {"XYZW", 0xffffffffUL - 82, 0xffffffffUL - 82, Z_OK},
  };

  char in[HTS_URLMAXSIZE], out[HTS_URLMAXSIZE], tmp[HTS_URLMAXSIZE];
  int fails = 0;
  size_t i;

  assertf(argc >= 1);
  assertf(hts_fpath_join(HTS_BUF(in), argv[0], "damaged.zip"));
  assertf(hts_fpath_join(HTS_BUF(out), argv[0], "repair.zip"));
  assertf(hts_fpath_join(HTS_BUF(tmp), argv[0], "repair.tmp"));
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char name[8], data[17];
    uLong nrec = 0, bytes = 0;
    int err = Z_ERRNO;
    unzFile zf;
    FILE *fp = fopen(in, "wb");
    hts_boolean ok = fp != NULL &&
                     zip_write_member(fp, 'a', NULL, 16, 16, 16) &&
                     zip_write_member(fp, 'b', cases[i].extra, cases[i].cpsize,
                                      cases[i].uncpsize, 16);

    if (fp != NULL && fclose(fp) != 0)
      ok = HTS_FALSE;
    if (ok)
      err = unzRepair(in, out, tmp, &nrec, &bytes);
    if (!ok || err != cases[i].err) {
      printf("zip-repair-4gb: FAIL row %lu err=%d\n", (unsigned long) i, err);
      fails++;
      continue;
    }
    if (err != Z_OK)
      continue;
    /* Only "a" is kept, and it reads where the directory says. */
    zf = unzOpen(out);
    if (nrec != 1 || bytes != 16 || zf == NULL ||
        unzGoToFirstFile(zf) != UNZ_OK ||
        unzGetCurrentFileInfo(zf, NULL, name, sizeof(name), NULL, 0, NULL, 0) !=
            UNZ_OK ||
        strcmp(name, "a") != 0 || unzOpenCurrentFile(zf) != UNZ_OK ||
        unzReadCurrentFile(zf, data, sizeof(data)) != 16 ||
        memcmp(data, "xxxxxxxxxxxxxxxx", 16) != 0 ||
        /* the CRC is 0, so closing reports a mismatch */
        ((void) unzCloseCurrentFile(zf), unzGoToNextFile(zf)) !=
            UNZ_END_OF_LIST_OF_FILE) {
      printf("zip-repair-4gb: FAIL row %lu kept nrec=%lu bytes=%lu\n",
             (unsigned long) i, (unsigned long) nrec, (unsigned long) bytes);
      fails++;
    }
    if (zf != NULL)
      unzClose(zf);
  }
  (void) UNLINK(in);
  (void) UNLINK(out);
  if (fails == 0)
    printf("zip-repair-4gb: OK\n");
  return fails != 0;
}

#ifdef _WIN32
#define HTS_FILENO(fp) _fileno(fp)
#else
#define HTS_FILENO(fp) fileno(fp)
#endif

/* Grades one unzRepair call whose `which` file cannot be opened: it must leave
   neither `out` nor `tmp` behind, and must give back every descriptor it took.
   fopen hands out the lowest free descriptor, so a leak pushes the probe past
   `fd0`, the number a fresh open returned before any repair ran. */
static int zip_repair_openfail_case(const char *which, const char *file,
                                    const char *fileOut, const char *fileOutTmp,
                                    const char *out, const char *tmp,
                                    const char *probe, int fd0) {
  hts_boolean leaked;
  FILE *fp;

  unzRepair(file, fileOut, fileOutTmp, NULL, NULL);
  if (fexist(out) || fexist(tmp)) {
    printf("zip-repair-openfail: FAIL (%s: output left behind)\n", which);
    return 1;
  }
  fp = fopen(probe, "rb");
  if (fp == NULL) {
    printf("zip-repair-openfail: FAIL (%s: cannot probe descriptors)\n", which);
    return 1;
  }
  leaked = HTS_FILENO(fp) != fd0 ? HTS_TRUE : HTS_FALSE;
  fclose(fp);
  if (leaked) {
    printf("zip-repair-openfail: FAIL (%s: descriptor not given back)\n",
           which);
    return 1;
  }
  return 0;
}

/* unzRepair must write no output and give back every descriptor it took when
   any one of its three files fails to open. */
static int st_zip_repair_openfail(httrackp *opt, int argc, char **argv) {
  char in[HTS_URLMAXSIZE], out[HTS_URLMAXSIZE], tmp[HTS_URLMAXSIZE];
  char nodir[HTS_URLMAXSIZE];
  FILE *fp;
  int fd0;

  snprintf(in, sizeof(in), "%s/damaged.zip", argv[0]);
  snprintf(out, sizeof(out), "%s/repair.zip", argv[0]);
  snprintf(tmp, sizeof(tmp), "%s/repair.tmp", argv[0]);
  /* Under a directory that does not exist, so this is the open that fails. */
  snprintf(nodir, sizeof(nodir), "%s/nodir/unopenable", argv[0]);
  /* One byte: every case fails an open before anything parses the archive. */
  fp = fopen(in, "wb");
  if (fp == NULL || !hts_fwrite_exact("P", 1, fp)) {
    if (fp != NULL)
      fclose(fp);
    fprintf(stderr, "zip-repair-openfail: cannot write %s\n", in);
    return 1;
  }
  fd0 = HTS_FILENO(fp);
  fclose(fp);

  if (zip_repair_openfail_case("input", nodir, out, tmp, out, tmp, in, fd0) ||
      zip_repair_openfail_case("output", in, nodir, tmp, out, tmp, in, fd0) ||
      zip_repair_openfail_case("temporary", in, out, nodir, out, tmp, in,
                               fd0)) {
    return 1;
  }
  printf("zip-repair-openfail: OK\n");
  return 0;
}

/* Members kept on either side of the abandoned one. */
static const char *const zip_abandon_kept[] = {"before.bin", "after1.bin",
                                               "after2.bin"};
static const char zip_abandon_body[] = "zip-abandon kept member body";

/* Fill `zf` with the kept members, opening a `doomed`-byte member after the
   first one and abandoning it mid-write (0: never open it, the reference). The
   doomed member is stored, so its body reaches the file byte for byte. What the
   abandon returned lands in *abandon_err. */
static int zip_abandon_fill(zipFile zf, size_t doomed, int *abandon_err) {
  char chunk[4096];
  zip_fileinfo fi;
  size_t i;

  memset(&fi, 0, sizeof(fi));
  memset(chunk, 'Z', sizeof(chunk));
  for (i = 0; i < sizeof(zip_abandon_kept) / sizeof(zip_abandon_kept[0]); i++) {
    size_t left;

    if (zipOpenNewFileInZip(zf, zip_abandon_kept[i], &fi, NULL, 0, NULL, 0,
                            NULL, Z_DEFLATED,
                            Z_DEFAULT_COMPRESSION) != ZIP_OK ||
        zipWriteInFileInZip(zf, zip_abandon_body,
                            (unsigned) (sizeof(zip_abandon_body) - 1)) !=
            ZIP_OK ||
        zipCloseFileInZip(zf) != ZIP_OK)
      goto fail;
    if (i != 0 || doomed == 0)
      continue;
    if (zipOpenNewFileInZip(zf, "doomed.bin", &fi, NULL, 0, NULL, 0, NULL,
                            0 /* stored */, Z_NO_COMPRESSION) != ZIP_OK)
      goto fail;
    for (left = doomed; left != 0;) {
      const size_t n = left < sizeof(chunk) ? left : sizeof(chunk);

      if (zipWriteInFileInZip(zf, chunk, (unsigned) n) != ZIP_OK)
        goto fail;
      left -= n;
    }
    *abandon_err = zipAbandonFileInZip(zf);
  }
  return 0;

fail:
  return -1;
}

/* zip_abandon_fill() through a private filefunc table, `truncatable` telling
   whether it carries a truncate entry: without one, as the Win32 tables were
   before #1402, a rollback can only rewind. */
static int zip_abandon_build_table(const char *path, size_t doomed,
                                   hts_boolean truncatable, int *abandon_err) {
  char catbuff[CATBUFF_SIZE];
  zlib_filefunc64_def ff;
  zipFile zf;
  int ret;

  hts_zip_filefunc64(&ff);
  if (!truncatable)
    ff.ztruncate64_file = NULL;
  zf = zipOpen2_64(fconv(catbuff, sizeof(catbuff), path), APPEND_STATUS_CREATE,
                   NULL, &ff);
  if (zf == NULL)
    return -1;
  ret = zip_abandon_fill(zf, doomed, abandon_err);
  return zipClose(zf, NULL) == ZIP_OK ? ret : -1;
}

static int zip_abandon_build(const char *path, size_t doomed) {
  int abandon_err = ZIP_OK;

  if (zip_abandon_build_table(path, doomed, HTS_TRUE, &abandon_err) != 0)
    return -1;
  return abandon_err == ZIP_OK ? 0 : -1;
}

/* Whole file into a malloct'd buffer: binary, not terminated. */
static int zip_abandon_slurp(const char *path, char **out, size_t *len) {
  char catbuff[CATBUFF_SIZE];
  const LLint size = fsize_utf8(fconv(catbuff, sizeof(catbuff), path));
  FILE *fp;

  *out = NULL;
  *len = 0;
  if (size < 0)
    return -1;
  fp = FOPEN(fconv(catbuff, sizeof(catbuff), path), "rb");
  if (fp == NULL)
    return -1;
  *out = malloct((size_t) size + 1);
  if (*out == NULL ||
      (size != 0 && !hts_fread_exact(*out, (size_t) size, fp))) {
    freet(*out);
    fclose(fp);
    return -1;
  }
  fclose(fp);
  *len = (size_t) size;
  return 0;
}

/* Every kept member is readable and holds its body. */
static int zip_abandon_check_members(unzFile uf) {
  char got[sizeof(zip_abandon_body)];
  size_t i;

  for (i = 0; i < sizeof(zip_abandon_kept) / sizeof(zip_abandon_kept[0]); i++) {
    const int want = (int) sizeof(zip_abandon_body) - 1;
    int n;

    if (unzLocateFile(uf, zip_abandon_kept[i], 1) != UNZ_OK ||
        unzOpenCurrentFile(uf) != UNZ_OK) {
      fprintf(stderr, "zip-abandon: '%s' is missing\n", zip_abandon_kept[i]);
      return -1;
    }
    n = unzReadCurrentFile(uf, got, (unsigned) sizeof(got));
    unzCloseCurrentFile(uf);
    if (n != want || memcmp(got, zip_abandon_body, (size_t) want) != 0) {
      fprintf(stderr, "zip-abandon: '%s' read back %d byte(s), want %d\n",
              zip_abandon_kept[i], n, want);
      return -1;
    }
  }
  return 0;
}

/* A member abandoned mid-write must leave the archive as if it never opened. */
static int st_zip_abandon(httrackp *opt, int argc, char **argv) {
  static const size_t doomed[] = {
      70000,  /* one 64KB flush: a leftover tail a reader still scans past */
      200000, /* three of them: a tail that buries the directory for good */
  };
  char refpath[HTS_URLMAXSIZE], path[HTS_URLMAXSIZE], name[64];
  char *ref = NULL;
  size_t reflen = 0;
  size_t i;
  int fail = 0;

  assertf(hts_fpath_join(HTS_BUF(refpath), argv[0], "zip-abandon-ref.zip"));
  if (zip_abandon_build(refpath, 0) != 0 ||
      zip_abandon_slurp(refpath, &ref, &reflen) != 0 || reflen == 0) {
    fprintf(stderr, "zip-abandon: cannot build the reference archive\n");
    freet(ref);
    return 1;
  }
  for (i = 0; i < sizeof(doomed) / sizeof(doomed[0]); i++) {
    unz_global_info64 gi;
    unzFile uf;
    char *got = NULL;
    size_t gotlen = 0;

    snprintf(name, sizeof(name), "zip-abandon-%d.zip", (int) doomed[i]);
    assertf(hts_fpath_join(HTS_BUF(path), argv[0], name));
    if (zip_abandon_build(path, doomed[i]) != 0 ||
        zip_abandon_slurp(path, &got, &gotlen) != 0) {
      fprintf(stderr, "zip-abandon: cannot build '%s'\n", path);
      fail++;
      freet(got);
      continue;
    }
    if (gotlen != reflen || memcmp(got, ref, reflen) != 0) {
      fprintf(stderr,
              "zip-abandon: %d abandoned byte(s) left a %d-byte archive, want "
              "%d byte(s) identical to the reference\n",
              (int) doomed[i], (int) gotlen, (int) reflen);
      fail++;
    }
    freet(got);
    uf = hts_unzOpen_utf8(path);
    if (uf == NULL) {
      fprintf(stderr,
              "zip-abandon: '%s' does not open: no directory found within the "
              "backscan\n",
              path);
      fail++;
      continue;
    }
    if (unzGetGlobalInfo64(uf, &gi) != UNZ_OK ||
        gi.number_entry !=
            sizeof(zip_abandon_kept) / sizeof(zip_abandon_kept[0])) {
      fprintf(stderr,
              "zip-abandon: '%s' holds %" PRIu64 " entr(ies), want %d\n", path,
              (uint64_t) gi.number_entry,
              (int) (sizeof(zip_abandon_kept) / sizeof(zip_abandon_kept[0])));
      fail++;
    } else if (zip_abandon_check_members(uf) != 0)
      fail++;
    unzClose(uf);
  }
  freet(ref);
  return st_verdict("zip-abandon", fail);
}

/* A rewind-only rollback must say so, as readers may miss its dir (#1402). */
static int st_zip_abandon_notrunc(httrackp *opt, int argc, char **argv) {
  static const size_t doomed = 200000; /* a tail past unzip.c's 64KB backscan */
  char refpath[HTS_URLMAXSIZE], path[HTS_URLMAXSIZE];
  char *ref = NULL, *got = NULL;
  size_t reflen = 0, gotlen = 0;
  int abandon_err = ZIP_OK;
  int fail = 0;
  unzFile uf;

  assertf(hts_fpath_join(HTS_BUF(refpath), argv[0], "zip-notrunc-ref.zip"));
  assertf(hts_fpath_join(HTS_BUF(path), argv[0], "zip-notrunc.zip"));

  /* control: the table the cache opens with truncates, and reports ZIP_OK */
  if (zip_abandon_build_table(refpath, doomed, HTS_TRUE, &abandon_err) != 0 ||
      zip_abandon_slurp(refpath, &ref, &reflen) != 0 || reflen == 0) {
    fprintf(stderr, "zip-abandon-notrunc: cannot build the reference\n");
    freet(ref);
    return 1;
  }
  freet(ref);
  if (abandon_err != ZIP_OK) {
    fprintf(stderr,
            "zip-abandon-notrunc: a truncating backend returned %d, want %d\n",
            abandon_err, ZIP_OK);
    fail++;
  }
  /* a flushed-but-kept member must leave more than a backscan of leftovers */
  if (reflen > 65535) {
    fprintf(stderr,
            "zip-abandon-notrunc: the reference kept %d byte(s), so the "
            "abandoned member was not truncated away\n",
            (int) reflen);
    fail++;
  }

  abandon_err = ZIP_OK;
  if (zip_abandon_build_table(path, doomed, HTS_FALSE, &abandon_err) != 0 ||
      zip_abandon_slurp(path, &got, &gotlen) != 0) {
    fprintf(stderr, "zip-abandon-notrunc: cannot build '%s'\n", path);
    freet(got);
    return fail + 1;
  }
  freet(got);
  if (abandon_err == ZIP_OK) {
    fprintf(stderr, "zip-abandon-notrunc: a backend with no truncate reported "
                    "the rollback as done\n");
    fail++;
  }
  /* only what the member had flushed stays, and it takes more than a reader's
     64KB backscan (unzip.c uMaxBack) to bury the directory behind it */
  if (gotlen <= reflen + 65535) {
    fprintf(stderr,
            "zip-abandon-notrunc: %d byte(s) left over the reference's %d, too "
            "few to outgrow a 64KB backscan\n",
            (int) gotlen, (int) reflen);
    fail++;
  }
  /* the tail must bury the directory written after it */
  uf = hts_unzOpen_utf8(path);
  if (uf != NULL) {
    fprintf(stderr,
            "zip-abandon-notrunc: '%s' still opens, so the case proves "
            "nothing\n",
            path);
    unzClose(uf);
    fail++;
  }
  return st_verdict("zip-abandon-notrunc", fail);
}

/* Fill buf with text compressible enough to use the whole deflate window. */
static void zbuf_fill(hts_buf buf, unsigned seed) {
  size_t i;

  for (i = 0; i < buf.size; i++) {
    seed = seed * 1103515245u + 12345u;
    buf.p[i] = (char) ('a' + (seed >> 16) % 7);
  }
}

#define ZBUF_MEMBERS 24
#define ZBUF_MAXLEN 70000

static size_t zbuf_len(int i) { return 1000 + (size_t) i * 2851; }

/* Each zipfile allocates deflate blocks for its first member only, and every
   member reads back byte-exact. Two zipfiles interleave to show the blocks are
   not shared. */
static int cache_zbuf_selftest(const char *dir) {
  static char data[ZBUF_MAXLEN], back[ZBUF_MAXLEN];
  char path[2][HTS_URLMAXSIZE];
  zipFile zf[2];
  uLong first[2] = {0, 0};
  zip_fileinfo fi;
  unzFile uf;
  int failures = 0;
  int i, z;

  memset(&fi, 0, sizeof(fi));
  for (z = 0; z < 2; z++) {
    snprintf(path[z], sizeof(path[z]), "%s/zbuf%d.zip", dir, z);
  }
  zf[0] = hts_zipOpen_utf8(path[0], 0);
  assertf(zf[0] != NULL);
  for (i = 0; i < ZBUF_MEMBERS; i++) {
    for (z = 0; z < 2; z++) {
      char name[32];

      if (i == 0 && z == 1) {
        zf[1] = hts_zipOpen_utf8(path[1], 0);
        assertf(zf[1] != NULL);
        if (zipDeflateAllocations(zf[1]) != 0) {
          fprintf(stderr, "cache-zbuf: a new zipfile counts %d allocations\n",
                  (int) zipDeflateAllocations(zf[1]));
          failures++;
        }
      }
      snprintf(name, sizeof(name), "m%02d", i);
      zbuf_fill(hts_buf_at(data, zbuf_len(i)), (unsigned) i);
      assertf(zipOpenNewFileInZip(zf[z], name, &fi, NULL, 0, NULL, 0, NULL,
                                  Z_DEFLATED, Z_DEFAULT_COMPRESSION) == ZIP_OK);
      assertf(zipWriteInFileInZip(zf[z], data, (unsigned) zbuf_len(i)) ==
              ZIP_OK);
      assertf(zipCloseFileInZip(zf[z]) == ZIP_OK);
      if (i == 0)
        first[z] = zipDeflateAllocations(zf[z]);
    }
  }
  for (z = 0; z < 2; z++) {
    /* zlib-ng makes one block per stream, zlib several, so 0 means broken */
    if (first[z] < 1 || zipDeflateAllocations(zf[z]) != first[z]) {
      fprintf(stderr,
              "cache-zbuf: zipfile %d made %d deflate allocations, the first "
              "member alone %d\n",
              z, (int) zipDeflateAllocations(zf[z]), (int) first[z]);
      failures++;
    }
    assertf(zipClose(zf[z], NULL) == ZIP_OK);
  }

  uf = hts_unzOpen_utf8(path[0]);
  assertf(uf != NULL);
  assertf(unzGoToFirstFile(uf) == UNZ_OK);
  for (i = 0; i < ZBUF_MEMBERS; i++) {
    const size_t len = zbuf_len(i);

    assertf(unzOpenCurrentFile(uf) == UNZ_OK);
    zbuf_fill(hts_buf_at(data, len), (unsigned) i);
    if (unzReadCurrentFile(uf, back, ZBUF_MAXLEN) != (int) len ||
        memcmp(back, data, len) != 0) {
      fprintf(stderr, "cache-zbuf: member %d does not read back\n", i);
      failures++;
    }
    assertf(unzCloseCurrentFile(uf) == UNZ_OK);
    if (i + 1 < ZBUF_MEMBERS)
      assertf(unzGoToNextFile(uf) == UNZ_OK);
  }
  unzClose(uf);
  return failures;
}

static int st_cache_zbuf(httrackp *opt, int argc, char **argv) {
  return st_verdict("cache-zbuf", cache_zbuf_selftest(argv[0]));
}

static int st_cache_legacy(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_legacy_refused_selftest(opt, argv[0]);
  return st_verdict("cache-legacy", err);
}

static int st_ref_portable(httrackp *opt, int argc, char **argv) {
  int err;

  err = ref_portable_selftest(opt, argv[0]);
  return st_verdict("ref-portable", err);
}

/* Read the ref back. Was it accepted? */
static hts_boolean refwritten_read(httrackp *opt) {
  lien_back *back = NULL;

  if (back_unserialize_ref(opt, REF_ST_ADR, REF_ST_FIL, &back) != 0)
    return HTS_FALSE;
  back_clear_entry(back);
  freet(back);
  return HTS_TRUE;
}

/* A log path past HTS_URLMAXSIZE still finds its ref directory. */
static int refwritten_longpath(httrackp *opt, const char *dir) {
  char longdir[HTS_URLMAXSIZE * 2];
  char seg[101];
  STRUCT_STAT st;
  int k, fail = 0;

  memset(seg, 'd', sizeof(seg) - 1);
  seg[sizeof(seg) - 1] = '\0';
  strcpybuff(longdir, dir);
  for (k = 0; k < 12; k++) {
    strcatbuff(longdir, "/");
    strcatbuff(longdir, seg);
    (void) MKDIR(longdir);
  }
  strcatbuff(longdir, "/");
  StringCopy(opt->path_log, longdir);
  (void) MKDIR(reconcile_st_path(opt, "hts-cache"));
  (void) MKDIR(reconcile_st_path(opt, CACHE_REFNAME));
  if (strlen(reconcile_st_path(opt, CACHE_REFNAME)) <= HTS_URLMAXSIZE) {
    fprintf(stderr, "%s: the long log path was cut\n", selftest_tag);
    fail++;
  } else if (STAT(reconcile_st_path(opt, CACHE_REFNAME), &st) != 0) {
    /* GNU/Hurd cannot look up a path this long */
    fprintf(stderr, "%s: no long ref directory here, case skipped\n",
            selftest_tag);
    selftest_setup_dir(opt, dir);
    return 0;
  }
  url_savename_refnames_start(opt);
  if (opt->refs_written != NULL) {
    fprintf(stderr, "%s: a ref directory under a long path was missed\n",
            selftest_tag);
    fail++;
  }
  url_savename_refnames_free(opt);
  selftest_setup_dir(opt, dir);
  return fail;
}

/* A mirror that started with no hts-cache/ref opens only the refs it wrote,
   and a ref planted by hand stands for one it did not write. */
static int refwritten_selftest(httrackp *opt, const char *dir) {
  int fail = 0;
  char path[HTS_URLMAXSIZE * 2];
  unsigned char *golden;
  const size_t size = ref_st_build(NULL);
  lien_back *back = NULL;

  selftest_tag = "ref-written";
  selftest_setup_dir(opt, dir);
  (void) MKDIR(reconcile_st_path(opt, "hts-cache"));
  (void) MKDIR(reconcile_st_path(opt, CACHE_REFNAME));
  ref_st_refpath(opt, HTS_BUF(path));
  golden = malloct(size);
  assertf(golden != NULL);
  (void) ref_st_build(golden);
  st_put_file(path, hts_span_at((const char *) golden, size));

  /* an earlier run's ref, which --continue resumes from */
  url_savename_refnames_start(opt);
  if (!refwritten_read(opt)) {
    fprintf(stderr, "%s: a ref left by an earlier run was refused\n",
            selftest_tag);
    fail++;
  }
  /* kept: written back below as this mirror's own ref */
  assertf(back_unserialize_ref(opt, REF_ST_ADR, REF_ST_FIL, &back) == 0);

  /* a mirror that started with no ref directory */
  (void) UNLINK(path);
  (void) RMDIR(reconcile_st_path(opt, CACHE_REFNAME));
  url_savename_refnames_start(opt);
  (void) MKDIR(reconcile_st_path(opt, CACHE_REFNAME));
  st_put_file(path, hts_span_at((const char *) golden, size));
  if (refwritten_read(opt)) {
    fprintf(stderr, "%s: a ref this mirror never wrote was opened\n",
            selftest_tag);
    fail++;
  }
  /* written by the mirror, so a retry resumes from it */
  if (back_serialize_ref(opt, back) != 0) {
    fprintf(stderr, "%s: cannot write the reference\n", selftest_tag);
    fail++;
  }
  if (!refwritten_read(opt)) {
    fprintf(stderr, "%s: a ref this mirror wrote was not read back\n",
            selftest_tag);
    fail++;
  }
  /* removed, then put back by hand */
  if (!url_savename_refname_remove(opt, REF_ST_ADR, REF_ST_FIL)) {
    fprintf(stderr, "%s: cannot remove the reference\n", selftest_tag);
    fail++;
  }
  st_put_file(path, hts_span_at((const char *) golden, size));
  if (refwritten_read(opt)) {
    fprintf(stderr, "%s: a removed ref was still tracked\n", selftest_tag);
    fail++;
  }
  /* freeing the record makes every ref possible again */
  url_savename_refnames_free(opt);
  if (opt->refs_written != NULL || !refwritten_read(opt)) {
    fprintf(stderr, "%s: freeing the record still skips refs\n", selftest_tag);
    fail++;
  }
  back_clear_entry(back);
  freet(back);
  freet(golden);
  return fail + refwritten_longpath(opt, dir);
}

/* Removing a ref says whether one remains: gone, never there, or kept. */
static int refname_remove_selftest(httrackp *opt, const char *dir) {
  int fail = 0;
  char path[HTS_URLMAXSIZE * 2];
  const hts_span body = hts_span_of("ref");

  selftest_tag = "refname-remove";
  selftest_setup_dir(opt, dir);
  (void) MKDIR(reconcile_st_path(opt, "hts-cache"));
  url_savename_refnames_start(opt);
  (void) MKDIR(reconcile_st_path(opt, CACHE_REFNAME));
  ref_st_refpath(opt, HTS_BUF(path));
  st_put_file(path, body);
  if (!url_savename_refname_remove(opt, REF_ST_ADR, REF_ST_FIL) ||
      fexist(path)) {
    fprintf(stderr, "%s: a removed ref was not reported gone\n", selftest_tag);
    fail++;
  }
  url_savename_refname_written(opt, path);
  if (!url_savename_refname_remove(opt, REF_ST_ADR, REF_ST_FIL) ||
      url_savename_refname_may_exist(opt, path)) {
    fprintf(stderr, "%s: an absent ref was reported kept\n", selftest_tag);
    fail++;
  }
#ifndef _WIN32
  st_put_file(path, body);
  /* root can unlink here anyway */
  if (geteuid() != 0 &&
      (chmod(reconcile_st_path(opt, CACHE_REFNAME), 0555) != 0 ||
       url_savename_refname_remove(opt, REF_ST_ADR, REF_ST_FIL) ||
       !fexist(path))) {
    fprintf(stderr, "%s: a ref that stayed was reported gone\n", selftest_tag);
    fail++;
  }
  (void) chmod(reconcile_st_path(opt, CACHE_REFNAME), 0755);
#endif
  (void) UNLINK(path);
  url_savename_refnames_free(opt);
  return fail;
}

static int st_refname_remove(httrackp *opt, int argc, char **argv) {
  return st_verdict("refname-remove", refname_remove_selftest(opt, argv[0]));
}

static int st_ref_written(httrackp *opt, int argc, char **argv) {
  int err;

  err = refwritten_selftest(opt, argv[0]);
  return st_verdict("ref-written", err);
}

static int st_reconcile(httrackp *opt, int argc, char **argv) {
  int err;

  err = cache_reconcile_selftest(opt, argv[0]);
  return st_verdict("cache-reconcile", err);
}

static int st_reconcile_save(httrackp *opt, int argc, char **argv) {
  return st_verdict("cache-reconcile-save",
                    cache_reconcile_save_selftest(opt, argv[0]));
}

/* Report when `src` escaped as JSON is not `want`. Returns 1 if so. */
static int json_differs(String *out, const char *src, const char *want) {
  StringClear(*out);
  hts_json_string(out, src);
  if (strcmp(StringBuff(*out), want) == 0)
    return 0;
  fprintf(stderr, "changes: %s -> %s, expected %s\n", src, StringBuff(*out),
          want);
  return 1;
}

/* --changes bucket accounting and JSON escaping (#714). */
static int st_changes(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  int err = 0;

  /* A file the crawl did not rewrite is unchanged whatever the wire said. */
  assertf(hts_changes_classify(HTS_FALSE, HTS_TRUE, HTS_FALSE, HTS_FALSE,
                               HTS_FALSE) == HTS_CHANGE_UNCHANGED);
  /* Rewritten with no previous copy: new, digests or not. */
  assertf(hts_changes_classify(HTS_TRUE, HTS_FALSE, HTS_FALSE, HTS_TRUE,
                               HTS_FALSE) == HTS_CHANGE_NEW);
  /* Digests decide, and outrank the transfer signal both ways: a server with
     no validators answers 200 with the same bytes, and a 304 can still sit in
     front of a locally damaged copy. */
  assertf(hts_changes_classify(HTS_TRUE, HTS_TRUE, HTS_FALSE, HTS_TRUE,
                               HTS_TRUE) == HTS_CHANGE_UNCHANGED);
  assertf(hts_changes_classify(HTS_TRUE, HTS_TRUE, HTS_TRUE, HTS_TRUE,
                               HTS_FALSE) == HTS_CHANGE_CHANGED);
  /* Only with no digest at all does the transfer signal get a say. */
  assertf(hts_changes_classify(HTS_TRUE, HTS_TRUE, HTS_TRUE, HTS_FALSE,
                               HTS_FALSE) == HTS_CHANGE_UNCHANGED);
  assertf(hts_changes_classify(HTS_TRUE, HTS_TRUE, HTS_FALSE, HTS_FALSE,
                               HTS_FALSE) == HTS_CHANGE_CHANGED);

  err |= json_differs(&out, "/a/b.html", "\"/a/b.html\"");
  err |= json_differs(&out, "a\"b\\c", "\"a\\\"b\\\\c\"");
  err |= json_differs(&out, "tab\there", "\"tab\\u0009here\"");
  /* Valid UTF-8 rides through; a lone Latin-1 byte, a truncated sequence and
     an overlong encoding of '/' each become U+FFFD rather than invalid JSON. */
  err |= json_differs(&out, "caf\xc3\xa9", "\"caf\xc3\xa9\"");
  err |= json_differs(&out, "caf\xe9", "\"caf\\ufffd\"");
  err |= json_differs(&out, "\xc3", "\"\\ufffd\"");
  err |= json_differs(&out, "\xc0\xaf", "\"\\ufffd\\ufffd\"");
  /* A UTF-16 surrogate half is well-formed UTF-8 by shape only. */
  err |= json_differs(&out, "\xed\xa0\x80", "\"\\ufffd\\ufffd\\ufffd\"");

  StringFree(out);
  return st_verdict("changes self-test", err);
}

#define CHANGES_RACE_FILES 8
#define CHANGES_RACE_ROUNDS 400

static void changes_race_notify(httrackp *opt, int n) {
  char fil[64];
  char BIGSTK save[HTS_URLMAXSIZE * 2];

  snprintf(fil, sizeof(fil), "/f%d.bin", n);
  strlcpybuff(save, StringBuff(opt->path_html), sizeof(save));
  strlcatbuff(save, "race.example", sizeof(save));
  strlcatbuff(save, fil, sizeof(save));
  hts_changes_notify(opt, "race.example", fil, save, HTS_TRUE, HTS_FALSE);
}

static htsmutex changes_race_lock = HTSMUTEX_INIT;
static int changes_race_started = 0;

static int changes_race_count(int *which) {
  int n;

  hts_mutexlock(&changes_race_lock);
  n = *which;
  hts_mutexrelease(&changes_race_lock);
  return n;
}

static void changes_race_thread(void *arg) {
  httrackp *const opt = (httrackp *) arg;
  int i;

  hts_mutexlock(&changes_race_lock);
  changes_race_started++;
  hts_mutexrelease(&changes_race_lock);
  for (i = 0; i < CHANGES_RACE_ROUNDS; i++)
    changes_race_notify(opt, i % CHANGES_RACE_FILES);
}

/* A transfer thread the crawl never joins (FTP) reaches hts_changes_notify()
   while the report is being resolved and written. Run it under TSan. */
static int st_changes_race(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  char base[HTS_URLMAXSIZE];
  int err = 0;
  int i;

  strcpybuff(base, argv[0]);
  if (base[0] != '\0' && hts_lastchar(base) != '/')
    strcatbuff(base, "/");
  StringCopy(opt->path_html, base);
  StringCopy(opt->path_html_utf8, base);
  StringCopy(opt->path_log, base);
  opt->changes = HTS_TRUE;
  hts_changes_free_opt(opt);

  /* Real files, so the reader hashes and stats them for as long as it takes. */
  {
    char BIGSTK dir[HTS_URLMAXSIZE * 2];

    strlcpybuff(dir, base, sizeof(dir));
    strlcatbuff(dir, "race.example", sizeof(dir));
    for (i = 0; i < CHANGES_RACE_FILES; i++) {
      char BIGSTK path[HTS_URLMAXSIZE * 2];
      char name[64];
      FILE *fp;
      int n;

      snprintf(name, sizeof(name), "/f%d.bin", i);
      strlcpybuff(path, dir, sizeof(path));
      strlcatbuff(path, name, sizeof(path));
      structcheck(path);
      fp = FOPEN(path, "wb");
      if (fp == NULL) {
        fprintf(stderr, "changes-race: cannot write %s\n", path);
        return 1;
      }
      for (n = 0; n < 16384; n++)
        (void) hts_fwrite_exact("0123456789abcdef", 16, fp);
      fclose(fp);
    }
  }

  /* Take both locks once here: hts_mutexlock() initializes lazily, and two
     threads reaching a fresh one together race on the init itself. */
  hts_mutexlock(&changes_race_lock);
  changes_race_started = 0;
  hts_mutexrelease(&changes_race_lock);
  for (i = 0; i < 4; i++) {
    if (hts_newthread_checked(changes_race_thread, opt) != 0) {
      fprintf(stderr, "changes-race: cannot spawn a notifier thread\n");
      return 1;
    }
  }
  /* Report only once they are all notifying, or there is nothing to race. */
  while (changes_race_count(&changes_race_started) < 4)
    Sleep(10);
  for (i = 0; i < 64; i++)
    hts_changes_report(opt, &out);
  if (!hts_changes_close_opt(opt)) {
    fprintf(stderr, "changes-race: the report was not written\n");
    err = 1;
  }
  htsthread_wait();

  /* After close, a straggler must be dropped rather than start a report. */
  changes_race_notify(opt, CHANGES_RACE_FILES + 1);
  hts_changes_report(opt, &out);
  if (StringLength(out) == 0) {
    fprintf(stderr, "changes-race: the report was lost after close\n");
    err = 1;
  } else if (strstr(StringBuff(out), "f9.bin") != NULL) {
    fprintf(stderr, "changes-race: a post-close notify reached the report\n");
    err = 1;
  }

  StringFree(out);
  hts_changes_free_opt(opt);
  return st_verdict("changes-race self-test", err);
}

/* zip-write-errors: one member written with each write in turn failing once */
enum { ZW_OPEN, ZW_OPENFILE, ZW_WRITE, ZW_CLOSEFILE, ZW_CLOSE, ZW_NPHASES };

static const char *const zwerr_phase[ZW_NPHASES] = {
    "zipOpen", "zipOpenNewFileInZip4_64", "zipWriteInFileInZip",
    "zipCloseFileInZip", "zipClose"};

typedef struct {
  write_file_func write;
  seek64_file_func seek;
  tell64_file_func tell;
  ZPOS64_T shift;   /**< offset added to every position zip.c sees */
  int writes;       /**< write calls so far */
  int fail_at;      /**< 1-based write call that fails, 0 for none */
  int seeks;        /**< seek calls so far */
  int seek_fail_at; /**< 1-based seek call that fails, 0 for none */
  int phase;        /**< public call running now */
  int failed_phase; /**< public call running when the write failed, or -1 */
} zwerr_ctx;

static uLong ZCALLBACK zwerr_write(voidpf opaque, voidpf stream,
                                   const void *buf, uLong size) {
  zwerr_ctx *const c = (zwerr_ctx *) opaque;

  if (++c->writes == c->fail_at) {
    c->failed_phase = c->phase;
    errno = EIO;
    return 0;
  }
  return c->write(opaque, stream, buf, size);
}

/* A shifted position puts the member past 4GB, which forces the Zip64 end
   records without writing 4GB. */
static ZPOS64_T ZCALLBACK zwerr_tell(voidpf opaque, voidpf stream) {
  zwerr_ctx *const c = (zwerr_ctx *) opaque;

  return c->tell(opaque, stream) + c->shift;
}

static long ZCALLBACK zwerr_seek(voidpf opaque, voidpf stream, ZPOS64_T offset,
                                 int origin) {
  zwerr_ctx *const c = (zwerr_ctx *) opaque;

  if (++c->seeks == c->seek_fail_at)
    return -1;
  if (origin == ZLIB_FILEFUNC_SEEK_SET)
    offset -= c->shift;
  return c->seek(opaque, stream, offset, origin);
}

static void zwerr_filefunc(zwerr_ctx *c, zlib_filefunc64_def *ff) {
  hts_zip_filefunc64(ff);
  c->write = ff->zwrite_file;
  c->seek = ff->zseek64_file;
  c->tell = ff->ztell64_file;
  ff->zwrite_file = zwerr_write;
  ff->zseek64_file = zwerr_seek;
  ff->ztell64_file = zwerr_tell;
  ff->opaque = c;
  c->writes = c->seeks = 0;
  c->failed_phase = -1;
  c->phase = ZW_OPEN;
}

static zipFile zwerr_open(const char *path, zwerr_ctx *c, int append) {
  char catbuff[CATBUFF_SIZE];
  zlib_filefunc64_def ff;

  zwerr_filefunc(c, &ff);
  return zipOpen2_64(fconv(catbuff, sizeof(catbuff), path), append, NULL, &ff);
}

/* Write one stored member; rc[p] is what public call p returned. */
static void zwerr_run(const char *path, zwerr_ctx *c, int zip64, hts_span data,
                      int rc[ZW_NPHASES]) {
  zip_fileinfo fi;
  zipFile zf;
  int p;

  for (p = 0; p < ZW_NPHASES; p++)
    rc[p] = ZIP_OK;
  memset(&fi, 0, sizeof(fi));
  zf = zwerr_open(path, c, APPEND_STATUS_CREATE);
  if (zf == NULL) {
    rc[ZW_OPEN] = ZIP_ERRNO;
    return;
  }
  /* level 0 stores, so the last flush happens inside zipCloseFileInZip() */
  c->phase = ZW_OPENFILE;
  rc[ZW_OPENFILE] = zipOpenNewFileInZip4_64(
      zf, "entry.bin", &fi, NULL, 0, NULL, 0, NULL, Z_DEFLATED, 0, 0,
      -MAX_WBITS, 8, Z_DEFAULT_STRATEGY, NULL, 0, 0, 0, zip64);
  if (rc[ZW_OPENFILE] == ZIP_OK) {
    c->phase = ZW_WRITE;
    rc[ZW_WRITE] = zipWriteInFileInZip(zf, data.p, (unsigned) data.len);
    c->phase = ZW_CLOSEFILE;
    rc[ZW_CLOSEFILE] = zipCloseFileInZip(zf);
  }
  c->phase = ZW_CLOSE;
  rc[ZW_CLOSE] = zipClose(zf, NULL);
}

/* Does the archive hold `data`, with a CRC that unzip accepts? */
static hts_boolean zwerr_reads_back(const char *path, hts_span data) {
  const unsigned size = (unsigned) data.len;
  char catbuff[CATBUFF_SIZE];
  unzFile z = unzOpen(fconv(catbuff, sizeof(catbuff), path));
  char *out = malloct(size + 1);
  hts_boolean ok = HTS_FALSE;

  if (z != NULL && unzGoToFirstFile(z) == UNZ_OK &&
      unzOpenCurrentFile(z) == UNZ_OK) {
    ok = unzReadCurrentFile(z, out, size + 1) == (int) size &&
         memcmp(out, data.p, size) == 0;
    if (unzCloseCurrentFile(z) != UNZ_OK)
      ok = HTS_FALSE;
  }
  if (z != NULL)
    unzClose(z);
  freet(out);
  return ok;
}

static int st_zip_write_errors(httrackp *opt, int argc, char **argv) {
  static const struct {
    ZPOS64_T shift;
    int zip64;
    int min_writes;
  } cases[] = {
      /* Zip64 extra field in the local header */
      {0, 1, 31},
      /* Zip64 end records, through the shifted position */
      {(ZPOS64_T) 1 << 32, 0, 41},
  };

  const unsigned size = 200000;
  char path[HTS_URLMAXSIZE];
  char *data = malloct(size);
  zwerr_ctx c;
  int rc[ZW_NPHASES];
  int fail = 0;
  size_t k;

  gen_body(hts_buf_at(data, size), 1 /* incompressible */);
  assertf(hts_fpath_join(HTS_BUF(path), argv[0], "/zip-write-errors.zip"));
  memset(&c, 0, sizeof(c));
  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    int w, nwrites, p;

    c.shift = cases[k].shift;
    c.fail_at = 0;
    zwerr_run(path, &c, cases[k].zip64, hts_span_at(data, size), rc);
    for (p = 0; p < ZW_NPHASES && rc[p] == ZIP_OK; p++) {
    }
    nwrites = c.writes;
    if (p < ZW_NPHASES || nwrites < cases[k].min_writes) {
      fprintf(stderr,
              "zip-write-errors: case %d: clean run failed (%d writes)\n",
              (int) k, nwrites);
      fail++;
      continue;
    }
    if (c.shift == 0 && !zwerr_reads_back(path, hts_span_at(data, size))) {
      fprintf(stderr, "zip-write-errors: case %d: archive does not read back\n",
              (int) k);
      fail++;
    }
    for (w = 1; w <= nwrites; w++) {
      c.fail_at = w;
      zwerr_run(path, &c, cases[k].zip64, hts_span_at(data, size), rc);
      if (c.failed_phase < 0 || rc[c.failed_phase] == ZIP_OK) {
        fprintf(stderr,
                "zip-write-errors: case %d: write %d of %d failed in %s, "
                "which returned ZIP_OK\n",
                (int) k, w, nwrites,
                c.failed_phase < 0 ? "no call" : zwerr_phase[c.failed_phase]);
        fail++;
      }
    }
  }
  /* APPEND_STATUS_CREATEAFTER must not write over the file it cannot seek */
  c.shift = 0;
  c.fail_at = 0;
  c.seek_fail_at = 1;
  {
    zipFile zf = zwerr_open(path, &c, APPEND_STATUS_CREATEAFTER);

    if (zf != NULL) {
      fprintf(stderr, "zip-write-errors: zipOpen ignored a failed seek\n");
      (void) zipClose(zf, NULL);
      fail++;
    }
  }
  freet(data);
  return st_verdict("zip-write-errors", fail);
}

/* cache-walk-far: a cache with its directory beyond 2GB, then beyond 4GB */
typedef struct {
  coucal hashtable;
  int refused;
} walk_far_ctx;

static void walk_far_entry(void *arg, const char *name, intptr_t pos) {
  coucal_add(((walk_far_ctx *) arg)->hashtable, name, pos);
}

static void walk_far_bad(void *arg, const char *what, int entry) {
  (void) what;
  (void) entry;
  ((walk_far_ctx *) arg)->refused++;
}

/* Reads FIL back and tells whether an entry with ETag ETAG answered. */
static hts_boolean walk_far_reads(httrackp *opt, cache_back *cache,
                                  const char *fil, const char *etag) {
  char location[HTS_LOCATION_SIZE];
  htsblk r =
      cache_read_ro(opt, cache, "example.com", fil, "", HTS_BUF(location));
  const hts_boolean found = r.statuscode == 200 && strcmp(r.etag, etag) == 0;

  freet(r.adr);
  return found;
}

/* Each entry reads back from its full offset, or is refused where the index is
   too narrow for it, and an offset pointing at another entry is refused. */
static int st_cache_walk_far(httrackp *opt, int argc, char **argv) {
  static const ZPOS64_T shifts[] = {(ZPOS64_T) 1 << 31, (ZPOS64_T) 1 << 32};
  static const char *const fils[] = {"/one.html", "/two.html"};
  const int count = (int) (sizeof(fils) / sizeof(fils[0]));
  /* an index value is an intptr_t */
  const hts_boolean reachable = sizeof(intptr_t) > 4;
  /* unzip searches the last 64KB for the end record, so they have to exist */
  const size_t size = 100000;
  char *body = malloct(size);
  char path[HTS_URLMAXSIZE];
  char catbuff[CATBUFF_SIZE];
  int fail = 0;
  size_t k;

  assertf(argc >= 1);
  gen_body(hts_buf_at(body, size), 1 /* incompressible */);
  selftest_setup_dir(opt, argv[0]);
  assertf(hts_fpath_join(HTS_BUF(path), argv[0], "cache-walk-far.zip"));
  for (k = 0; k < sizeof(shifts) / sizeof(shifts[0]); k++) {
    zlib_filefunc64_def ff;
    walk_far_ctx walk;
    cache_back cache;
    zwerr_ctx c;
    intptr_t pos;
    int entries = 0;
    int i;

    memset(&c, 0, sizeof(c));
    c.shift = shifts[k];
    memset(&cache, 0, sizeof(cache));
    cache.type = 1;
    cache.log = cache.errlog = stderr;
    cache.zipOutput = zwerr_open(path, &c, APPEND_STATUS_CREATE);
    assertf(cache.zipOutput != NULL);
    for (i = 0; i < count; i++) {
      store_entry(opt, &cache, "example.com", fils[i], "example.com/far.html",
                  200, "OK", "text/html", "", "", fils[i], "", "",
                  hts_span_at(body, size));
    }
    selftest_close(&cache);

    zwerr_filefunc(&c, &ff);
    cache.zipInput = unzOpen2_64(fconv(catbuff, sizeof(catbuff), path), &ff);
    cache.hashtable = walk.hashtable = coucal_new(0);
    walk.refused = 0;
    if (cache.zipInput == NULL ||
        hts_cache_walk_index(cache.zipInput, walk_far_entry, walk_far_bad,
                             &walk, &entries) != Z_OK ||
        entries != count || walk.refused != (reachable ? 0 : count)) {
      fprintf(stderr, "cache-walk-far: case %d: %d entries, %d refused\n",
              (int) k, entries, walk.refused);
      fail++;
    }
    for (i = 0; i < count; i++) {
      if (walk_far_reads(opt, &cache, fils[i], fils[i]) != reachable) {
        fprintf(stderr, "cache-walk-far: case %d: %s misread\n", (int) k,
                fils[i]);
        fail++;
      }
    }
    /* An index pointing at the other entry must not serve it. */
    if (reachable &&
        coucal_read(cache.hashtable, "example.com/one.html", &pos)) {
      coucal_write(cache.hashtable, "example.com/two.html", pos);
      if (walk_far_reads(opt, &cache, "/two.html", "/one.html") ||
          !walk_far_reads(opt, &cache, "/one.html", "/one.html")) {
        fprintf(stderr, "cache-walk-far: case %d: wrong entry served\n",
                (int) k);
        fail++;
      }
    }
    selftest_close(&cache);
  }
  freet(body);
  return st_verdict("cache-walk-far", fail);
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

/* Longer than the small capacities below, shorter than HTS_LOCATION_SIZE. */
#define SIZED_LOCATION                                                         \
  "http://example.com/moved/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"

/* Did the reader clip SIZED_LOCATION into buf[cap] and stop there? */
static int sized_location_bad(const char *what, const char *buf, size_t cap) {
  if (!st_sized_clip_ok(buf, cap, SIZED_LOCATION)) {
    printf("cache-sized: %s: Location into %u bytes is '%.*s'\n", what,
           (unsigned) cap, (int) cap, buf);
    return 1;
  }
  return 0;
}

/* Did the reader return save whole into buf[cap], or refuse it if too long? */
static int sized_save_bad(const char *what, const htsblk *r, const char *buf,
                          size_t cap, const char *save, int fit_status) {
  const hts_boolean fits = strlen(save) < cap;

  if (!st_sized_guard_ok(buf, cap) ||
      (fits ? r->statuscode != fit_status || strcmp(buf, save) != 0
            : r->statuscode != STATUSCODE_INVALID || buf[0] != '\0')) {
    printf("cache-sized: %s: save name into %u bytes gave status %d, '%.*s'\n",
           what, (unsigned) cap, r->statuscode, (int) cap, buf);
    return 1;
  }
  return 0;
}

/* The sized cache readers clip Location and refuse a long save name. */
static int st_cache_sized(httrackp *opt, int argc, char **argv) {
  const char *const adr = "example.com";
  const char *const fil = "/moved.html";
  const char *const broken_fil = "/broken.html";
  const size_t caps[] = {8, 33, sizeof(SIZED_LOCATION)};
  char BIGSTK save[HTS_URLMAXSIZE * 2];
  char BIGSTK locw[HTS_LOCATION_SIZE];
  cache_back cache;
  lien_back *entry;
  htsblk w, r;
  size_t i, savelen;
  int fail = 0;

  assertf(argc >= 1);
  selftest_tag = "cache-sized";
  selftest_setup_dir(opt, argv[0]);
  assertf(hts_path_join(HTS_BUF(save), StringBuff(opt->path_html_utf8),
                        "example.com/moved.html"));
  savelen = strlen(save);

  hts_init_htsblk(&w);
  w.statuscode = 301;
  strcpybuff(w.msg, "Moved");
  strcpybuff(w.contenttype, "text/html");
  strcpybuff(locw, SIZED_LOCATION);
  w.location = locw;
  selftest_open_for_write(&cache, opt);
  cache_add(opt, &cache, &w, adr, fil, save, 1,
            StringBuff(opt->path_html_utf8));
  selftest_close(&cache);

  /* an interrupted transfer, read back by cache_read_including_broken() */
  entry = calloct(1, sizeof(lien_back));
  assertf(entry != NULL);
  strcpybuff(entry->url_adr, adr);
  strcpybuff(entry->url_fil, broken_fil);
  strcpybuff(entry->url_sav, save);
  hts_init_htsblk(&entry->r);
  entry->r.statuscode = 200;
  strcpybuff(entry->r.msg, "OK");
  strcpybuff(entry->r.contenttype, "text/html");
  entry->r.location = entry->location_buffer;
  strcpybuff(entry->location_buffer, SIZED_LOCATION);
  assertf(back_serialize_ref(opt, entry) == 0);
  freet(entry);

  selftest_open_for_read(&cache, opt);
  for (i = 0; i < sizeof(caps) / sizeof(caps[0]); i++) {
    const size_t cap = caps[i];
    char *loc = st_sized_alloc(cap);
    char *sav = st_sized_alloc(cap);

    r = cache_read_ro(opt, &cache, adr, fil, NULL, hts_buf_at(loc, cap));
    fail |= r.statuscode != 301 || sized_location_bad("read_ro", loc, cap);
    freet(r.adr);
    loc[0] = 'Q';
    r = cache_read(opt, &cache, adr, fil, NULL, hts_buf_at(loc, cap));
    fail |= sized_location_bad("read", loc, cap);
    freet(r.adr);
    sav[0] = 'Q';
    r = cache_readex(opt, &cache, adr, fil, NULL, hts_buf_none(),
                     hts_buf_at(sav, cap), 1);
    fail |= sized_save_bad("readex", &r, sav, cap, save, 301);
    freet(r.adr);
    sav[0] = 'Q';
    r = cache_read_including_broken(opt, &cache, adr, fil, hts_buf_at(sav, cap),
                                    hts_buf_at(loc, cap));
    fail |= sized_save_bad("including_broken", &r, sav, cap, save, 301) ||
            sized_location_bad("including_broken", loc, cap);
    sav[0] = 'Q';
    r = cache_read_including_broken(opt, &cache, adr, broken_fil,
                                    hts_buf_at(sav, cap), hts_buf_at(loc, cap));
    fail |= sized_save_bad("broken ref", &r, sav, cap, save, 200) ||
            sized_location_bad("broken ref", loc, cap);
    freet(loc);
    freet(sav);
  }
  /* a save name that fills its buffer to the last byte, and one byte less */
  for (i = savelen; i <= savelen + 1; i++) {
    char *sav = st_sized_alloc(i);

    sav[0] = 'Q';
    r = cache_readex(opt, &cache, adr, fil, NULL, hts_buf_none(),
                     hts_buf_at(sav, i), 1);
    fail |= sized_save_bad("readex edge", &r, sav, i, save, 301);
    freet(r.adr);
    sav[0] = 'Q';
    r = cache_read_including_broken(opt, &cache, adr, broken_fil,
                                    hts_buf_at(sav, i), hts_buf_none());
    fail |= sized_save_bad("broken ref edge", &r, sav, i, save, 200);
    freet(sav);
  }
  /* a miss empties both outputs, so callers need not */
  save[0] = locw[0] = 'Q';
  r = cache_read_including_broken(opt, &cache, adr, "/absent.html",
                                  HTS_BUF(save), HTS_BUF(locw));
  assertf(r.statuscode == -1 && save[0] == '\0' && locw[0] == '\0');
  selftest_close(&cache);
  return st_verdict("cache-sized", fail);
}

/* Longest header line hts_cache_read_fields keeps, its NUL aside. */
#define FIELDS_LINE_MAX (HTS_CACHE_LINE_SIZE - 1)

/* Read "Etag: " padded to len bytes, after crs CRs that do not count, back
   through hts_cache_read_fields, and return the value length kept. */
static size_t fields_etag_kept(size_t len, size_t crs) {
  char BIGSTK etag[HTS_CACHE_LINE_SIZE + 32];
  const hts_cache_field fields[] = {
      {"Etag", HTS_CACHE_FIELD_STRING, etag, sizeof(etag)}};
  String block = STRING_EMPTY;
  size_t i;

  etag[0] = '\0';
  StringCat(block, "X-In-Cache: 1\r\nEtag: ");
  for (i = 0; i < crs; i++)
    StringAddchar(block, '\r');
  for (i = strlen("Etag: "); i < len; i++)
    StringAddchar(block, 'e');
  StringCat(block, "\r\nX-Size: 1\r\n");
  assertf(
      hts_cache_read_fields(hts_span_at(StringBuff(block), StringLength(block)),
                            fields, 1, NULL, NULL));
  StringFree(block);
  return strlen(etag);
}

/* Bytes past the span must not be read as header. */
static int fields_span_check(void) {
  static const char block[] = "X-Size: 12\r\nX-In-Cache: 1\r\n";
  const size_t first = strlen("X-Size: 12\r\n");
  /* the byte just past this span is the '1' that would say "in zip" */
  const size_t to_digit = first + strlen("X-In-Cache: ");
  LLint size = -1;
  const hts_cache_field fields[] = {
      {"X-Size", HTS_CACHE_FIELD_LLINT, &size, 0}};
  int fail = 0;

  if (hts_cache_header_says_data_in_zip(hts_span_at(block, to_digit)) ||
      !hts_cache_header_says_data_in_zip(hts_span_at(block, to_digit + 1))) {
    fprintf(stderr, "cache-fields: X-In-Cache read past the span\n");
    fail = 1;
  }
  if (!hts_cache_read_fields(hts_span_at(block, first - 3), fields, 1, NULL,
                             NULL) ||
      size != 1) {
    fprintf(stderr, "cache-fields: a cut span read %d\n", (int) size);
    fail = 1;
  }
  return fail;
}

/* Cache header lines read back off disk are kept up to the reader's line cap
   and dropped whole past it. */
static int st_cache_fields(httrackp *opt, int argc, char **argv) {
  static const char marker[] = "\nX-In-Cache: 1\n";
  char status[64];
  char BIGSTK first[HTS_LOCATION_SIZE * 2];
  size_t used, len;
  int fail = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  len = fields_etag_kept(FIELDS_LINE_MAX, 1);
  if (len != FIELDS_LINE_MAX - strlen("Etag: ")) {
    fprintf(stderr, "cache-fields: a full line kept %d bytes\n", (int) len);
    fail = 1;
  }
  len = fields_etag_kept(FIELDS_LINE_MAX + 1, 0);
  if (len != 0) {
    fprintf(stderr, "cache-fields: a cut line kept %d bytes\n", (int) len);
    fail = 1;
  }

  /* a first line past the scan buffer is consumed whole */
  memset(first, 'M', sizeof(first));
  memcpy(first + sizeof(first) - 1 - strlen(marker), marker, strlen(marker));
  if (!hts_cache_header_says_data_in_zip(
          hts_span_at(first, sizeof(first) - 1))) {
    fprintf(stderr, "cache-fields: X-In-Cache after a long line missed\n");
    fail = 1;
  }
  if (fields_span_check() != 0) {
    fail = 1;
  }

  used = 0;
  if (hts_cache_status_line(HTS_BUF_N(status, 10), &used, 200, "OK") ||
      used != 0) {
    fprintf(stderr, "cache-fields: a status line that does not fit\n");
    fail = 1;
  }
  return st_verdict("cache-fields", fail);
}

/* Collects the value of a confining line hts_cache_read_fields passes on. */
static void confines_other(void *arg, const char *name, const char *value) {
  if (strcmp(name, "Content-Security-Policy") == 0) {
    *(size_t *) arg = strlen(value);
  }
}

/* Does headers hold "name: value\r\n"? */
static hts_boolean confines_has(const char *headers, const char *name,
                                const char *value) {
  char BIGSTK line[HTS_CACHE_CONFINE_LINE_SIZE];

  snprintf(line, sizeof(line), "%s: %s\r\n", name, value);
  return strstr(headers, line) != NULL;
}

/* Confining lines are stored whole, or as their stand-in, at every fill of
   the block before them, and leave the reserved room free. */
static int st_cache_confines(httrackp *opt, int argc, char **argv) {
  static const char trimmed[] = "Content-Security-Policy: a;\r\n b\r\n"
                                "x-content-type-options: nosniff\r\n";
  const size_t reserve = 100;
  const char *const csp_stand_in =
      hts_cache_confine_find(hts_span_of("content-security-policy"), HTS_FALSE)
          ->stand_in;
  char BIGSTK big[HTS_CACHE_CONFINE_LINE_SIZE];
  char BIGSTK headers[8192];
  String block = STRING_EMPTY;
  char *cut;
  size_t pre, kept = 0;
  int fail = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  memset(big, 'p', 7000);
  big[7000] = '\0';
  StringCat(block, "HTTP/1.1 200 OK\r\nContent-Security-Policy: ");
  StringCat(block, big);
  StringCat(block, "\r\ncontent-security-policy: script-src 'none'\r\n"
                   "X-Content-Type-Options: nosniff\r\n"
                   "Content-Disposition: attachment; filename=a\r\n\r\n");
  for (pre = 0; pre < sizeof(headers); pre++) {
    const hts_boolean roomy = pre + reserve + 160 < sizeof(headers);
    size_t used = pre;
    int dropped = 0;

    memset(headers, 'P', pre);
    headers[pre] = '\0';
    (void) hts_cache_put_confines(HTS_BUF(headers), &used, &dropped, reserve,
                                  hts_span_of(StringBuff(block)), HTS_FALSE, 0);
    if (used != pre && used + reserve >= sizeof(headers)) {
      fprintf(stderr, "cache-confines: %d bytes used the reserve\n", (int) pre);
      fail = 1;
    }
    if (roomy &&
        (dropped != 0 ||
         !(confines_has(headers, "Content-Security-Policy", csp_stand_in) ||
           (confines_has(headers, "Content-Security-Policy", big) &&
            confines_has(headers, "Content-Security-Policy",
                         "script-src 'none'"))) ||
         !confines_has(headers, "X-Content-Type-Options", "nosniff") ||
         !(confines_has(headers, "X-Content-Disposition",
                        "attachment; filename=a") ||
           confines_has(headers, "X-Content-Disposition", "attachment")))) {
      fprintf(stderr, "cache-confines: %d bytes before lost a policy\n",
              (int) pre);
      fail = 1;
    }
  }

  /* only a confining line may be longer than the other fields' cap */
  StringClear(block);
  StringCat(block, "Content-Security-Policy: ");
  StringCat(block, big);
  StringCat(block, "\r\n");
  if (!hts_cache_read_fields(hts_span_of(StringBuff(block)), NULL, 0,
                             confines_other, &kept) ||
      kept != 7000) {
    fprintf(stderr, "cache-confines: a long policy read back %d bytes\n",
            (int) kept);
    fail = 1;
  }

  /* a slot keeps the confining lines and their folds, and nothing else */
  cut = strdupt("HTTP/1.1 200 OK\r\nSet-Cookie: s=1\r\n"
                "Content-Security-Policy: a;\n b\r\nX-Other: 1\r\n c\r\n"
                "x-content-type-options: nosniff\r\n\r\nbody: 1\r\n");
  hts_cache_trim_confines(&cut);
  if (cut == NULL || strcmp(cut, trimmed) != 0) {
    fprintf(stderr, "cache-confines: trimmed to \"%s\"\n",
            cut != NULL ? cut : "(null)");
    fail = 1;
  }
  freet(cut);
  cut = strdupt("HTTP/1.1 200 OK\r\nSet-Cookie: s=1\r\n\r\n");
  hts_cache_trim_confines(&cut);
  if (cut == NULL || cut[0] != '\0') {
    fprintf(stderr, "cache-confines: a block with no policy kept \"%s\"\n",
            cut != NULL ? cut : "(null)");
    fail = 1;
  }
  freet(cut);
  StringFree(block);
  return st_verdict("cache-confines", fail);
}

const struct selftest_entry selftests_cache[] = {
    {"changes", "", "--changes bucket accounting and JSON escaping (#714)",
     st_changes},
    {"changes-race", "<dir>", "--changes under a late transfer thread (#714)",
     st_changes_race},
    {"cache", "<dir>", "cache read/write round-trip self-test", st_cache},
    {"cacheindex", "", "cache-index (.ndx) parse must stay in bounds",
     st_cacheindex},
    {"cache-golden", "<dir> [regen]", "frozen cache-format read self-test",
     st_cache_golden},
    {"cache-writefail", "<dir>", "cache write-failure handling self-test",
     st_cache_writefail},
    {"reconcile", "<dir>", "cache generation reconcile policy self-test",
     st_reconcile},
    {"reconcile-save", "<dir>",
     "an interrupted run's file names win over the promoted cache",
     st_reconcile_save},
    {"cache-zbuf", "<dir>", "deflate buffers reused across cache members",
     st_cache_zbuf},
    {"cache-legacy", "<dir>", "pre-3.31 legacy cache refusal self-test",
     st_cache_legacy},
    {"ref-portable", "<dir>",
     "the .ref resume state is host-independent, and refuses a legacy one",
     st_ref_portable},
    {"ref-blob-cap", "<dir>",
     "a .ref heap field longer than the file is refused before allocating",
     st_ref_blobcap},
    {"ref-written", "<dir>",
     "a mirror that started with no ref directory opens only its own refs",
     st_ref_written},
    {"refname-remove", "<dir>", "removing a ref reports whether one remains",
     st_refname_remove},
    {"cache-corrupt", "<dir>", "cache read-side corruption self-test",
     st_cache_corrupt},
    {"cache-readfail", "<dir>",
     "a failed source read abandons the entry, never truncates it",
     st_cache_readfail},
    {"cache-hdrbounds", "<dir>",
     "cache header block must stay bounded at max-length fields",
     st_cache_hdrbounds},
    {"cache-urlbounds", "<dir>",
     "cache store and lookup at max-length URLs must not abort or alias",
     st_cache_urlbounds},
    {"cache-nul", "<dir>", "a NUL in a cache entry's headers makes it corrupt",
     st_cache_nul},
    {"cache-walk", "<dir>", "the cache index walk keys and flags each entry",
     st_cache_walk},
    {"cache-walk-far", "<dir>",
     "a cache entry past 2GB and 4GB is read at its full offset, and only as "
     "itself",
     st_cache_walk_far},
    {"cache-fields", "",
     "cache header lines read back are kept to the line cap or dropped",
     st_cache_fields},
    {"cache-confines", "",
     "confining headers are cached whole or as a stricter stand-in",
     st_cache_confines},
    {"cache-sized", "<dir>",
     "sized cache readers clip Location and refuse a save name that overflows",
     st_cache_sized},
    {"cache-savebounds", "<dir>",
     "cached save name rebuilt under a deeper html path must fit or be refused",
     st_cache_savebounds},
    {"zip-repair-shift", "<dir>",
     "cache zip-repair header read must not overflow a signed shift",
     st_zip_repair_shift},
    {"zip-repair-size", "<dir>",
     "cache zip-repair must copy an untrusted entry size, never allocate it",
     st_zip_repair_size},
    {"zip-repair-openfail", "<dir>",
     "cache zip-repair must not write through an output it failed to open",
     st_zip_repair_openfail},
    {"zip-repair-4gb", "<dir>",
     "cache zip-repair must end before an offset its directory cannot hold",
     st_zip_repair_4gb},
    {"zip-abandon", "<dir>",
     "an abandoned member leaves the archive byte-identical", st_zip_abandon},
    {"zip-abandon-notrunc", "<dir>",
     "a rollback that could only rewind reports a failure",
     st_zip_abandon_notrunc},
    {"zip-write-errors", "<dir>",
     "a member write that fails once is reported by some zip call",
     st_zip_write_errors},
    {NULL, NULL, NULL, NULL},
};
