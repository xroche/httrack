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
/*       backing system (multiple socket download)              */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* specific definitions */
#include "htsnet.h"
#include "htsbundle.h"
#include "htscontrol.h"
#include "htscore.h"
#include "htsio.h"
#include "htswarc.h"
#include "htschanges.h"
#include "htsmanifest.h"
#include "htsthread.h"
#include "htsarrays.h"
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#ifndef _WIN32
#include <signal.h>
#endif
/* END specific definitions */

/* Which limits back_size_refused() applies: size rules, -m, or both. */
typedef enum {
  BACK_SIZE_RULES = 1,
  BACK_SIZE_MAX = 2,
  BACK_SIZE_ALL = BACK_SIZE_RULES | BACK_SIZE_MAX
} back_size_check;

static HTS_CHECK_RESULT hts_boolean back_size_refused(httrackp *opt,
                                                      const lien_back *b,
                                                      const htsblk *r,
                                                      LLint bytes,
                                                      back_size_check which);
static HTS_CHECK_RESULT hts_boolean back_headers_too_big(
    httrackp *opt, const lien_back *eback, hts_boolean only_totalsize);

#include "htsback.h"
#include "htsmirror.h"
#include "htsfetch.h"

#include "htsftp.h"
#include "htsrun.h"
#include "htscodec.h"
#include "htsproxy.h"
#include "htslines.h"
#include "htscachecodec.h"

#ifdef _WIN32
#ifndef __cplusplus
// DOS
#include <process.h>            /* _beginthread, _endthread */
#endif
#endif

/* A spooled slot in the ready table, followed in the same allocation by its
   record, or by the name of the file holding it. */
typedef struct back_spooled {
  size_t len; /* record bytes, 0 when a file name follows */
  hts_boolean cancelled; /* Did the user cancel the slot? */
  hts_fetch_end end;     /* How did the slot's transfer end? */
} back_spooled;

#define BACK_SPOOLED_HEAD sizeof(back_spooled)
#define BACK_SPOOLED_DATA(e) ((char *) ((e) + 1))
#define BACK_SPOOLED_CDATA(e) ((const char *) ((e) + 1))

/* Where a spool record goes: a file, or a growing buffer when fp is NULL. */
typedef struct back_sink {
  FILE *fp;
  TypedArray(char) buf;
} back_sink;

/* Where a spool record is read from: a file, or a buffer when fp is NULL.
   len bounds both, so a size field cannot claim more than is left, and the
   guard byte's extra byte cannot wrap. */
typedef struct back_source {
  FILE *fp;
  const char *buf;
  size_t len;
  size_t pos;
} back_source;

static back_spooled *back_spool_record(const lien_back *back);
static size_t back_spool_room(httrackp *opt, const struct_back *sback,
                              const lien_back *self);
static hts_boolean back_record_read(back_source *s, lien_back **dst);

/* Slot operations */
static hts_boolean back_tmpname(hts_buf dest, const char *save,
                                const char *ext);

unsigned long back_self_pid(void) {
#ifdef _WIN32
  return (unsigned long) GetCurrentProcessId();
#else
  return (unsigned long) getpid();
#endif
}

/* An unsure answer is "alive". A run on another host or in another pid
   namespace sharing the mirror can lose a spooled page; that is accepted. */
static hts_boolean back_pid_is_alive(unsigned long pid) {
#ifdef _WIN32
  HANDLE h;
  hts_boolean alive;

  h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD) pid);
  if (h == NULL)
    return GetLastError() != ERROR_INVALID_PARAMETER ? HTS_TRUE : HTS_FALSE;
  alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT ? HTS_TRUE : HTS_FALSE;
  CloseHandle(h);
  return alive;
#else
  /* a negative pid_t would signal a process group */
  if (pid > (unsigned long) INT_MAX)
    return HTS_TRUE;
  return kill((pid_t) pid, 0) == 0 || errno == EPERM ? HTS_TRUE : HTS_FALSE;
#endif
}

hts_boolean back_spoolname(httrackp *opt, hts_buf dest) {
  /* At the mirror root, so a reply never saved leaves no empty directory.
     path_html_utf8 brings its own separator, and is "" with no -O. */
  if (!hts_buf_printf(dest, "%s" HTS_TMPDIR "/tmpfile%lu-%u.tmp",
                      StringBuff(opt->path_html_utf8), back_self_pid(),
                      opt->state.tmpnameid++)) {
    dest.p[0] = '\0';
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Returns the pid in a back_spoolname() name, or 0 if the name is not one. */
static unsigned long back_spool_owner(const char *name) {
  static const char prefix[] = "tmpfile";
  const char *p = name;
  unsigned long pid = 0;

  if (strncmp(p, prefix, sizeof(prefix) - 1) != 0)
    return 0;
  p += sizeof(prefix) - 1;
  for (; hts_isdigit((unsigned char) *p); p++) {
    if (pid > (ULONG_MAX - 9) / 10)
      return 0;
    pid = pid * 10 + (unsigned long) (*p - '0');
  }
  if (*p++ != '-' || !hts_isdigit((unsigned char) *p))
    return 0;
  while (hts_isdigit((unsigned char) *p))
    p++;
  return strcmp(p, ".tmp") == 0 ? pid : 0;
}

void back_spool_sweep(httrackp *opt) {
  char BIGSTK dir[HTS_URLMAXSIZE * 2];
  char BIGSTK path[HTS_URLMAXSIZE * 2 + 64];
  DIR *d;
  struct dirent *entry;
  const unsigned long self = back_self_pid();

  if (!slprintfbuff(dir, sizeof(dir), "%s" HTS_TMPDIR,
                    StringBuff(opt->path_html_utf8)) ||
      (d = opendir(dir)) == NULL)
    return;
  while ((entry = readdir(d)) != NULL) {
    const unsigned long pid = back_spool_owner(entry->d_name);

    /* nothing is spooled yet, so a file of our own pid is a previous run's */
    if (pid != 0 && (pid == self || !back_pid_is_alive(pid)) &&
        slprintfbuff(path, sizeof(path), "%s/%s", dir, entry->d_name) &&
        UNLINK(path) == 0)
      hts_log_print(opt, LOG_DEBUG, "removed stale spool file %s", path);
  }
  closedir(d);
  (void) RMDIR(dir); /* refused while the directory is not empty */
}

const char *back_spooled_file(const void *spooled) {
  const back_spooled *const entry = (const back_spooled *) spooled;

  return entry != NULL && entry->len == 0 ? BACK_SPOOLED_CDATA(entry) : NULL;
}

/* Writes rec, or serializes back when rec is NULL. */
static hts_boolean back_spool_put(httrackp *opt, const char *filename,
                                  const lien_back *back,
                                  const back_spooled *rec) {
  /* the record holds the URL and referer with their logins */
  FILE *fp = hts_fopen_private(filename, "wb");
  hts_boolean written;

  if (fp == NULL && structcheck_utf8(filename) == 0)
    fp = hts_fopen_private(filename, "wb");
  if (fp == NULL) {
    hts_log_print(
        opt, LOG_WARNING | LOG_ERRNO,
        "engine: warning: serialize error for %s%s to %s: open "
        "error (%s, %s)",
        adr_nologin(opt, back->url_adr), back->url_fil, filename,
        dir_exists(filename) ? "directory exists" : "directory does NOT exist!",
        fexist_utf8(filename) ? "file already exists!" : "file does not exist");
    back_tmpdir_drop(filename); /* structcheck_utf8() may have made it */
    return HTS_FALSE;
  }
  if (rec != NULL)
    written = hts_fwrite_exact(BACK_SPOOLED_CDATA(rec), rec->len, fp);
  else
    written = back_serialize(fp, back);
  if (fclose(fp) != 0)
    written = HTS_FALSE;
  if (!written) {
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "engine: warning: serialize error for %s%s to %s: write "
                  "error",
                  adr_nologin(opt, back->url_adr), back->url_fil, filename);
    (void) UNLINK(filename);
    back_tmpdir_drop(filename);
  }
  return written;
}

hts_boolean back_spool_write(httrackp *opt, const char *filename,
                             const lien_back *back) {
  return back_spool_put(opt, filename, back, NULL);
}

static hts_boolean slot_can_be_cleaned(const lien_back *back);
static hts_boolean slot_can_be_finalized(httrackp *opt, const lien_back *back);

static hts_mirror_limit back_mirror_limit(httrackp *opt);
static hts_boolean back_mirror_capped(const httrackp *opt);
static hts_boolean back_user_stopped(const httrackp *opt);
static const char *back_stop_msg(const httrackp *opt);
static hts_run_reason back_stop_reason(const httrackp *opt);
static void back_stop_slot(httrackp *opt, struct_back *sback, int p);
static hts_boolean back_ftp_handed_back(const lien_back *back);
static void back_ftp_reap(httrackp *opt, cache_back *cache, struct_back *sback,
                          int i);
static void back_note_cancel_refusal(httrackp *opt, struct_back *sback,
                                     const char *adr, const char *fil);

static void back_move(lien_back *src, lien_back *dst);
static void back_connxfr(htsblk *src, htsblk *dst);

/* Slots for maxsoc connections, clamped to what back_new() can size, because
   -cN is unclamped under --bypass-limits. */
int back_max_slots(int maxsoc) {
  if (maxsoc <= 0)
    return 1024;
  if (maxsoc >= (INT_MAX - 1024) / 32)
    return INT_MAX - 1;
  return maxsoc * 32 + 1024;
}

/* Slot scans skip slots whose busy bit is clear. */
/* At least one word, so an empty table still allocates. */
static size_t back_busy_words(int count) { return (size_t) count / 64 + 1; }

static void back_busy_mark(struct_back *sback, int i) {
  sback->busy[i / 64] |= (uint64_t) 1 << (i % 64);
}

/* Next slot in [from, to) whose busy bit is set, or -1. */
static int back_busy_next(const struct_back *sback, int from, int to) {
  while (from < to) {
    uint64_t w = sback->busy[from / 64] >> (from % 64);

    if (w == 0) {
      from = (from / 64 + 1) * 64;
      continue;
    }
    while ((w & 1) == 0) {
      w >>= 1;
      from++;
    }
    return from < to ? from : -1;
  }
  return -1;
}

/* First busy slot in rotated order start..count-1, 0..start-1, or -1. */
static int back_busy_first(const struct_back *sback, int start) {
  const int i = back_busy_next(sback, start, sback->count);

  return i >= 0 ? i : back_busy_next(sback, 0, start);
}

/* Busy slot after i in the rotated order of back_busy_first(), or -1. */
static int back_busy_after(const struct_back *sback, int start, int i) {
  if (i >= start) {
    const int j = back_busy_next(sback, i + 1, sback->count);

    return j >= 0 ? j : back_busy_next(sback, 0, start);
  }
  return back_busy_next(sback, i + 1, start);
}

#define BACK_FOR_EACH_BUSY(sback, i)                                           \
  for ((i) = back_busy_next((sback), 0, (sback)->count); (i) >= 0;             \
       (i) = back_busy_next((sback), (i) + 1, (sback)->count))

/* Busy slots in rotated order from start, as back_busy_first() gives them. */
#define BACK_FOR_EACH_BUSY_FROM(sback, start, i)                               \
  for ((i) = back_busy_first((sback), (start)); (i) >= 0;                      \
       (i) = back_busy_after((sback), (start), (i)))

static void back_busy_prune(struct_back *sback) {
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&sback->lnk[i]) == STATUS_FREE)
      sback->busy[i / 64] &= ~((uint64_t) 1 << (i % 64));
  }
}

hts_boolean back_busy_consistent(const struct_back *sback, hts_boolean exact) {
  int i;

  for (i = 0; i < sback->count; i++) {
    const hts_boolean bit = (sback->busy[i / 64] >> (i % 64)) & 1;
    const hts_boolean used = back_status(&sback->lnk[i]) != STATUS_FREE;

    if (used && !bit)
      return HTS_FALSE;
    if (exact && bit && !used)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* NULL when the slot table cannot be allocated, which httpmirror() already
   answers by aborting the mirror with a message. Failing here rather than
   aborting the process: back_max grows with -cN, so the size is the user's. */
struct_back *back_new(httrackp *opt, int back_max) {
  int i;
  struct_back *sback;

  /* Both tables below are sized back_max + 1, so a count this side of INT_MAX
     is the most that sum can express. Refuse the rest rather than overflow it.
   */
  if (back_max < 0 || back_max == INT_MAX)
    return NULL;
  sback = calloct(1, sizeof(struct_back));
  if (sback == NULL)
    return NULL;
  sback->count = back_max;
  sback->lnk = (lien_back *) calloct((back_max + 1), sizeof(lien_back));
  sback->connect_fallback = (hts_connect_fallback *) calloct(
      (back_max + 1), sizeof(hts_connect_fallback));
  sback->fetch =
      (hts_fetch_meta *) calloct((back_max + 1), sizeof(hts_fetch_meta));
  sback->strings =
      (hts_slot_strings *) calloct((back_max + 1), sizeof(hts_slot_strings));
  sback->ready = coucal_new(0);
  sback->busy =
      (uint64_t *) calloct(back_busy_words(back_max), sizeof(uint64_t));
  sback->ids = (unsigned int *) calloct((back_max + 1), sizeof(unsigned int));
  sback->cancelled =
      (hts_boolean *) calloct((back_max + 1), sizeof(hts_boolean));
  sback->uncached =
      (hts_boolean *) calloct((back_max + 1), sizeof(hts_boolean));
  sback->end = (hts_fetch_end *) calloct((back_max + 1), sizeof(hts_fetch_end));
  if (sback->lnk == NULL || sback->connect_fallback == NULL ||
      sback->fetch == NULL || sback->strings == NULL || sback->ready == NULL ||
      sback->busy == NULL || sback->ids == NULL || sback->cancelled == NULL ||
      sback->uncached == NULL || sback->end == NULL) {
    back_free(&sback);
    return NULL;
  }
  hts_set_hash_handler(sback->ready, opt);
  coucal_set_name(sback->ready, "back_new");
  sback->ready_size_bytes = 0;
  sback->ready_mem_max = -1;
  {
    /* Debug/test hook: HTTRACK_DEBUG_SPOOL_MEM=N replaces opt->maxcache as the
       spool's memory budget, and 0 forces the disk spool. */
    const char *const max = getenv("HTTRACK_DEBUG_SPOOL_MEM");

    if (max != NULL && hts_isdigit((unsigned char) max[0]))
      sback->ready_mem_max = (LLint) strtoul(max, NULL, 10);
  }
  /* Test hook: keep reading inside one back_wait() call, like a busy mirror. */
  sback->debug_greedy_recv =
      getenv("HTTRACK_DEBUG_GREEDY_RECV") != NULL ? HTS_TRUE : HTS_FALSE;
  coucal_value_is_malloc(sback->ready, 1);
  // init
  for(i = 0; i < sback->count; i++) {
    sback->lnk[i].r.location = sback->lnk[i].location_buffer;
    sback->lnk[i].status = STATUS_FREE;
    sback->lnk[i].r.soc = INVALID_SOCKET;
    sback->connect_fallback[i].addr_count = -1; // not yet probed
    back_busy_mark(sback, i);
  }
  return sback;
}

/* Copy SRC into the slot's DST, keeping a never-written SRC as NULL. */
static const char *slot_string(String *dst, const String *src) {
  if (StringBuff(*src) == NULL)
    return NULL;
  StringCopyS(*dst, *src);
  return StringBuff(*dst);
}

void hts_slot_strings_take(httrackp *opt, hts_slot_strings *dst,
                           htsrequest *req) {
  hts_mutexlock(&opt->state.lock);
  req->user_agent = slot_string(&dst->user_agent, &opt->user_agent);
  req->lang_iso = slot_string(&dst->lang_iso, &opt->lang_iso);
  req->accept = slot_string(&dst->accept, &opt->accept);
  req->user_agent_send = opt->user_agent_send;
  hts_mutexrelease(&opt->state.lock);
}

/* Give slot p's request the UA, headers, referer and From of opt, or those of
   the login bundle holding its host. */
static void back_slot_identity(httrackp *opt, struct_back *sback, int p) {
  htsrequest *const req = &sback->lnk[p].r.req;

  hts_slot_strings_take(opt, &sback->strings[p], req);
  req->referer = StringBuff(opt->referer);
  req->from = StringBuff(opt->from);
  req->headers = StringBuff(opt->headers);
  hts_bundle_identity(opt, sback->lnk[p].url_adr, &sback->strings[p], req);
}

void hts_slot_strings_free(hts_slot_strings *s) {
  StringFree(s->user_agent);
  StringFree(s->accept);
  StringFree(s->lang_iso);
  StringFree(s->headers);
}

void back_free(struct_back ** sback) {
  if (sback != NULL && *sback != NULL) {
    if ((*sback)->lnk != NULL) {
      freet((*sback)->lnk);
      (*sback)->lnk = NULL;
    }
    freet((*sback)->connect_fallback);
    freet((*sback)->fetch);
    if ((*sback)->strings != NULL) {
      int i;

      for (i = 0; i <= (*sback)->count; i++)
        hts_slot_strings_free(&(*sback)->strings[i]);
      freet((*sback)->strings);
    }
    freet((*sback)->busy);
    freet((*sback)->ids);
    freet((*sback)->cancelled);
    freet((*sback)->uncached);
    freet((*sback)->end);
    if ((*sback)->ready != NULL) {
      coucal_delete(&(*sback)->ready);
      (*sback)->ready_size_bytes = 0;
      (*sback)->ready_mem_bytes = 0;
      (*sback)->ready_files = 0;
    }
    freet(*sback);
    *sback = NULL;
  }
}

/* Seconds before a connect falls back to the next address (dead IPv6). The
   last candidate gets the full timeout. */
#define HTS_CONNECT_FALLBACK_TIMEOUT 10

/* Milliseconds between two looks at a pending resolve. */
#define HTS_DNS_POLL_MS 10

int back_connect_fallback_due(int addr_index, int addr_count, hts_mono since,
                              hts_mono now, int timeout) {
  int deadline;

  if (addr_index + 1 >= addr_count) // last (or only) candidate: no fallback
    return 0;
  if (timeout <= 0) // no timeout management: never force it
    return 0;
  deadline = (timeout < HTS_CONNECT_FALLBACK_TIMEOUT)
                 ? timeout
                 : HTS_CONNECT_FALLBACK_TIMEOUT;
  return hts_timeout_elapsed(since, now, deadline);
}

/* Restart slot i's timeout window. timeout_refresh keeps the wall clock for
   library readers; the timeout itself runs on the monotonic copy. */
static void back_timeout_refresh(struct_back *sback, int i) {
  sback->lnk[i].timeout_refresh = time_local();
  sback->connect_fallback[i].timeout_since = hts_mono_now();
}

/* Log the outcome of a stored link. */
static void back_log_link(httrackp *opt, const lien_back *b, const char *what) {
  hts_log_print(opt, LOG_INFO, "engine: transfer-status: link %s: %s%s -> %s",
                what, adr_nologin(opt, b->url_adr), b->url_fil, b->url_sav);
}

/* Retry a stuck/failed connecting slot against its next resolved address.
   Returns 0 if the caller must fail the slot. Returns 1 if a new connect
   started, or if keep_pending is set under -%b and no later address opens,
   so the current connect keeps its timeout. */
static int back_connect_next(httrackp *opt, struct_back *sback, int i,
                             hts_boolean keep_pending) {
  hts_connect_fallback *const cf = &sback->connect_fallback[i];
  lien_back *const back = sback->lnk;
  const int next = cf->addr_index + 1;
  // keep the pending connect only under -%b
  const hts_boolean keep =
      keep_pending && strnotempty(back[i].r.req.proxy.bindhost);
  SOCaddr address;
  const int address_size = back[i].r.address_size;
  const int statuscode = back[i].r.statuscode;
  char msg[sizeof(back[i].r.msg)];
  int skipped = 0;
  T_SOC soc;

  if (next >= cf->addr_count)
    return 0;

  // close first, so a slot at the descriptor limit can still fall back
  if (!keep && back[i].r.soc != INVALID_SOCKET) {
    deletehttp(&back[i].r);
  }
  // save these, since a kept connect can still succeed
  SOCaddr_copy_SOCaddr(address, back[i].r.address);
  strcpybuff(msg, back[i].r.msg);
  soc = newhttp_addrs(opt, back[i].url_adr, &back[i].r, -1,
                      (cf->addr_first + next) % cf->addr_count,
                      cf->addr_count - next, NULL, &skipped);
  if (soc == INVALID_SOCKET) {
    // ends the fallback wait, so the slot's own timeout can fire
    cf->addr_index = cf->addr_count - 1;
    if (!keep)
      return 0;
    // failing to open another address says nothing about the pending connect
    SOCaddr_copy_SOCaddr(back[i].r.address, address);
    back[i].r.address_size = address_size;
    back[i].r.statuscode = statuscode;
    strcpybuff(back[i].r.msg, msg);
    return 1;
  }

  if (back[i].r.soc != INVALID_SOCKET) {
    deletehttp(&back[i].r);
  }
  back[i].r.soc = soc;
  // a fresh socket, even if the dead one was a reused keep-alive
  back[i].r.keep_alive = HTS_FALSE;
  cf->reused = HTS_FALSE;
  cf->addr_index = next + skipped;
  if (back[i].timeout > 0)
    back_timeout_refresh(sback, i);
  back[i].status = STATUS_CONNECTING;
  hts_log_print(
      opt, LOG_DEBUG, "connect failed, trying next address (%d/%d) for %s",
      cf->addr_index + 1, cf->addr_count, adr_nologin(opt, back[i].url_adr));
  return 1;
}

void back_delete_all(httrackp * opt, cache_back * cache, struct_back * sback) {
  if (sback != NULL) {
    int i;

    if (sback->cancel_refused > 1)
      hts_log_print(opt, LOG_WARNING,
                    "%d more file requests not added due to mirror cancel",
                    sback->cancel_refused - 1);
    sback->cancel_refused = 0;
    /* An FTP worker writes through its slot until it returns, so nothing here
       may wipe or free one under it. */
    ftp_stop_workers();
    /* A slot still writing leaves its partial on disk, so hts-cache/ref must
       outlive the run (#1595). */
    BACK_FOR_EACH_BUSY(sback, i) {
      const lien_back *const back = &sback->lnk[i];

      if (back_is_live(back_status(back)) && back->r.is_write &&
          !IS_DELAYED_EXT(back->url_sav))
        opt->abort_left_partial = HTS_TRUE;
    }
    // delete live slots
    for(i = 0; i < sback->count; i++) {
      back_delete(opt, cache, sback, i);
    }
    // delete stored slots
    if (sback->ready != NULL) {
      struct_coucal_enum e = coucal_enum_new(sback->ready);
      coucal_item *item;

      while ((item = coucal_enum_next(&e))) {
        const char *const filename = back_spooled_file(item->value.ptr);

        if (filename != NULL) {
          (void) UNLINK(filename);
          back_tmpdir_drop(filename);
        }
      }
      /* delete hashtable & content */
      coucal_delete(&sback->ready);
      sback->ready_size_bytes = 0;
      sback->ready_mem_bytes = 0;
      sback->ready_files = 0;
    }
  }
}

// ---
// routines de backing

static int back_index_ready(httrackp * opt, struct_back * sback, const char *adr,
                            const char *fil, const char *sav, int getIndex);
static int back_index_fetch(httrackp * opt, struct_back * sback, const char *adr,
                            const char *fil, const char *sav, int getIndex);

// retourne l'index d'un lien dans un tableau de backing
int back_index(httrackp * opt, struct_back * sback, const char *adr, const char *fil,
               const char *sav) {
  return back_index_fetch(opt, sback, adr, fil, sav, 1);
}

int back_index_peek(httrackp *opt, struct_back *sback, const char *adr,
                    const char *fil, const char *sav) {
  return back_index_fetch(opt, sback, adr, fil, sav, 0);
}

static int back_index_fetch(httrackp * opt, struct_back * sback, const char *adr,
                            const char *fil, const char *sav, int getIndex) {
  lien_back *const back = sback->lnk;
  int index = -1;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (hts_load_acquire_int(&back[i].status) >= 0 /* not free or alive */
        && adr[0] != '\0' && hts_streq_ci(back[i].url_adr, adr) &&
        strcmp(back[i].url_fil, fil) == 0) {
      if (index == -1)          /* first time we meet, store it */
        index = i;
      else if (sav != NULL && strcmp(back[i].url_sav, sav) == 0) {      /* oops, check sav too */
        index = i;
        return index;
      }
    }
  }
  // not found in fast repository - search in the storage hashtable
  if (index == -1 && sav != NULL) {
    index = back_index_ready(opt, sback, adr, fil, sav, getIndex);
  }
  return index;
}

/* Read back a spooled slot, or return NULL after logging why it could not
   be. adr, fil and sav only name it in the log. The caller frees the result
   with back_clear_entry() and freet(). */
static lien_back *back_spooled_load(httrackp *opt, const back_spooled *spooled,
                                    const char *adr, const char *fil,
                                    const char *sav) {
  const char *const fileback = back_spooled_file(spooled);
  lien_back *itemback = NULL;
  FILE *fp;
  char catbuff[CATBUFF_SIZE];

  if (fileback == NULL) {
    back_source src;

    memset(&src, 0, sizeof(src));
    src.buf = BACK_SPOOLED_CDATA(spooled);
    src.len = spooled->len;
    if (!back_record_read(&src, &itemback))
      hts_log_print(opt, LOG_WARNING,
                    "engine: warning: unserialize error for %s%s (%s)",
                    adr_nologin(opt, adr), fil, sav);
  } else if ((fp = FOPEN(fconv(catbuff, sizeof(catbuff), fileback), "rb")) !=
             NULL) {
    if (!back_unserialize(fp, &itemback)) {
      if (itemback != NULL) {
        back_clear_entry(itemback);
        freet(itemback);
        itemback = NULL;
      }
      hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                    "engine: warning: unserialize error for %s%s (%s)",
                    adr_nologin(opt, adr), fil, sav);
    }
    fclose(fp);
  } else {
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                  "engine: warning: unserialize error for %s%s (%s), file "
                  "disappeared",
                  adr_nologin(opt, adr), fil, sav);
  }
  return itemback;
}

/* resurrect stored entry */
static int back_index_ready(httrackp * opt, struct_back * sback, const char *adr,
                            const char *fil, const char *sav, int getIndex) {
  lien_back *const back = sback->lnk;
  void *ptr = NULL;

  if (coucal_read_pvoid(sback->ready, sav, &ptr)) {
    if (!getIndex) {            /* don't "pagefault" the entry */
      if (ptr != NULL) {
        return sback->count;    /* (invalid but) positive result */
      } else {
        return -1;              /* not found */
      }
    } else if (ptr != NULL) {
      lien_back *itemback = NULL;
      const back_spooled *const spooled = (const back_spooled *) ptr;
      const char *const fileback = back_spooled_file(spooled);
      /* take the slot first: without one, the spool file must survive */
      const int q = back_search(opt, sback);

      if (q == -1) {
        hts_log_print(opt, LOG_DEBUG,
                      "engine: no free slot yet to wake up %s%s (%s)",
                      adr_nologin(opt, adr), fil, sav);
        return -1;
      }
      itemback = back_spooled_load(opt, spooled, adr, fil, sav);
      if (fileback == NULL)
        sback->ready_mem_bytes -= BACK_SPOOLED_HEAD + spooled->len;
      if (fileback != NULL) {
        (void) UNLINK(fileback);
        /* the spool shares one directory, so only its last file can empty it */
        if (--sback->ready_files == 0)
          back_tmpdir_drop(fileback);
      }
      if (itemback != NULL) {
        // move from hashtable to fast repository
        deletehttp(&back[q].r); // security check
        back_move(itemback, &back[q]);
        sback->cancelled[q] = spooled->cancelled;
        sback->end[q] = spooled->end;
        back_clear_entry(itemback); /* delete entry content */
        freet(itemback);            /* delete item */
        itemback = NULL;
        coucal_remove(sback->ready, sav);          // delete item
        sback->ready_size_bytes -= back[q].r.size; /* substract for stats */
        back_set_locked(sback, q);                 /* locked */
        return q;
      }
      coucal_remove(sback->ready, sav); /* it could not be read back */
      opt->links_unqueued = HTS_TRUE;   /* so its page goes unparsed */
    }
  }
  return -1;
}

/* Is sav the name of a HEAD or GET type-test slot? url_savename() holds such
   a slot's index until it deletes the slot itself. */
static hts_boolean back_is_type_test_sav(const char *sav) {
  return strcmp(sav, BACK_ADD_TEST) == 0 || strcmp(sav, BACK_ADD_TEST2) == 0;
}

hts_boolean slot_can_be_cached_on_disk(const lien_back *back) {
  /* status first, because an FTP worker still writes tmpfile in its slot */
  if (hts_load_acquire_int(&back->status) != STATUS_READY)
    return HTS_FALSE;
  /* A pending backup or spool means the slot is not finalized, and the swap
     would unlink it through back_clear_entry() (#771). */
  if (back->tmpfile != NULL && back->tmpfile[0] != '\0')
    return HTS_FALSE;
  /* locked == 0: neither locked nor pinned */
  return (back->locked == 0 && back->url_sav[0] != '\0' &&
          !back_is_type_test_sav(back->url_sav));
  /* Note: not checking !IS_DELAYED_EXT(back->url_sav) or it will quickly cause the slots to be filled! */
}

int back_cleanup_background(httrackp *opt, cache_back *cache,
                            struct_back *sback) {
  lien_back *const back = sback->lnk;
  int nclean = 0;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    // ready, not locked and suitable
    if (slot_can_be_cached_on_disk(&back[i])) {
      /* Security check */
      int checkIndex =
        back_index_ready(opt, sback, back[i].url_adr, back[i].url_fil,
                         back[i].url_sav, 1);
      if (checkIndex != -1) {
        hts_log_print(opt, LOG_WARNING,
                      "engine: unexpected duplicate file entry: %s%s -> %s (%d "
                      "'%s') / %s%s -> %s (%d '%s')",
                      adr_nologin(opt, back[checkIndex].url_adr),
                      back[checkIndex].url_fil, back[checkIndex].url_sav,
                      back[checkIndex].r.statuscode, back[checkIndex].r.msg,
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil,
                      back[i].url_sav, back[i].r.statuscode, back[i].r.msg);
        back_delete(NULL, NULL, sback, checkIndex);
#ifdef _DEBUG
        /* This should NOT happend! */
        {
          int duplicateEntryInBacklog = 1;

          assertf(!duplicateEntryInBacklog);
        }
#endif
      } else if (back_index_ready(opt, sback, back[i].url_adr, back[i].url_fil,
                                  back[i].url_sav, 0) != -1) {
        continue; /* no slot to wake the duplicate: spooling would orphan it */
      }
      {
        const size_t room = back_spool_room(opt, sback, &back[i]);
        const size_t body = back[i].r.adr != NULL ? (size_t) back[i].r.size : 0;
        /* a body alone past the room cannot fit, so it streams to disk */
        back_spooled *rec = body < room ? back_spool_record(&back[i]) : NULL;

        if (rec != NULL) {
          rec->cancelled = sback->cancelled[i];
          rec->end = sback->end[i];
        }
        if (rec != NULL && room >= BACK_SPOOLED_HEAD &&
            rec->len <= room - BACK_SPOOLED_HEAD) {
          coucal_add_pvoid(sback->ready, back[i].url_sav, rec);
          sback->ready_mem_bytes += BACK_SPOOLED_HEAD + rec->len;
          sback->ready_size_bytes += back[i].r.size;
          nclean++;
          back_clear_entry(&back[i]);
          continue; /* rec now belongs to the table */
        }
        {
          /* filecreate() aborts on a longer name */
          char BIGSTK tmpname[HTS_URLMAXSIZE * 2];
          const hts_boolean named = back_spoolname(opt, HTS_BUF(tmpname));
          const size_t namelen = named ? strlen(tmpname) + 1 : 0;
          back_spooled *ondisk =
              named ? malloct(BACK_SPOOLED_HEAD + namelen) : NULL;

          if (ondisk != NULL) {
            ondisk->len = 0;
            ondisk->cancelled = sback->cancelled[i];
            ondisk->end = sback->end[i];
            memcpy(BACK_SPOOLED_DATA(ondisk), tmpname, namelen);
            /* Security check */
            if (fexist_utf8(BACK_SPOOLED_DATA(ondisk))) {
              hts_log_print(opt, LOG_WARNING,
                            "engine: warning: temporary file %s already exists",
                            BACK_SPOOLED_DATA(ondisk));
            }
            if (back_spool_put(opt, BACK_SPOOLED_DATA(ondisk), &back[i], rec)) {
              hts_log_print(opt, LOG_DEBUG, "engine: spooled %s to %s",
                            back[i].url_sav, BACK_SPOOLED_DATA(ondisk));
              coucal_add_pvoid(sback->ready, back[i].url_sav, ondisk);
              ondisk = NULL;
              sback->ready_files++;
              sback->ready_size_bytes += back[i].r.size;
              nclean++;
              back_clear_entry(&back[i]);
            }
            if (ondisk != NULL)
              freet(ondisk);
          } else {
            hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                          "engine: warning: serialize error for %s%s: %s",
                          adr_nologin(opt, back[i].url_adr), back[i].url_fil,
                          named ? "memory full"
                                : "temporary filename too long");
          }
        }
        if (rec != NULL)
          freet(rec);
      }
    }
  }
  return nclean;
}

// nombre d'entrées libres dans le backing
int back_available(const struct_back * sback) {
  const lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  int i;
  int nb = back_max;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&back[i]) != STATUS_FREE)
      nb--;
  }
  return nb;
}

/* Bytes one slot holds in memory, as back_incache() counts them. */
static LLint back_slot_incache(const lien_back *back) {
  if (back->r.adr == NULL)
    return 0;
  const LLint size = hts_load_relaxed_llint(&back->r.size);
  const LLint total = hts_load_relaxed_llint(&back->r.totalsize);

  return hts_max_i64(size, total);
}

/* Estimated bytes of the pages and files held in memory. */
LLint back_incache(const struct_back * sback) {
  const lien_back *const back = sback->lnk;
  int i;
  LLint sum = 0;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&back[i]) != STATUS_FREE)
      sum += back_slot_incache(&back[i]);
  }
  return sum;
}

/* Bytes left in the spool's memory budget for one more record. */
static size_t back_spool_room(httrackp *opt, const struct_back *sback,
                              const lien_back *self) {
  const LLint budget =
      sback->ready_mem_max >= 0 ? sback->ready_mem_max : (LLint) opt->maxcache;
  LLint used = back_incache(sback) - back_slot_incache(self);
  uint64_t left;

  if (used < 0)
    used = 0;
  if (budget <= used)
    return 0;
  left = (uint64_t) (budget - used);
  if (left <= (uint64_t) sback->ready_mem_bytes)
    return 0;
  left -= (uint64_t) sback->ready_mem_bytes;
  return left > (uint64_t) SIZE_MAX ? SIZE_MAX : (size_t) left;
}

/* Counts finished results not yet taken, in slots or spooled. */
int back_done_incache(const struct_back * sback) {
  const lien_back *const back = sback->lnk;
  int i;
  int n = 0;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&back[i]) == STATUS_READY)
      n++;
  }
  // stored (ready) slots
  if (sback->ready != NULL) {
    n += (int) coucal_nitems(sback->ready);
  }
  return n;
}

// le lien a-t-il été mis en backing?
HTS_INLINE int back_exist(struct_back * sback, httrackp * opt, const char *adr,
                          const char *fil, const char *sav) {
  return (back_index_fetch(opt, sback, adr, fil, sav, /*don't fetch */ 0) >= 0);
}

// nombre de sockets en tâche de fond
int back_nsoc(const struct_back * sback) {
  const lien_back *const back = sback->lnk;
  int n = 0;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_in_flight(&back[i])) // only receive
      n++;
  }

  return n;
}

static int back_nsoc_overall(const struct_back *sback) {
  const lien_back *const back = sback->lnk;
  int n = 0;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_in_flight(&back[i]) || back_status(&back[i]) == STATUS_ALIVE)
      n++;
  }

  return n;
}

/* Build save's temporary in HTS_TMPDIR beside save, outside the site's name
   space, so a site's own <path>.bak is never taken as the backup (#774).
   HTS_FALSE (dest emptied) if too long. Note: utf-8. */
static hts_boolean back_tmpname(hts_buf dest, const char *save,
                                const char *ext) {
  const char *const slash = strrchr(save, '/');
  const int dirlen = slash != NULL ? (int) (slash - save) + 1 : 0;

  if (!hts_buf_printf(dest, "%.*s" HTS_TMPDIR "/%s.%s", dirlen, save,
                      slash != NULL ? slash + 1 : save, ext)) {
    dest.p[0] = '\0';
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Note: utf-8 */
void back_tmpdir_drop(const char *tmp) {
  char BIGSTK dir[HTS_URLMAXSIZE * 2];
  const char *slash;

  if (tmp == NULL || (slash = strrchr(tmp, '/')) == NULL)
    return;
  if (!strclipbuff(dir, sizeof(dir), tmp))
    return;
  dir[slash - tmp] = '\0';
  slash = strrchr(dir, '/');
  if (strcmp(slash != NULL ? slash + 1 : dir, HTS_TMPDIR) == 0)
    (void) RMDIR(dir);
}

/* generate temporary file on lien_back */
/* Note: utf-8 */
static int create_back_tmpfile(httrackp *opt, lien_back *const back,
                               const char *ext) {
  // do not use tempnam() but a regular filename
  back->tmpfile_buffer[0] = '\0';
  if (back->url_sav[0] != '\0') {
    if (!back_tmpname(HTS_BUF(back->tmpfile_buffer), back->url_sav, ext)) {
      hts_log_print(opt, LOG_WARNING, "temporary filename too long for %s",
                    back->url_sav);
      return -1;
    }
    back->tmpfile = back->tmpfile_buffer;
    if (structcheck_utf8(back->tmpfile) != 0) {
      hts_log_print(opt, LOG_WARNING, "can not create directory to %s",
                    back->tmpfile);
      back->tmpfile_buffer[0] = '\0';
      back->tmpfile = NULL;
      return -1;
    }
  } else {
    /* same directory as the named case, so back_tmpdir_drop() only removes one
       the engine made (#842) */
    /* truncation here would collide distinct tmpnameid's onto one name */
    if (!sprintfbuff(back->tmpfile_buffer, "%s" HTS_TMPDIR "/tmp%d.%s",
                     StringBuff(opt->path_html_utf8), opt->state.tmpnameid++,
                     ext)) {
      hts_log_print(opt, LOG_WARNING, "temporary filename too long in %s",
                    StringBuff(opt->path_html_utf8));
      back->tmpfile_buffer[0] = '\0';
      return -1;
    }
    back->tmpfile = back->tmpfile_buffer;
    if (structcheck_utf8(back->tmpfile) != 0) {
      hts_log_print(opt, LOG_WARNING, "can not create directory to %s",
                    back->tmpfile);
      back->tmpfile_buffer[0] = '\0';
      back->tmpfile = NULL;
      return -1;
    }
  }
  /* OK */
  hts_log_print(opt, LOG_TRACE, "produced temporary name %s", back->tmpfile);
  return 0;
}

/* Note: utf-8 */
void back_refetch_backup(httrackp *opt, lien_back *const back,
                         hts_boolean foreign) {
  back->tmpfile = NULL;
  /* a failure must not put another URL's bytes back under this name */
  if (foreign) {
    hts_log_print(opt, LOG_DEBUG, "no backup of %s, which is not this link's",
                  back->url_sav);
  } else if (fexist_utf8(back->url_sav)) {
    hts_boolean saved = HTS_FALSE;

    if (create_back_tmpfile(opt, back, "bak") == 0) {
      /* clobber a .bak a killed run left behind, or the guard stays off for
         good (#758) */
      if (fexist_utf8(back->tmpfile))
        hts_log_print(opt, LOG_WARNING, "replacing leftover backup %s",
                      back->tmpfile);
      saved = hts_rename_over(opt, back->url_sav, back->tmpfile);
      /* Another slot sharing the directory may have removed it since: recreate
         it and try once more. */
      if (!saved && structcheck_utf8(back->tmpfile) == 0)
        saved = hts_rename_over(opt, back->url_sav, back->tmpfile);
    }
    if (!saved) {
      hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                    "could not back up %s; an aborted re-fetch will lose it",
                    back->url_sav);
      back->tmpfile = NULL;
    }
  }
}

static const char *const login_page_names[] = {HTS_SPAN_WORDS(
    "login", "log-in", "logon", "signin", "sign-in", "sign_in", "wp-login")};

hts_boolean back_is_bot_challenge(const htsblk *r) {
  return statuscode_is_http(r->statuscode) && HTTP_IS_ERROR(r->statuscode) &&
         http_headers_have_field(r->headers, "cf-mitigated");
}

hts_boolean back_location_is_login(hts_span location) {
  const size_t scheme = hts_span_find_any(location, ":/?#");
  hts_span rest, path, seg;

  if (scheme < location.len && location.p[scheme] == ':')
    location = hts_span_skip(location, scheme + 1);
  if (hts_span_starts_with(location, hts_span_of("//"))) {
    location = hts_span_skip(location, 2);
    (void) hts_span_take_until(&location, "/?#");
  }
  rest = location;
  path = hts_span_take_until(&rest, "?#");
  while (hts_span_next_in(&path, '/', &seg)) {
    const hts_span name = hts_span_at(seg.p, hts_span_find(seg, '.'));

    if (hts_span_index_ci(name, login_page_names) >= 0)
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Copy af's host into host, and point path at its path without the query and
   the fragment. */
static hts_boolean back_host_path(const lien_adrfil *af,
                                  char host[COOKIE_MAX_DOMAIN],
                                  hts_span *path) {
  *path = hts_span_at(af->fil, strcspn(af->fil, "?#"));
  return cookie_host(af->adr, host, COOKIE_MAX_DOMAIN);
}

/* Resolve location against adr and fil into target, as the engine follows a
   redirect: without its fragment. */
static hts_boolean back_location_resolve(const char *adr, const char *fil,
                                         const char *location,
                                         lien_adrfil *target) {
  char BIGSTK link[HTS_URLMAXSIZE * 2];

  if (!hts_buf_try_cpy(HTS_BUF(link), location))
    return HTS_FALSE;
  url_drop_fragment(link);
  if (link[0] == '\0' && location[0] == '#') // stays on the asked page
    return hts_buf_try_cpy(HTS_BUF(target->adr), adr) &&
           hts_buf_try_cpy(HTS_BUF(target->fil), fil);
  return ident_url_relatif(link, adr, fil, target) == 0;
}

void back_challenge_target(const char *adr, const char *fil,
                           const char *location, hts_boolean bot, hts_buf out) {
  lien_adrfil BIGSTK target;
  char BIGSTK link[HTS_URLMAXSIZE * 2];

  if (bot || location[0] == '\0') {
    hts_link_url_bare(adr, fil, out);
  } else if (back_location_resolve(adr, fil, location, &target)) {
    hts_link_url_bare(target.adr, target.fil, out);
  } else if ((hts_starts_with_ci(location, "http://") ||
              hts_starts_with_ci(location, "https://")) &&
             hts_buf_try_cpy(HTS_BUF(link), location)) {
    // a build without TLS cannot resolve an https URL, which a browser opens
    url_drop_fragment(link);
    (void) hts_url_drop_login(out, link, HTS_URL_TYPED);
  } else {
    hts_link_url_bare(adr, fil, out);
  }
}

hts_boolean back_location_hits_login(const char *login, const char *adr,
                                     const char *fil, const char *location) {
  char lhost[COOKIE_MAX_DOMAIN], thost[COOKIE_MAX_DOMAIN];
  lien_adrfil BIGSTK page, target;
  char BIGSTK link[HTS_URLMAXSIZE * 2];
  hts_span lpath, tpath;

  // the scheme does not count, and a build without TLS refuses https
  if (login == NULL ||
      !hts_buf_try_cpy(HTS_BUF(link), hts_starts_with_ci(login, "https://")
                                          ? "http://"
                                          : "") ||
      !hts_buf_try_cat(HTS_BUF(link), hts_starts_with_ci(login, "https://")
                                          ? login + 8
                                          : login) ||
      ident_url_absolute(link, &page) < 0 ||
      !back_location_resolve(adr, fil, location, &target))
    return HTS_FALSE;
  return back_host_path(&page, lhost, &lpath) &&
         back_host_path(&target, thost, &tpath) && strcmp(lhost, thost) == 0 &&
         hts_span_eq(lpath, tpath);
}

hts_boolean back_transfer_failed(const int statuscode) {
  switch (statuscode) {
  case STATUSCODE_TOO_BIG:
  case STATUSCODE_EXCLUDED:
  case STATUSCODE_TEST_OK:
    return HTS_FALSE;
  default:
    return !statuscode_is_http(statuscode);
  }
}

hts_boolean back_keeps_previous_copy(httrackp *opt, cache_back *cache,
                                     const htsblk *r, const char *adr,
                                     const char *fil, const char *save) {
  char BIGSTK prev_save[HTS_URLMAXSIZE * 2];
  htsblk prev;
  LLint size;

  if (r->statuscode != STATUSCODE_TOO_BIG)
    return back_transfer_failed(r->statuscode);
  // the limits back_size_refused() applies: size filter rules, then -m
  size = fsize_utf8(save);
  if (size < 0 || hts_size_rules_refuse(opt, adr, fil, size))
    return HTS_FALSE;
  /* -m picks its limit by the copy's own type, which may differ from r's */
  prev = cache_read_including_broken(opt, cache, adr, fil, HTS_BUF(prev_save),
                                     hts_buf_none());
  return !istoobig(opt, size, opt->maxfile_html, opt->maxfile_nonhtml,
                   HTTP_IS_OK(prev.statuscode) && strcmp(prev_save, save) == 0
                       ? prev.contenttype
                       : r->contenttype);
}

/* back_unserialize_ref() of the record at filename. */
static int back_unserialize_ref_path(httrackp *opt, const char *filename,
                                     lien_back **dst);

/* The key of save in the claims index. */
static hts_boolean back_claim_key(hts_buf key, const char *save) {
  if (!hts_buf_try_cpy(key, save))
    return HTS_FALSE;
  hts_lowcase(key.p); /* the link table names files case-insensitively */
  return HTS_TRUE;
}

/* The URL of a claim, as the claims index stores it. */
static hts_boolean back_claim_url(hts_buf url, const char *adr,
                                  const char *fil) {
  size_t used = 0;

  return slcatprintfbuff(url.p, url.size, &used, "%s\n%s", adr, fil);
}

/* Note one more claim of key, by url or, if NULL, by several URLs. The
   index keeps the one URL that claims each save name, or NULL once two do. */
static void back_claim_put(coucal claims, const char *key, const char *url) {
  void *prev = NULL;

  if (!coucal_read_pvoid(claims, key, &prev))
    coucal_write_pvoid(claims, key, url != NULL ? strdupt(url) : NULL);
  else if (prev != NULL && (url == NULL || strcmp(prev, url) != 0))
    coucal_write_pvoid(claims, key, NULL);
}

/* Note one more URL claiming save. */
static void back_claim_note(coucal claims, const char *save, const char *adr,
                            const char *fil) {
  char BIGSTK key[HTS_URLMAXSIZE * 2];
  char BIGSTK url[HTS_URLMAXSIZE * 4 + 2];
  const hts_boolean has_url = back_claim_url(HTS_BUF(url), adr, fil);

  if (save[0] == '\0' || !back_claim_key(HTS_BUF(key), save))
    return;
  /* a URL too long to store counts as another one */
  back_claim_put(claims, key, has_url ? url : NULL);
}

/* Note in dst every claim of src whose name skip does not hold. */
static void back_claims_merge(coucal dst, coucal src, coucal skip) {
  struct_coucal_enum e = coucal_enum_new(src);
  coucal_item *item;

  while ((item = coucal_enum_next(&e)) != NULL) {
    if (skip == NULL || !coucal_exists(skip, item->name))
      back_claim_put(dst, (const char *) item->name, item->value.ptr);
  }
}

/* A new claims index, or NULL when memory runs out. */
static coucal back_claims_new(httrackp *opt, const char *name) {
  coucal claims = coucal_new(0);

  if (claims != NULL) {
    hts_set_hash_handler(claims, opt);
    coucal_set_name(claims, name);
    coucal_value_is_malloc(claims, 1);
  }
  return claims;
}

/* Note the save names the resume records of hts-cache/ref give. */
static void back_claims_from_refs(httrackp *opt, coucal claims) {
  char BIGSTK dir[HTS_URLMAXSIZE * 2];
  char BIGSTK path[HTS_URLMAXSIZE * 2];
  DIR *d;
  struct dirent *entry;

  if (!hts_buf_try_cpy(HTS_BUF(dir), hts_logpath(opt, CACHE_REFNAME)) ||
      (d = opendir(dir)) == NULL)
    return;
  while ((entry = readdir(d)) != NULL) {
    STRUCT_STAT st;
    lien_back *ref = NULL;

    if (entry->d_name[0] != '.' &&
        hts_path_join(HTS_BUF(path), dir, entry->d_name) &&
        STAT(path, &st) == 0 && S_ISREG(st.st_mode) &&
        back_unserialize_ref_path(opt, path, &ref) == 0) {
      back_claim_note(claims, ref->url_sav, ref->url_adr, ref->url_fil);
      back_clear_entry(ref);
      freet(ref);
    }
  }
  closedir(d);
}

/* See htsback.h. */
void back_claims_snapshot(httrackp *opt, cache_back *cache) {
  if (cache->prev_saves != NULL ||
      (cache->prev_saves = back_claims_new(opt, "cache_prev_saves")) == NULL)
    return;
  cache->prev_refs = back_claims_new(opt, "cache_prev_refs");
  if (cache->prev_refs == NULL) {
    coucal_delete(&cache->prev_saves); /* every file then counts unclaimed */
    return;
  }
  back_claims_from_refs(opt, cache->prev_refs);
  back_claims_merge(cache->prev_saves, cache->prev_refs, NULL);
}

/* The status of the broken or kept zip entry of adr fil, which names save.
   STATUSCODE_INVALID when only its resume record gives one. */
static int back_zip_claim_status(httrackp *opt, cache_back *cache,
                                 const char *adr, const char *fil,
                                 const char *save) {
  char BIGSTK named[HTS_URLMAXSIZE * 2];
  const int status = cache_read_including_broken(opt, cache, adr, fil,
                                                 HTS_BUF(named), hts_buf_none())
                         .statuscode;

  return strcmp(named, save) == 0 ? status : STATUSCODE_INVALID;
}

/* Add the previous zip's claims to the index. The zip does not change during
   the run, so this waits for the first lookup. A redirect claims its name only
   when no other entry does: a target that does not fit that name leaves the
   moved page there. */
static void back_claims_from_zip(httrackp *opt, cache_back *cache) {
  coucal files, moved;
  struct_coucal_enum e;
  coucal_item *item;

  cache->prev_saves_zip = HTS_TRUE;
  if (cache->hashtable == NULL)
    return;
  files = back_claims_new(opt, "cache_prev_files");
  moved = back_claims_new(opt, "cache_prev_moved");
  if (files == NULL || moved == NULL) {
    coucal_delete(&files);
    coucal_delete(&moved);
    coucal_delete(&cache->prev_saves); /* every file then counts unclaimed */
    return;
  }
  e = coucal_enum_new(cache->hashtable);
  while ((item = coucal_enum_next(&e)) != NULL) {
    char BIGSTK adr[HTS_URLMAXSIZE * 2];
    char BIGSTK save[HTS_URLMAXSIZE * 2];
    const char *const key = (const char *) item->name;
    /* a key is adr then fil, and fil starts with '/' */
    const char *const id = jump_identification_const(key);
    const char *const fil = id + strcspn(id, "/");
    int status;

    if (*fil == '\0' ||
        !hts_buf_put_span(HTS_BUF(adr), hts_span_at(key, (size_t) (fil - key))))
      continue;
    save[0] = '\0';
    /* not cache_read_including_broken(): for a broken entry, it gives the save
       name of the URL's resume record, a claim the snapshot already holds */
    status = cache_readex(opt, cache, adr, fil, NULL, hts_buf_none(),
                          HTS_BUF(save), 1)
                 .statuscode;
    if (!statuscode_is_http(status))
      status = back_zip_claim_status(opt, cache, adr, fil, save);
    back_claim_note(HTTP_IS_REDIRECT(status) ? moved : files, save, adr, fil);
  }
  back_claims_merge(cache->prev_saves, files, NULL);
  back_claims_merge(cache->prev_saves, moved, files);
  coucal_delete(&files);
  coucal_delete(&moved);
}

/* Who does the claims index give save to? */
typedef enum back_copy_claim {
  BACK_COPY_NONE,      /* no file at save */
  BACK_COPY_UNCLAIMED, /* no URL */
  BACK_COPY_OWN,       /* this URL alone */
  BACK_COPY_OTHER      /* another URL, maybe beside this one */
} back_copy_claim;

/* Who claims the file at save? A partial an older build left has no claim,
   and bandwidth outranks a wrong resume of a file nobody claims. This URL's
   own ref does not outweigh another's claim. */
static back_copy_claim back_disk_copy_claim(httrackp *opt, cache_back *cache,
                                            const char *adr, const char *fil,
                                            const char *save) {
  char BIGSTK key[HTS_URLMAXSIZE * 2];
  char BIGSTK url[HTS_URLMAXSIZE * 4 + 2];
  void *claim = NULL;

  if (cache->prev_saves != NULL && !cache->prev_saves_zip)
    back_claims_from_zip(opt, cache);
  if (cache->prev_saves == NULL)
    return BACK_COPY_UNCLAIMED; /* no snapshot: a self-test, or no memory */
  if (!back_claim_key(HTS_BUF(key), save))
    return BACK_COPY_OTHER;
  if (!coucal_read_pvoid(cache->prev_saves, key, &claim))
    return BACK_COPY_UNCLAIMED;
  return claim != NULL && back_claim_url(HTS_BUF(url), adr, fil) &&
                 strcmp(claim, url) == 0
             ? BACK_COPY_OWN
             : BACK_COPY_OTHER;
}

/* Do claims give save to the link of this run that saves under it too? A
   redirect target takes its source's name, so the file there is then the copy
   of the source it replaced. */
static hts_boolean back_source_copy(httrackp *opt, coucal claims,
                                    const char *save) {
  char BIGSTK key[HTS_URLMAXSIZE * 2];
  char BIGSTK adr[HTS_URLMAXSIZE * 2];
  void *claim = NULL;
  const char *fil;
  int k;

  if (opt->hash == NULL || claims == NULL ||
      !back_claim_key(HTS_BUF(key), save) ||
      !coucal_read_pvoid(claims, key, &claim) || claim == NULL ||
      (fil = strchr(claim, '\n')) == NULL ||
      !hts_buf_put_span(HTS_BUF(adr),
                        hts_span_at(claim, (size_t) (fil - (char *) claim))))
    return HTS_FALSE;
  k = hash_read(opt->hash, adr, fil + 1, HASH_STRUCT_ADR_PATH);
  return k >= 0 && strcmp(heap_sav(opt, k), save) == 0;
}

/* May a file claimed so hold another URL's bytes? It may when another URL
   claims it, or when the caller says so and this URL does not claim it. */
static hts_boolean back_claim_foreign(back_copy_claim claim,
                                      hts_boolean disk_copy_foreign) {
  switch (claim) {
  case BACK_COPY_NONE:
  case BACK_COPY_OWN:
    return HTS_FALSE;
  case BACK_COPY_UNCLAIMED:
    return disk_copy_foreign;
  case BACK_COPY_OTHER:
    return HTS_TRUE;
  }
  return HTS_TRUE;
}

/* Close the output file of b, if open. */
static void back_close_out(lien_back *b) {
  if (b->r.out != NULL) {
    fclose(b->r.out);
    b->r.out = NULL;
  }
}

hts_boolean back_finalize_backup(httrackp *opt, lien_back *const back,
                                 hts_boolean commit, hts_fetch_end *end) {
  const hts_boolean wanted = commit;

  if (back->tmpfile == NULL || back->r.compressed)
    return HTS_TRUE;
  /* Keep the backup if filecreate() failed, or both copies are lost (#775). */
  if (commit && !fexist_utf8(back->url_sav)) {
    hts_log_print(opt, LOG_WARNING, "%s was never created; restoring %s",
                  back->url_sav, back->tmpfile);
    commit = HTS_FALSE;
  }
  if (commit) {
    (void) UNLINK(back->tmpfile); /* new copy is good; drop the backup */
    back_tmpdir_drop(back->tmpfile);
  } else {
    back_close_out(back);
    /* the name goes back to what it held before this run */
    hts_owned_withdraw(opt, back->url_sav);
    /* On failure keep the backup: an orphaned temp beats losing the good copy.
     */
    if (!hts_rename_over(opt, back->tmpfile, back->url_sav)) {
      hts_log_print(opt, LOG_WARNING | LOG_ERRNO,
                    "could not restore %s; previous copy kept as %s",
                    back->url_sav, back->tmpfile);
    } else {
      back_tmpdir_drop(back->tmpfile);
      if (end != NULL)
        end->wrote = HTS_FALSE;
      /* The restore replaced the partial, so its byte ranges now describe a
         file that is gone (#1595). */
      // best-effort here and below: each caller cleans up either way
      (void) !url_savename_refname_remove(opt, back->url_adr, back->url_fil);
    }
  }
  back->tmpfile = NULL;
  return commit == wanted ? HTS_TRUE : HTS_FALSE;
}

/* Close and delete the partial file a transfer wrote at its name, and clear
   end->wrote. */
static void back_unlink_partial(httrackp *opt, lien_back *const back,
                                hts_fetch_end *end) {
  // a stopped transfer is still open, and Windows cannot unlink an open file
  back_close_out(back);
  (void) UNLINK(back->url_sav); // best effort
  end->wrote = HTS_FALSE;
  (void) !url_savename_refname_remove(opt, back->url_adr, back->url_fil);
}

/* Call after back_finalize_backup(). Remove a cut page saved unparsed, unless
   its restore cleared end->wrote. */
static void back_drop_cut_spill(httrackp *opt, lien_back *const back,
                                hts_fetch_end *end) {
  if (end->spilled && end->wrote)
    back_unlink_partial(opt, back, end);
}

/* Call after back_drop_cut_spill(). A cut body left at its name resumes on the
   next run from its ref alone, so hts-cache/ref must outlive this run. */
static void back_keep_cut_ref(httrackp *opt, const lien_back *back,
                              const hts_fetch_end *end) {
  if (end->wrote && back->r.is_write && !IS_DELAYED_EXT(back->url_sav))
    opt->abort_left_partial = HTS_TRUE;
}

/* May the file at b's name, which b did not write, stand as b's copy? Not
   another URL's file, unless that URL is the redirect source b replaced. */
static hts_boolean back_copy_may_stand(httrackp *opt, cache_back *cache,
                                       const lien_back *b,
                                       const hts_fetch_end *end) {
  return !end->foreign_copy ||
         back_source_copy(opt, cache->prev_saves, b->url_sav);
}

/* Note the copy that stands at a transfer's name in place of its answer, so
   the update purge keeps it and --changes lists it. Return whether one
   stands. */
static hts_boolean back_note_previous_copy(httrackp *opt,
                                           const lien_back *back) {
  if (back->url_sav[0] == '\0' || !fexist_utf8(back->url_sav))
    return HTS_FALSE;
  filenote(&opt->state.strc, back->url_sav, NULL);
  file_notify(opt, back->url_adr, back->url_fil, back->url_sav, 0, 0,
              back->r.notmodified);
  return HTS_TRUE;
}

/* Note what stands at the name of a transfer whose previous copy is kept and
   that ended as `end`: the
   previous copy, or else the cut copy, kept from the purge but out of
   --changes. Return whether a previous copy stands. */
static hts_boolean back_note_standing_copy(httrackp *opt, cache_back *cache,
                                           const lien_back *back,
                                           const hts_fetch_end *end) {
  if (!end->wrote)
    return back_copy_may_stand(opt, cache, back, end) &&
           back_note_previous_copy(opt, back);
  hts_changes_cut(opt, back->url_sav);
  if (back->url_sav[0] != '\0' && fexist_utf8(back->url_sav))
    filenote(&opt->state.strc, back->url_sav, NULL);
  return HTS_FALSE;
}

/* Finish slot p with no reply to store. Put back the previous copy and note
   it when it may stand, then keep its cache entry if keep_entry is set. */
static void back_finalize_unstored(httrackp *opt, cache_back *cache,
                                   struct_back *sback, const int p,
                                   const hts_boolean keep_entry) {
  lien_back *const back = &sback->lnk[p];
  hts_fetch_end *const end = &sback->end[p];

  (void) !back_finalize_backup(opt, back, HTS_FALSE, end);
  if (!back->testmode && back_transfer_failed(back->r.statuscode)) {
    back_drop_cut_spill(opt, back, end); // stopped, as by -M
    back_keep_cut_ref(opt, back, end);
    hts_changes_unfinished(opt, back->url_sav);
  }
  /* Note the surviving copy, or the end-of-update purge drops what this run
     never managed to replace (#746). */
  if (!back->testmode &&
      back_keeps_previous_copy(opt, cache, &back->r, back->url_adr,
                               back->url_fil, back->url_sav) &&
      back_note_standing_copy(opt, cache, back, end) && keep_entry) {
    /* This run stored no entry, and the entry is what names the copy on the
       next run: keep the previous one (#1421). */
    cache_keep_previous(opt, cache, back->url_adr, back->url_fil,
                        back->url_sav);
  }
}

/* See htsback.h. */
void back_restore_failed(httrackp *opt, cache_back *cache, struct_back *sback,
                         int i) {
  back_finalize_unstored(opt, cache, sback, i, HTS_FALSE);
}

/* A chunked body is framed by its terminating zero-length chunk (#840);
   chunk_blocksize is reset per response and reaches -1 only once it is seen. */
static hts_boolean back_chunked_unterminated(const lien_back *const back) {
  return back->is_chunk && back->chunk_blocksize != -1 ? HTS_TRUE : HTS_FALSE;
}

/* Past the terminating chunk, the line still owed is the optional trailer
   section (RFC 9112 7.1.2), read and discarded like a header block. */
static hts_boolean back_in_chunk_trailers(const lien_back *const back) {
  return back_status(back) == STATUS_CHUNK_CR && back->chunk_blocksize == -1
             ? HTS_TRUE
             : HTS_FALSE;
}

/* Name a write we could not complete -- a failing close, or a decode that could
   not write its output -- and give up the mirror on the fatal class. */
static void back_report_write_failure(httrackp *opt, lien_back *const back) {
  const hts_boolean fatal = check_fatal_io_errno() ? HTS_TRUE : HTS_FALSE;

  /* the read path already named and classed a write error it saw itself */
  if (!statuscode_is_write_error(back->r.statuscode)) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "Unable to write file %s",
                  back->url_sav);
    /* a slot still claiming success would be cached as mirrored; a
       STATUSCODE_INVALID must survive, the decode site's purge rests on it */
    if (statuscode_is_http(back->r.statuscode)) {
      back->r.statuscode = fatal ? STATUSCODE_IO_FATAL : STATUSCODE_IO_ERROR;
      strcpybuff(back->r.msg, "Write error on disk");
    }
  }
  if (fatal && hts_load_acquire_int(&opt->state.exit_xh) == 0) {
    hts_log_print(opt, LOG_ERROR,
                  "Mirror aborted: disk full or filesystem problems");
    hts_store_release_int(&opt->state.exit_xh, -1);
  }
}

/* Decode tmpfile into unpacked: the transfer coding, then the content coding.
 *layer names the last one run. */
static int back_unpack_layers(httrackp *opt, lien_back *const back,
                              hts_codec codec, const char *unpacked,
                              const char **layer, LLint cap) {
  const LLint coded = fsize_utf8(back->tmpfile);
  /* the content decoder's work follows its input: tie that to coded too */
  const LLint inner =
      codec != HTS_CODEC_IDENTITY ? hts_codec_layer_budget(coded, cap) : cap;
  int size;

  *layer = back->r.contentencoding;
  if (back->r.transfer_coding == HTS_TE_NONE)
    return hts_codec_unpack_max(codec, back->tmpfile, unpacked, cap);
  *layer = "Transfer-Encoding";
  size =
      hts_codec_unpack_max(HTS_CODEC_DEFLATE, back->tmpfile, unpacked, inner);
  if (size == HTS_CODEC_TOOBIG && inner != cap) {
    errno = 0; /* the layer budget stopped it, not -m: a bomb */
    return -1;
  }
  if (size < 0 || codec == HTS_CODEC_IDENTITY)
    return size;
  if (!hts_rename_over(opt, unpacked, back->tmpfile)) {
    if (errno == 0)
      errno = EIO;
    return -1;
  }
  *layer = back->r.contentencoding;
  /* the ratio guard counts from the bytes received, or two layers square it */
  size = hts_codec_unpack_max(codec, back->tmpfile, unpacked,
                              hts_codec_budget(coded, cap));
  if (size == HTS_CODEC_TOOBIG && !hts_codec_cap_binds(coded, cap)) {
    errno = 0;
    return -1;
  }
  return size;
}

/* As back_unpack_layers(), but a size rule judges the decoded size. */
static int back_unpack_checked(httrackp *opt, lien_back *const back,
                               hts_codec codec, const char *unpacked,
                               const char **layer, LLint cap) {
  const int size = back_unpack_layers(opt, back, codec, unpacked, layer, cap);

  if (back_size_refused(opt, back, &back->r, size, BACK_SIZE_RULES))
    return HTS_CODEC_TOOBIG;
  return size;
}

/* Is the slot a 200 body held in memory, that url_sav could store? */
static hts_boolean back_is_savable_200(const lien_back *back) {
  return back->r.is_write == 0 && strnotempty(back->url_sav) &&
         strcmp(back->url_fil, "/robots.txt") != 0 &&
         back->r.statuscode == HTTP_OK;
}

/* Is the slot free to write url_sav? A locked slot waits for
   hts_wait_delayed() to name its file, and a pinned one does not. */
static hts_boolean back_unlocked_for_disk(const lien_back *back) {
  return back->locked == 0 || back->locked == BACK_PINNED;
}

/* Can a page too large for memory be saved unparsed, if -p keeps its type? */
static hts_boolean back_may_spill(httrackp *opt, const lien_back *back) {
  const int mode = is_hypertext_mime(opt, back->r.contenttype, back->url_fil)
                       ? HTS_GETMODE_HTML
                       : HTS_GETMODE_NONHTML;

  return back_is_savable_200(back) && (opt->getmode & mode) != 0;
}

/* Should this read wait until hts_wait_delayed() unlocks the slot, so the page
   can spill? That wait ends once a TAILLE_BUFFER read no longer fits. */
static hts_boolean back_spill_waits_unlock(httrackp *opt, const lien_back *back,
                                           int bufl) {
  return back_status(back) == STATUS_TRANSFER && back_may_spill(opt, back) &&
         !back_unlocked_for_disk(back) && !hts_inmem_read_fits(&back->r, bufl);
}

static void back_log_spill(httrackp *opt, const lien_back *back) {
  hts_log_print(opt, LOG_WARNING,
                "Page too large to hold in memory, saved without parsing "
                "its links: %s%s",
                adr_nologin(opt, back->url_adr), back->url_fil);
}

hts_boolean back_set_decoded_size(htsblk *r, LLint size) {
  if (!r->is_write && !hts_inmem_size_fits(size)) {
    r->statuscode = STATUSCODE_TOO_BIG;
    strcpybuff(r->msg, "Decompressed content too large");
    deleteaddr(r);
    return HTS_FALSE;
  }
  r->size = r->totalsize = size;
  return HTS_TRUE;
}

/* Do the first bytes of the SZ-byte file fp read as text? Rewinds fp. */
static hts_boolean back_file_looks_text(FILE *fp, LLint sz) {
  char head[4096];
  const size_t n = sz < (LLint) sizeof(head) ? (size_t) sz : sizeof(head);
  unsigned int map[256];
  hts_boolean swap;

  if (!hts_fread_exact(head, n, fp) || fseek(fp, 0, SEEK_SET) != 0)
    return HTS_FALSE;
  map_characters(hts_span_at(head, n), map);
  if (hts_utf16_bom_converts(hts_span_at(head, n), map, &swap))
    return HTS_TRUE;
  return map[0] == 0 && !map_looks_binary(map, n) ? HTS_TRUE : HTS_FALSE;
}

/* Does the saved file read as text, so httrack may have rewritten it? */
static hts_boolean back_saved_looks_text(const char *path) {
  char catbuff[CATBUFF_SIZE];
  const LLint sz = fsize_utf8(path);
  FILE *const fp =
      sz >= 0 ? FOPEN(fconv(catbuff, sizeof(catbuff), path), "rb") : NULL;
  hts_boolean text;

  if (fp == NULL)
    return HTS_FALSE;
  text = back_file_looks_text(fp, sz);
  fclose(fp);
  return text;
}

/* Escape s for a cache txt index field, into a ring slot of opt. */
static HTS_RING char *esc_url(httrackp *opt, const char *s) {
  return escape_check_url_addr(
      s, hts_buf_at(OPT_GET_BUFF(opt), OPT_GET_BUFF_SIZE(opt)));
}

/* Close a transfer, fetched or read from the cache: decode its body, store it
   and run the callbacks. */
void back_finalize(httrackp *opt, cache_back *cache, struct_back *sback,
                   const int p) {
  char catbuff[CATBUFF_SIZE];
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(p >= 0 && p < back_max);

  /* Store ? */
  if (!back[p].finalized) {
    back[p].finalized = BACK_FINALIZED;

    /* Don't store broken files. Note: check is done before compression.
       If the file is partial, the next run will attempt to continue it with compression too.
     */
    const hts_boolean cut_chunked = back_chunked_unterminated(&back[p]);
    /* the reader dropped the bytes past totalsize */
    const hts_boolean long_body =
        back[p].r.totalsize >= 0 && back[p].r.size > back[p].r.totalsize;
    const hts_boolean bad_length = back[p].r.totalsize >= 0 &&
                                   back[p].r.size != back[p].r.totalsize &&
                                   !long_body;

    /* a -t probe, unlike a type probe, has no save name and stops at the
       headers on purpose */
    const hts_boolean link_probe =
        back[p].testmode && back[p].url_sav[0] == '\0';
    /* a type probe reads no body either, so its size is the header count */
    const hts_boolean type_probe = back[p].head_request != 0;

    /* A cut body is still this reply's, so keep it rather than restore the
       previous copy, which would then pass as this reply. */
    const hts_boolean skip_cache = long_body && !link_probe &&
                                   statuscode_is_http(back[p].r.statuscode) &&
                                   !opt->tolerant;

    if (skip_cache && !type_probe) {
      hts_log_print(opt, LOG_WARNING,
                    "incomplete transfer (expected " LLintP
                    " bytes, got " LLintP
                    "): extra bytes dropped, file not cached, will be retried"
                    " on the next update (use -%%B to cache anyway): %s%s",
                    back[p].r.totalsize, back[p].r.size,
                    adr_nologin(opt, back[p].url_adr), back[p].url_fil);
    }
    if (long_body)
      back[p].r.size = back[p].r.totalsize;

    if ((bad_length || cut_chunked) && !link_probe &&
        statuscode_is_http(back[p].r.statuscode) && !opt->tolerant) {
      if (type_probe) {
        /* no body to report on */
      } else if (cut_chunked) {
        hts_log_print(
            opt, LOG_WARNING,
            "truncated chunked transfer (terminating chunk missing, got " LLintP
            " bytes): file not cached, will be retried on the next"
            " update (use -%%B to cache anyway): %s%s",
            back[p].r.size, adr_nologin(opt, back[p].url_adr), back[p].url_fil);
      } else if (back_status(&back[p]) == STATUS_READY) {
        hts_log_print(opt, LOG_WARNING,
                      "incomplete transfer (expected " LLintP
                      " bytes, got " LLintP
                      "): file not cached, will be retried on the next update"
                      " (use -%%B to cache anyway): %s%s",
                      back[p].r.totalsize, back[p].r.size,
                      adr_nologin(opt, back[p].url_adr), back[p].url_fil);
      } else {
        hts_log_print(
            opt, LOG_INFO,
            "incomplete file not yet stored in cache (expected " LLintP
            " got " LLintP "): %s%s",
            back[p].r.totalsize, back[p].r.size,
            adr_nologin(opt, back[p].url_adr), back[p].url_fil);
      }
      (void) !back_finalize_backup(opt, &back[p], HTS_FALSE, &sback->end[p]);
      /* first, or the check below lists the cut page in new.lst */
      back_drop_cut_spill(opt, &back[p], &sback->end[p]);
      back_keep_cut_ref(opt, &back[p], &sback->end[p]);
      hts_changes_unfinished(opt, back[p].url_sav);
      /* the restore failed, so the cut file stands */
      if (sback->end[p].wrote)
        hts_changes_cut(opt, back[p].url_sav);
      /* Keep the surviving copy in new.lst, else the update purge drops the
         file we refused to overwrite with the partial body (#562). */
      if (fexist_utf8(back[p].url_sav))
        filenote(&opt->state.strc, back[p].url_sav, NULL);
      return;
    }

    if ((back_status(&back[p]) == STATUS_READY) // ready
        && statuscode_is_http(back[p].r.statuscode)) {
      if (!back[p].testmode) {  // not test mode
        const char *state = "unknown";

        /* Undo the content coding */
        if (back[p].r.compressed) {
          /* an empty body in memory is not decoded, so judge it here */
          if (back[p].r.size == 0 && !back[p].r.is_write &&
              back_size_refused(opt, &back[p], &back[p].r, 0,
                                BACK_SIZE_RULES)) {
            back[p].r.statuscode = STATUSCODE_TOO_BIG;
            strcpybuff(back[p].r.msg, "File too big");
          }
          /* an empty spool is decoded too, or a stale file at the save name
             would stand for this body */
          if (back[p].r.size > 0 || back[p].r.is_write) {
            // stats
            back[p].compressed_size = back[p].r.size;
            // en mémoire -> passage sur disque
            if (!back[p].r.is_write) {
              // do not use tempnam() but a regular filename
              if (create_back_tmpfile(opt, &back[p], "z") == 0) {
                assertf(back[p].tmpfile != NULL);
                /* note: tmpfile is utf-8 */
                back[p].r.out = FOPEN(back[p].tmpfile, "wb");
                if (back[p].r.out) {
                  const hts_span body = hts_blk_body(&back[p].r);

                  if (body.len > 0) {
                    if (!hts_fwrite_span(body, back[p].r.out)) {
                      back[p].r.statuscode = STATUSCODE_INVALID;
                      strcpybuff(back[p].r.msg,
                                 "Write error when decompressing");
                    }
                  } else {
                    back[p].tmpfile[0] = '\0';
                    back[p].r.statuscode = STATUSCODE_INVALID;
                    strcpybuff(back[p].r.msg, "Empty compressed file");
                  }
                } else {
                  htsblk_failf(&back[p].r,
                               "Open error when decompressing (can not create "
                               "temporary file %s)",
                               back[p].tmpfile);
                  back[p].tmpfile[0] = '\0';
                  back[p].r.statuscode = STATUSCODE_INVALID;
                }
              } else {
                /* never let the coded bytes be committed as the page */
                htsblk_failf(&back[p].r, "Open error when decompressing (can "
                                         "not generate a temporary file)");
                back[p].r.statuscode = STATUSCODE_INVALID;
                deleteaddr(&back[p].r);
                /* keep the previous copy out of the --update purge */
                if (fexist_utf8(back[p].url_sav))
                  filenote(&opt->state.strc, back[p].url_sav, NULL);
              }
            }
            back_close_out(&back[p]);
            // décompression
            if (back[p].tmpfile != NULL) {
              if (back[p].url_sav[0]) {
                const hts_codec codec =
                    hts_codec_parse(back[p].r.contentencoding);
                /* Never decode over url_sav: a failed decode would destroy the
                   copy an --update re-fetch is supposed to refresh (#557). */
                char BIGSTK unpacked[HTS_URLMAXSIZE * 2];
                const char *layer = back[p].r.contentencoding;
                LLint size;

                /* fits whenever the .z temp it decodes from did */
                if (!back_tmpname(HTS_BUF(unpacked), back[p].url_sav, "u")) {
                  back[p].r.statuscode = STATUSCODE_INVALID;
                  strcpybuff(back[p].r.msg, "Error when decompressing (the "
                                            "temporary filename is too long)");
                  /* as the decode-failure branch below: never let the coded
                     bytes be committed as the page */
                  if (!back[p].r.is_write)
                    deleteaddr(&back[p].r);
                } else if ((size = back_unpack_checked(
                                opt, &back[p], codec, unpacked, &layer,
                                /* with no -m, only the ratio guard caps it */
                                is_hypertext_mime(opt, back[p].r.contenttype,
                                                  "")
                                    ? back[p].maxfile_html
                                    : back[p].maxfile_nonhtml)) >= 0) {
                  hts_boolean sized;

                  /* the rename below saves a page too large to load */
                  if (!hts_inmem_size_fits(size) &&
                      back_may_spill(opt, &back[p])) {
                    deleteaddr(&back[p].r);
                    back[p].r.is_write = 1;
                    back_log_spill(opt, &back[p]);
                  }
                  sized = back_set_decoded_size(&back[p].r, size);

                  if (sized && back[p].r.is_write) {
                    /* Sample the previous copy now: the rename below replaces
                       it, and file_notify() only fires once it is gone. */
                    hts_changes_notify(
                        opt, back[p].url_adr, back[p].url_fil, back[p].url_sav,
                        HTS_TRUE, back[p].r.notmodified ? HTS_TRUE : HTS_FALSE);
                  }
                  if (!sized) {
                    UNLINK(unpacked);
                  } else if (!back[p].r.is_write) {
                    // fichier -> mémoire ; le fichier est écrit plus tard
                    deleteaddr(&back[p].r);
                    back[p].r.adr = readfile_utf8(unpacked);
                    if (!back[p].r.adr) {
                      back[p].r.statuscode = STATUSCODE_INVALID;
                      strcpybuff(back[p].r.msg,
                                 "Read error when decompressing");
                    }
                    UNLINK(unpacked);
                  } else if (hts_rename_over(opt, unpacked, back[p].url_sav) ||
                             (hts_rmdir_empty(back[p].url_sav) &&
                              hts_rename_over(opt, unpacked,
                                              back[p].url_sav))) {
                    /* The temp bypassed filecreate(), which is what chmods. */
#ifndef _WIN32
                    chmod(back[p].url_sav, HTS_ACCESS_FILE);
#endif
                    file_notify(opt, back[p].url_adr, back[p].url_fil,
                                back[p].url_sav, 1, 1, back[p].r.notmodified);
                    filenote(&opt->state.strc, back[p].url_sav, NULL);
                  } else {
                    back[p].r.statuscode = STATUSCODE_INVALID;
                    strcpybuff(back[p].r.msg,
                               "Write error when decompressing (can not rename "
                               "the temporary file)");
                    /* Keep the decoded body: the failed replace may have
                       removed the previous copy, leaving this as the only one.
                     */
                    hts_log_print(
                        opt, LOG_WARNING | LOG_ERRNO,
                        "could not replace %s; decoded copy kept as %s",
                        back[p].url_sav, unpacked);
                  }
                } else if (size == HTS_CODEC_TOOBIG) {
                  /* over -m or a size rule once decoded: a verdict */
                  back[p].r.statuscode = STATUSCODE_TOO_BIG;
                  strcpybuff(back[p].r.msg, "File too big");
                  if (!back[p].r.is_write)
                    deleteaddr(&back[p].r);
                  UNLINK(unpacked);
                } else {
                  back[p].r.statuscode = STATUSCODE_INVALID;
                  /* errno is 0 for a bad stream, set for a failed write. */
                  if (errno != 0)
                    back_report_write_failure(opt, &back[p]);
                  htsblk_failf(&back[p].r,
                               codec == HTS_CODEC_UNSUPPORTED &&
                                       layer == back[p].r.contentencoding
                                   ? "Unsupported Content-Encoding (%s)"
                                   : "Error when decompressing (%s)",
                               layer);
                  /* Drop the undecoded body so the writer can't commit the
                     coded bytes as the page; url_sav is left untouched. */
                  if (!back[p].r.is_write)
                    deleteaddr(&back[p].r);
                  UNLINK(unpacked);
                }
                /* Note the kept copy, or the update purge would delete it. */
                if (back[p].r.statuscode == STATUSCODE_INVALID &&
                    fexist_utf8(back[p].url_sav))
                  filenote(&opt->state.strc, back[p].url_sav, NULL);
              }
              /* Keep the compressed spool so the WARC record stores the body
                 verbatim (Content-Encoding preserved) instead of unlinking it.
               */
              /* a transfer coding alone leaves nothing verbatim to keep */
              if (StringNotEmpty(opt->warc_file) &&
                  hts_codec_parse(back[p].r.contentencoding) !=
                      HTS_CODEC_IDENTITY) {
                warc_adopt_rawspool(&back[p].r, back[p].tmpfile);
                if (back[p].r.warc_rawpath != NULL)
                  back[p].tmpfile =
                      NULL; /* adopted: freed via warc_free_request */
              }
              /* ensure that no remaining temporary file exists */
              if (back[p].tmpfile != NULL) {
                UNLINK(back[p].tmpfile);
                back_tmpdir_drop(back[p].tmpfile); /* the .u went with it */
                back[p].tmpfile = NULL;
              }
            }
            // stats
            HTS_STAT.total_packed += back[p].compressed_size;
            HTS_STAT.total_unpacked += back[p].r.size;
            HTS_STAT.total_packedfiles++;
            // unflag
          }
        }
        /* refused for its size once decoded, so no reply replaces the copy */
        if (back[p].r.statuscode == STATUSCODE_TOO_BIG) {
          back[p].r.lastmodified[0] = '\0'; // the kept copy keeps its date
          back_finalize_unstored(opt, cache, sback, p, HTS_TRUE);
          return;
        }
        /* Body fully received: keep the freshly written url_sav, drop the
           backup of the previous copy. */
        if (!back_finalize_backup(opt, &back[p], HTS_TRUE, &sback->end[p])) {
          /* The previous copy is back because the new one was never created;
             caching this response's validators against it would pin the stale
             body on every later --update. */
          if (fexist_utf8(back[p].url_sav))
            filenote(&opt->state.strc, back[p].url_sav, NULL);
          return;
        }
        /* Write mode to disk */
        if (back[p].r.is_write && back[p].r.adr != NULL) {
          freet(back[p].r.adr);
          back[p].r.adr = NULL;
        }

        /* remove reference file, if any */
        if (back[p].r.is_write) {
          (void) !url_savename_refname_remove(opt, back[p].url_adr,
                                              back[p].url_fil);
        }

        /* ************************************************************************
           REAL MEDIA HACK
           Check if we have to load locally the file
           ************************************************************************ */
        if (back[p].r.statuscode == HTTP_OK) { // OK (or 304 when backing)
          if (back[p].r.is_write) {     // Written file
            if (may_be_hypertext_mime(opt, back[p].r.contenttype, back[p].url_fil)) {   // to parse!
              LLint sz;

              sz = fsize_utf8(back[p].url_sav);
              if (sz > 0) {     // ok, exists!
                /* Cache the text the parser rewrites, never a big binary. */
                if (sz < INT_MAX) {
                  FILE *fp = FOPEN(back[p].url_sav, "rb");

                  if (fp != NULL && sz >= 8192 &&
                      !back_file_looks_text(fp, sz)) {
                    fclose(fp);
                    fp = NULL;
                  }
                  if (fp) {
                    back[p].r.adr = malloct((size_t) sz + 1);
                    if (back[p].r.adr) {
                      if (hts_fread_exact(back[p].r.adr, (size_t) sz, fp)) {
                        back[p].r.size = sz;
                        back[p].r.adr[sz] = '\0';
                        back[p].r.is_write = 0; /* not anymore a direct-to-disk file */
                      } else {
                        freet(back[p].r.adr);
                        back[p].r.size = 0;
                        back[p].r.adr = NULL;
                        back[p].r.statuscode = STATUSCODE_INVALID;
                        strcpybuff(back[p].r.msg, ".RAM read error");
                      }
                      fclose(fp);
                      fp = NULL;
                      // remove (temporary) file!
                      UNLINK(fconv(catbuff, sizeof(catbuff), back[p].url_sav));
                    }
                    if (fp)
                      fclose(fp);
                  }
                }
              }
            }
          }
        }
        /* END OF REAL MEDIA HACK */

        /* Stats */
        if (cache->txt) {
          char flags[32];
          char s[256];
          time_t tt;
          struct tm tmv;

          tt = time(NULL);
          if (!hts_localtime(tt, &tmv)) {
            int localtime_returned_null = 0;

            assertf(localtime_returned_null);
          }
          strftime(s, 250, "%H:%M:%S", &tmv);

          {
            /* update, range, direct to disk, modified, chunked, coded */
            const int on[] = {
                back[p].is_update != 0,  back[p].range_req_size != 0,
                back[p].r.is_file != 0,  !back[p].r.notmodified,
                back[p].r.is_chunk != 0, back[p].r.compressed != 0};
            const char *const letters = "URFMCZ";
            size_t k;

            for (k = 0; k < sizeof(on) / sizeof(on[0]); k++)
              flags[k] = on[k] ? letters[k] : '-';
            flags[k] = '\0';
          }
          /* Err I had to split these.. */
          fprintf(cache->txt, "%s\t", s);
          fprintf(cache->txt, LLintP "/", (LLint) back[p].r.size);
          fprintf(cache->txt, LLintP, (LLint) back[p].r.totalsize);
          fprintf(cache->txt, "\t%s\t", flags);
        }
        back[p].r.compressed = 0;

        if (back[p].r.statuscode == HTTP_OK) {
          if (back[p].r.size >= 0) {
            if (strcmp(back[p].url_fil, "/robots.txt") != 0) {
              HTS_STAT.stat_bytes += back[p].r.size;
              HTS_STAT.stat_files++;
              back[p].finalized = BACK_FINALIZED_COUNTED;
              hts_log_print(opt, LOG_TRACE, "added file %s%s => %s",
                            adr_nologin(opt, back[p].url_adr), back[p].url_fil,
                            back[p].url_sav);
            }
            if ((!back[p].r.notmodified) && (opt->is_update)) {
              HTS_STAT.stat_updated_files++;    // page modifiée
              back_log_link(opt, &back[p],
                            back[p].is_update ? "updated" : "added");
              if (cache->txt) {
                if (back[p].is_update) {
                  state = "updated";
                } else {
                  state = "added";
                }
              }
            } else {
              back_log_link(opt, &back[p], "recorded");
              if (cache->txt) {
                if (opt->is_update)
                  state = "untouched";
                else
                  state = "added";
              }
            }
          } else {
            hts_log_print(
                opt, LOG_INFO,
                "engine: transfer-status: empty file? (%d, '%s'): %s%s",
                back[p].r.statuscode, back[p].r.msg,
                adr_nologin(opt, back[p].url_adr), back[p].url_fil);
            if (cache->txt) {
              state = "empty";
            }
          }
        } else {
          hts_log_print(opt, LOG_INFO,
                        "engine: transfer-status: link error (%d, '%s'): %s%s",
                        back[p].r.statuscode, back[p].r.msg,
                        adr_nologin(opt, back[p].url_adr), back[p].url_fil);
          if (cache->txt) {
            state = "error";
          }
        }
        if (cache->txt) {
          fprintf(cache->txt,
                  "%d\t"
                  "%s ('%s')\t"
                  "%s\t"
                  "%s%s\t"
                  "%s%s%s\t%s\t"
                  "(from %s%s%s)" LF,
                  back[p].r.statuscode, state, esc_url(opt, back[p].r.msg),
                  esc_url(opt, back[p].r.contenttype),
                  ((back[p].r.etag[0])
                       ? "etag:"
                       : ((back[p].r.lastmodified[0]) ? "date:" : "")),
                  esc_url(opt, (back[p].r.etag[0]) ? back[p].r.etag
                                                   : (back[p].r.lastmodified)),
                  (link_has_authority(back[p].url_adr) ? "" : "http://"),
                  esc_url(opt, back[p].url_adr), esc_url(opt, back[p].url_fil),
                  esc_url(opt, back[p].url_sav),
                  (link_has_authority(back[p].referer_adr) ||
                   !back[p].referer_adr[0])
                      ? ""
                      : "http://",
                  esc_url(opt, back[p].referer_adr),
                  esc_url(opt, back[p].referer_fil));
          if (opt->flush)
            fflush(cache->txt);
        }

        /* Cache */
        if (skip_cache) {
          /* warned above */
        } else if (!IS_DELAYED_EXT(back[p].url_sav)) {
          cache_mayadd(opt, cache, &back[p].r, back[p].url_adr, back[p].url_fil,
                       back[p].url_sav);
        } else {
          /* error */
          if (!HTTP_IS_OK(back[p].r.statuscode)) {
            hts_log_print(opt, LOG_DEBUG, "redirect to %s%s",
                          adr_nologin(opt, back[p].url_adr), back[p].url_fil);
            /* Store only header reference */
            cache_mayadd(opt, cache, &back[p].r, back[p].url_adr,
                         back[p].url_fil, NULL);
          } else {
            /* Partial file, but marked as "ok" ? */
            hts_log_print(
                opt, LOG_WARNING,
                "file with unresolved type not cached (%s (%d), size " LLintP
                "): %s%s",
                back[p].r.msg, back[p].r.statuscode, (LLint) back[p].r.size,
                adr_nologin(opt, back[p].url_adr), back[p].url_fil);
          }
        }

        // status finished callback
        RUN_CALLBACK1(opt, xfrstatus, &back[p]);

        // WARC archive of the transaction (request + response/revisit)
        if (StringNotEmpty(opt->warc_file))
          warc_write_backtransaction(opt, &back[p]);

        return;
      } else {                  // testmode
        /* Store 3XX, 4XX, 5XX test response codes, but NOT 2XX. A -t
           probe's answer is not stored, or a later fetch would take it. */
        if (back[p].r.statuscode / 100 >= 3 && back[p].url_sav[0] != '\0') {
          /* Cache */
          cache_mayadd(opt, cache, &back[p].r, back[p].url_adr, back[p].url_fil,
                       NULL);
        }
      }
    }
  }
  /* The transfer was aborted, failed or is not ready, so url_sav is broken. */
  back_finalize_unstored(opt, cache, sback, p, HTS_TRUE);
}

/* try to keep the connection alive */
static int back_letlive(httrackp *opt, cache_back *cache, struct_back *sback,
                        const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  int checkerror;
  htsblk *src = &back[p].r;

  assertf(p >= 0 && p < back_max);
  if (src && !src->is_file && src->soc != INVALID_SOCKET &&
      !statuscode_is_internal(src->statuscode) &&
      /* not yet supported (chunk trailers) */
      src->keep_alive_trailers == 0 &&
      /* unread bytes are refused at reuse, in back_trylive() */
      !(checkerror = check_sockerror(src->soc))) {
    htsblk tmp;

    memset(&tmp, 0, sizeof(tmp));
    /* clear everything but connection: switch, close, and reswitch */
    back_connxfr(src, &tmp);
    back_delete(opt, cache, sback, p);
    back_connxfr(&tmp, src);
    src->req.flush_garbage = 1; /* ignore CRLF garbage */
    return 1;
  }
  return 0;
}

static void back_connxfr(htsblk *src, htsblk *dst) {
  dst->soc = src->soc;
  src->soc = INVALID_SOCKET;
#if HTS_USEOPENSSL
  dst->ssl = src->ssl;
  src->ssl = 0;
  dst->ssl_con = src->ssl_con;
  src->ssl_con = NULL;
#endif
  dst->keep_alive = src->keep_alive;
  src->keep_alive = 0;
  dst->keep_alive_max = src->keep_alive_max;
  src->keep_alive_max = 0;
  dst->keep_alive_t = src->keep_alive_t;
  src->keep_alive_t = 0;
  dst->debugid = src->debugid;
  src->debugid = 0;
  dst->address = src->address; // peer IP survives the cache-entry swap (#838)
}

/* Release the buffers a response owns. The connection members are left alone:
   back_connxfr() moves those, and the file handles are closed elsewhere. */
static void back_free_response(htsblk *r) {
  deleteaddr(r);
  warc_free_request(r);
}

static void back_move(lien_back *src, lien_back *dst) {
  memcpy(dst, src, sizeof(lien_back));
  memset(src, 0, sizeof(lien_back));
  src->r.soc = INVALID_SOCKET;
  src->status = STATUS_FREE;
  src->r.location = src->location_buffer;
  dst->r.location = dst->location_buffer;
}

void back_copy_static(const lien_back * src, lien_back * dst) {
  memcpy(dst, src, sizeof(lien_back));
  dst->r.soc = INVALID_SOCKET;
  dst->r.adr = NULL;
  dst->r.headers = NULL;
  dst->r.warc_reqhdr = NULL;
  dst->r.warc_resphdr = NULL;
  dst->r.warc_rawpath =
      NULL; /* the spool stays owned by src (no double-unlink) */
  dst->r.warc_truncated = 0;
  dst->r.out = NULL;
  dst->r.location = dst->location_buffer;
  dst->r.fp = NULL;
#if HTS_USEOPENSSL
  dst->r.ssl_con = NULL;
#endif
}

static hts_boolean back_sink_put(back_sink *s, const void *data, size_t size) {
  if (s->fp != NULL)
    return hts_fwrite_exact(data, size, s->fp);
  if (!TypedArrayReserve(s->buf, size))
    return HTS_FALSE;
  TypedArrayAppend(s->buf, (const char *) data, size);
  return HTS_TRUE;
}

static hts_boolean back_source_get(back_source *s, void *dst, size_t size) {
  if (size > s->len - s->pos)
    return HTS_FALSE;
  if (s->fp != NULL) {
    if (!hts_fread_exact(dst, size, s->fp))
      return HTS_FALSE;
  } else if (size != 0)
    memcpy(dst, s->buf + s->pos, size);
  s->pos += size;
  return HTS_TRUE;
}

static hts_boolean back_data_serialize(back_sink *s, hts_span data) {
  return back_sink_put(s, &data.len, sizeof(data.len)) &&
         (data.len == 0 || back_sink_put(s, data.p, data.len));
}

static hts_boolean back_string_serialize(back_sink *s, const char *str) {
  size_t size = (str != NULL) ? (strlen(str) + 1) : 0;

  return back_data_serialize(s, hts_span_at(str, size));
}

/* Stores the buffer through a void *, never the caller's own pointer type,
   and sets it on the error paths too so the caller can free it. */
static hts_boolean back_data_unserialize(back_source *s, void **str,
                                         size_t *size) {
  *str = NULL;
  if (back_source_get(s, size, sizeof(*size))) {
    if (*size == 0)             /* serialized NULL ptr */
      return HTS_TRUE;
    if (*size > s->len - s->pos)
      return HTS_FALSE;
    *str = malloct(*size + 1);
    if (*str == NULL)
      return HTS_FALSE;
    ((char *) *str)[*size] = 0; /* guard byte */
    return back_source_get(s, *str, *size);
  }
  return HTS_FALSE;
}

static hts_boolean back_string_unserialize(back_source *s, char **str) {
  size_t dummy;
  void *data;
  const hts_boolean ok = back_data_unserialize(s, &data, &dummy);

  *str = (char *) data;
  return ok;
}

/* String fields in struct order. A record is sizeof(lien_back), then the
   struct with each of these fields replaced by its length and used bytes. */
#define BACK_SPOOL_STR(f) {offsetof(lien_back, f), sizeof(((lien_back *) 0)->f)}

static const struct {
  size_t offset;
  size_t size;
} back_spool_strings[] = {
    BACK_SPOOL_STR(url_adr),        BACK_SPOOL_STR(url_fil),
    BACK_SPOOL_STR(url_sav),        BACK_SPOOL_STR(referer_adr),
    BACK_SPOOL_STR(referer_fil),    BACK_SPOOL_STR(location_buffer),
    BACK_SPOOL_STR(tmpfile_buffer), BACK_SPOOL_STR(send_too),
    BACK_SPOOL_STR(r.msg),          BACK_SPOOL_STR(r.contenttype),
    BACK_SPOOL_STR(r.charset),      BACK_SPOOL_STR(r.contentencoding),
    BACK_SPOOL_STR(r.lastmodified), BACK_SPOOL_STR(r.etag),
    BACK_SPOOL_STR(r.cdispo),       BACK_SPOOL_STR(info)};

#undef BACK_SPOOL_STR

#define BACK_SPOOL_NSTR                                                        \
  (sizeof(back_spool_strings) / sizeof(back_spool_strings[0]))

/* Spools one slot for this run only, so it may hold pointers. */
static hts_boolean back_record_write(back_sink *s, const lien_back *src) {
  const char *const base = (const char *) src;
  const size_t whole = sizeof(lien_back);
  size_t lens[BACK_SPOOL_NSTR];
  size_t at = 0;
  size_t i;

  /* an unterminated field is refused before anything is written */
  for (i = 0; i < BACK_SPOOL_NSTR; i++) {
    const char *const field = base + back_spool_strings[i].offset;
    const char *const end = memchr(field, '\0', back_spool_strings[i].size);

    if (end == NULL)
      return HTS_FALSE;
    lens[i] = (size_t) (end - field);
  }
  if (!back_sink_put(s, &whole, sizeof(whole)))
    return HTS_FALSE;
  for (i = 0; i < BACK_SPOOL_NSTR; i++) {
    const size_t off = back_spool_strings[i].offset;

    if (off < at) /* the table is out of struct order */
      return HTS_FALSE;
    if ((off != at && !back_sink_put(s, base + at, off - at)) ||
        !back_data_serialize(s, hts_span_at(base + off, lens[i])))
      return HTS_FALSE;
    at = off + back_spool_strings[i].size;
  }
  if (!back_sink_put(s, base + at, whole - at))
    return HTS_FALSE;
  return back_data_serialize(s, hts_blk_body(&src->r)) &&
         back_string_serialize(s, src->r.headers) &&
         (s->fp == NULL || fflush(s->fp) == 0);
}

hts_boolean back_serialize(FILE *fp, const lien_back *src) {
  back_sink s;

  memset(&s, 0, sizeof(s));
  s.fp = fp;
  return back_record_write(&s, src);
}

/* Reads one string field into its fixed slot. A length with no room for the
   terminator is refused, not clipped. */
static hts_boolean back_field_unserialize(back_source *s, hts_buf dst) {
  size_t len;

  if (!back_source_get(s, &len, sizeof(len)) || len >= dst.size)
    return HTS_FALSE;
  if (len != 0 && !back_source_get(s, dst.p, len))
    return HTS_FALSE;
  dst.p[len] = '\0';
  return HTS_TRUE;
}

static hts_boolean back_record_unserialize(back_source *s, lien_back *dst) {
  char *const base = (char *) dst;
  size_t at = 0;
  size_t i;

  for (i = 0; i < BACK_SPOOL_NSTR; i++) {
    const size_t off = back_spool_strings[i].offset;

    if ((off != at && !back_source_get(s, base + at, off - at)) ||
        !back_field_unserialize(
            s, hts_buf_at(base + off, back_spool_strings[i].size)))
      return HTS_FALSE;
    at = off + back_spool_strings[i].size;
  }
  return back_source_get(s, base + at, sizeof(lien_back) - at);
}

static hts_boolean back_record_read(back_source *s, lien_back **dst) {
  size_t size;

  *dst = NULL;
  errno = 0;
  if (!back_source_get(s, &size, sizeof(size)) || size != sizeof(lien_back))
    return HTS_FALSE;
  *dst = calloct(1, sizeof(lien_back));
  if (*dst == NULL)
    return HTS_FALSE;
  if (back_record_unserialize(s, *dst)) {
    (*dst)->tmpfile = NULL;
    (*dst)->chunk_adr = NULL;
    (*dst)->r.adr = NULL;
    (*dst)->r.out = NULL;
    (*dst)->r.warc_reqhdr = NULL;
    (*dst)->r.warc_resphdr = NULL;
    (*dst)->r.warc_rawpath = NULL;
    (*dst)->r.warc_truncated = 0;
    (*dst)->r.location = (*dst)->location_buffer;
    (*dst)->r.fp = NULL;
    (*dst)->r.soc = INVALID_SOCKET;
#if HTS_USEOPENSSL
    (*dst)->r.ssl_con = NULL;
#endif
    (*dst)->r.headers = NULL;
    /* stored addresses are stale, and a ready slot sends no request */
    memset(&(*dst)->r.req, 0, sizeof((*dst)->r.req));
    {
      void *adr;
      const hts_boolean adr_ok = back_data_unserialize(s, &adr, &size);

      (*dst)->r.adr = (char *) adr;
      if (adr_ok) {
        /* A bodyless slot already wrote its bytes to url_sav (FTP, direct to
           disk); zeroing r.size makes the writer blank that file (#797). */
        if ((*dst)->r.adr != NULL)
          (*dst)->r.size = size;
        if (back_string_unserialize(s, &(*dst)->r.headers))
          return HTS_TRUE;
        if ((*dst)->r.headers != NULL)
          freet((*dst)->r.headers);
      }
    }
    if ((*dst)->r.adr != NULL)
      freet((*dst)->r.adr);
  }
  freet(*dst);
  *dst = NULL;
  return HTS_FALSE;
}

hts_boolean back_unserialize(FILE *fp, lien_back **dst) {
  const LLint size = fpsize(fp);
  const LLint pos = ftello(fp);
  back_source s;

  memset(&s, 0, sizeof(s));
  s.fp = fp;
  s.len = size >= 0 && pos >= 0 && pos <= size &&
                  (uint64_t) (size - pos) <= SIZE_MAX
              ? (size_t) (size - pos)
              : 0;
  return back_record_read(&s, dst);
}

/* Builds the slot's spool record in one allocation, which the caller frees
   with freet(). Returns NULL on failure. */
static back_spooled *back_spool_record(const lien_back *back) {
  back_sink s;
  void *mem;
  void *fit;
  back_spooled *rec;
  size_t len;

  memset(&s, 0, sizeof(s));
  if (!TypedArrayReserve(s.buf, BACK_SPOOLED_HEAD + 4096))
    return NULL;
  memset(TypedArrayPtr(s.buf), 0, BACK_SPOOLED_HEAD); /* the caller fills it */
  TypedArraySize(s.buf) = BACK_SPOOLED_HEAD;
  if (!back_record_write(&s, back)) {
    TypedArrayFree(s.buf);
    return NULL;
  }
  len = TypedArraySize(s.buf);
  mem = TypedArrayPtr(s.buf);
  if (len < TypedArrayCapa(s.buf) && (fit = realloct(mem, len)) != NULL)
    mem = fit;
  rec = mem;
  rec->len = len - BACK_SPOOLED_HEAD;
  return rec;
}

/* --- the .ref resume state -------------------------------------------------

   Fields are little-endian fixed widths, because another machine may resume
   the mirror. Unwritten fields come back zeroed.
 */

/* A pre-3.50.2 file opens with a size_t sizeof(lien_back), which has a zero
   byte in its first eight on every host. The magic has none. */
HTS_STATIC_ASSERT(sizeof(lien_back) < 0x10000, ref_magic_unambiguous);

static hts_boolean ref_put_u32(FILE *fp, uint32_t v) {
  unsigned char b[4];

  b[0] = (unsigned char) (v & 0xff);
  b[1] = (unsigned char) ((v >> 8) & 0xff);
  b[2] = (unsigned char) ((v >> 16) & 0xff);
  b[3] = (unsigned char) ((v >> 24) & 0xff);
  return hts_fwrite_exact(b, sizeof(b), fp);
}

static hts_boolean ref_put_u64(FILE *fp, uint64_t v) {
  unsigned char b[8];
  int i;

  for (i = 0; i < 8; i++)
    b[i] = (unsigned char) ((v >> (8 * i)) & 0xff);
  return hts_fwrite_exact(b, sizeof(b), fp);
}

static hts_boolean ref_get_u32(FILE *fp, uint32_t *v) {
  unsigned char b[4];

  if (!hts_fread_exact(b, sizeof(b), fp))
    return HTS_FALSE;
  *v = (uint32_t) b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16) |
       ((uint32_t) b[3] << 24);
  return HTS_TRUE;
}

static hts_boolean ref_get_u64(FILE *fp, uint64_t *v) {
  unsigned char b[8];
  int i;

  if (!hts_fread_exact(b, sizeof(b), fp))
    return HTS_FALSE;
  *v = 0;
  for (i = 0; i < 8; i++)
    *v |= (uint64_t) b[i] << (8 * i);
  return HTS_TRUE;
}

static hts_boolean ref_put_int(FILE *fp, int v) {
  return ref_put_u32(fp, (uint32_t) v);
}

/* Decodes two's complement by hand, because a cast back is
   implementation-defined above the signed maximum. */
static hts_boolean ref_get_int(FILE *fp, int *v) {
  uint32_t u;

  if (!ref_get_u32(fp, &u))
    return HTS_FALSE;
  *v = u <= (uint32_t) INT32_MAX ? (int) u : -(int) (UINT32_MAX - u) - 1;
  return HTS_TRUE;
}

static hts_boolean ref_put_llint(FILE *fp, LLint v) {
  return ref_put_u64(fp, (uint64_t) v);
}

static hts_boolean ref_get_llint(FILE *fp, LLint *v) {
  uint64_t u;

  if (!ref_get_u64(fp, &u))
    return HTS_FALSE;
  *v =
      u <= (uint64_t) INT64_MAX ? (int64_t) u : -(int64_t) (UINT64_MAX - u) - 1;
  return HTS_TRUE;
}

/* A value outside the field's range is malformed, not something to truncate. */
static hts_boolean ref_get_short(FILE *fp, short int *v) {
  int i;

  if (!ref_get_int(fp, &i) || i < SHRT_MIN || i > SHRT_MAX)
    return HTS_FALSE;
  *v = (short int) i;
  return HTS_TRUE;
}

/* A NULL is written like an empty string; only the heap readers below tell the
   two apart, and they are the only fields where the difference matters. */
static hts_boolean ref_put_str(FILE *fp, const char *str) {
  const size_t len = str != NULL ? strlen(str) : 0;

  if (len > HTS_REF_MAX_STR)
    return HTS_FALSE;
  return ref_put_u32(fp, (uint32_t) len) &&
         (len == 0 || hts_fwrite_exact(str, len, fp));
}

/* Clips into a fixed destination rather than aborting: the bytes come off a
   file another build, or another machine, wrote. */
static hts_boolean ref_get_str(FILE *fp, hts_buf dst) {
  uint32_t len;
  size_t copied = 0;
  char chunk[1024];

  assertf(dst.size != 0);
  dst.p[0] = '\0';
  if (!ref_get_u32(fp, &len) || len > HTS_REF_MAX_STR)
    return HTS_FALSE;
  while (len != 0) {
    const size_t n =
        len < (uint32_t) sizeof(chunk) ? (size_t) len : sizeof(chunk);

    if (!hts_fread_exact(chunk, n, fp))
      return HTS_FALSE;
    len -= (uint32_t) n;
    if (copied < dst.size - 1) {
      const size_t room = dst.size - 1 - copied;
      const size_t take = n < room ? n : room;

      memcpy(dst.p + copied, chunk, take);
      copied += take;
    }
  }
  dst.p[copied] = '\0';
  return HTS_TRUE;
}

/* Charges n bytes against the file's remainder, refusing more than is left. */
static hts_boolean ref_take(uint64_t *left, uint64_t n) {
  if (n > *left)
    return HTS_FALSE;
  *left -= n;
  return HTS_TRUE;
}

static hts_boolean ref_get_heapstr(FILE *fp, uint64_t *left, char **dst) {
  uint32_t len;
  char *buf;

  *dst = NULL;
  if (!ref_get_u32(fp, &len) || !ref_take(left, 4) || len > HTS_REF_MAX_STR ||
      !ref_take(left, len))
    return HTS_FALSE;
  if (len == 0) /* a serialized NULL */
    return HTS_TRUE;
  buf = malloct((size_t) len + 1);
  if (buf == NULL)
    return HTS_FALSE;
  buf[len] = '\0'; /* guard byte */
  if (!hts_fread_exact(buf, (size_t) len, fp)) {
    freet(buf);
    return HTS_FALSE;
  }
  *dst = buf;
  return HTS_TRUE;
}

static hts_boolean ref_put_blob(FILE *fp, const void *data, uint64_t len) {
  if (len > HTS_REF_MAX_BLOB)
    return HTS_FALSE;
  return ref_put_u64(fp, len) &&
         (len == 0 || hts_fwrite_exact(data, (size_t) len, fp));
}

static hts_boolean ref_get_blob(FILE *fp, uint64_t *left, char **dst,
                                uint64_t *len) {
  uint64_t size;
  char *buf;

  *dst = NULL;
  *len = 0;
  if (!ref_get_u64(fp, &size) || !ref_take(left, 8))
    return HTS_FALSE;
  if (size == 0) /* a serialized NULL */
    return HTS_TRUE;
  /* the guard byte must not wrap the allocation on a 32-bit size_t */
  if (size > HTS_REF_MAX_BLOB || size > (uint64_t) (SIZE_MAX - 1) ||
      !ref_take(left, size))
    return HTS_FALSE;
  buf = malloct((size_t) size + 1);
  if (buf == NULL)
    return HTS_FALSE;
  buf[size] = '\0'; /* guard byte */
  if (!hts_fread_exact(buf, (size_t) size, fp)) {
    freet(buf);
    return HTS_FALSE;
  }
  *dst = buf;
  *len = size;
  return HTS_TRUE;
}

/* Fields the readers of a reference consume: what identifies the link, where
   its partial bytes are, and the response metadata a resumed request or a
   broken-cache read needs. */
static hts_boolean ref_put_record(FILE *fp, const lien_back *src) {
  const uint64_t body = hts_blk_body(&src->r).len;

  return hts_fwrite_exact(HTS_REF_MAGIC, HTS_REF_MAGIC_SIZE, fp) &&
         ref_put_u32(fp, HTS_REF_VERSION) && ref_put_str(fp, src->url_adr) &&
         ref_put_str(fp, src->url_fil) && ref_put_str(fp, src->url_sav) &&
         ref_put_str(fp, src->referer_adr) &&
         ref_put_str(fp, src->referer_fil) &&
         ref_put_str(fp, src->r.location) &&
         ref_put_int(fp, src->r.statuscode) &&
         ref_put_int(fp, src->r.notmodified) &&
         ref_put_int(fp, src->r.compressed) && ref_put_int(fp, src->r.empty) &&
         ref_put_llint(fp, src->r.size) &&
         ref_put_llint(fp, src->r.totalsize) &&
         ref_put_llint(fp, src->r.crange) &&
         ref_put_llint(fp, src->r.crange_start) &&
         ref_put_llint(fp, src->r.crange_end) && ref_put_str(fp, src->r.msg) &&
         ref_put_str(fp, src->r.contenttype) &&
         ref_put_str(fp, src->r.charset) &&
         ref_put_str(fp, src->r.contentencoding) &&
         ref_put_str(fp, src->r.lastmodified) && ref_put_str(fp, src->r.etag) &&
         ref_put_str(fp, src->r.cdispo) && ref_put_blob(fp, src->r.adr, body) &&
         ref_put_str(fp, src->r.headers);
}

/* Fills an entry whose in-memory scaffolding the caller already zeroed. */
static hts_boolean ref_get_record(FILE *fp, lien_back *dst) {
  char magic[HTS_REF_MAGIC_SIZE];
  uint32_t version;
  uint64_t body;
  uint64_t left;

  if (!hts_fread_exact(magic, sizeof(magic), fp) ||
      memcmp(magic, HTS_REF_MAGIC, HTS_REF_MAGIC_SIZE) != 0)
    return HTS_FALSE; /* a pre-3.50.2 blit, or not a reference */
  if (!ref_get_u32(fp, &version) || version != HTS_REF_VERSION)
    return HTS_FALSE;
  if (!ref_get_str(fp, HTS_BUF(dst->url_adr)) ||
      !ref_get_str(fp, HTS_BUF(dst->url_fil)) ||
      !ref_get_str(fp, HTS_BUF(dst->url_sav)) ||
      !ref_get_str(fp, HTS_BUF(dst->referer_adr)) ||
      !ref_get_str(fp, HTS_BUF(dst->referer_fil)) ||
      !ref_get_str(fp, HTS_BUF(dst->location_buffer)) ||
      !ref_get_int(fp, &dst->r.statuscode) ||
      !ref_get_short(fp, &dst->r.notmodified) ||
      !ref_get_short(fp, &dst->r.compressed) ||
      !ref_get_short(fp, &dst->r.empty) || !ref_get_llint(fp, &dst->r.size) ||
      !ref_get_llint(fp, &dst->r.totalsize) ||
      !ref_get_llint(fp, &dst->r.crange) ||
      !ref_get_llint(fp, &dst->r.crange_start) ||
      !ref_get_llint(fp, &dst->r.crange_end) ||
      !ref_get_str(fp, HTS_BUF(dst->r.msg)) ||
      !ref_get_str(fp, HTS_BUF(dst->r.contenttype)) ||
      !ref_get_str(fp, HTS_BUF(dst->r.charset)) ||
      !ref_get_str(fp, HTS_BUF(dst->r.contentencoding)) ||
      !ref_get_str(fp, HTS_BUF(dst->r.lastmodified)) ||
      !ref_get_str(fp, HTS_BUF(dst->r.etag)) ||
      !ref_get_str(fp, HTS_BUF(dst->r.cdispo)))
    return HTS_FALSE;
  /* A resume ref written before the engine refused these, or edited since */
  if (!hts_location_is_safe(dst->location_buffer))
    dst->location_buffer[0] = '\0';
  /* The heap fields cannot claim more bytes than the file still holds. */
  {
    const LLint size = fpsize(fp);
    const LLint pos = ftello(fp);

    if (size < 0 || pos < 0 || pos > size)
      return HTS_FALSE;
    left = (uint64_t) (size - pos);
  }
  if (!ref_get_blob(fp, &left, &dst->r.adr, &body))
    return HTS_FALSE;
  if (!ref_get_heapstr(fp, &left, &dst->r.headers)) {
    freet(dst->r.adr);
    return HTS_FALSE;
  }
  /* A bodyless slot already wrote its bytes to url_sav (FTP, direct to disk);
     zeroing r.size makes the writer blank that file (#797). */
  if (dst->r.adr != NULL)
    dst->r.size = (LLint) body;
  return HTS_TRUE;
}

/* Record the state an interrupted transfer resumes from. Note: utf-8 */
int back_serialize_ref(httrackp * opt, const lien_back * src) {
  const char *filename =
    url_savename_refname_fullpath(opt, src->url_adr, src->url_fil);
  FILE *fp;

  url_savename_refname_written(opt, filename);
  /* the record holds the URL and referer with their logins */
  fp = hts_fopen_private(filename, "wb");
  if (fp == NULL && MKDIR(hts_logpath(opt, CACHE_REFNAME)) == 0) {
    /* note: local filename */
    filename = url_savename_refname_fullpath(opt, src->url_adr, src->url_fil);
    fp = hts_fopen_private(filename, "wb");
  }
  if (fp != NULL) {
    const int ser = ref_put_record(fp, src) && fflush(fp) == 0 ? 0 : 1;

    fclose(fp);
    return ser;
  }
  return 1;
}

/* Read one back into a fresh entry the caller owns (back_clear_entry, then
   freet). Anything but a current record is refused, a pre-3.50.2 host-native
   blit included, and *dst stays NULL. */
int back_unserialize_ref(httrackp * opt, const char *adr, const char *fil,
                         lien_back ** dst) {
  const char *const filename = url_savename_refname_fullpath(opt, adr, fil);

  *dst = NULL;
  /* Skip the open when no ref can exist. */
  if (!url_savename_refname_may_exist(opt, filename))
    return 1;
  return back_unserialize_ref_path(opt, filename, dst);
}

static int back_unserialize_ref_path(httrackp *opt, const char *filename,
                                     lien_back **dst) {
  FILE *fp;
  lien_back *back;

  *dst = NULL;
  fp = FOPEN(filename, "rb");
  if (fp == NULL)
    return 1;
  back = calloct(1, sizeof(lien_back));
  if (back == NULL) {
    fclose(fp);
    return 1;
  }
  hts_init_htsblk(&back->r);
  back->r.location = back->location_buffer;
  errno = 0;
  if (!ref_get_record(fp, back)) {
    hts_log_print(opt, LOG_DEBUG, "Ignoring an unreadable resume reference %s",
                  filename);
    fclose(fp);
    back_clear_entry(back);
    freet(back);
    return 1;
  }
  fclose(fp);
  *dst = back;
  return 0;
}

// clear, or leave for keep-alive
void back_maydelete(httrackp *opt, cache_back *cache, struct_back *sback,
                    const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(p >= 0 && p < back_max);
  if (p >= 0 && p < back_max) { // on sait jamais..
    if (
         /* Keep-alive authorized by user */
         !opt->nokeepalive
         /* Socket currently is keep-alive! */
         && back[p].r.keep_alive
         /* Remaining authorized requests */
         && back[p].r.keep_alive_max > 1
         /* Known keep-alive start (security) */
         && back[p].ka_time_start
         /* We're on time */
         && time_local() < back[p].ka_time_start + back[p].r.keep_alive_t
         /* Connection delay must not exceed keep-alive timeout */
         && (opt->maxconn <= 0
             || (back[p].r.keep_alive_t > (1.0 / opt->maxconn)))
      ) {
      lien_back tmp;

      strcpybuff(tmp.url_adr, back[p].url_adr);
      tmp.ka_time_start = back[p].ka_time_start;
      if (back_letlive(opt, cache, sback, p)) {
        strcpybuff(back[p].url_adr, tmp.url_adr);
        back[p].ka_time_start = tmp.ka_time_start;
        back[p].status = STATUS_ALIVE;  // alive & waiting
        assertf(back[p].ka_time_start != 0);
        hts_log_print(opt, LOG_DEBUG,
                      "(Keep-Alive): successfully saved #%d (%s)",
                      back[p].r.debugid, adr_nologin(opt, back[p].url_adr));
        return;
      }
    }
    back_delete(opt, cache, sback, p);
  }
}

// clear, or leave for keep-alive
static void back_maydeletehttp(httrackp *opt, cache_back *cache,
                               struct_back *sback, const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  TStamp lt = 0;

  assertf(p >= 0 && p < back_max);
  if (back[p].r.soc != INVALID_SOCKET) {
    int q;

    if (back[p].r.soc != INVALID_SOCKET /* security check */ &&
        !statuscode_is_internal(back[p].r.statuscode) &&
        /* not yet supported (chunk trailers) */
        back[p].r.keep_alive_trailers == 0 &&
        /* Socket not in I/O error status */
        !back[p].r.is_file && !check_sockerror(back[p].r.soc) &&
        /* Keep-alive authorized by user */
        !opt->nokeepalive &&
        /* Socket currently is keep-alive! */
        back[p].r.keep_alive &&
        /* Remaining authorized requests */
        back[p].r.keep_alive_max > 1 &&
        /* Known keep-alive start (security) */
        back[p].ka_time_start &&
        /* We're on time */
        (lt = time_local()) < back[p].ka_time_start + back[p].r.keep_alive_t &&
        /* Connection delay must not exceed keep-alive timeout */
        (opt->maxconn <= 0 ||
         (back[p].r.keep_alive_t > (1.0 / opt->maxconn))) &&
        /* Available slot in backing */
        (q = back_search(opt, sback)) >= 0) {
      lien_back tmp;

      strcpybuff(tmp.url_adr, back[p].url_adr);
      tmp.ka_time_start = back[p].ka_time_start;
      deletehttp(&back[q].r);   // security check
      back_connxfr(&back[p].r, &back[q].r);     // transfer live connection settings from p to q
      back[q].ka_time_start = back[p].ka_time_start;    // refresh
      back[p].r.soc = INVALID_SOCKET;
      strcpybuff(back[q].url_adr, tmp.url_adr); // address
      back[q].ka_time_start = tmp.ka_time_start;
      back[q].status = STATUS_ALIVE;    // alive & waiting
      assertf(back[q].ka_time_start != 0);
      hts_log_print(opt, LOG_DEBUG,
                    "(Keep-Alive): successfully preserved #%d (%s)",
                    back[q].r.debugid, adr_nologin(opt, back[q].url_adr));
    } else {
      deletehttp(&back[p].r);
    }
  }
}

/* Is nothing waiting on this parked connection: no byte, close or error?
   Bytes there answer no request, and must not become the next reply. */
static hts_boolean back_live_is_idle(htsblk *r) {
#if HTS_USEOPENSSL
  if (r->ssl) {
    /* decrypted bytes may sit in OpenSSL, where select() cannot see them */
    sigpipe_mask m;
    hts_ssl_read_cap cap;
    char c;
    int ret, err;

    BIO *const rbio = SSL_get_rbio(r->ssl_con);
    const uint64_t wire = rbio != NULL ? (uint64_t) BIO_number_read(rbio) : 0;

    sigpipe_hold(&m);
    hts_ssl_read_cap_hold(&cap, r->ssl_con);
    ERR_clear_error(); // SSL_get_error() reads this thread's queue
    ret = SSL_peek(r->ssl_con, &c, 1);
    err = ret > 0 ? SSL_ERROR_NONE : SSL_get_error(r->ssl_con, ret);
    hts_ssl_read_cap_release(&cap);
    sigpipe_release(&m);
    if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE)
      return HTS_FALSE;
    /* the peek may have read part of a record it cannot decrypt yet */
    if (rbio != NULL && (uint64_t) BIO_number_read(rbio) != wire)
      return HTS_FALSE;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L &&                                   \
    (!defined(LIBRESSL_VERSION_NUMBER) ||                                      \
     LIBRESSL_VERSION_NUMBER >= 0x2070000fL)
    if (SSL_has_pending(r->ssl_con))
      return HTS_FALSE;
#endif
  }
#endif
  return !check_readinput(r);
}

/* attempt to attach a live connection to this slot */
static int back_trylive(httrackp *opt, cache_back *cache, struct_back *sback,
                        const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(p >= 0 && p < back_max);
  if (p >= 0 && back_status(&back[p]) != STATUS_ALIVE) { // we never know..
    int i;

    while ((i = back_searchlive(opt, sback, back[p].url_adr)) >= 0 && i != p &&
           !back_live_is_idle(&back[i].r)) {
      hts_log_print(opt, LOG_DEBUG,
                    "(Keep-Alive): live socket #%d (%s) closed (not idle)",
                    back[i].r.debugid, adr_nologin(opt, back[i].url_adr));
      back_delete(opt, cache, sback, i);
    }
    if (i >= 0 && i != p) {
      deletehttp(&back[p].r);   // security check
      back_connxfr(&back[i].r, &back[p].r);     // transfer live connection settings from i to p
      back[p].ka_time_start = back[i].ka_time_start;
      back_delete(opt, cache, sback, i);        // delete old slot
      back[p].status = STATUS_CONNECTING;       // ready to connect
      sback->connect_fallback[p].reused = HTS_TRUE;
      return 1;                 // success: will reuse live connection
    }
  }
  return 0;
}

/* See htsback.h. */
int back_searchlive(httrackp *opt, struct_back *sback,
                    const char *search_addr) {
  lien_back *const back = sback->lnk;
  int i;

  if (search_addr[0] == '\0')
    return -1;
  /* search for a live socket */
  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&back[i]) == STATUS_ALIVE) {
      /* same location (xxc: check also virtual hosts?) */
      if (hts_streq_ci(back[i].url_adr, search_addr)) {
#if HTS_USEOPENSSL
        // opened before --check-cert was turned on, so never verified
        if (opt->check_cert == HTS_TRUE && back[i].r.ssl_con != NULL &&
            (SSL_get_verify_mode(back[i].r.ssl_con) & SSL_VERIFY_PEER) == 0)
          continue;
#endif
        if (time_local() < back[i].ka_time_start + back[i].r.keep_alive_t) {
          return i;
        }
      }
    }
  }
  return -1;
}

/* Last transfer id handed out, process-wide so a later mirror never reuses
   one. */
static volatile int back_last_id = 0;

/* Forget how the last transfer of slot i ended. */
static void back_end_reset(struct_back *sback, int i) {
  sback->end[i].wrote = HTS_FALSE;
  sback->end[i].stop_reason = HTS_RUN_REASON_NONE;
  sback->end[i].cut_short = HTS_FALSE;
  sback->end[i].spilled = HTS_FALSE;
  sback->end[i].connect_failed = HTS_FALSE;
  sback->end[i].foreign_copy = HTS_FALSE;
  sback->end[i].copy_judged = HTS_FALSE;
  sback->end[i].disk_copy_foreign = HTS_FALSE;
}

/* Give slot i a new transfer id, so a cancel aimed at its last one misses. */
static void back_new_id(struct_back *sback, int i) {
  unsigned int id;

  /* 0 means no id, so skip it when the counter wraps */
  while ((id = (unsigned int) hts_increment_int(&back_last_id)) == 0)
    ;
  sback->ids[i] = id;
  sback->cancelled[i] = HTS_FALSE;
  sback->uncached[i] = HTS_FALSE;
  back_end_reset(sback, i);
}

int back_search_quick(struct_back * sback) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  int i;

  /* try to find an empty place */
  for(i = 0; i < back_max; i++) {
    if (back_status(&back[i]) == STATUS_FREE) {
      back_busy_mark(sback, i);
      back_new_id(sback, i);
      return i;
    }
  }

  /* oops, can't find a place */
  return -1;
}

int back_search(httrackp *opt, struct_back *sback) {
  lien_back *const back = sback->lnk;
  int i;

  /* try to find an empty place */
  if ((i = back_search_quick(sback)) != -1)
    return i;

  /* couldn't find an empty place, try to requisition a keep-alive place */
  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&back[i]) == STATUS_ALIVE) {
      lien_back *const back = sback->lnk;

      /* close this place */
      back_clear_entry(&back[i]);       /* Already finalized (this is the night of the living dead) */
      /*back_delete(opt,cache,sback, i); */
      back_new_id(sback, i);
      return i;
    }
  }

  /* oops, can't find a place */
  return -1;
}

/* Let go of slot p's pending resolve, if any. */
static void back_dns_drop(struct_back *sback, const int p) {
  hts_connect_fallback *const cf = &sback->connect_fallback[p];

  if (cf->dns_job != NULL) {
    hts_dns_job_release(cf->dns_job);
    cf->dns_job = NULL;
  }
}

void back_set_finished(httrackp *opt, struct_back *sback, const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(p >= 0 && p < back_max);
  if (p >= 0 && p < sback->count) {     // we never know..
    back_dns_drop(sback, p);
    /* status: finished (waiting to be validated) */
    back[p].status = STATUS_READY;      /* finished */
    /* close open r/w streams, if any */
    if (back[p].r.fp != NULL) {
      fclose(back[p].r.fp);
      back[p].r.fp = NULL;
    }
    if (back[p].r.out != NULL) {        // fermer fichier sortie
      const hts_boolean closed = fclose(back[p].r.out) == 0;

      back[p].r.out = NULL;
      if (!closed)
        back_report_write_failure(opt, &back[p]);
    }
    if (back[p].r.statuscode == STATUSCODE_ADDR_REFUSED)
      hts_link_refused(opt, 0, back[p].url_adr, back[p].url_fil,
                       HTS_REFUSAL_PRIVATE_ADDRESS, NULL);
    /* a GET follows a HEAD probe, unless it redirects */
    if (back[p].head_request != 1 || HTTP_IS_REDIRECT(back[p].r.statuscode))
      hts_control_fetched(opt, back[p].url_adr, back[p].url_fil,
                          back[p].r.statuscode, back[p].r.contenttype);
  }
}

void back_slot_attach(struct_back *sback, const int p, const int status,
                      const htsblk *r, const char *adr, const char *fil) {
  lien_back *const back = &sback->lnk[p];

  back->r = *r;
  back->r.location = back->location_buffer;
  back->status = status;
  back_busy_mark(sback, p);
  back->timeout = -1;
  back->rateout = -1;
  strcpybuff(back->url_adr, adr);
  strcpybuff(back->url_fil, fil);
  /* already probed: re-probing would resolve adr */
  sback->connect_fallback[p].addr_count = 1;
}

void back_slot_fail(httrackp *opt, struct_back *sback, const int p,
                    const int statuscode, const char *msg) {
  htsblk *const r = &sback->lnk[p].r;

  r->statuscode = statuscode;
  if (msg != NULL)
    htsblk_failf(r, "%s", msg);
  back_set_finished(opt, sback, p);
}

/* back_slot_fail() after deletehttp(), which frees ssl_con even on a closed
   socket, so sites that test soc first keep their own close. */
static void back_slot_close_fail(httrackp *opt, struct_back *sback, const int p,
                                 const int statuscode, const char *msg) {
  deletehttp(&sback->lnk[p].r);
  back_slot_fail(opt, sback, p, statuscode, msg);
}

/* Has slot p's socket connected before, kept alive or past its TLS handshake?
   Ask before the socket is closed. */
static hts_boolean back_was_connected(const struct_back *sback, const int p) {
  return sback->connect_fallback[p].reused
#if HTS_USEOPENSSL
         || sback->lnk[p].r.ssl_con != NULL
#endif
      ;
}

/* Fail slot p, out of addresses. A refused address keeps its status, and
   unanswered says the last connect failed before the peer accepted. */
static void back_connect_fail(httrackp *opt, struct_back *sback, const int p,
                              const hts_boolean unanswered) {
  const hts_boolean refused =
      sback->lnk[p].r.statuscode == STATUSCODE_ADDR_REFUSED;

  sback->end[p].connect_failed = !refused && unanswered;
  back_slot_close_fail(opt, sback, p,
                       refused ? STATUSCODE_ADDR_REFUSED : STATUSCODE_CONNERROR,
                       refused ? NULL : "Connect Error");
}

void back_slot_fail_nonfatal(httrackp *opt, struct_back *sback, const int p,
                             const char *fallback) {
  back_slot_close_fail(opt, sback, p, STATUSCODE_NON_FATAL,
                       strnotempty(sback->lnk[p].r.msg) ? NULL : fallback);
}

/* Refuse a transfer for its size. Close the socket first, or the chunk end
   path relabels it "Invalid chunk". */
static void back_set_too_big(httrackp *opt, struct_back *sback, const int p) {
  back_slot_close_fail(opt, sback, p, STATUSCODE_TOO_BIG,
                       sback->lnk[p].testmode ? "Test: File too big"
                                              : "File too big");
}

/* End redirect slot p without its body, over -m: its Location is the link. */
static void back_drop_redirect_body(httrackp *opt, struct_back *sback,
                                    const int p) {
  lien_back *const b = &sback->lnk[p];

  deletehttp(&b->r);
  deleteaddr(&b->r);
  b->r.size = b->r.totalsize = 0;
  b->chunk_blocksize = -1; // a chunked body ended here on purpose
  back_set_finished(opt, sback, p);
}

/* Closes slot i as excluded, without fetching the body, when a -mime: filter
   refuses type. Returns HTS_TRUE when it closed the slot. */
static hts_boolean back_exclude_mime(httrackp *opt, struct_back *sback, int i,
                                     const char *type) {
  lien_back *const back = sback->lnk;

  if (back[i].testmode || !strnotempty(type) ||
      hts_acceptmime(opt, -1, back[i].url_adr, back[i].url_fil, type) != 1)
    return HTS_FALSE;
  back_slot_close_fail(opt, sback, i, STATUSCODE_EXCLUDED,
                       "Excluded by MIME type filter");
  hts_log_print(opt, LOG_NOTICE, "File excluded by MIME type filter (%s): %s%s",
                type, adr_nologin(opt, back[i].url_adr), back[i].url_fil);
  return HTS_TRUE;
}

/* Does slot b revalidate a copy the previous mirror left under its name? */
static hts_boolean back_has_previous_copy(const lien_back *b) {
  return b->is_update && !b->testmode && b->range_req_size == 0 &&
         b->url_sav[0] != '\0' && fexist_utf8(b->url_sav);
}

/* Cached redirect hops followed to find a previous copy. */
#define BACK_PREVIOUS_COPY_HOPS 5

/* Does b's cached redirect chain end at a 200 saved under b's name? */
static hts_boolean back_redirect_target_copy(httrackp *opt, cache_back *cache,
                                             const lien_back *b) {
  char BIGSTK location[HTS_LOCATION_SIZE];
  char BIGSTK save[HTS_URLMAXSIZE * 2];
  lien_adrfil BIGSTK hop[2];
  const char *adr = b->url_adr, *fil = b->url_fil;
  int i;

  // b->is_update stays 0 here, because a cached redirect sends no validator
  if (!opt->is_update || b->testmode || b->range_req_size != 0 ||
      b->url_sav[0] == '\0' || !fexist_utf8(b->url_sav))
    return HTS_FALSE;
  // a loop runs out of hops
  for (i = 0; i <= BACK_PREVIOUS_COPY_HOPS; i++) {
    const htsblk r = cache_read_including_broken(
        opt, cache, adr, fil, HTS_BUF(save), HTS_BUF(location));

    if (r.statuscode == HTTP_OK)
      return i > 0 && strcmp(save, b->url_sav) == 0;
    if (i == BACK_PREVIOUS_COPY_HOPS || !HTTP_IS_REDIRECT(r.statuscode) ||
        !back_location_resolve(adr, fil, location, &hop[i % 2]))
      return HTS_FALSE;
    adr = hop[i % 2].adr;
    fil = hop[i % 2].fil;
  }
  return HTS_FALSE;
}

/* Is there a previous copy? A -%D0 placeholder asks the cache. */
static hts_boolean back_previous_copy(httrackp *opt, cache_back *cache,
                                      const lien_back *b, hts_buf where) {
  hts_buf_cpy(where, "");
  /* A stale placeholder left on disk by an earlier run is not the copy. */
  if (b->is_update && !b->testmode && b->range_req_size == 0 &&
      hts_placeholder_awaits_type(opt, b->url_sav)) {
    const htsblk r = cache_read_including_broken(
        opt, cache, b->url_adr, b->url_fil, where, hts_buf_none());

    if (r.statuscode == -1 || !fexist_utf8(where.p))
      hts_buf_cpy(where, "");
  } else if (back_has_previous_copy(b)) {
    hts_buf_cpy(where, b->url_sav);
  } else if (back_redirect_target_copy(opt, cache, b)) {
    hts_buf_cpy(where, b->url_sav);
  }
  return where.p[0] != '\0';
}

/* Replaces the previous copy of a refused update with a page to the live URL,
   since the pages that link it keep its name (#2661). Only for an HTML name,
   because an image or a script cannot follow a stub. */
static void back_write_moved_page(httrackp *opt, const lien_back *b) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  const char *const adr = b->url_adr;
  const char *const aut = strstr(adr, "//");
  const char *const dot = hts_path_ext_dot(b->url_sav, "/");
  char *page;

  if (!back_has_previous_copy(b) || dot == NULL ||
      ishtml_ext(hts_span_of(dot + 1)) != 1)
    return;
  if (link_has_authority(adr) && aut != NULL)
    hts_buf_printf_clip(HTS_BUF(url), "%.*s%s%s%s", (int) (aut - adr) + 2, adr,
                        jump_identification_const(adr),
                        b->url_fil[0] != '/' ? "/" : "", b->url_fil);
  else
    hts_buf_printf_clip(HTS_BUF(url), "http://%s%s%s",
                        jump_identification_const(adr),
                        b->url_fil[0] != '/' ? "/" : "", b->url_fil);
  page = hts_moved_page_to(url);
  if (page == NULL)
    return;
  /* before the write, so the change report hashes the previous copy */
  file_notify(opt, b->url_adr, b->url_fil, b->url_sav, 1, 1, 0);
  if (filesave(opt, hts_span_of(page), b->url_sav, b->url_adr, b->url_fil) ==
      0) {
    hts_log_print(opt, LOG_NOTICE, "Wrote a moved page to the live URL at %s",
                  b->url_sav);
  } else {
    hts_owned_withdraw(opt, b->url_sav);
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "Unable to save file %s",
                  b->url_sav);
  }
  freet(page);
}

/* Runs back_exclude_mime() on the cached copy's type. When it closes the slot,
   it also copies that type to r.contenttype for the delayed name. */
static hts_boolean back_exclude_cached_mime(httrackp *opt, cache_back *cache,
                                            struct_back *sback, int i) {
  lien_back *const back = sback->lnk;
  htsblk cached;

  if (back[i].testmode)
    return HTS_FALSE;
  cached = cache_read(opt, cache, back[i].url_adr, back[i].url_fil, NULL,
                      hts_buf_none()); // headers only
  if (!HTTP_IS_OK(cached.statuscode) ||
      !back_exclude_mime(opt, sback, i, cached.contenttype))
    return HTS_FALSE;
  /* keep the type, as a refused 200 does, for the delayed name */
  strcpybuff(back[i].r.contenttype, cached.contenttype);
  return HTS_TRUE;
}

/* Set the lock state of slot p: 0, 1 (locked) or BACK_PINNED. */
static void back_set_lock(struct_back *sback, const int p, const int state) {
  assertf(p >= 0 && p < sback->count);
  if (p >= 0 && p < sback->count)
    sback->lnk[p].locked = state;
}

void back_set_locked(struct_back *sback, const int p) {
  back_set_lock(sback, p, 1);
}

/* See htsback.h. back_set_unlocked() releases it. */
void back_set_pinned(struct_back *sback, const int p) {
  back_set_lock(sback, p, BACK_PINNED);
}

void back_set_unlocked(struct_back *sback, const int p) {
  back_set_lock(sback, p, 0);
}

static hts_boolean back_flush_output(httrackp *opt, cache_back *cache,
                                     struct_back *sback, const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(p >= 0 && p < back_max);
  if (p >= 0 && p < sback->count) {     // on sait jamais..
    /* close input file */
    if (back[p].r.fp != NULL) {
      fclose(back[p].r.fp);
      back[p].r.fp = NULL;
    }
    /* fichier de sortie */
    if (back[p].r.out != NULL) {        // fermer fichier sortie
      const hts_boolean closed = fclose(back[p].r.out) == 0;

      back[p].r.out = NULL;
      if (!closed)
        back_report_write_failure(opt, &back[p]);
    }
    /* set file time */
    if (back[p].r.is_write) {
      if (strnotempty(back[p].url_sav) && strnotempty(back[p].r.lastmodified))
        hts_stamp_filetime(opt, back[p].url_sav, back[p].r.lastmodified);
      /* executer commande utilisateur après chargement du fichier */
      //xx usercommand(opt,0,NULL,back[p].url_sav, back[p].url_adr, back[p].url_fil);
      back[p].r.is_write = 0;
    }
    return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* See htsback.h. */
void back_delayed_drop_stale(httrackp *opt, const lien_back *back,
                             const char *newname) {
  if (!IS_DELAYED_EXT(back->url_sav) || strcmp(back->url_sav, newname) == 0 ||
      back->r.is_write)
    return;
  /* finalized: back_finalize reloaded a small page this run wrote */
  if ((!opt->html_tree_new || back->finalized) && UNLINK(back->url_sav) == 0)
    hts_log_print(opt, LOG_DEBUG, "removed a stale placeholder %s",
                  back->url_sav);
}

/* See htsback.h. */
void back_delayed_move_previous(httrackp *opt, cache_back *cache,
                                const lien_back *back, const char *newname) {
  char BIGSTK prev[HTS_URLMAXSIZE * 2];

  if (!back->r.notmodified ||
      !hts_placeholder_awaits_type(opt, back->url_sav) ||
      !fexist_utf8(back->url_sav))
    return;
  cache_read_including_broken(opt, cache, back->url_adr, back->url_fil,
                              HTS_BUF(prev), hts_buf_none());
  /* Defensive: back_kept_copy_blocked() already sent this request without a
     revalidation, so no 304 reaches here for a blocked copy. */
  if (prev[0] == '\0' || !hts_kept_may_move(opt, prev, newname) ||
      !hts_move_kept(opt, back->url_sav, newname))
    return;
  filenote(&opt->state.strc, newname, NULL);
  file_notify(opt, back->url_adr, back->url_fil, newname, 0, 0, 1);
}

/* See htsback.h. */
hts_boolean back_delayed_settled_empty(const lien_back *back) {
  return back_status(back) == STATUS_READY &&
         back->r.statuscode == STATUSCODE_INVALID && back->r.adr == NULL;
}

// effacer entrée
/* Discard a cancelled mid-write .delayed placeholder (unusable across runs). */
void back_delayed_discard(httrackp *opt, lien_back *back) {
  back_close_out(back);
  back->r.is_write = 0;
  if (opt != NULL)
    (void) !url_savename_refname_remove(opt, back->url_adr, back->url_fil);
  (void) UNLINK(back->url_sav);
}

void back_delete(httrackp *opt, cache_back *cache, struct_back *sback,
                 const int p) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(p >= 0 && p < back_max);
  if (p >= 0 && p < sback->count) {     // on sait jamais..
    /* Drop a .delayed placeholder, but keep a real partial for --continue. */
    if (back[p].r.is_write && IS_DELAYED_EXT(back[p].url_sav) &&
        (back_status(&back[p]) != STATUS_READY ||
         !statuscode_is_http(back[p].r.statuscode))) {
      back_delayed_discard(opt, &back[p]);
    }

    // Finalize
    if (!back[p].finalized) {
      if ((back_status(&back[p]) == STATUS_READY) // ready
          && (!back[p].testmode)                  // not test mode
          && statuscode_is_http(back[p].r.statuscode)) {
        hts_log_print(opt, LOG_DEBUG,
                      "File '%s%s' -> %s not yet saved in cache - saving now",
                      adr_nologin(opt, back[p].url_adr), back[p].url_fil,
                      back[p].url_sav);
      }
      if (cache != NULL) {
        back_finalize(opt, cache, sback, p);
      }
    }
    back[p].finalized = 0;

    // flush output buffers
    (void) back_flush_output(opt, cache, sback, p);

    back_dns_drop(sback, p);
    back_clear_entry(&back[p]);
  }
}

/* the entry is available again */
static void back_set_free(lien_back * back) {
  back->locked = 0;
  back->status = STATUS_FREE;
}

void back_clear_entry(lien_back *back) {
  if (back != NULL) {
    if (back->r.soc != INVALID_SOCKET) {
      deletehttp(&back->r);
      back->r.soc = INVALID_SOCKET;
    }

    back_free_response(&back->r);
    if (back->chunk_adr != NULL) {
      freet(back->chunk_adr);
      back->chunk_adr = NULL;
      back->chunk_size = 0;
      back->chunk_blocksize = 0;
      back->is_chunk = 0;
    }
    // only for security
    if (back->tmpfile && back->tmpfile[0] != '\0') {
      (void) UNLINK(back->tmpfile);
      back_tmpdir_drop(back->tmpfile);
      back->tmpfile = NULL;
    }
    memset(back, 0, sizeof(lien_back));
    back->r.soc = INVALID_SOCKET;
    back->r.location = back->location_buffer;

    back_set_free(back);
  }
}

// ajouter un lien en backing
int back_add_if_not_exists(struct_back *sback, httrackp *opt, cache_back *cache,
                           const char *adr, const char *fil, const char *save,
                           const char *referer_adr, const char *referer_fil,
                           int test, const hts_fetch_meta *fetch) {
  back_clean(opt, cache, sback);        /* first cleanup the backlog to ensure that we have some entry left */
  if (!back_exist(sback, opt, adr, fil, save)) {
    return back_add(sback, opt, cache, adr, fil, save, referer_adr, referer_fil,
                    test, HTS_FALSE, HTS_FALSE, fetch);
  }
  return 0;
}

/* Open slot p's connection, or its local file, and set its status. */
static void back_open(httrackp *opt, struct_back *sback, const int p) {
  lien_back *const back = &sback->lnk[p];
  const T_SOC soc = http_xfopen(opt, back->url_adr, back->url_fil, &back->r);

  if (soc == INVALID_SOCKET) {
    /* only a connect() that failed at once leaves this status */
    sback->end[p].connect_failed = back->r.statuscode == STATUSCODE_CONNERROR;
    back_set_finished(opt, sback, p);
  } else if (!back->r.is_file) {
    back->status = STATUS_CONNECTING;
  } else {
    back->status = 1; // file
  }
}

/* Park slot p in STATUS_WAIT_DNS while a worker resolves the host it will
   connect to, so other slots go on. HTS_FALSE when the DNS cache answers or
   no worker starts, and the caller connects at once. */
static hts_boolean back_dns_defer(httrackp *opt, struct_back *sback,
                                  const int p) {
  lien_back *const back = sback->lnk;
  // the proxy resolves the origin, so resolve the proxy
  const char *const host =
      back[p].r.req.proxy.active ? back[p].r.req.proxy.name : back[p].url_adr;
  hts_dns_job *job = NULL;
  int i;

  if (host == NULL || strcmp(back[p].url_adr, "file://") == 0 ||
      hts_dns_cached(opt, host))
    return HTS_FALSE;
  BACK_FOR_EACH_BUSY(sback, i) { // one resolve per host
    hts_dns_job *const other = sback->connect_fallback[i].dns_job;

    if (i != p && other != NULL && hts_dns_job_is(other, host)) {
      job = hts_dns_job_ref(other);
      break;
    }
  }
  if (job == NULL && (job = hts_dns_start(opt, host)) == NULL)
    return HTS_FALSE;
  sback->connect_fallback[p].dns_job = job;
  sback->connect_fallback[p].dns_deadline =
      opt->timeout > 0 ? hts_mono_add_s(hts_mono_now(), opt->timeout)
                       : hts_mono_never();
  back[p].status = STATUS_WAIT_DNS;
  return HTS_TRUE;
}

/* Reopen slot i on a fresh connection when its kept-alive socket died before
   any answer byte. A server may close an idle connection at any time, so this
   is no error and spends no retry. A POST is never sent twice. */
static hts_boolean back_reconnect_reused(httrackp *opt, struct_back *sback,
                                         int i) {
  lien_back *const back = sback->lnk;
  hts_connect_fallback *const cf = &sback->connect_fallback[i];

  /* r.size counts header bytes a failed read may have kept */
  if (!cf->reused || back[i].r.size > 0 ||
      strstr(back[i].url_fil, POSTTOK) != NULL)
    return HTS_FALSE;
  hts_log_print(opt, LOG_DEBUG,
                "(Keep-Alive): live socket #%d closed before answering %s%s, "
                "reconnecting",
                back[i].r.debugid, adr_nologin(opt, back[i].url_adr),
                back[i].url_fil);
  deletehttp(&back[i].r);
  deleteaddr(&back[i].r);
  back[i].r.keep_alive = HTS_FALSE;
  back[i].r.statuscode = STATUSCODE_INVALID;
  back[i].r.msg[0] = '\0';
  cf->reused = HTS_FALSE;
  cf->addr_index = 0;
  cf->addr_count = -1;
  cf->addr_first = 0;
  if (back[i].timeout > 0)
    back_timeout_refresh(sback, i);
  if (!back_dns_defer(opt, sback, i))
    back_open(opt, sback, i);
  return HTS_TRUE;
}

/* Connect slot p once its resolve is answered and the connect pacing allows,
   or fail it. *budget is the connects this pass may still open, -1 until the
   pacing is asked, as back_fill() asks it once per call. */
static void back_dns_poll(httrackp *opt, struct_back *sback, const int p,
                          int *budget) {
  lien_back *const back = &sback->lnk[p];
  hts_connect_fallback *const cf = &sback->connect_fallback[p];
  hts_dns_result dns;
  // no job left: resolved, and waiting for the pacing
  const int count =
      cf->dns_job != NULL ? hts_dns_poll(opt, cf->dns_job, &dns) : 1;

  if (count > 0) {
    back_dns_drop(sback, p);
    if (*budget < 0) {
      const hts_boolean may_wait = !hts_load_acquire_int(&opt->state.stop);

      // Retry-After may have been set after this slot was admitted
      if (may_wait && sback->retry_after_until > 0) {
        if (mtime_local() < sback->retry_after_until)
          *budget = 0;
        else
          sback->retry_after_until = 0;
      }
      if (*budget < 0)
        *budget = hts_connect_pace(opt, opt->maxsoc, may_wait);
    }
    if (*budget == 0)
      return;
    (*budget)--;
    if (back->timeout > 0) // the connect gets the full timeout
      back_timeout_refresh(sback, p);
    back_open(opt, sback, p);
    return;
  }
  if (count == HTS_DNS_PENDING &&
      hts_mono_before(hts_mono_now(), cf->dns_deadline))
    return;
  if (count == HTS_DNS_PENDING) {
    memset(&dns, 0, sizeof(dns));
    dns.status = HTS_DNS_TIMEOUT;
  }
  back->r.statuscode = STATUSCODE_NON_FATAL;
  htsblk_failf(&back->r, HTS_DNS_FAIL_PREFIX "%s", hts_dns_strerror(&dns));
  back_set_finished(opt, sback, p);
}

/* Must a 304 leave this link's kept copy under its previous name? */
static hts_boolean back_kept_copy_blocked(httrackp *opt, cache_back *cache,
                                          const char *adr, const char *fil,
                                          const char *save) {
  char BIGSTK prev[HTS_URLMAXSIZE * 2];
  char BIGSTK location[HTS_LOCATION_SIZE];

  prev[0] = '\0';
  (void) cache_readex(opt, cache, adr, fil, NULL, HTS_BUF(location),
                      HTS_BUF(prev), 1);
  return strnotempty(prev) && !hts_kept_may_move(opt, prev, save);
}

/* Does the resume record of a URL other than adr fil, or than the source it
   replaced, name save? */
static hts_boolean back_ref_claims_other(httrackp *opt, cache_back *cache,
                                         const char *adr, const char *fil,
                                         const char *save) {
  char BIGSTK key[HTS_URLMAXSIZE * 2];
  char BIGSTK url[HTS_URLMAXSIZE * 4 + 2];
  void *claim = NULL;

  if (cache->prev_refs == NULL || !back_claim_key(HTS_BUF(key), save) ||
      !coucal_read_pvoid(cache->prev_refs, key, &claim))
    return HTS_FALSE;
  if (claim != NULL && back_claim_url(HTS_BUF(url), adr, fil) &&
      strcmp(claim, url) == 0)
    return HTS_FALSE;
  return !back_source_copy(opt, cache->prev_refs, save);
}

/* Would the cached answer of adr fil, read to save, take its body from a file
   that another URL's cut transfer may have written? Zip entries name whole
   files. */
static hts_boolean back_cached_body_foreign(httrackp *opt, cache_back *cache,
                                            const char *adr, const char *fil,
                                            const char *save) {
  char BIGSTK disk[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];

  if (cache->prev_refs == NULL || coucal_nitems(cache->prev_refs) == 0 ||
      !cache_body_on_disk(opt, cache, adr, fil, HTS_BUF(disk)))
    return HTS_FALSE;
  /* the reader falls back to save when the cached file is gone */
  return back_ref_claims_other(
      opt, cache, adr, fil,
      fexist_utf8(fconv(catbuff, sizeof(catbuff), disk)) ? disk : save);
}

int back_add(struct_back *sback, httrackp *opt, cache_back *cache,
             const char *adr, const char *fil, const char *save,
             const char *referer_adr, const char *referer_fil, int test,
             hts_boolean refetch_whole, hts_boolean disk_copy_foreign,
             const hts_fetch_meta *fetch) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  int p = 0;
  lien_back *itemback = NULL;
  back_copy_claim claim;    /* Who claims the file at save? */
  hts_boolean save_claimed; /* Does another URL claim the file at save? */

#if (defined(_DEBUG) || defined(DEBUG))
  if (!test && back_exist(sback, opt, adr, fil, save)) {
    int already_there = 0;

    hts_log_print(opt, LOG_ERROR, "error: back_add(%s,%s,%s) duplicate",
                  adr_nologin(opt, adr), fil, save);
  }
#endif

  // vérifier cohérence de adr et fil (non vide!)
  if (strnotempty(adr) == 0) {
    hts_log_print(opt, LOG_WARNING, "error: adr is empty for back_add");
    return -1;                  // erreur!
  }
  if (strnotempty(fil) == 0) {
    hts_log_print(opt, LOG_WARNING, "error: fil is empty for back_add");
    return -1;                  // erreur!
  }
  // FIN vérifier cohérence de adr et fil (non vide!)

  // stats
  opt->state.back_add_stats++;

  // rechercher emplacement
  back_clean(opt, cache, sback);
  if ((p = back_search(opt, sback)) >= 0) {
    back[p].send_too[0] = '\0'; // éventuels paramètres supplémentaires à transmettre au serveur

    // clear r
    if (back[p].r.soc != INVALID_SOCKET) {      /* we never know */
      deletehttp(&back[p].r);
    }
    hts_init_htsblk(&back[p].r);
    back[p].r.location = back[p].location_buffer;

    // créer entrée
    strcpybuff(back[p].url_adr, adr);
    strcpybuff(back[p].url_fil, fil);
    strcpybuff(back[p].url_sav, save);
    // copier referer si besoin
    strcpybuff(back[p].referer_adr, "");
    strcpybuff(back[p].referer_fil, "");
    if ((referer_adr) && (referer_fil)) {       // existe
      if ((strnotempty(referer_adr)) && (strnotempty(referer_fil))) {   // non vide
        if (strcmp(referer_adr, "file://")) {   // not file://
          if (strcmp(referer_adr, "primary")) { // not the start URLs' page
            strcpybuff(back[p].referer_adr, referer_adr);
            strcpybuff(back[p].referer_fil, referer_fil);
          }
        }
      }
    }
    // sav ne sert à rien pour le moment
    back[p].r.size = 0;         // rien n'a encore été chargé
    back[p].r.adr = NULL;       // pas de bloc de mémoire
    back[p].r.is_write = 0;     // à priori stockage en mémoire
    back[p].maxfile_html = opt->maxfile_html;
    back[p].maxfile_nonhtml = opt->maxfile_nonhtml;
    back[p].testmode = test;    // mode test?
    if (!opt->http10)           // option "forcer 1.0" désactivée
      back[p].http11 = 1;       // autoriser http/1.1
    back[p].head_request = 0;
    if (strcmp(back[p].url_sav, BACK_ADD_TEST) == 0)    // HEAD
      back[p].head_request = 1;
    else if (strcmp(back[p].url_sav, BACK_ADD_TEST2) == 0)      // test en GET
      back[p].head_request = 2; // test en get

    /* Forced whole refetch (#581): drop the stale temp-ref and skip the resume
       branches below, so a surviving partial can't Range-loop. */
    if (refetch_whole) {
      (void) !url_savename_refname_remove(opt, adr, fil);
    }

    /* a foreign file is neither resumed nor restored on failure; a
       placeholder is judged once it has its name */
    sback->end[p].copy_judged = !IS_DELAYED_EXT(save);
    /* defensive: no crawl gives a placeholder this hint today */
    sback->end[p].disk_copy_foreign = disk_copy_foreign;
    claim = !test && strnotempty(save) && sback->end[p].copy_judged &&
                    fexist_utf8(save)
                ? back_disk_copy_claim(opt, cache, adr, fil, save)
                : BACK_COPY_NONE;
    save_claimed = claim == BACK_COPY_OTHER;
    sback->end[p].foreign_copy = back_claim_foreign(claim, disk_copy_foreign);
    if (sback->end[p].foreign_copy)
      hts_log_print(opt, LOG_DEBUG, "%s may hold another URL's file: %s%s",
                    save, adr_nologin(opt, adr), fil);

    /* Stop requested - abort backing */
    /* For update mode: second check after cache lookup not to lose all previous cache data ! */
    if (hts_load_acquire_int(&opt->state.stop) && !opt->is_update) {
      back_stop_slot(opt, sback, p);
      back_note_cancel_refusal(opt, sback, adr, fil);
      return 0;
    }
    // test "fast header" cache ; that is, tests we did that lead to 3XX/4XX/5XX response codes
    if (cache->cached_tests != NULL) {
      const hts_buf key = OPT_GET_HTS_BUF(opt);
      intptr_t ptr = 0;

      if (cache_url_key(key, adr, fil) &&
          coucal_read(cache->cached_tests, key.p, &ptr)) {
        if (ptr != 0) {
          char *text = (char *) ptr;
          char *lf = strchr(text, '\n');
          int code = 0;

          if (sscanf(text, "%d", &code) == 1) { // got code
            back[p].r.statuscode = code;
            back[p].status = STATUS_READY;      // done
            if (lf != NULL && *lf != '\0') {    // got location ?
              // r.location aliases location_buffer (set above); write the array
              // so the bounded macro picks up its capacity.
              strcpybuff(back[p].location_buffer, lf + 1);
            }
            /* stored when first received; a probe or a .delayed redirect is
               dropped unnamed, so it must not be stored and logged again */
            if (test || (HTTP_IS_REDIRECT(code) && IS_DELAYED_EXT(save)))
              back[p].finalized = BACK_FINALIZED;
            return 0;
          }
        }
      }
    }
    // tester cache
    if ((strcmp(adr, "file://")) /* pas fichier */
        && ((!test) ||
            (cache->type == 1)) /* cache prioritaire, laisser passer en test! */
        &&
        ((strnotempty(save)) || (strcmp(fil, "/robots.txt") ==
                                 0))) { // si en test on ne doit pas utiliser le
                                        // cache sinon telescopage avec le 302..
      int hash_pos_return = 0;

      if (cache->hashtable) {
        char BIGSTK buff[CACHE_KEY_SIZE];
        size_t used = 0;

        /* a key too long for the table is just a miss */
        if (slcatprintfbuff(buff, sizeof(buff), &used, "%s%s", adr, fil)) {
          hash_pos_return = coucal_read(cache->hashtable, buff, NULL);
        }
      }

      sback->uncached[p] = hash_pos_return ? HTS_FALSE : HTS_TRUE;
      if (hash_pos_return) { // in cache, with data
        const int cache_is_prioritary =
            cache->type == 1 || hts_load_acquire_int(&opt->state.stop) != 0;
        /* neither served nor revalidated: that body is not this URL's */
        const hts_boolean foreign_body =
            !test && back_cached_body_foreign(opt, cache, adr, fil, save);

        if (foreign_body) {
          hts_log_print(opt, LOG_DEBUG, "%s may hold another URL's file: %s%s",
                        save, adr_nologin(opt, adr), fil);
        } else if (cache_is_prioritary) { // cache first: no If-Modified-Since
          /* refuse before the read writes the copy under SAVE */
          if (!test && back_exclude_cached_mime(opt, cache, sback, p))
            return 0;
          // read from the cache, which may also hold a 404 or a 302
          if (!test)
            back[p].r = cache_read(opt, cache, adr, fil, save,
                                   HTS_BUF(back[p].location_buffer));
          else
            back[p].r =
                cache_read(opt, cache, adr, fil, NULL,
                           HTS_BUF(back[p].location_buffer)); // headers only

          /* ensure correct location buffer set */
          back[p].r.location = back[p].location_buffer;

          /* a cached body over a size limit is dropped */
          if (back[p].r.statuscode != -1) { // the cache read succeeded
            if (back_headers_too_big(opt, &back[p], HTS_FALSE)) {
              back_set_finished(opt, sback, p);
              back[p].r.statuscode = STATUSCODE_TOO_BIG;
              if (!back[p].testmode)
                strcpybuff(back[p].r.msg, "Cached file skipped (too big)");
              else
                strcpybuff(back[p].r.msg,
                           "Test: Cached file skipped  (too big)");
              return 0;
            }
          }

          if (back[p].r.statuscode != -1 || IS_DELAYED_EXT(save)) {     // pas d'erreur de lecture ou test retardé
            if (!test) {
              hts_log_print(opt, LOG_DEBUG,
                            "File immediately loaded from cache: %s%s",
                            adr_nologin(opt, back[p].url_adr), back[p].url_fil);
            } else {
              hts_log_print(opt, LOG_DEBUG,
                            "File immediately tested from cache: %s%s",
                            adr_nologin(opt, back[p].url_adr), back[p].url_fil);
            }
            back[p].r.notmodified = 1;  // fichier non modifié
            // no request was sent at all, so this is never a server 304 (#839)
            back[p].r.warc_forced_notmodified = HTS_TRUE;
            back_set_finished(opt, sback, p);

            // finalize transfer
            if (!test) {
              if (statuscode_is_http(back[p].r.statuscode)) {
                hts_log_print(opt, LOG_TRACE, "finalizing in back_add");
                back_finalize(opt, cache, sback, p);
              }
            }

            return 0;
          } else {              // erreur
            // effacer r
            hts_init_htsblk(&back[p].r);
            back[p].r.location = back[p].location_buffer;
            // et continuer (chercher le fichier)
          }

        } else if (cache->type == 2 &&
                   !refetch_whole) { // cached: ask If-Modified-Since
          htsblk r;
          const hts_boolean cached = cache_header(opt, cache, adr, fil, &r);

          /* Is the cached length over a size limit? */
          if (back_size_refused(opt, &back[p], &r, r.totalsize,
                                BACK_SIZE_ALL)) {
            back_set_too_big(opt, sback, p);
            return 0;
          }

          /* a kept copy that cannot move to save is fetched again */
          if (cached && !back_kept_copy_blocked(opt, cache, adr, fil, save)) {
            if (r.statuscode == HTTP_OK) {      // only a 200 is revalidated
              if (strnotempty(r.etag)) {        // ETag (RFC2616)
                /*
                   - If both an entity tag and a Last-Modified value have been
                   provided by the origin server, SHOULD use both validators in
                   cache-conditional requests. This allows both HTTP/1.0 and
                   HTTP/1.1 caches to respond appropriately.
                 */
                /* etag and lastmodified come back out of the cache, so name
                   the capacity here rather than rely on their reader's clip */
                if (strnotempty(r.lastmodified))
                  slprintfbuff_clip(back[p].send_too, sizeof(back[p].send_too),
                                    "If-None-Match: %s\r\nIf-Modified-Since: "
                                    "%s\r\n",
                                    r.etag, r.lastmodified);
                else
                  slprintfbuff_clip(back[p].send_too, sizeof(back[p].send_too),
                                    "If-None-Match: %s\r\n", r.etag);
              } else if (strnotempty(r.lastmodified))
                slprintfbuff_clip(back[p].send_too, sizeof(back[p].send_too),
                                  "If-Modified-Since: %s\r\n", r.lastmodified);
              else if (strnotempty(cache->lastmodified))
                slprintfbuff_clip(back[p].send_too, sizeof(back[p].send_too),
                                  "If-Modified-Since: %s\r\n",
                                  cache->lastmodified);

              /* this is an update of a file */
              if (strnotempty(back[p].send_too))
                back[p].is_update = 1;
            }
          }
        }
      }
      /* Not in cache ; maybe in temporary cache ? Warning: non-movable
         "url_sav" (skipped on a forced whole refetch, #581) */
      else if (!refetch_whole &&
               back_unserialize_ref(opt, adr, fil, &itemback) == 0) {
        /* a ref naming another file says nothing of the one at save, nor
           does one that another URL's claim may have outlived */
        const hts_boolean same_file =
            strcmp(itemback->url_sav, save) == 0 && !save_claimed;
        const LLint file_size = same_file ? fsize_utf8(itemback->url_sav) : -1;

        sback->uncached[p] = !same_file;
        /* Found file on disk */
        if (file_size > 0) {
          char *const send_too = back[p].send_too;
          const size_t send_size = sizeof(back[p].send_too);
          size_t used = 0;

          send_too[0] = '\0';
          slcatprintfbuff_clip(send_too, send_size, &used,
                               "Range: bytes=" LLintP "-\r\n",
                               (LLint) file_size);
          /* add etag information */
          if (strnotempty(itemback->r.etag)) {
            slcatprintfbuff_clip(send_too, send_size, &used, "If-Match: %s\r\n",
                                 itemback->r.etag);
          }
          /* add date information */
          if (strnotempty(itemback->r.lastmodified)) {
            slcatprintfbuff_clip(send_too, send_size, &used,
                                 "If-Unmodified-Since: %s\r\n",
                                 itemback->r.lastmodified);
          }
          back[p].http11 = 1;   /* 1.1 */
          back[p].range_req_size = (LLint) file_size;
          back[p].is_update = 1; /* this is an update of a file */
          /* the resume record says an earlier run wrote this partial */
          hts_owned_note(opt, itemback->url_sav, HTS_OWNED_EARLIER);
          sback->end[p].foreign_copy = HTS_FALSE;
        } else {
          /* broken ; remove */
          (void) !url_savename_refname_remove(opt, adr, fil);
        }
        /* cleanup */
        back_clear_entry(itemback);     /* delete entry content */
        freet(itemback);        /* delete item */
        itemback = NULL;
      }
      /* Not in cache or temporary cache ; found on disk ? (hack)
         (skipped on a forced whole refetch, #581; a placeholder name is
         numbered per run, so a file under it is another run's) */
      else if (!refetch_whole && !sback->end[p].foreign_copy &&
               !IS_DELAYED_EXT(save) && fexist_utf8(save)) {
        const LLint sz = fsize_utf8(save);

        // Bon, là il est possible que le fichier ait été partiellement transféré
        // (s'il l'avait été en totalité il aurait été inscrit dans le cache ET existerait sur disque)
        // PAS de If-Modified-Since, on a pas connaissance des données à la date du cache
        // On demande juste les données restantes si le date est valide (206), tout sinon (200)
        if ((ishtml(opt, save) != 1) && (ishtml(opt, back[p].url_fil) != 1)) {  // NON HTML (liens changés!!)
          if (sz > 0) {         // Fichier non vide? (question bête, sinon on transfert tout!)
            char lastmodified[256];

            if (get_filetime_rfc822(save, HTS_BUF(lastmodified))) {
              hts_log_print(opt, LOG_DEBUG,
                            "File partially present (" LLintP " bytes): %s%s",
                            (LLint) sz, adr_nologin(opt, back[p].url_adr),
                            back[p].url_fil);

              slprintfbuff_clip(
                  back[p].send_too, sizeof(back[p].send_too),
                  "If-Unmodified-Since: %s\r\nRange: bytes=" LLintP "-\r\n",
                  lastmodified, (LLint) sz);
              back[p].http11 = 1;    // HTTP/1.1 header
              back[p].is_update = 1; /* this is an update of a file */
              back[p].range_req_size = sz;

            } else {
              hts_log_print(opt, LOG_NOTICE,
                            "File partially present (" LLintP
                            " bytes) retransferred due to lack of cache: %s%s",
                            (LLint) sz, adr_nologin(opt, back[p].url_adr),
                            back[p].url_fil);
              /* Sinon requête normale... */
              back[p].http11 = 0;
            }
          } else if (opt->norecatch) {  // tester norecatch
            filenote(&opt->state.strc, save, NULL);     // ne pas purger tout de même
            file_notify(opt, back[p].url_adr, back[p].url_fil, back[p].url_sav,
                        0, 0, back[p].r.notmodified);
            back_slot_fail(opt, sback, p, STATUSCODE_INVALID,
                           "Null-size file not recaught");
            return 0;
          }
        } else {
          hts_log_print(opt, LOG_NOTICE,
                        "HTML file (" LLintP
                        " bytes) retransferred due to lack of cache: %s%s",
                        (LLint) sz, adr_nologin(opt, back[p].url_adr),
                        back[p].url_fil);
          /* Sinon requête normale... */
          back[p].http11 = 0;
        }
      }
    }

    /* Stop requested - abort backing */
    if (hts_load_acquire_int(&opt->state.stop)) {
      back_stop_slot(opt, sback, p);
      back_note_cancel_refusal(opt, sback, adr, fil);
      return 0;
    }

    {
      /// htsblk r;   non directement dans la structure-réponse!

      // ouvrir liaison, envoyer requète
      // ne pas traiter ou recevoir l'en tête immédiatement
      hts_init_htsblk(&back[p].r);
      back[p].r.location = back[p].location_buffer;
      // fresh connect: address list not yet probed, start at the first
      sback->connect_fallback[p].addr_index = 0;
      sback->connect_fallback[p].addr_count = -1;
      sback->connect_fallback[p].addr_first = 0;
      sback->connect_fallback[p].reused = HTS_FALSE;
      /* A type probe carries no fetch metadata. */
      memset(&sback->fetch[p], 0, sizeof(sback->fetch[p]));
      if (fetch != NULL && !test) {
        sback->fetch[p] = *fetch;
        hts_fetch_through(opt, &sback->fetch[p], adr);
      }
      // -%b binds every connection, direct or proxied
      if (StringBuff(opt->proxy.bindhost) != NULL)
        back[p].r.req.proxy.bindhost = StringBuff(opt->proxy.bindhost);
      if ((back[p].r.req.proxy.active = opt->proxy.active)) {
        if (StringBuff(opt->proxy.name) != NULL)
          back[p].r.req.proxy.name = StringBuff(opt->proxy.name);
        back[p].r.req.proxy.port = opt->proxy.port;
      }
      back_slot_identity(opt, sback, p);
      // et http11
      back[p].r.req.http11 = back[p].http11;
      back[p].r.req.nocompression = opt->nocompression;
      // set here: hts_init_htsblk() above wiped the request
      back[p].r.req.range_used = back[p].range_req_size > 0;
      back[p].r.req.nokeepalive = opt->nokeepalive;

      // mode ftp, court-circuit!
      if (hts_starts_with_ci(back[p].url_adr, "ftp://")) {
        if (back[p].testmode) {
          hts_log_print(opt, LOG_DEBUG,
                        "error: forbidden test with ftp link for back_add");
          return -1;            // erreur pas de test permis
        }
        // the ftp client dials the origin itself: over socks that would bypass
        // the proxy, so fail the link rather than leak the connection (#563)
        if (back[p].r.req.proxy.active &&
            hts_proxy_is_socks(back[p].r.req.proxy.name)) {
          back_slot_fail(opt, sback, p, STATUSCODE_NON_FATAL,
                         "ftp:// is not supported over a SOCKS proxy");
          return 0;
        }
        // a worker thread connects directly
        if (hts_connects_direct(opt, back[p].url_adr)) {
          FTPDownloadStruct *str = calloct(1, sizeof(FTPDownloadStruct));
          if (str == NULL) {
            back_slot_fail(opt, sback, p, STATUSCODE_CONNERROR,
                           "Out of memory");
            return 0;
          }
          str->pBack = &back[p];
          str->pEnd = &sback->end[p];
          str->pOpt = opt;
          /* */
          back[p].status = STATUS_FTP_TRANSFER; // connexion ftp
          launch_ftp(str);
          return 0;
        }
        // a tunnel would carry the link and its login as http to the host
        if (hts_proxy_is_connect(back[p].r.req.proxy.name)) {
          back_slot_fail(opt, sback, p, STATUSCODE_NON_FATAL,
                         "ftp:// is not supported over a CONNECT proxy");
          return 0;
        }
      } else if (hts_starts_with_ci(back[p].url_adr, "https://")) {
#if HTS_USEOPENSSL
        back[p].r.ssl = 1; // let's rock
        back[p].r.ssl_con = NULL;
#else
        // Transferring it would mean a cleartext request to an https URL.
        back_slot_fail(opt, sback, p, STATUSCODE_NON_FATAL,
                       "https:// is not supported by this build");
        return 0;
#endif
      }

      if (!back_trylive(opt, cache, sback, p)) {
        if (!back_dns_defer(opt, sback, p))
          back_open(opt, sback, p);
      } else {
        hts_log_print(opt, LOG_DEBUG,
                      "(Keep-Alive): successfully linked #%d (for %s%s)",
                      back[p].r.debugid, adr_nologin(opt, back[p].url_adr),
                      back[p].url_fil);
      }

      if (opt->timeout > 0) {   // gestion du opt->timeout
        back[p].timeout = opt->timeout;
        back_timeout_refresh(sback, p);
      } else {
        back[p].timeout = -1;   // pas de gestion (default)
      }

      if (opt->rateout > 0) {   // gestion d'un taux minimum de transfert toléré
        back[p].rateout = opt->rateout;
        back[p].rateout_time = time_local();
      } else {
        back[p].rateout = -1;   // pas de gestion (default)
      }

      // Note: on charge les code-page erreurs (erreur 404, etc) dans le cas où
      // cela est rattrapable (exemple: 301,302 moved xxx -> refresh sur la
      // page!)
    }

    // note: si il y a erreur (404,etc) status=2 (terminé/échec) mais
    // le lien est considéré comme traité

    return 0;
  } else {
    if (opt->log != NULL) {
      hts_log_print(opt, LOG_WARNING,
                    "error: no space left in stack for back_add");
      if (hts_log_once(opt, HTS_LOGGED_BACK_FULL)) {
        int i;

        hts_log_print(opt, LOG_WARNING, "debug: DUMPING %d BLOCKS", back_max);
        /* OUTPUT FULL DEBUG INFORMATION THE FIRST TIME WE SEE THIS VERY ANNOYING BUG,
           HOPING THAT SOME USER REPORT WILL QUICKLY SOLVE THIS PROBLEM :p */
        for(i = 0; i < back_max; i++) {
          if (back_status(&back[i]) != STATUS_FREE) {
            hts_boolean may_clean = slot_can_be_cleaned(&back[i]);
            hts_boolean may_finalize =
                may_clean && slot_can_be_finalized(opt, &back[i]);
            hts_boolean may_serialize = slot_can_be_cached_on_disk(&back[i]);

            hts_log_print(
                opt, LOG_DEBUG,
                "back[%03d]: may_clean=%d, may_finalize_disk=%d, "
                "may_serialize=%d:" LF "\t"
                "finalized(%d), status(%d), locked(%d), delayed(%d), "
                "test(%d), " LF "\t"
                "statuscode(%d), size(%d), is_write(%d), may_hypertext(%d), " LF
                "\t"
                "contenttype(%s), url(%s%s), save(%s)",
                i, may_clean, may_finalize, may_serialize, back[i].finalized,
                back_status(&back[i]), back[i].locked,
                IS_DELAYED_EXT(back[i].url_sav), back[i].testmode,
                back[i].r.statuscode,
                (int) hts_load_relaxed_llint(&back[i].r.size),
                back[i].r.is_write,
                may_be_hypertext_mime(opt, back[i].r.contenttype,
                                      back[i].url_fil),
                /* */
                back[i].r.contenttype, adr_nologin(opt, back[i].url_adr),
                back[i].url_fil, back[i].url_sav);
          }
        }
      }
    }
    return -1;                  // plus de place
  }
}

// élimine les fichiers non html en backing (anticipation)
// cleanup non-html files in backing to save backing space
// and allow faster "save in cache" operation
// also cleanup keep-alive sockets and ensure that not too many sockets are being opened

static hts_boolean slot_can_be_cleaned(const lien_back *back) {
  return (back_status(back) == STATUS_READY) // ready
         /* Check autoclean */
         && (!back->locked)   // not locked or pinned by hts_wait_delayed
         && (!back->testmode) // not test mode
         && (strnotempty(back->url_sav))     // filename exists
         && (HTTP_IS_OK(back->r.statuscode)) // HTTP "OK"
         && (back->r.size >= 0)              // size>=0
      ;
}

/* Is this the finished slot of a link refused with its type unknown? No link
   records a .delayed name, so nothing would ever claim or free it (a redirect
   hop is still read by hts_wait_delayed() while unlocked). */
static hts_boolean slot_is_refused_placeholder(httrackp *opt,
                                               const lien_back *back) {
  return back_status(back) == STATUS_READY && !back->locked &&
         !back->testmode && back->early_add && IS_DELAYED_EXT(back->url_sav) &&
         !HTTP_IS_REDIRECT(back->r.statuscode) &&
         !hts_savename_claimed(opt, back->url_sav);
}

static hts_boolean slot_can_be_finalized(httrackp *opt, const lien_back *back) {
  /* on disk, not parseable, and not added early or now on the heap */
  return back->r.is_write &&
         !is_hypertext_mime(opt, back->r.contenttype, back->url_fil) &&
         !may_be_hypertext_mime(opt, back->r.contenttype, back->url_fil) &&
         (!back->early_add || hts_savename_claimed(opt, back->url_sav));
}

/* Subtract from the totals a page still in memory, which was never saved. Was
   it counted? */
static hts_boolean back_uncount_leftover(httrackp *opt, const lien_back *back) {
  if (back->testmode || back->finalized != BACK_FINALIZED_COUNTED ||
      back->r.is_write)
    return HTS_FALSE;
  HTS_STAT.stat_bytes -= back->r.size;
  HTS_STAT.stat_files--;
  if (!back->r.notmodified && opt->is_update)
    HTS_STAT.stat_updated_files--;
  return HTS_TRUE;
}

/* Did the slot get an answer that only the crawl, which never took it, would
   have saved? */
static hts_boolean back_answer_unsaved(const lien_back *back,
                                       const hts_fetch_end *end) {
  return back_status(back) == STATUS_READY && HTTP_IS_OK(back->r.statuscode) &&
         !back->r.is_write && !end->wrote;
}

/* Write the --manifest line and --stats-patterns count of slot `back`, whose
   disk state is final. A transfer still running, or a page still in memory and
   so never saved, is recorded as stopped. */
static void back_manifest_slot(httrackp *opt, const lien_back *back,
                               const hts_fetch_end *slot_end,
                               hts_boolean cancelled) {
  /* by address: a sitemap entry has no saved name */
  const int index =
      hash_read(opt->hash, back->url_adr, back->url_fil, HASH_STRUCT_ADR_PATH);
  htsblk r = back->r;
  hts_fetch_end end = *slot_end;

  if (back->testmode)
    return;
  /* so the size read is what the close will leave */
  if (back->r.out != NULL)
    (void) fflush(back->r.out);
  /* without a link, nothing saves even a complete answer */
  if (back_status(back) != STATUS_READY ||
      (index < 0 && HTTP_IS_OK(r.statuscode)) ||
      back_answer_unsaved(back, &end)) {
    back_mark_stopped(opt, &r, &end);
    r.location = NULL;
    cancelled = back_user_stopped(opt);
  }
  if (index >= 0)
    hts_manifest_record(opt, index, &r, &end, cancelled);
  else /* no link owns a type check or a held answer */
    hts_manifest_orphan(opt, back->url_adr, back->url_fil, back->referer_adr,
                        back->referer_fil, &r, &end, cancelled);
}

/* See htsback.h. */
void back_finish_stopped(httrackp *opt, cache_back *cache, struct_back *sback,
                         int i) {
  lien_back *const back = &sback->lnk[i];

  /* a worker writes through its slot until it returns */
  if (back_status(back) == STATUS_FTP_TRANSFER)
    ftp_stop_workers();
  if (back_ftp_handed_back(back))
    back_ftp_reap(opt, cache, sback, i);
  if (back_status(back) == STATUS_FREE)
    return;
  /* a cut transfer failed, so the copy it leaves is noted like any other */
  if (back_status(back) != STATUS_READY &&
      sback->end[i].stop_reason == HTS_RUN_REASON_NONE)
    back_mark_stopped(opt, &back->r, &sback->end[i]);
  /* put back what the transfer replaced before saying what stands */
  back_finalize(opt, cache, sback, i);
  if (!back->testmode && back_answer_unsaved(back, &sback->end[i]) &&
      back_copy_may_stand(opt, cache, back, &sback->end[i]))
    (void) back_note_previous_copy(opt, back); /* none may stand */
  if (opt->manifest || opt->stats_patterns)
    back_manifest_slot(opt, back, &sback->end[i], sback->cancelled[i]);
}

/* See htsback.h. */
int back_finish_leftovers(httrackp *opt, cache_back *cache,
                          struct_back *sback) {
  int uncounted = 0;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    const lien_back *const back = &sback->lnk[i];
    const int status = back_status(back);

    /* a worker may still be writing in the short window before it notices the
       stop, which no test pins */
    if (status == STATUS_READY || status == STATUS_FTP_TRANSFER ||
        status == STATUS_FTP_READY || back_is_live(status)) {
      back_finish_stopped(opt, cache, sback, i);
      uncounted += back_uncount_leftover(opt, back);
    }
  }
  if (sback->ready == NULL)
    return uncounted;
  {
    struct_coucal_enum e = coucal_enum_new(sback->ready);
    const coucal_item *item;

    while ((item = coucal_enum_next(&e)) != NULL) {
      const back_spooled *const spooled =
          (const back_spooled *) item->value.ptr;
      lien_back *itemback = spooled != NULL
                                ? back_spooled_load(opt, spooled, "", "",
                                                    (const char *) item->name)
                                : NULL;

      /* a spooled slot was finalized, so no backup waits */
      if (itemback != NULL) {
        if (back_transfer_failed(itemback->r.statuscode))
          hts_changes_unfinished(opt, itemback->url_sav);
        else if (back_answer_unsaved(itemback, &spooled->end) &&
                 back_copy_may_stand(opt, cache, itemback, &spooled->end))
          (void) back_note_previous_copy(opt, itemback); /* none may stand */
        if (opt->manifest || opt->stats_patterns)
          back_manifest_slot(opt, itemback, &spooled->end, spooled->cancelled);
        uncounted += back_uncount_leftover(opt, itemback);
        back_clear_entry(itemback);
        freet(itemback);
      }
    }
  }
  return uncounted;
}

void back_clean(httrackp * opt, cache_back * cache, struct_back * sback) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  int oneMore = ((opt->state._hts_in_html_parsing == 2 && opt->maxsoc >= 2) || (opt->state._hts_in_html_parsing == 1 && opt->maxsoc >= 4)) ? 1 : 0;     // testing links
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    if (slot_is_refused_placeholder(opt, &back[i])) {
      hts_log_print(opt, LOG_DEBUG, "engine: dropped refused link %s%s (%s)",
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil,
                    back[i].url_sav);
      if (back[i].r.is_write)
        back_delayed_discard(opt, &back[i]);
      back_delete(opt, NULL, sback, i); /* unfinalized: nothing to save */
    } else if (slot_can_be_cleaned(&back[i])) {
      if (slot_can_be_finalized(opt, &back[i])) {
        (void) back_flush_output(opt, cache, sback, i); // flush output buffers
        usercommand(opt, 0, NULL, back[i].url_sav, back[i].url_adr,
                    back[i].url_fil);
        /* MANDATORY if we don't want back_fill() to endlessly put the same file on download! */
        {
          int index = hash_read(opt->hash, back[i].url_sav, NULL, HASH_STRUCT_FILENAME );       // lecture type 0 (sav)

          if (index >= 0) {
            opt->liens[index]->pass2 = -1;        /* DONE! */
            hts_manifest_record(opt, index, &back[i].r, &sback->end[i],
                                HTS_FALSE);
          } else {
            hts_log_print(opt, LOG_INFO,
                          "engine: warning: entry cleaned up, but no trace on "
                          "heap: %s%s (%s)",
                          adr_nologin(opt, back[i].url_adr), back[i].url_fil,
                          back[i].url_sav);
          }
        }
        HTS_STAT.stat_background++;
        hts_log_print(opt, LOG_INFO,
                      "File successfully written in background: %s",
                      back[i].url_sav);
        back_maydelete(opt, cache, sback, i);   // May delete backing entry
      } else {
        if (!back[i].finalized) {
          /* recycle the socket, but keep back[i].r.adr in memory */
          hts_log_print(opt, LOG_DEBUG,
                        "file %s%s validated (cached, left in memory)",
                        adr_nologin(opt, back[i].url_adr), back[i].url_fil);
          back_maydeletehttp(opt, cache, sback, i);
        }
      }
    } else if (back_status(&back[i]) == STATUS_ALIVE) { // waiting (keep-alive)
      if (!back[i].r.keep_alive || back[i].r.soc == INVALID_SOCKET
          || back[i].r.keep_alive_max < 1
          || time_local() >= back[i].ka_time_start + back[i].r.keep_alive_t) {
        const char *reason = "unknown";
        char buffer[128];
        if (!back[i].r.keep_alive) {
          reason = "not keep-alive";
        } else if (back[i].r.soc == INVALID_SOCKET) {
          reason = "closed";
        } else if (back[i].r.keep_alive_max < 1) {
          reason = "keep-alive-max reached";
        } else if (time_local() >= back[i].ka_time_start + back[i].r.keep_alive_t) {
          assertf(back[i].ka_time_start != 0);
          snprintf(buffer, sizeof(buffer), "keep-alive timeout = %ds)",
                   (int) back[i].r.keep_alive_t);
          reason = buffer;
        }
        hts_log_print(
            opt, LOG_DEBUG, "(Keep-Alive): live socket #%d (%s) closed (%s)",
            back[i].r.debugid, adr_nologin(opt, back[i].url_adr), reason);
        back_delete(opt, cache, sback, i);      // delete backing entry
      }
    }
  }
  /* switch connections to live ones */
  BACK_FOR_EACH_BUSY(sback, i) {
    if (back_status(&back[i]) == STATUS_READY) { // ready
      if (back[i].r.soc != INVALID_SOCKET) {
        back_maydeletehttp(opt, cache, sback, i);
      }
    }
  }
  /* delete sockets if too many keep-alive'd sockets in background */
  if (opt->maxsoc > 0) {
    int max = opt->maxsoc + oneMore;
    int curr = back_nsoc_overall(sback);

    if (curr > max) {
      hts_log_print(opt, LOG_DEBUG, "(Keep-Alive): deleting #%d sockets",
                    curr - max);
    }
    for (i = back_busy_next(sback, 0, back_max); i >= 0 && curr > max;
         i = back_busy_next(sback, i + 1, back_max)) {
      if (back_status(&back[i]) == STATUS_ALIVE) {
        back_delete(opt, cache, sback, i);      // delete backing entry
        curr--;
      }
    }
  }
  /* transfer ready slots to the storage hashtable */
  {
    int nxfr = back_cleanup_background(opt, cache, sback);

    if (nxfr > 0) {
      hts_log_print(opt, LOG_DEBUG,
                    "(htsback): %d slots ready moved to background", nxfr);
    }
  }
  back_busy_prune(sback);
}

/* Slot waiting for a connection to come up: nothing requested on it yet. */
static hts_boolean back_is_preconnect(const int status) {
  return status == STATUS_WAIT_DNS || status == STATUS_CONNECTING ||
         status == STATUS_SSL_WAIT_HANDSHAKE;
}

/* Has the FTP worker handed this slot back? Acquire, so the payload it wrote
   before publishing the status is visible to us once we see it. */
static hts_boolean back_ftp_handed_back(const lien_back *back) {
  return hts_load_acquire_int(&back->status) == STATUS_FTP_READY ? HTS_TRUE
                                                                 : HTS_FALSE;
}

/* Take back slot i from its FTP worker, which is done with it. */
static void back_ftp_reap(httrackp *opt, cache_back *cache, struct_back *sback,
                          int i) {
  lien_back *const back = &sback->lnk[i];

  /* back_mark_stopped names a time cap, but not a size cap within its grace */
  if (hts_load_acquire_int(&back->stop_ftp) == FTP_STOP_SIZE)
    sback->end[i].stop_reason = HTS_RUN_REASON_MAX_SIZE;
  back_set_finished(opt, sback, i);
  if (statuscode_is_http(back->r.statuscode)) {
    hts_log_print(opt, LOG_TRACE, "finalizing ftp");
    back_finalize(opt, cache, sback, i);
  }
}

/* Tear down live slot p, reported as statuscode/msg. trunc is the
   WARC-Truncated reason to archive its partial body under, WARC_TRUNC_NONE to
   leave the body unarchived. */
static void back_abort_slot(httrackp *opt, struct_back *sback, const int p,
                            const int statuscode, const char *msg,
                            const int trunc) {
  lien_back *const back = &sback->lnk[p];

  /* Archive a truncated body before the abort overwrites its 2xx status. */
  if (trunc != WARC_TRUNC_NONE && StringNotEmpty(opt->warc_file) &&
      statuscode_is_http(back->r.statuscode) && back->r.warc_resphdr != NULL &&
      back->r.size > 0 &&
      !(back->r.is_write && IS_DELAYED_EXT(back->url_sav))) {
    if (back->r.is_write && back->r.out != NULL)
      fflush(back->r.out);
    back->r.warc_truncated = trunc;
    warc_write_backtransaction(opt, back);
  }
  if (back->r.soc != INVALID_SOCKET)
    deletehttp(&back->r);
  /* drop a .delayed placeholder; real partials survive for resume */
  if (back->r.is_write && IS_DELAYED_EXT(back->url_sav))
    back_delayed_discard(opt, back);
  /* That partial outlives the run, so hts-cache/ref must too or the next
     --continue refetches the file whole (#1595). */
  else if (back->r.is_write)
    opt->abort_left_partial = HTS_TRUE;
  back_slot_fail(opt, sback, p, statuscode, msg);
}

/* Drop what a stop must not leave running, and return the count. A first stop
   and a cap let running transfers finish, and only abort the slots still
   connecting (#1073). A second stop cuts every transfer. A cap's grace ends in
   back_abort_limit() (#77, #481). */
static int back_abort_stopped(httrackp *opt, struct_back *sback) {
  const hts_boolean cut =
      hts_load_acquire_int(&opt->state.stop) >= HTS_STOP_CUT;
  int aborted = 0;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    const int status = back_status(&sback->lnk[i]);

    /* FTP is not live: its worker owns the slot, so only flag it. */
    if (status == STATUS_FTP_TRANSFER) {
      if (cut && ftp_flag_stop(&sback->lnk[i], FTP_STOP_USER)) {
        sback->cancelled[i] = back_user_stopped(opt);
        aborted++;
      }
      continue;
    }
    if (!back_is_live(status) || (!cut && !back_is_preconnect(status)))
      continue;
    /* fatal, as back_add() reports a stop: no retry may reschedule the link */
    back_abort_slot(opt, sback, i, STATUSCODE_INVALID, back_stop_msg(opt),
                    WARC_TRUNC_NONE);
    sback->end[i].stop_reason = back_stop_reason(opt);
    if (back_user_stopped(opt))
      sback->cancelled[i] = HTS_TRUE;
    aborted++;
  }
  return aborted;
}

/* Abort every live slot once a cap has overrun its grace, and return the
   count. Partial bodies keep their resume data. */
static int back_abort_limit(httrackp *opt, struct_back *sback,
                            const hts_mirror_limit limit) {
  const hts_boolean size = limit == HTS_MIRROR_LIMIT_SIZE;
  int aborted = 0;
  int i;

  BACK_FOR_EACH_BUSY(sback, i) {
    const int status = back_status(&sback->lnk[i]);

    if (status == STATUS_FTP_TRANSFER) {
      if (ftp_flag_stop(&sback->lnk[i], size ? FTP_STOP_SIZE : FTP_STOP_TIME))
        aborted++;
      continue;
    }
    if (!back_is_live(status))
      continue;
    back_abort_slot(opt, sback, i, STATUSCODE_TIMEOUT,
                    size ? "Mirror Size Limit" : "Mirror Time Out",
                    size ? WARC_TRUNC_LENGTH : WARC_TRUNC_TIME);
    sback->end[i].stop_reason =
        size ? HTS_RUN_REASON_MAX_SIZE : HTS_RUN_REASON_MAX_TIME;
    aborted++;
  }
  return aborted;
}

/* Would the parser read the reply, or the file at its save name? A 416 body
   says nothing of the file, so it passes with_reply unset. */
static hts_boolean back_reply_parsed(httrackp *opt, const lien_back *b,
                                     hts_boolean with_reply) {
  char saved[HTS_MIMETYPE_SIZE];

  if (with_reply && (is_hypertext_mime(opt, b->r.contenttype, b->url_fil) ||
                     may_be_hypertext_mime(opt, b->r.contenttype, b->url_fil)))
    return HTS_TRUE;
  saved[0] = '\0';
  if (!get_httptype_sized(opt, saved, sizeof(saved), b->url_sav, 1))
    return HTS_FALSE;
  return is_hypertext_mime(opt, saved, b->url_fil) ||
         may_be_hypertext_mime(opt, saved, b->url_fil);
}

/* Judge foreign_copy of slot i at its save name, if not done yet. */
static void back_judge_copy(httrackp *opt, cache_back *cache,
                            struct_back *sback, int i) {
  const lien_back *const b = &sback->lnk[i];
  hts_fetch_end *const end = &sback->end[i];

  if (end->copy_judged)
    return;
  end->copy_judged = HTS_TRUE;
  /* for a placeholder, disk_copy_foreign is defensive: no crawl sets it */
  end->foreign_copy = back_claim_foreign(
      fexist_utf8(b->url_sav)
          ? back_disk_copy_claim(opt, cache, b->url_adr, b->url_fil, b->url_sav)
          : BACK_COPY_NONE,
      end->disk_copy_foreign);
}

/* May the reply reuse the file at the save name? Not when it may be another
   URL's file. With no cache record that file may be another URL's, so a parsed
   type never does. A kept copy that cannot move to the save name leaves
   another link's file there (#2809). */
static hts_boolean back_may_reuse_disk(httrackp *opt, cache_back *cache,
                                       struct_back *sback, int i,
                                       hts_boolean with_reply) {
  const lien_back *const b = &sback->lnk[i];

  if (!IS_DELAYED_EXT(b->url_sav))
    back_judge_copy(opt, cache, sback, i);
  return !sback->end[i].foreign_copy &&
         (!sback->uncached[i] || !back_reply_parsed(opt, b, with_reply)) &&
         !back_kept_copy_blocked(opt, cache, b->url_adr, b->url_fil,
                                 b->url_sav);
}

/* Keep the file already on disk: end the transfer and report it as a 304. */
static void back_keep_existing(httrackp *opt, struct_back *sback, int i,
                               LLint size_on_disk, const char *why) {
  lien_back *const b = &sback->lnk[i];

  deletehttp(&b->r);
  back_set_finished(opt, sback, i);
  b->r.size = b->r.totalsize = size_on_disk;
  filenote(&opt->state.strc, b->url_sav, NULL);
  file_notify(opt, b->url_adr, b->url_fil, b->url_sav, 0, 0, b->r.notmodified);
  b->r.statuscode = HTTP_NOT_MODIFIED;
  hts_log_print(
      opt, LOG_NOTICE, "Kept existing file %s (" LLintP " bytes), %s: %s%s",
      b->url_sav, size_on_disk, why, adr_nologin(opt, b->url_adr), b->url_fil);
}

/* End the transfer so the slot is fetched again whole, with no Range. */
static void back_restart_whole(httrackp *opt, struct_back *sback, int i,
                               const char *msg) {
  lien_back *const b = &sback->lnk[i];

  deletehttp(&b->r);
  b->r.statuscode = STATUSCODE_NON_FATAL;
  b->r.refetch_wholefile = HTS_TRUE; // retry whole, no Range (#581)
  strcpybuff(b->r.msg, msg);
  back_set_finished(opt, sback, i);
}

// attente (gestion des buffers des sockets)
/* Fail a slot whose socket cannot go into an fd_set, rather than overflow it.
 */
static void back_fail_unselectable(httrackp *opt, struct_back *sback, int i) {
  lien_back *const b = &sback->lnk[i];

  hts_log_print(opt, LOG_WARNING, "Socket %d is beyond FD_SETSIZE",
                (int) b->r.soc);
  back_slot_close_fail(opt, sback, i, STATUSCODE_CONNERROR,
                       "Socket number too high for select()");
}

/* Read the status line at BUFF + *PTR into LINE, past one empty line, and
   advance *PTR. TRUE when it was cut with only blanks read. */
static hts_boolean back_read_status_line(const char *buff, const char *end,
                                         hts_buf line, int *ptr) {
  int adv = 0;
  hts_boolean cut = binput_line(buff + *ptr, end, line, &adv);

  *ptr += adv;
  if (!strnotempty(line.p)) {
    /* bogus CRLF, or a recycled connection's trailing chunk CRLF */
    cut = binput_line(buff + *ptr, end, line, &adv);
    *ptr += adv;
  }
  return cut && line.p[strspn(line.p, " \t")] == '\0';
}

/* State shared by the phases of one back_wait() call. */
typedef struct back_wait_state {
  fd_set fds, fds_c, fds_e; // read, connect (write) and error sets
  T_SOC nfds;
  int nsockets;
  LLint max_read_bytes; // max bytes read per socket
  int do_wait;
  int check_timeouts;
  int busy_recv;  // a socket delivered data in this pass
  int busy_state; // a connect completed in this pass
  int dns_wait;   // a slot waits for its resolve
} back_wait_state;

/* Add every live socket to the select() sets, and resolve pending names. */
static void back_wait_register_sockets(back_wait_state *w, httrackp *opt,
                                       struct_back *sback, int start) {
  int i;
  int max_c;
  int dns_budget = -1; // see back_dns_poll()
  lien_back *const back = sback->lnk;

  max_c = 1;
  BACK_FOR_EACH_BUSY_FROM(sback, start, i) {
    // before st, so a socket it opens is selected in this pass
    if (back_status(&back[i]) == STATUS_WAIT_DNS)
      back_dns_poll(opt, sback, i, &dns_budget);
    // One status read serves every branch below.
    const int st = back_status(&back[i]);

    if (st == STATUS_WAIT_DNS && sback->connect_fallback[i].dns_job != NULL)
      w->dns_wait = 1; // only a pending resolve needs the short wake
    /* clang-format off: an edit reindents this whole #if-split chain. */
    /* clang-format off */
    if (st == STATUS_CONNECTING) {        // connecting
      // a connecting slot always carries a live socket; guard anyway so a
      // stray INVALID_SOCKET can never reach FD_SET (mirrors the recv branch)
      if (back[i].r.soc != INVALID_SOCKET && !hts_soc_selectable(back[i].r.soc)) {
        back_fail_unselectable(opt, sback, i);
      } else if (back[i].r.soc != INVALID_SOCKET) {
        w->do_wait = 1;

        // watch for write
        FD_SET(back[i].r.soc, &w->fds_c);

        // watch for errors
        FD_SET(back[i].r.soc, &w->fds_e);

        // track the highest socket
        if (max_c) {
          max_c = 0;
          w->nfds = back[i].r.soc;
        } else if (back[i].r.soc > w->nfds) {
          // highest socket so far
          w->nfds = back[i].r.soc;
        }
      }

    } else
      // poll the receiving sockets for reading
    if ((st > 0) && (st < 100)) {     // receiving http

      // not a local file and not ftp
      if (!back[i].r.is_file) {
        //## if (back[i].url_adr[0]!=lOCAL_CHAR) {

        // safety check
        if (back[i].r.soc != INVALID_SOCKET && !hts_soc_selectable(back[i].r.soc)) {
          back_fail_unselectable(opt, sback, i);
        } else if (back[i].r.soc != INVALID_SOCKET) {        // hey, you never know..
          if (
              // Do not endlessly wait when receiving SSL http data (Patrick Pfeifer)
#if HTS_USEOPENSSL
              !back[i].r.ssl && 
#endif
              st > 0 && st < 1000) {
            w->do_wait = 1;

            // watch for read
            FD_SET(back[i].r.soc, &w->fds);

            // watch for errors
            FD_SET(back[i].r.soc, &w->fds_e);

            // count the socket
            w->nsockets++;

            // track the highest socket
            if (max_c) {
              max_c = 0;
              w->nfds = back[i].r.soc;
            } else if (back[i].r.soc > w->nfds) {
              // highest socket so far
              w->nfds = back[i].r.soc;
            }
          }
        } else {
          back[i].r.statuscode = STATUSCODE_CONNERROR;
          if (back_status(&back[i]) == STATUS_CONNECTING)
            strcpybuff(back[i].r.msg, "Connect Error");
          else
            strcpybuff(back[i].r.msg, "Receive Error");
          back_set_finished(opt, sback, i);
          hts_log_print(opt, LOG_WARNING,
                        "Unexpected socket error during pre-loop");
        }
      }

    }
    /* clang-format on */
  }
  w->nfds++;
}

/* Wait up to 100 ms for socket activity, or 10 ms while a name resolves. */
static void back_wait_select(back_wait_state *w) {
  struct timeval tv;

  tv.tv_sec = HTS_SOCK_SEC;
  tv.tv_usec = w->dns_wait ? HTS_DNS_POLL_MS * 1000 : HTS_SOCK_MS;

  /* Discard the sets select() did not write: on EINTR they still hold
     every socket we filled in, which reads back as an error (#1110). */
  if (select((int) w->nfds, &w->fds, &w->fds_c, &w->fds_e, &tv) <= 0) {
    FD_ZERO(&w->fds);
    FD_ZERO(&w->fds_c);
    FD_ZERO(&w->fds_e);
  }
}

/* Share the --max-rate budget between the sockets being read. */
static void back_wait_read_budget(back_wait_state *w, httrackp *opt) {
  if (w->nsockets) {
    if (opt->maxrate > 0) {
      w->max_read_bytes =
          (check_downloadable_bytes(opt->maxrate) / w->nsockets);
      if (w->max_read_bytes > TAILLE_BUFFER) {
        /* limit size */
        w->max_read_bytes = TAILLE_BUFFER;
      } else if (w->max_read_bytes < TAILLE_BUFFER) {
        /* a small pause */
        Sleep(10);
      }
    }
  }
  if (!w->max_read_bytes)
    w->busy_recv = 0;
}

/* Close a slot whose socket select() flagged in error. */
static void back_wait_reap_socket_error(back_wait_state *w, httrackp *opt,
                                        cache_back *cache, struct_back *sback,
                                        int i) {
  lien_back *const back = sback->lnk;

  if (back_in_flight(&back[i]) && back_status(&back[i]) != STATUS_CONNECTING) {
    if (!back[i].r.is_file) {                // not file..
      if (back[i].r.soc != INVALID_SOCKET) { // hey, you never know..
        int err = FD_ISSET(back[i].r.soc, &w->fds_e);

        if (err) {
          if (back[i].r.soc != INVALID_SOCKET) {
            deletehttp(&back[i].r);
          }
          back[i].r.soc = INVALID_SOCKET;
          back[i].r.statuscode = STATUSCODE_CONNERROR;
          strcpybuff(back[i].r.msg, "Receive Error");
          if (back_status(&back[i]) == STATUS_ALIVE) { /* keep-alive */
            back_delete(opt, cache, sback, i);
          } else {
            back_set_finished(opt, sback, i);
          }
        }
      }
    }
  }
}

/* Finish a pending connect, set up proxy and TLS, then send the request. */
static void back_wait_connect(back_wait_state *w, httrackp *opt,
                              struct_back *sback, int i) {
  lien_back *const back = sback->lnk;
  hts_connect_fallback *const cf = &sback->connect_fallback[i];
  int dispo = 0;

  // Skip under a proxy, because resolving the origin would leak its DNS.
  // A proxy failure must not fall back to direct.
  if (cf->addr_count < 0 && back[i].r.soc != INVALID_SOCKET &&
      !back[i].r.is_file && !back[i].r.req.proxy.active) {
    SOCaddr scratch[HTS_MAXADDRNUM];
    int first;

    cf->addr_count =
        hts_dns_resolve_all(opt, back[i].url_adr, scratch, HTS_MAXADDRNUM);
    // the first connect took the preferred address, so count from it
    first = hts_dns_addr_index(scratch, cf->addr_count, &back[i].r.address);
    // a replaced record lost it, so use the preferred index
    if (first < 0)
      first = hts_dns_preferred(opt, back[i].url_adr);
    cf->addr_first = first < cf->addr_count ? first : 0;
  }

  // vérifier l'existance de timeout-check
  if (!w->check_timeouts)
    if (back[i].timeout > 0)
      w->check_timeouts = 1;

  // connecté?
  dispo =
      back[i].r.soc != INVALID_SOCKET && (FD_ISSET(back[i].r.soc, &w->fds_c) ||
                                          FD_ISSET(back[i].r.soc, &w->fds_e));
  if (dispo) { // socket ready: connect() finished (ok or failed)
    // probe SO_ERROR and, on failure, fall back to the next address
    const int soerr = connect_socket_error(back[i].r.soc);

    if (soerr != 0) {
      // after TLS, a soft ICMP error can still show up here
      const hts_boolean unanswered = !back_was_connected(sback, i) &&
                                     hts_connect_error_is_unanswered(soerr);

      if (back_reconnect_reused(opt, sback, i))
        return;
      if (!back_connect_next(opt, sback, i, HTS_FALSE))
        back_connect_fail(opt, sback, i, unanswered);
      return; // reconnected (stay connecting) or failed
    }
    // Start next time at a fallback or skipped address that worked.
    if (cf->addr_index > 0 ||
        (cf->addr_count > 1 &&
         cf->addr_first != hts_dns_preferred(opt, back[i].url_adr)))
      hts_dns_set_preferred(opt, back[i].url_adr, &back[i].r.address);
    /* A keep-alive slot and the post-TLS re-entry share one socket, so
       count it once. */
    if (!back[i].r.keep_alive
#if HTS_USEOPENSSL
        && back[i].r.ssl_con == NULL
#endif
    ) {
      hts_mptcp_account(opt, back[i].r.soc);
      hts_ipfamily_account(opt, &back[i].r);
    }
    w->busy_state = 1;

    // socks5: tunnel to the origin before anything is written, for http
    // as well as https. Skip on a reused keep-alive socket (already
    // tunneled) and on the post-TLS re-entry (ssl_con set) (#563).
    if (back[i].r.req.proxy.active &&
        hts_proxy_is_socks(back[i].r.req.proxy.name) && !back[i].r.keep_alive
#if HTS_USEOPENSSL
        && back[i].r.ssl_con == NULL
#endif
    ) {
      const int timeout = back[i].timeout > 0 ? back[i].timeout : 30;

      if (!socks5_handshake(opt, &back[i].r, back[i].url_adr, timeout)) {
        back_slot_fail_nonfatal(opt, sback, i, "SOCKS5 handshake failed");
        return;
      }
    }

    // plain http tunneled through a CONNECT-only proxy (#564)
    if (back[i].r.req.proxy.active &&
        hts_proxy_is_connect(back[i].r.req.proxy.name) && !back[i].r.keep_alive
#if HTS_USEOPENSSL
        && !back[i].r.ssl
#endif
    ) {
      const int timeout = back[i].timeout > 0 ? back[i].timeout : 30;

      if (!http_proxy_tunnel(opt, &back[i].r, back[i].url_adr, timeout)) {
        back_slot_fail_nonfatal(opt, sback, i, "proxy CONNECT failed");
        return;
      }
    }

#if HTS_USEOPENSSL
    /* SSL mode */
    if (back[i].r.ssl) {
      int tunnel_ok = 1;

      // https via an http proxy: CONNECT-tunnel before TLS (#85); socks
      // already carries the origin connection
      if (back[i].r.req.proxy.active &&
          !hts_proxy_is_socks(back[i].r.req.proxy.name) &&
          back[i].r.ssl_con == NULL) {
        const int timeout = back[i].timeout > 0 ? back[i].timeout : 30;

        tunnel_ok =
            http_proxy_tunnel(opt, &back[i].r, back[i].url_adr, timeout);
        if (!tunnel_ok) {
          back_slot_fail_nonfatal(opt, sback, i, "proxy CONNECT failed");
        }
      }
      // handshake not yet launched
      if (tunnel_ok && !back[i].r.ssl_con) {
        SSL_CTX_set_options(openssl_ctx, SSL_OP_ALL);
        // new session
        back[i].r.ssl_con = SSL_new(openssl_ctx);
        if (back[i].r.ssl_con) {
          char hostname[256];
          // some servers expect the hostname on the clienthello (SNI TLS
          // extension)
          if (hts_sni_hostname(back[i].url_adr, HTS_BUF(hostname)))
            SSL_set_tlsext_host_name(back[i].r.ssl_con, hostname);
          SSL_clear(back[i].r.ssl_con);
          if (opt->check_cert == HTS_TRUE &&
              !hts_ssl_check_cert(back[i].r.ssl_con, back[i].url_adr)) {
            htsblk_failf(&back[i].r,
                         "cannot check the certificate of %s "
                         "(--check-cert)",
                         jump_identification_const(back[i].url_adr));
            back[i].r.statuscode = STATUSCODE_SSL_HANDSHAKE;
          } else if (SSL_set_fd(back[i].r.ssl_con, (int) back[i].r.soc) == 1) {
            SSL_set_connect_state(back[i].r.ssl_con);
            back[i].status = STATUS_SSL_WAIT_HANDSHAKE; /* handshake wait */
            // the handshake gets its own timeout window, as connect does
            if (back[i].timeout > 0)
              back_timeout_refresh(sback, i);
          } else
            back[i].r.statuscode = STATUSCODE_SSL_HANDSHAKE;
        } else
          back[i].r.statuscode = STATUSCODE_SSL_HANDSHAKE;
      }
      /* Error */
      if (tunnel_ok && back[i].r.statuscode == STATUSCODE_SSL_HANDSHAKE) {
        back_slot_fail_nonfatal(opt, sback, i, "bad SSL/TLS handshake");
      }
    }
#endif

    if ((back[i].r.soc != INVALID_SOCKET) &&
        (back_status(&back[i]) == STATUS_CONNECTING)) {
      /* limit nb. connections/seconds to avoid server overload */
      /*if (opt->maxconn>0) {
         Sleep(1000/opt->maxconn);
         } */

      back[i].ka_time_start = time_local();
      if (back[i].timeout > 0) {
        back_timeout_refresh(sback, i);
      }
      // the transfer rate is measured from the start of the connection
      if (back[i].rateout > 0) {
        back[i].rateout_time = back[i].ka_time_start;
      }
      // envoyer header
      HTS_STAT.stat_nrequests++;
      /* taken with the cookies, so a login reload never mixes two logins */
      back_slot_identity(opt, sback, i);
      const int sent = http_sendhead(
          opt, opt->cookie, back[i].head_request == 1, back[i].send_too,
          back[i].url_adr, back[i].url_fil, back[i].referer_adr,
          back[i].referer_fil, &sback->fetch[i], &back[i].r);

      /* A refused or unsent request left the socket closed, so the slot
         is finished rather than waiting for headers (#1822). */
      if (sent < 0) {
        back[i].r.statuscode = STATUSCODE_CONNERROR;
        back_set_finished(opt, sback, i);
      } else {
        back[i].status = STATUS_WAIT_HEADERS; // now wait for the headers
      }
    }
  }
  // attente gethostbyname
}

#if HTS_USEOPENSSL
/* Advance a non-blocking TLS handshake. */
static void back_wait_ssl_handshake(back_wait_state *w, httrackp *opt,
                                    struct_back *sback, int i) {
  lien_back *const back = sback->lnk;

  // a peer that never speaks TLS must be reaped by --timeout too (#607)
  if (!w->check_timeouts)
    if (back[i].timeout > 0)
      w->check_timeouts = 1;

  /* SSL mode */
  if (back[i].r.ssl) {
    int conn_code;
    int conn_errno;
    sigpipe_mask ssl_m;
    hts_ssl_read_cap cap;

    sigpipe_hold(&ssl_m);
    hts_ssl_read_cap_hold(&cap, back[i].r.ssl_con);
    ERR_clear_error(); // SSL_get_error() reads this thread's queue
    conn_code = SSL_connect(back[i].r.ssl_con);
    conn_errno = hts_socket_errno();
    hts_ssl_read_cap_release(&cap);
    sigpipe_release(&ssl_m);
    if (conn_code <= 0) {
      /* non blocking I/O, will retry */
      int err_code = SSL_get_error(back[i].r.ssl_con, conn_code);

      if ((err_code != SSL_ERROR_WANT_READ) &&
          (err_code != SSL_ERROR_WANT_WRITE)) {
        const unsigned long ssl_err = ERR_peek_last_error();

        if (ssl_err != 0) {
          char tmp[256];

          ERR_error_string_n(ssl_err, tmp, sizeof(tmp));
          strclipbuff(back[i].r.msg, sizeof(back[i].r.msg), tmp);
        } else if (err_code == SSL_ERROR_SYSCALL && conn_code < 0 &&
                   conn_errno != 0) {
          char errbuf[HTS_STRERROR_SIZE];

          htsblk_failf(&back[i].r, "SSL/TLS error: %s",
                       hts_strerror(conn_errno, HTS_BUF(errbuf)));
        } else if (err_code == SSL_ERROR_SYSCALL ||
                   err_code == SSL_ERROR_ZERO_RETURN) {
          htsblk_failf(&back[i].r, "SSL/TLS error: connection closed");
        } else {
          htsblk_failf(&back[i].r, "SSL/TLS error %d", err_code);
        }
        ERR_clear_error();
        if (opt->check_cert == HTS_TRUE) {
          const long verdict = SSL_get_verify_result(back[i].r.ssl_con);

          if (verdict != X509_V_OK)
            htsblk_failf(&back[i].r,
                         "certificate of %s rejected (--check-cert): %s",
                         jump_identification_const(back[i].url_adr),
                         X509_verify_cert_error_string(verdict));
        }
        back_slot_close_fail(opt, sback, i, STATUSCODE_NON_FATAL, NULL);
      }
    } else {                              /* got it! */
      back[i].status = STATUS_CONNECTING; // connecting again
    }
  } else {
    back_slot_close_fail(opt, sback, i, STATUSCODE_NON_FATAL,
                         "unexpected SSL/TLS error");
  }
}
#endif

/* Does the slot save a .gz/.br/.zst under its own coding, packed on disk? */
static hts_boolean back_keeps_packed(const lien_back *back) {
  return hts_codec_is_archive_ext(hts_codec_parse(back->r.contentencoding),
                                  hts_fil_ext(back->url_sav));
}

/* Will back_finalize() decode the body before it is saved? */
static hts_boolean back_decodes_body(const lien_back *back) {
  return back->r.compressed &&
         (!back_keeps_packed(back) || back->r.transfer_coding != HTS_TE_NONE);
}

#if HTS_DIRECTDISK
/* Open the slot's body output on disk: url_sav, or a temporary file when the
   body comes coded. On failure, log, end the slot as a write error and return
   HTS_FALSE. */
static hts_boolean back_open_disk_output(httrackp *opt, cache_back *cache,
                                         struct_back *sback, int i) {
  lien_back *const back = sback->lnk;
  int fcheck = 0;
  int last_errno = 0;
  const hts_boolean packed = back_keeps_packed(&back[i]);

  // HTS_TE_UNREADABLE failed at the header, so any coding here is one to undo
  const hts_boolean te = back[i].r.transfer_coding != HTS_TE_NONE;

  /* back_headers_too_big() may have deferred this body as one to decode, but
     it is kept packed, so its coded size is its size on disk. */
  if (back[i].r.compressed && packed && !te && back[i].r.totalsize > 0 &&
      back_size_refused(opt, &back[i], &back[i].r, back[i].r.totalsize,
                        BACK_SIZE_RULES)) {
    back_set_too_big(opt, sback, i);
    return HTS_FALSE;
  }
  back_judge_copy(opt, cache, sback, i);
  back[i].r.is_write = 1; // to disk
  /* leave the .gz packed: back_finalize undoes only the transfer layer */
  if (packed && te)
    back[i].r.contentencoding[0] = '\0';
  if (back[i].r.compressed && (!packed || te)) {
    /* as filecreate() would, or a failure leaves another URL's file here */
    if (sback->end[i].foreign_copy)
      (void) UNLINK(back[i].url_sav);
    if (create_back_tmpfile(opt, &back[i], "z") == 0) {
      assertf(back[i].tmpfile != NULL);
      /* note: tmpfile is utf-8 */
      if ((back[i].r.out = FOPEN(back[i].tmpfile, "wb")) == NULL) {
        last_errno = errno;
      }
    }
  } else {
    file_notify(opt, back[i].url_adr, back[i].url_fil, back[i].url_sav, 1, 1,
                back[i].r.notmodified);
    back[i].r.compressed = 0;
    back_refetch_backup(opt, &back[i], sback->end[i].foreign_copy);
    if ((back[i].r.out = filecreate(&opt->state.strc, back[i].url_sav)) ==
        NULL) {
      last_errno = errno;
    } else {
      sback->end[i].wrote = HTS_TRUE;
    }
  }
  if (back[i].r.out == NULL) {
    errno = last_errno;
    if ((fcheck = check_fatal_io_errno())) {
      hts_io_fatal_abort(opt);
    }
  }
  hts_log_print(opt, LOG_DEBUG, "File received from net to disk: %s%s",
                adr_nologin(opt, back[i].url_adr), back[i].url_fil);

  if (back[i].r.out == NULL) {
    hts_owned_withdraw(opt, back[i].url_sav);
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "Unable to save file %s",
                  back[i].url_sav);
    if (fcheck) {
      hts_log_print(opt, LOG_ERROR, "* * Fatal write error, giving up");
    }
    back[i].r.is_write = 0; // error, give up
    back[i].r.statuscode = fcheck ? STATUSCODE_IO_FATAL : STATUSCODE_IO_ERROR;
    strcpybuff(back[i].r.msg, "Write error on disk");
    back_set_finished(opt, sback, i);
    if (back[i].r.soc != INVALID_SOCKET) {
      deletehttp(&back[i].r);
    }
  } else {
    /* filecreate() set the mode, and a coded body is spooled elsewhere */
    /* create a temporary reference file in case of broken mirror, only when
       the bytes go to the file it names */
    if (opt->cache != 0 && !back[i].r.compressed) {
      if (back_serialize_ref(opt, &back[i]) != 0) {
        hts_log_print(opt, LOG_WARNING,
                      "Could not create temporary "
                      "reference file for %s%s",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
      }
    }
  }
  return back[i].r.out != NULL;
}

/* Store a non-HTML body straight on disk, sparing memory. */
static void back_wait_direct_disk(httrackp *opt, cache_back *cache,
                                  struct_back *sback, int i) {
  lien_back *const back = sback->lnk;

  if (back_status(&back[i]) && back_is_savable_200(&back[i]) &&
      back_unlocked_for_disk(&back[i]) && back[i].r.adr == NULL &&
      !is_hypertext_mime(opt, back[i].r.contenttype, back[i].url_fil)) {
    if (opt->getmode & HTS_GETMODE_NONHTML) {
      back_open_disk_output(opt, cache, sback, i);
    } else { // drop it
      hts_log_print(opt, LOG_DEBUG, "File cancelled (non HTML): %s%s",
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil);
      if (back[i].r.soc != INVALID_SOCKET) {
        deletehttp(&back[i].r);
      }
      back_slot_fail(opt, sback, i, STATUSCODE_INVALID, NULL);
    }
  }
}

/* Move a page too large to hold in memory to disk, to be saved unparsed,
   before the next read of up to bufl bytes would refuse it. */
static void back_wait_spill_oversize(httrackp *opt, cache_back *cache,
                                     struct_back *sback, int i, int bufl) {
  lien_back *const back = sback->lnk;
  char *adr = back[i].r.adr;
  const LLint held = adr != NULL ? back[i].r.size : 0;

  if (!back_may_spill(opt, &back[i]) || !back_unlocked_for_disk(&back[i]) ||
      hts_inmem_read_fits(&back[i].r, bufl))
    return;
  if (!back_open_disk_output(opt, cache, sback, i))
    return;
  sback->end[i].spilled = HTS_TRUE;
  back_log_spill(opt, &back[i]);
  back[i].r.adr = NULL;
  if (held > 0 && !hts_fwrite_exact(adr, (size_t) held, back[i].r.out)) {
    back_report_write_failure(opt, &back[i]);
    back_set_finished(opt, sback, i);
    if (back[i].r.soc != INVALID_SOCKET)
      deletehttp(&back[i].r);
  }
  freet(adr);
}
#endif

/* Refuse slot i as "File too big", and delete a body written straight to
   disk. */
static void back_refuse_too_big(httrackp *opt, struct_back *sback, int i) {
  lien_back *const back = &sback->lnk[i];

  back_set_too_big(opt, sback, i);
  // back_finalize() restores a backup over the deleted file, where one exists
  if (back->r.is_write && back->tmpfile == NULL && back->url_sav[0] != '\0')
    back_unlink_partial(opt, back, &sback->end[i]);
}

/* Does a size rule refuse this 200 body, not decoded later, at size bytes? */
static hts_boolean back_size_rules_refuse(httrackp *opt, const lien_back *back,
                                          LLint size) {
  return !back->r.compressed &&
         back_size_refused(opt, back, &back->r, size, BACK_SIZE_RULES);
}

/* Refuse a complete 200 body of unknown length that a size rule refuses, and
   finish the slot. Return whether it refused. */
static hts_boolean back_refuse_by_size_rules(httrackp *opt, struct_back *sback,
                                             int i) {
  if (!back_size_rules_refuse(opt, &sback->lnk[i], sback->lnk[i].r.size))
    return HTS_FALSE;
  back_refuse_too_big(opt, sback, i);
  return HTS_TRUE;
}

/* The read ended: close the slot, then check the received length. */
static void back_wait_end_transfer(httrackp *opt, cache_back *cache,
                                   struct_back *sback, int i,
                                   LLint retour_fread) {
  lien_back *const back = sback->lnk;

  /* a body with no length and no chunks ends when the connection closes */
  if (retour_fread != READ_EOF || back[i].is_chunk ||
      back[i].r.totalsize >= 0 || !back_refuse_by_size_rules(opt, sback, i))
    back_set_finished(opt, sback, i);
  /*KA back[i].r.soc=INVALID_SOCKET; */
  if (retour_fread < 0 && retour_fread != READ_EOF) {
    if (statuscode_is_write_error(back[i].r.statuscode)) {
      /* keep the write error rather than blame the transfer */
      hts_log_print(opt, LOG_ERROR, "Unable to write file %s", back[i].url_sav);
      if (back[i].r.statuscode == STATUSCODE_IO_FATAL) {
        /* A retry cannot write to a full disk. */
        hts_io_fatal_abort(opt);
      }
    } else if (back[i].r.statuscode != STATUSCODE_TOO_BIG) {
      if (back[i].r.size > 0)
        strcpybuff(back[i].r.msg, "Interrupted transfer");
      else
        strcpybuff(back[i].r.msg, "No data (connection closed)");
      back[i].r.statuscode = STATUSCODE_CONNERROR;
    }
  } else if (!statuscode_is_http(back[i].r.statuscode) &&
             (strnotempty(back[i].r.msg) == 0)) {
    if (back[i].r.size > 0)
      strcpybuff(back[i].r.msg, "Interrupted transfer");
    else
      strcpybuff(back[i].r.msg, "No data (connection closed)");
    back[i].r.statuscode = STATUSCODE_CONNERROR;
  }
  // Close socket
  if (back[i].r.soc != INVALID_SOCKET) {
    /*KA deletehttp(&back[i].r); */
    back_maydeletehttp(opt, cache, sback, i);
  }
  // finalize transfer
  if (statuscode_is_http(back[i].r.statuscode) &&
      !IS_DELAYED_EXT(back[i].url_sav)) {
    hts_log_print(opt, LOG_TRACE, "finalizing regular file");
    back_finalize(opt, cache, sback, i);
  }

  /* Same for an unterminated chunked stream. */
  if (statuscode_is_http(back[i].r.statuscode) &&
      back_chunked_unterminated(&back[i])) {
    if (!opt->tolerant) {
      deleteaddr(&back[i].r);
      back[i].r.statuscode = STATUSCODE_CONNERROR; // recatch
      htsblk_failf(&back[i].r,
                   "Truncated chunked transfer (" LLintP
                   " Bytes, terminating chunk missing)",
                   (LLint) back[i].r.size);
    } else {
      hts_log_print(opt, LOG_WARNING,
                    "Truncated chunked transfer (" LLintP
                    " Bytes, terminating chunk missing) for %s%s",
                    (LLint) back[i].r.size, adr_nologin(opt, back[i].url_adr),
                    back[i].url_fil);
    }
  }

  /* A body cut by a failed write keeps its write-failure class. */
  if (back[i].r.totalsize >= 0 &&
      !statuscode_is_write_error(back[i].r.statuscode) &&
      back[i].r.statuscode != STATUSCODE_TOO_BIG) {
    if (back[i].r.totalsize != back[i].r.size) { // mismatch
      if (!opt->tolerant) {
        deleteaddr(&back[i].r);
        if (back[i].r.size < back[i].r.totalsize)
          back[i].r.statuscode = STATUSCODE_CONNERROR; // recatch
        htsblk_failf(&back[i].r,
                     "Incorrect length (" LLintP " Bytes, " LLintP " expected)",
                     (LLint) back[i].r.size, (LLint) back[i].r.totalsize);
      } else {
        // a warning is enough
        hts_log_print(opt, LOG_WARNING,
                      "Incorrect length (" LLintP "!=" LLintP
                      " expected) for %s%s",
                      (LLint) back[i].r.size, (LLint) back[i].r.totalsize,
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
      }
    }
  }
}

/* Refuse slot i as "File too big" once size passes -m, or passes every size
   bound while a size rule refuses it, and delete a body written straight to
   disk. A redirect keeps its link and loses only its body. Return whether it
   refused. */
static hts_boolean back_refuse_over_max(httrackp *opt, struct_back *sback,
                                        int i, LLint size) {
  const lien_back *const back = &sback->lnk[i];
  // past every size bound, the rules' verdict no longer changes as size grows
  const LLint bound =
      fa_size_bound_max(*opt->filters.filters, *opt->filters.filptr);

  if (!back_size_refused(opt, back, &back->r, size, BACK_SIZE_MAX) &&
      (bound < 0 || size / 1024 <= bound ||
       !back_size_rules_refuse(opt, back, size)))
    return HTS_FALSE;
  if (HTTP_IS_REDIRECT(back->r.statuscode))
    back_drop_redirect_body(opt, sback, i);
  else
    back_refuse_too_big(opt, sback, i);
  return HTS_TRUE;
}

/* Parse a chunk-size line, the CRLF after a chunk, or the trailers. */
static void back_wait_chunk_line(httrackp *opt, cache_back *cache,
                                 struct_back *sback, int i) {
  lien_back *const back = sback->lnk;

  const hts_boolean in_trailers = back_in_chunk_trailers(&back[i]);

  /* The reader drops every CR, so a blank line is two LFs. */
  if (back[i].chunk_size > 0 &&
      back[i].chunk_adr[back[i].chunk_size - 1] == 10 &&
      (!in_trailers || back[i].chunk_size == 1 ||
       back[i].chunk_adr[back[i].chunk_size - 2] == 10)) {
    int chunk_size = -1;
    char chunk_data[64];

    if (in_trailers) {
      chunk_size = 0; /* fields discarded, the blank line ends the body */
    } else if (back[i].chunk_size < 32) { // not too big
      char *chstrip = back[i].chunk_adr;

      back[i].chunk_adr[back[i].chunk_size - 1] = '\0';
      // skip leading spaces or cr
      while (hts_isspace((unsigned char) *chstrip))
        chstrip++;
      chunk_data[0] = '\0';
      strncatbuff(chunk_data, chstrip, sizeof(chunk_data) - 2);
      // strip chunk-extension
      while ((chstrip = strchr(chunk_data, ';')))
        *chstrip = '\0';
      while ((chstrip = strchr(chunk_data, ' ')))
        *chstrip = '\0';
      while ((chstrip = strchr(chunk_data, '\r')))
        *chstrip = '\0';
      /* count from the bytes held, as a 206 resume starts at its offset */
      if (back[i].r.totalsize < 0)
        back[i].r.totalsize = back[i].r.size;
      if (back_status(&back[i]) == STATUS_CHUNK_WAIT) {
        /* Parse the hostile chunk size wide, because sscanf "%x"
           maps 80000000 to INT_MIN. */
        char *chunk_end = NULL;
        const unsigned long long chunk_value =
            strtoull(chunk_data, &chunk_end, 16);

        if (chunk_end != chunk_data && *chunk_end == '\0' &&
            chunk_value <= (unsigned long long) INT32_MAX) {
          chunk_size = (int) chunk_value;
          if (chunk_size > 0)
            back[i].chunk_blocksize =
                chunk_size; /* the data block chunk size */
          /* Only 0 ends the stream (#840). */
          else if (chunk_size == 0)
            back[i].chunk_blocksize = -1; /* ending */
          back[i].r.totalsize += chunk_size;
          /* Re-check -m and size rules per chunk, because the header carried
             no length (#1708). */
          if (back_refuse_over_max(opt, sback, i, back[i].r.totalsize)) {
            chunk_size = -1;
          } else if (back[i].r.adr != NULL ||
                     !back[i].r.is_write) { // Not to disk
            /* Refuse here what the next read would refuse, to avoid the
               realloc, unless back_wait_spill_oversize() takes the page. */
            if (!hts_inmem_size_fits(back[i].r.totalsize)) {
              if (!back_may_spill(opt, &back[i])) {
                hts_log_print(
                    opt, LOG_WARNING, "Chunked resource too large for %s%s",
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil);
                chunk_size = -1;
              }
            } else {
              char *const grown = (char *) realloct(
                  back[i].r.adr, (size_t) back[i].r.totalsize + 1);

              if (grown != NULL) {
                back[i].r.adr = grown;
              } else {
                /* r.totalsize already counts this chunk, so
                   dropping the buffer would have the next read
                   write past it. */
                hts_log_print(
                    opt, LOG_ERROR, "not enough memory (" LLintP ") for %s%s",
                    (LLint) back[i].r.totalsize,
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil);
                chunk_size = -1;
              }
            }
          }
        } else {
          hts_log_print(opt, LOG_WARNING, "Illegal chunk (%s) for %s%s",
                        back[i].chunk_adr, adr_nologin(opt, back[i].url_adr),
                        back[i].url_fil);
        }
      } else { /* STATUS_CHUNK_CR: the CRLF after the data */
        if (chunk_data[0] == '\0') {
          if (back[i].chunk_blocksize > 0)
            chunk_size =
                (int) back[i].chunk_blocksize; /* recent data chunk size */
          else if (back[i].chunk_blocksize == -1)
            chunk_size = 0; /* ending chunk */
          else
            chunk_size = 1; /* fake positive size for 1st chunk history */
        } else {
          hts_log_print(opt, LOG_WARNING, "illegal chunk CRLF (%s) for %s%s",
                        back[i].chunk_adr, adr_nologin(opt, back[i].url_adr),
                        back[i].url_fil);
        }
      }
    } else {
      hts_log_print(opt, LOG_WARNING, "chunk too big (" LLintP ") for %s%s",
                    (LLint) back[i].chunk_size,
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil);
    }

    // a non-empty chunk continues (or starts) the body
    if (back_status(&back[i]) == STATUS_CHUNK_CR && chunk_size > 0) {
      /* waiting for the next chunk */
      back[i].status = STATUS_CHUNK_WAIT;
    } else if (back_status(&back[i]) == STATUS_CHUNK_WAIT &&
               chunk_size == 0) {       /* final chunk */
      back[i].status = STATUS_CHUNK_CR; /* final CRLF */
    } else if (back_status(&back[i]) == STATUS_CHUNK_WAIT &&
               chunk_size >= 0) { /* will fetch data now */
      back[i].status = 1;         // fetch the body
    } else {                      /* zero-size-chunk-CRLF (end) or error */
      /* End, unless a refusal already finished the slot */
      if (back_status(&back[i]) != STATUS_READY &&
          (chunk_size != 0 || !back_refuse_by_size_rules(opt, sback, i)))
        back_set_finished(opt, sback, i);

      // finalize transfer if not temporary
      if (!IS_DELAYED_EXT(back[i].url_sav)) {
        hts_log_print(opt, LOG_TRACE, "finalizing at chunk end");
        back_finalize(opt, cache, sback, i);
      } else {
        if (back[i].r.statuscode == HTTP_OK) {
          hts_log_print(opt, LOG_WARNING,
                        "unexpected incomplete type with 200 code at %s%s",
                        adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        }
      }
      if (back[i].r.soc != INVALID_SOCKET) {
        /* Error */
        if (chunk_size < 0) {
          deletehttp(&back[i].r);
          deleteaddr(&back[i].r);
          back[i].r.statuscode = STATUSCODE_INVALID;
          strcpybuff(back[i].r.msg, "Invalid chunk");
        } else { /* if chunk_size == 0 */

          /* check the length once the chunks end */
          if ((back[i].r.totalsize >= 0)) {
            if (back[i].r.totalsize != back[i].r.size) { // mismatch
              if (!opt->tolerant) {
                deleteaddr(&back[i].r);
                back[i].r.statuscode = STATUSCODE_INVALID;
                strcpybuff(back[i].r.msg, "Incorrect length");
              } else {
                // a warning is enough
                hts_log_print(
                    opt, LOG_WARNING,
                    "Incorrect length (" LLintP "!=" LLintP
                    " expected) for %s%s",
                    (LLint) back[i].r.size, (LLint) back[i].r.totalsize,
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil);
              }
            }
          }
        }
      }
    }

    // free the chunk line buffer
    if (back[i].chunk_adr != NULL) {
      freet(back[i].chunk_adr);
      back[i].chunk_adr = NULL;
      back[i].chunk_size = 0;
      // NO! xxback[i].chunk_blocksize = 0;
    }

  } // chunk buffer holds a complete line
  //
}

/* What reading the header block leaves for the checks after it. */
typedef struct back_header_scan {
  hts_boolean has_nul;
  int noFreebuff;
  hts_boolean length_conflict;
  hts_boolean te_unreadable;
} back_header_scan;

/* Read the status line and the header fields of a complete header block. */
static void back_wait_read_fields(httrackp *opt, struct_back *sback, int i,
                                  back_header_scan *scan) {
  lien_back *const back = sback->lnk;

  char rcvd[2048];
  int ptr = 0;
  int adv = 0;
  int noFreebuff = 0;
  LLint content_length = -1;
  hts_boolean length_conflict = HTS_FALSE;
  hts_boolean has_te = HTS_FALSE;
  hts_boolean te_unreadable = HTS_FALSE;
  /* binput_line stops at a NUL, hiding the fields after it */
  const hts_boolean has_nul =
      back[i].r.adr[0] != '<' &&
      memchr(back[i].r.adr, '\0', (size_t) back[i].r.size) != NULL;

  if (has_nul) {
    hts_log_print(opt, LOG_WARNING,
                  "NUL byte in response header, response "
                  "dropped: %s%s",
                  adr_nologin(opt, back[i].url_adr), back[i].url_fil);
    back_slot_close_fail(opt, sback, i, STATUSCODE_INVALID,
                         "NUL byte in response header");
  } else if (back_status(&back[i]) != STATUS_READY && back[i].r.adr[0] != '<') {
    /* Hack for zero-length headers */
    // ----------------------------------------
    /* parse the header, status line first */
    const hts_boolean blind =
        back_read_status_line(back[i].r.adr, back[i].r.adr + back[i].r.size,
                              HTS_BUF_N(rcvd, 2000), &ptr);

    treatfirstline(&back[i].r, rcvd);
    /* refuse a status line cut before anything but blanks */
    if (blind) {
      back[i].r.statuscode = STATUSCODE_INVALID;
      strcpybuff(back[i].r.msg, "Status line too long");
    }

    if (_DEBUG_HEAD) {
      if (ioinfo) {
        hts_secret_fprintf(
            opt, ioinfo, "[%d] response for %s%s:\r\ncode=%d\r\n",
            back[i].r.debugid, jump_identification_const(back[i].url_adr),
            back[i].url_fil, back[i].r.statuscode);
        fprintfio(ioinfo, back[i].r.adr, ">>> ", opt);
        fprintf(ioinfo, "\r\n");
        fflush(ioinfo);
      } // _DEBUG_HEAD
    }
    // header fields (HTTP/0.9 is not supported)
    do {
      const hts_boolean cut =
          binput_line(back[i].r.adr + ptr, back[i].r.adr + back[i].r.size,
                      HTS_BUF_N(rcvd, 2000), &adv);

      ptr += adv;
      if (cut) {
        /* a length we cannot read whole is one we cannot
           compare */
        if (hts_starts_with_ci(rcvd, "Content-length:"))
          length_conflict = HTS_TRUE;
        /* A cut header could carry a truncated Location. */
        hts_log_print(opt, hts_header_is_read(rcvd) ? LOG_WARNING : LOG_DEBUG,
                      "Over-long header dropped for %s%s",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        continue;
      }
      /*
         if (_DEBUG_HEAD) {
         if (ioinfo) {
         fprintf(ioinfo,"(buffer)>%s\r\n",rcvd);
         fflush(ioinfo);
         }
         }
       */

      {
        const char *cl = rcvd;

        if (hts_skip_prefix_ci(&cl, "Content-length:") &&
            !hts_content_length_agrees(cl, &content_length))
          length_conflict = HTS_TRUE;
      }
      if (hts_starts_with_ci(rcvd, "Transfer-Encoding:"))
        has_te = HTS_TRUE;
      /* an interim 100's fields do not describe the final response */
      if (strnotempty(rcvd) && back[i].r.statuscode != HTTP_CONTINUE)
        treathead_opt(opt, opt->cookie, back[i].url_adr, back[i].url_fil,
                      &back[i].r, rcvd);

      // some buggy servers send a content-range with a 200
      if (back[i].r.statuscode == HTTP_OK) // 'OK'
        if (hts_starts_with_ci(rcvd, "content-range:")) {
          // Fake range (the file is complete)
          if (!(back[i].r.crange_start == 0 &&
                back[i].r.crange_end == back[i].r.crange - 1)) {
            back[i].r.statuscode = HTTP_PARTIAL_CONTENT; // force 206
          }
        }

    } while (strnotempty(rcvd));
    /* RFC 9112 6.3: a coding list not ending in chunked runs
       to close, whatever Content-Length says, except on the
       statuses that never carry a body */
    if (has_te && back[i].r.statuscode / 100 != 1 &&
        back[i].r.statuscode != HTTP_NO_CONTENT &&
        back[i].r.statuscode != HTTP_NOT_MODIFIED) {
      if (!back[i].r.is_chunk) {
        back[i].r.totalsize = -1;
        back[i].r.empty = 0;
        back[i].r.keep_alive = 0;
      }
      te_unreadable = back[i].r.transfer_coding == HTS_TE_UNREADABLE &&
                      !back[i].head_request;
    }
    // ----------------------------------------

  } else {
    // assume text/html, OK
    treatfirstline(&back[i].r, back[i].r.adr);
    noFreebuff = 1;
  }

  scan->has_nul = has_nul;
  scan->noFreebuff = noFreebuff;
  scan->length_conflict = length_conflict;
  scan->te_unreadable = te_unreadable;
}

/* Adjust the status before use: 416, 406, update errors, size hacks. */
static void back_wait_status_hacks(httrackp *opt, cache_back *cache,
                                   struct_back *sback, int i) {
  lien_back *const back = sback->lnk;
  char BIGSTK kept[HTS_URLMAXSIZE * 2];

  /*
     Solve "false" 416 problems
   */
  if (back[i].r.statuscode ==
      HTTP_REQUESTED_RANGE_NOT_SATISFIABLE) { // 'Requested Range Not
                                              // Satisfiable'
    // Example:
    // Range: bytes=2830-
    // ->
    // Content-Range: bytes */2830
    if (back[i].range_req_size == back[i].r.crange) {
      if (back_may_reuse_disk(opt, cache, sback, i, HTS_FALSE)) {
        back_keep_existing(opt, sback, i, back[i].range_req_size,
                           "matching size and timestamp");
      } else { // the file may be another URL's: refetch it whole
        back_restart_whole(opt, sback, i,
                           "Range not satisfiable, no cached copy: "
                           "restarting");
      }
    }
  }
  // transform 406 into 200 ; we'll catch embedded links inside the
  // choice page
  if (back[i].r.statuscode == 406) { // 'Not Acceptable'
    back[i].r.statuscode = HTTP_OK;
  }
  // On update, keep the good copy on error (mask as 304); skip
  // resume paths so a stale-partial 416 still re-fetches, and a 401 the typed
  // login will answer once filed.
  if (HTTP_IS_ERROR(back[i].r.statuscode) &&
      !hts_file_login_for_401(opt, &back[i].r, back[i].url_adr,
                              back[i].url_fil) &&
      back_previous_copy(opt, cache, &back[i], HTS_BUF(kept))) {
    hts_log_print(opt, LOG_NOTICE,
                  "Kept existing file %s after error %d (%s) "
                  "on update: %s%s",
                  kept, back[i].r.statuscode, back[i].r.msg,
                  adr_nologin(opt, back[i].url_adr), back[i].url_fil);
    hts_manifest_kept(opt, back[i].url_adr, back[i].url_fil,
                      back[i].r.statuscode, back[i].r.msg);
    hts_changes_stale(opt, kept);
    back[i].r.statuscode = HTTP_NOT_MODIFIED;
    deletehttp(&back[i].r);
  }
  // Various hacks to limit re-transfers when updating a mirror
  // Force update if same size detected
  if (opt->sizehack) {
    // We already have the file
    // and ask the remote server for an update
    // Some servers, especially dynamic pages severs, always
    // answer that the page has been modified since last visit
    // And answer with a 200 (OK) response, and the same page
    // If the size is the same, and the option has been set, we assume
    // that the file is identical - and therefore let's break the
    // connection
    if (back[i].is_update) { // update
      // only a file stored verbatim, as in the two blocks below
      if (back[i].r.statuscode == HTTP_OK && !back[i].testmode &&
          !is_hypertext_mime(opt, back[i].r.contenttype, back[i].url_fil) &&
          strnotempty(back[i].url_sav)) {
        htsblk r =
            cache_read(opt, cache, back[i].url_adr, back[i].url_fil, NULL,
                       hts_buf_none()); // read the cache entry

        if (r.statuscode == HTTP_OK) { // cache read OK
          LLint len1, len2;
          const LLint ondisk = fsize_utf8(back[i].url_sav);

          len1 = r.totalsize;
          len2 = back[i].r.totalsize;
          if (r.size > 0)
            len1 = r.size;
          if (len1 >= 0) {
            // the cache size records a past fetch, so the
            // copy on disk has to still agree with it
            if (len1 == len2 && ondisk == len2) {
              back[i].r.statuscode = HTTP_NOT_MODIFIED; // force NOT MODIFIED
              deletehttp(&back[i].r);
              hts_log_print(opt, LOG_NOTICE,
                            "Kept existing file %s (" LLintP
                            " bytes), matching the cached size: %s%s",
                            back[i].url_sav, (LLint) len1,
                            adr_nologin(opt, back[i].url_adr), back[i].url_fil);
            }
          }
        } else {
          hts_log_print(opt, LOG_WARNING,
                        "File seems complete (same size), but there was "
                        "a cache read error (%u): %s%s",
                        r.statuscode, adr_nologin(opt, back[i].url_adr),
                        back[i].url_fil);
        }
        if (r.adr) {
          freet(r.adr);
          r.adr = NULL;
        }
      }
    }
  }
  // Various hacks to limit re-transfers when updating a mirror
  // Detect already downloaded file (with another browser, for
  // example)
  if (opt->sizehack) {
    if (!back[i].is_update) { // not an update
      if (back[i].r.statuscode == HTTP_OK && !back[i].testmode) { // 'OK'
        if (!is_hypertext_mime(opt, back[i].r.contenttype,
                               back[i].url_fil)) { // not HTML
          if (strnotempty(back[i].url_sav)) {      // target found
            LLint size = fsize_utf8(back[i].url_sav);

            if (size >= 0) {
              if (back[i].r.totalsize == size && // same size!
                  back_may_reuse_disk(opt, cache, sback, i, HTS_TRUE)) {
                back_keep_existing(opt, sback, i, size,
                                   "matching the announced size");
              }
            }
          }
        }
      }
    }
  }
  // Various hacks to limit re-transfers when updating a mirror
  // Detect bad range: header
  if (opt->sizehack) {
    // We have request for a partial file (with a 'Range: NNN-'
    // header) and received a complete file notification (200), with
    // 'Content-length: NNN' it might be possible that we had the
    // complete file this is the case in *most* cases, so break the
    // connection
    if (back[i].r.is_write == 0) { // in memory
      if (back[i].r.adr == NULL) { // nothing written yet
        if (!back[i].testmode) {   // not test mode
          if (strnotempty(back[i].url_sav)) {
            if (strcmp(back[i].url_fil, "/robots.txt")) {
              if (back[i].r.statuscode == HTTP_OK) { // 'OK'
                if (!is_hypertext_mime(opt, back[i].r.contenttype,
                                       back[i].url_fil)) { // not HTML
                  if (back[i].r.statuscode == HTTP_OK) {   // "OK"
                    if (back[i].range_req_size > 0) { // but Range: requested
                      if (back[i].range_req_size == back[i].r.totalsize &&
                          back_may_reuse_disk(opt, cache, sback, i, HTS_TRUE)) {
                        back_keep_existing(opt, sback, i,
                                           back[i].range_req_size,
                                           "matching the announced size, "
                                           "range ignored");
                      }
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
  // END - Various hacks to limit re-transfers when updating a mirror
}

/* Load a 304 answer from the cache, which holds the current copy. */
static void back_wait_cache_hit(httrackp *opt, cache_back *cache,
                                struct_back *sback, int i,
                                hts_boolean server_sent_304) {
  lien_back *const back = sback->lnk;

  // read it from the cache
  // NOTE: no size check here
  /* clear everything but connection: switch, close, and
   * reswitch */
  {
    htsblk tmp;
    /* the cache entry takes the confining lines this answer sent */
    char *confines = back[i].r.headers;

    back[i].r.headers = NULL;
    hts_cache_trim_confines(&confines);
    memset(&tmp, 0, sizeof(tmp));
    back_connxfr(&back[i].r, &tmp);
    /* Only a server-sent 304 has revisit headers (#826). */
    if (server_sent_304)
      warc_move_request(&back[i].r, &tmp);
    /* the cache entry overwrites the whole struct, so drop
       what the 304 response still owns first (#782) */
    back_free_response(&back[i].r);
    back[i].r = cache_read(opt, cache, back[i].url_adr, back[i].url_fil,
                           back[i].url_sav, HTS_BUF(back[i].location_buffer));
    back[i].r.location = back[i].location_buffer;
    back_connxfr(&tmp, &back[i].r);
    warc_move_request(&tmp, &back[i].r);
    if (confines != NULL && confines[0] != '\0') {
      back[i].r.headers = confines;
    } else {
      freet(confines);
    }
  }

  /* without our cached copy, a server's 304 cannot vouch for a file on disk */
  if (back[i].r.statuscode == STATUSCODE_INVALID) {
    if (server_sent_304) {
      deletehttp(&back[i].r);
      back[i].r.statuscode = STATUSCODE_NON_FATAL;
      back[i].r.refetch_wholefile = HTS_TRUE; // retry whole, no Range (#581)
      strcpybuff(back[i].r.msg, "Not modified, but no cached copy: restarting");
      back_set_finished(opt, sback, i);
      return;
    }
    if (fexist_utf8(back[i].url_sav)) {
      back[i].r.statuscode = HTTP_OK; // OK
      strcpybuff(back[i].r.msg, "OK (cached)");
      back[i].r.is_file = 1;
      back[i].r.totalsize = back[i].r.size = fsize_utf8(back[i].url_sav);
      get_httptype_sized(opt, back[i].r.contenttype,
                         sizeof(back[i].r.contenttype), back[i].url_sav, 1);
      hts_log_print(opt, LOG_DEBUG,
                    "Not-modified status without cache guessed: %s%s",
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil);
    }
  }
  // Status is okay?
  if (back[i].r.statuscode != -1) { // read OK
    back_set_finished(opt, sback, i);
    back[i].r.notmodified = 1; // not modified
    // WARC must not claim a 304 the server never sent (#839)
    back[i].r.warc_forced_notmodified = server_sent_304 ? HTS_FALSE : HTS_TRUE;
    hts_log_print(opt, LOG_DEBUG, "File loaded after test from cache: %s%s",
                  adr_nologin(opt, back[i].url_adr), back[i].url_fil);

    /* hts_wait_delayed() finalizes a -%D0 placeholder under its real name */
    if (statuscode_is_http(back[i].r.statuscode) &&
        !hts_placeholder_awaits_type(opt, back[i].url_sav)) {
      hts_log_print(opt, LOG_TRACE, "finalizing after cache load");
      back_finalize(opt, cache, sback, i);
    }

  } else { // error
    back_set_finished(opt, sback, i);
  }
}

/* Start receiving the body, resuming a partial file on a 206. */
static void back_wait_start_body(httrackp *opt, cache_back *cache,
                                 struct_back *sback, int i, int noFreebuff) {
  lien_back *const back = sback->lnk;

  // free the request buffer
  if (!noFreebuff) {
    /* the cache stores the lines that confine the body */
    hts_cache_trim_confines(&back[i].r.headers);
    freet(back[i].r.adr);
    back[i].r.size = 0;
  }
  // handle 206 (partial content)
  // xxc: does this work when chunked?
  if (back[i].r.statuscode == 206) { // the tail, because the start is on disk
    LLint sz = fsize_utf8(back[i].url_sav);
    /* Resume at the server's Content-Range start, which
       may be earlier than asked (#198). */
    const LLint resume = back[i].r.crange_start;
    /* a coded tail can not be appended to the plain prefix */
    const hts_boolean range_ok =
        !back[i].r.compressed && back[i].r.crange > 0 && resume >= 0 &&
        resume <= (LLint) sz && back[i].r.crange_end == back[i].r.crange - 1 &&
        (back[i].r.totalsize < 0 ||
         back[i].r.totalsize == back[i].r.crange_end - resume + 1);

    /* a media list saved as text may be our rewritten or converted copy */
    const hts_boolean rewritten =
        is_hypertext_mime(opt, back[i].r.contenttype, back[i].url_sav) ||
        (may_be_hypertext_mime(opt, back[i].r.contenttype, back[i].url_sav) &&
         back_saved_looks_text(back[i].url_sav));
    /* the file may be another URL's */
    const hts_boolean foreign =
        !back_may_reuse_disk(opt, cache, sback, i, HTS_TRUE);

    if (sz >= 0 && range_ok) {
      char catbuff[CATBUFF_SIZE];

      if (!rewritten && !foreign) {
        if (opt->getmode & HTS_GETMODE_NONHTML) {
          filenote(&opt->state.strc, back[i].url_sav,
                   NULL); // mark the file as known
          file_notify(opt, back[i].url_adr, back[i].url_fil, back[i].url_sav, 0,
                      1, back[i].r.notmodified);
          back[i].r.out =
              FOPEN(fconv(catbuff, sizeof(catbuff), back[i].url_sav),
                    "r+b"); // resume in place
          if (back[i].r.out && opt->cache != 0) {
            // is_write bars a later spill, so end.spilled stays clear
            sback->end[i].wrote = HTS_TRUE;
            back[i].r.is_write = 1;
            back[i].r.size = resume;        // bytes already on disk
            back[i].r.statuscode = HTTP_OK; // force 'OK'
            if (back[i].r.totalsize >= 0)
              back[i].r.totalsize += resume; // -> full size
            // on error, refetch the whole file
            /* (off_t) is 32-bit on MSVC and wraps past 2GB */
            if (HTS_FTRUNCATE(back[i].r.out, resume) != 0) {
              back_close_out(&back[i]);
              (void) !url_savename_refname_remove(opt, back[i].url_adr,
                                                  back[i].url_fil);
              UNLINK(back[i].url_sav);
              back_set_finished(opt, sback, i);
              strcpybuff(back[i].r.msg, "Can not truncate partial file, "
                                        "restarting");
            } else {
              /* not (off_t): 32-bit on MSVC, truncating a
                 resume past 2GB */
              fseeko(back[i].r.out, resume, SEEK_SET);
              /* create a temporary reference file in case of
               * broken mirror */
              if (back_serialize_ref(opt, &back[i]) != 0) {
                hts_log_print(opt, LOG_WARNING,
                              "Could not create temporary "
                              "reference file for %s%s",
                              adr_nologin(opt, back[i].url_adr),
                              back[i].url_fil);
              }
            }
          } else { // cannot resume
            back_set_finished(opt, sback, i);
            strcpybuff(back[i].r.msg, "Can not open partial file");
          }
        }
      } else if (resume == 0 && (back[i].r.totalsize < 0 ||
                                 hts_inmem_size_fits(back[i].r.totalsize))) {
        // the whole body, and it fits in memory: take it as a 200
        back[i].r.statuscode = HTTP_OK;
      } else if (foreign) {
        hts_log_print(opt, LOG_NOTICE,
                      "Partial content for %s%s with no cached copy, "
                      "restarting",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        back_set_finished(opt, sback, i);
        strcpybuff(back[i].r.msg, "Partial file not cached, restarting");
      } else {
        /* the hypertext on disk is our rewritten copy, not the server's */
        hts_log_print(opt, LOG_NOTICE,
                      "Partial content for %s%s cannot extend the saved "
                      "page, restarting",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        back_set_finished(opt, sback, i);
        strcpybuff(back[i].r.msg, "Partial hypertext file, restarting");
      }
    } else if (sz >= 0) { // unusable range -> restart whole file
      hts_log_print(opt, LOG_WARNING,
                    "Unusable partial-content range for %s%s "
                    "(have " LLintP " bytes, got " LLintP "-" LLintP "/" LLintP
                    "), restarting",
                    adr_nologin(opt, back[i].url_adr), back[i].url_fil,
                    (LLint) sz, back[i].r.crange_start, back[i].r.crange_end,
                    back[i].r.crange);
      /* no Range sent: a saved copy, keep it if the refetch fails (#581) */
      if (!rewritten && back[i].range_req_size > 0) {
        (void) !url_savename_refname_remove(opt, back[i].url_adr,
                                            back[i].url_fil);
        UNLINK(back[i].url_sav);
      }
      back_set_finished(opt, sback, i);
      strcpybuff(back[i].r.msg, "Unusable partial content, restarting");
    } else { // partial not found
      back_set_finished(opt, sback, i);
      strcpybuff(back[i].r.msg, "Can not find partial file");
    }
    // error?
    if (back_status(&back[i]) == STATUS_READY) {
      if (back[i].r.soc != INVALID_SOCKET) {
        deletehttp(&back[i].r);
      }
      back[i].r.soc = INVALID_SOCKET;
      back[i].r.statuscode = STATUSCODE_NON_FATAL;
      // the resume was rejected: the retry must GET the whole
      // file, never re-Range a surviving partial/ref (#581)
      back[i].r.refetch_wholefile = HTS_TRUE;
      if (strnotempty(back[i].r.msg))
        strcpybuff(back[i].r.msg,
                   "Error attempting to solve status 206 (partial file)");
    }
  }

  // not finished, so an error
  if (back_status(&back[i]) != STATUS_READY) {
    if (!back[i].testmode) { // regular file

      if (back[i]
              .r.empty /* ?? && back[i].r.statuscode==HTTP_OK */) { // empty
                                                                    // response
        // close the connection
        back_maydeletehttp(opt, cache, sback, i);
        /* KA deletehttp(&back[i].r);
         * back[i].r.soc=INVALID_SOCKET; */
        back_set_finished(opt, sback, i);
        if (deleteaddr(&back[i].r) && (back[i].r.adr = (char *) malloct(2))) {
          back[i].r.adr[0] = 0;
        }
        /* locked or pinned = name pending; the waiter
           finalizes after patching url_sav (else: cached as
           .delayed, #5) */
        if (!back[i].locked) {
          hts_log_print(opt, LOG_TRACE, "finalizing empty");
          back_finalize(opt, cache, sback, i);
        }
      } else if (!back[i].r.is_chunk) { // not chunked
        back[i].is_chunk = 0;
        back[i].status = 1; // start body
      } else {
        back[i].is_chunk = 1;
        back[i].chunk_adr = NULL;
        back[i].chunk_size = 0;
        back[i].chunk_blocksize = 0;
        back[i].status = STATUS_CHUNK_WAIT; // start body wait chunk
        back[i].r.totalsize = -1;           /* devalidate size! (rfc) */
      }
      if (back[i].rateout > 0) {
        back[i].rateout_time = time_local(); // for the transfer rate
      }
    } else { // test mode: never start the body
      back_set_finished(opt, sback, i);
      deletehttp(&back[i].r);
      if (back[i].r.statuscode == HTTP_OK) {
        strcpybuff(back[i].r.msg, "Test: OK");
        back[i].r.statuscode = STATUSCODE_TEST_OK; // test passed
      } else { // test failed: keep the error, for information
        char tempo[1000];

        strcpybuff(tempo, back[i].r.msg);
        strcpybuff(back[i].r.msg, "Test: ");
        strcatbuff(back[i].r.msg, tempo);
      }
    }
  }
}

/* Pause value held while the hook runs. hts_setpause() never writes it. */
#define CHALLENGE_PAUSE_MARK 2

hts_boolean back_wait_challenge(httrackp *opt, struct_back *sback, int i,
                                hts_boolean bot) {
  lien_back *const back = &sback->lnk[i];
  const int code = back->r.statuscode;
  const char *const location = back->r.location != NULL ? back->r.location : "";
  char url[HTS_URLMAXSIZE * 2];
  char BIGSTK target[HTS_URLMAXSIZE * 2];
  char BIGSTK bundle_url[HTS_URLMAXSIZE * 2];
  hts_challenge challenge;
  hts_boolean marked;

  if (!HAS_CALLBACK(opt, challenge) || (!bot && !HTTP_IS_REDIRECT(code)))
    return HTS_FALSE;
  hts_link_url_nologin(back->url_adr, back->url_fil, HTS_BUF(url));
  challenge.url = url;
  challenge.status = code;
  challenge.reason = bot ? HTS_CHALLENGE_BOT : HTS_CHALLENGE_REDIRECT;
  challenge.location = location;
  challenge.looks_like_login =
      !bot && back_location_is_login(hts_span_of(location)) &&
      !back_location_is_login(hts_span_of(back->url_fil));
  hts_bundle_login(opt, back->url_adr, &challenge.bundle, &challenge.login);
  challenge.hits_login = back_location_hits_login(
      challenge.login, back->url_adr, back->url_fil, location);
  back_challenge_target(back->url_adr, back->url_fil, location, bot,
                        HTS_BUF(target));
  challenge.target = target;
  challenge.bundle_url = NULL;
  if (challenge.bundle != NULL) {
    hts_bundle_start_url(opt, back->url_adr, HTS_BUF(bundle_url));
    if (bundle_url[0] != '\0')
      challenge.bundle_url = bundle_url;
  }
  /* paused before the hook, so a resume from inside it is kept */
  marked = hts_cas_int(&opt->state._hts_setpause, 0, CHALLENGE_PAUSE_MARK);
  if (RUN_CALLBACK1(opt, challenge, &challenge) != HTS_CHALLENGE_PAUSE) {
    if (marked)
      (void) hts_cas_int(&opt->state._hts_setpause, CHALLENGE_PAUSE_MARK, 0);
    return HTS_FALSE;
  }
  if (marked)
    (void) hts_cas_int(&opt->state._hts_setpause, CHALLENGE_PAUSE_MARK, 1);
  hts_log_print(opt, LOG_NOTICE,
                "Crawl paused on a %s at %s%s, which is fetched again on "
                "resume",
                bot ? "bot challenge" : "redirect",
                adr_nologin(opt, back->url_adr), back->url_fil);
  hts_control_challenge(opt, url);
  back_slot_close_fail(opt, sback, i, STATUSCODE_CHALLENGE,
                       "Challenge, fetched again on resume");
  return HTS_TRUE;
}

/* Parse the response headers once they are complete. Return HTS_FALSE
   on a Status 100, whose headers are followed by the real ones. */
static hts_boolean back_wait_headers(httrackp *opt, cache_back *cache,
                                     struct_back *sback, int i) {
  lien_back *const back = sback->lnk;

  //
  if (back[i].r.size >= 2) {
    // double LF
    if (((back[i].r.adr[back[i].r.size - 1] == 10) &&
         (back[i].r.adr[back[i].r.size - 2] == 10)) ||
        (back[i].r.adr[0] == '<') /* bogus server */
    ) {
      back_header_scan scan;

      back_wait_read_fields(opt, sback, i, &scan);

      /* RFC 9112 6.3: lengths that disagree leave the body's end
         unknown, so the response and its connection are dropped.
         An interim 100 has no body to frame. */
      if (scan.length_conflict && back[i].r.statuscode != HTTP_CONTINUE) {
        hts_log_print(opt, LOG_WARNING,
                      "Conflicting Content-Length, response "
                      "dropped: %s%s",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        back_slot_close_fail(opt, sback, i, STATUSCODE_INVALID,
                             "Conflicting Content-Length");
      } else if (scan.te_unreadable) {
        /* saving the coded bytes would pass them off as the page */
        back_slot_close_fail(opt, sback, i, STATUSCODE_INVALID,
                             "Unsupported Transfer-Encoding");
      } else if (!scan.has_nul) {
        /* a plugin must not see the header of a dropped response */
        int test_head = RUN_CALLBACK6(
            opt, receivehead, back[i].r.adr, back[i].url_adr, back[i].url_fil,
            back[i].referer_adr, back[i].referer_fil, &back[i].r);
        if (test_head != 1) {
          hts_log_print(opt, LOG_WARNING,
                        "External wrapper aborted transfer, "
                        "breaking connection: %s%s",
                        adr_nologin(opt, back[i].url_adr), back[i].url_fil);
          back_slot_close_fail(opt, sback, i, STATUSCODE_INVALID,
                               "External wrapper aborted transfer");
        }
      }

      // Free headers memory now
      // Actually, save them for informational purpose
      if (!scan.noFreebuff) {
        char *block = back[i].r.adr;

        back[i].r.adr = NULL;
        deleteaddr(&back[i].r);
        back[i].r.headers = block;
      }
      // Stash the raw response headers for WARC (deleteaddr frees
      // r.headers on the next response, before back_finalize)
      if (StringNotEmpty(opt->warc_file))
        warc_stash_response(&back[i].r, back[i].r.headers);

      const hts_boolean bot = back_is_bot_challenge(&back[i].r);

      /* Say a bot challenge caused the 4xx (#1732). */
      if (!sback->bot_challenge_noted && bot) {
        sback->bot_challenge_noted = HTS_TRUE;
        hts_log_print(opt, LOG_WARNING,
                      "Bot protection challenge at %s%s: the "
                      "server refused the request (cf-mitigated "
                      "header) rather than failing it",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        hts_log_print(opt, LOG_WARNING,
                      "Solve the challenge in a browser, then pass "
                      "its cookies with --cookies-file and its "
                      "exact User-Agent with --user-agent. The "
                      "clearance expires, and is tied to that "
                      "browser's address and User-Agent.");
      }

      if (back_wait_challenge(opt, sback, i, bot))
        return HTS_TRUE;

      /*
         Status code and header-response hacks
       */

      // Check response : 203 == 200
      if (back[i].r.statuscode == HTTP_NON_AUTHORITATIVE_INFORMATION) {
        back[i].r.statuscode = HTTP_OK; // force "OK"
      } else if (back[i].r.statuscode == HTTP_CONTINUE) {
        back[i].status = STATUS_WAIT_HEADERS;
        back[i].r.size = 0;
        back[i].r.totalsize = -1;
        back[i].chunk_size = 0;
        back[i].r.statuscode = STATUSCODE_INVALID;
        back[i].r.msg[0] = '\0';
        /* the interim block is not the final response's headers */
        freet(back[i].r.headers);
        hts_log_print(opt, LOG_DEBUG,
                      "Status 100 detected for %s%s, continuing headers",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        return HTS_FALSE;
      }

      // The *-hacks below force 304 only on a complete file.
      const hts_boolean server_sent_304 =
          (back[i].r.statuscode == HTTP_NOT_MODIFIED);

      back_wait_status_hacks(opt, cache, sback, i);

      /* size refused by the wizard? */
      if (back[i].r.soc != INVALID_SOCKET &&
          back_headers_too_big(opt, &back[i], HTS_TRUE)) {
        if (HTTP_IS_REDIRECT(back[i].r.statuscode))
          back_drop_redirect_body(opt, sback, i);
        else
          back_set_too_big(opt, sback, i);
      }

      // Out-of-protocol 304 to a Range resume: the file is still
      // partial, so drop it and refetch instead of trusting it.
      if (server_sent_304 && back[i].range_req_size > 0) {
        (void) !url_savename_refname_remove(opt, back[i].url_adr,
                                            back[i].url_fil);
        UNLINK(back[i].url_sav);
        back_restart_whole(opt, sback, i, "Bogus 304 on resume, restarting");
      }

      // HEAD request: done
      if (back[i].head_request) {
        hts_log_print(opt, LOG_DEBUG, "Tested file: %s%s",
                      adr_nologin(opt, back[i].url_adr), back[i].url_fil);
        // a GET test leaves its body unread, so only a HEAD may keep the socket
        if (!back[i].http11 || back[i].head_request != 1) {
          deletehttp(&back[i].r);
        }
        back_set_finished(opt, sback, i);
      }
      // a 304 carries no type, so the filter judges the cached one
      else if (back[i].r.statuscode == HTTP_NOT_MODIFIED) {
        /* a 304 to an unconditional GET cannot vouch for that file either */
        if (server_sent_304 &&
            back_cached_body_foreign(opt, cache, back[i].url_adr,
                                     back[i].url_fil, back[i].url_sav))
          back_restart_whole(opt, sback, i,
                             "Not modified, but the cached copy may be another "
                             "URL's: restarting");
        else if (!back_exclude_cached_mime(opt, cache, sback, i))
          back_wait_cache_hit(opt, cache, sback, i, server_sent_304);
      }
      // a -mime: filter refuses the type: skip the body (#58)
      else if (HTTP_IS_OK(back[i].r.statuscode) &&
               back_exclude_mime(opt, sback, i, back[i].r.contenttype)) {
        back_write_moved_page(opt, &back[i]);
      } else {
        back_wait_start_body(opt, cache, sback, i, scan.noFreebuff);
      }

      /*} */

    } // double LF
  } // r.size>=2
  return HTS_TRUE;
}

/* Read what arrived on a slot, then parse its headers or body. */
static void back_wait_receive(back_wait_state *w, httrackp *opt,
                              cache_back *cache, struct_back *sback, int i) {
  lien_back *const back = sback->lnk;
  int dispo = 0;

  // does a slot need the timeout check?
  if (!w->check_timeouts)
    if (back[i].timeout > 0)
      w->check_timeouts = 1;

  // data available?
  // ## if (back[i].url_adr[0]!=lOCAL_CHAR)
  if (back[i].r.is_file)
    dispo = 1;
#if HTS_USEOPENSSL
  else if (back[i].r.ssl)
    dispo = 1;
#endif
  else
    dispo = FD_ISSET(back[i].r.soc, &w->fds);

  // Check transfer rate!
  if (!w->max_read_bytes)
    dispo = 0; // limit transfer rate

  /* Leave the bytes in the socket until the unlock lets the page spill. */
  if (dispo && back_spill_waits_unlock(opt, &back[i], (int) w->max_read_bytes))
    dispo = 0;

  if (dispo) { // data available
    LLint retour_fread;

    w->busy_recv = 1; // still receiving

    // range size hack old location

#if HTS_DIRECTDISK
    back_wait_direct_disk(opt, cache, sback, i);
    back_wait_spill_oversize(opt, cache, sback, i, (int) w->max_read_bytes);
#endif

    // read from the socket or the file
    if (back_status(&back[i])) {
      if (back_status(&back[i]) == STATUS_WAIT_HEADERS)
        retour_fread = http_xfread1(&(back[i].r), HTS_XFREAD_LINE_BLOCK);
      else if (back_status(&back[i]) == STATUS_CHUNK_WAIT ||
               back_status(&back[i]) == STATUS_CHUNK_CR) {
        // save r, then read into the chunk buffer
        htsblk r;
        /* Block mode bounds the trailer section, which declares no length
           of its own, by HTS_LINE_BLOCK_SIZE. */
        const int chunk_read_mode = back_in_chunk_trailers(&back[i])
                                        ? HTS_XFREAD_LINE_BLOCK
                                        : HTS_XFREAD_LINE;

        memcpy(&r, &(back[i].r), sizeof(htsblk));
        back[i].r.is_write = 0; // in memory
        back[i].r.adr = back[i].chunk_adr;
        back[i].r.size = back[i].chunk_size;
        back[i].r.totalsize = -1; // total unknown
        back[i].r.out = NULL;
        back[i].r.is_file = 0;
        //
        // one line, or the whole trailer block
        retour_fread = http_xfread1(&(back[i].r), chunk_read_mode);
        // keep the chunk buffer, then restore r
        back[i].chunk_adr = back[i].r.adr;
        back[i].chunk_size = back[i].r.size;
        memcpy(&(back[i].r), &r, sizeof(htsblk));
      } else if (back[i].is_chunk) { // chunked: cap the read size
        retour_fread = (int) http_xfread1(
            &(back[i].r),
            (int) hts_min_i64(back[i].r.totalsize - back[i].r.size,
                              w->max_read_bytes));
      } else
        retour_fread =
            (int) http_xfread1(&(back[i].r), (int) w->max_read_bytes);
    } else
      retour_fread =
          READ_EOF; // interrupted or cancelled internally (maybe no error)

    // in a chunk, check whether it ended
    /* Skipped on a write error: these completion tests read r.size,
       which counts bytes read, and would relaunder the error into EOF. */
    if (back_status(&back[i]) == STATUS_TRANSFER &&
        !statuscode_is_write_error(back[i].r.statuscode)) {
      /* No Content-Length, so check -m and size rules as bytes arrive */
      if (!back[i].is_chunk && back[i].r.totalsize < 0 && retour_fread > 0 &&
          back_refuse_over_max(opt, sback, i, back[i].r.size))
        return;
      if (back[i].is_chunk) {                        // wait for the next chunk
        if (back[i].r.size == back[i].r.totalsize) { // end of chunk
          back[i].status = STATUS_CHUNK_CR;          /* fetch ending CRLF */
          if (back[i].chunk_adr != NULL) {
            freet(back[i].chunk_adr);
            back[i].chunk_adr = NULL;
          }
          back[i].chunk_size = 0;
          retour_fread = 0; // no error
        }
      } else if (back[i].r.keep_alive) {
        if (back[i].r.size == back[i].r.totalsize) {
          retour_fread = READ_EOF; // end
        }
      }
    }

    if (retour_fread > 0) {
      sback->connect_fallback[i].reused = HTS_FALSE;
    } else if (retour_fread < 0 &&
               back_status(&back[i]) == STATUS_WAIT_HEADERS &&
               back_reconnect_reused(opt, sback, i)) {
      return;
    }
    if (retour_fread < 0) { // end of reception
      back_wait_end_transfer(opt, cache, sback, i, retour_fread);
    } else if (retour_fread > 0) { // data and no error
      if (back[i].timeout > 0) {
        back_timeout_refresh(sback, i);
      }
      // chunk lines or response headers
      if (back_status(&back[i]) == STATUS_CHUNK_WAIT ||
          back_status(&back[i]) == STATUS_CHUNK_CR) {
        back_wait_chunk_line(opt, cache, sback, i);
      } else if (back_status(&back[i]) == STATUS_WAIT_HEADERS) {
        if (!back_wait_headers(opt, cache, sback, i))
          return; // Status 100: more headers follow
      } // status 99
    } // data and no error
  } // data available

  /* funny log for commandline users */
  if (opt->verbosedisplay == HTS_VERBOSE_SIMPLE) {
    if (back_status(&back[i]) == STATUS_READY) {
      if (back[i].r.statuscode == HTTP_OK)
        printf("* %s%s (" LLintP " bytes) - OK\n",
               adr_nologin(opt, back[i].url_adr), back[i].url_fil,
               (LLint) back[i].r.size);
      else
        printf("* %s%s (" LLintP " bytes) - %d\n",
               adr_nologin(opt, back[i].url_adr), back[i].url_fil,
               (LLint) back[i].r.size, back[i].r.statuscode);
      fflush(stdout);
    }
  }
}

/* Fail the slots past --timeout or under --min-rate. */
static void back_wait_check_timeouts(httrackp *opt, struct_back *sback,
                                     int start) {
  int i;
  lien_back *const back = sback->lnk;

  const TStamp act = time_local(); // the rate check counts seconds
  const hts_mono act_mono = hts_mono_now();
  BACK_FOR_EACH_BUSY_FROM(sback, start, i) {
    // back_dns_poll() times out STATUS_WAIT_DNS
    if (back_is_live(back_status(&back[i])) &&
        back_status(&back[i]) != STATUS_WAIT_DNS) {
      if (back[i].timeout > 0) {
        // The fallback to the next address runs before the timeout below,
        // so it wins the tie.
        if (back_status(&back[i]) == STATUS_CONNECTING) {
          const hts_connect_fallback *const cf = &sback->connect_fallback[i];

          if (back_connect_fallback_due(cf->addr_index, cf->addr_count,
                                        cf->timeout_since, act_mono,
                                        back[i].timeout)) {
            const hts_boolean unanswered = !back_was_connected(sback, i);

            if (!back_connect_next(opt, sback, i, HTS_TRUE))
              back_connect_fail(opt, sback, i, unanswered);
            continue;
          }
        }
        if (hts_timeout_elapsed(sback->connect_fallback[i].timeout_since,
                                act_mono, back[i].timeout)) {
          const int slot_status = back_status(&back[i]);

          hts_log_print(opt, LOG_DEBUG, "connection timed out for %s%s",
                        adr_nologin(opt, back[i].url_adr), back[i].url_fil);
          sback->end[i].connect_failed =
              slot_status == STATUS_CONNECTING && !back_was_connected(sback, i);
          if (back[i].r.soc != INVALID_SOCKET) {
            deletehttp(&back[i].r);
          }
          back_slot_fail(opt, sback, i, STATUSCODE_TIMEOUT,
                         slot_status == STATUS_CONNECTING ? "Connect Time Out"
                         : slot_status == STATUS_SSL_WAIT_HANDSHAKE
                             ? "SSL/TLS Handshake Time Out"
                             : "Receive Time Out");
        } else if ((back[i].rateout > 0) &&
                   (back_status(&back[i]) < STATUS_WAIT_HEADERS)) {
          if (((int) (act - back[i].rateout_time)) >=
              HTS_WATCHRATE) { // checker au bout de 15s
            if ((int) ((back[i].r.size) / (act - back[i].rateout_time)) <
                back[i].rateout) { // trop lent
              if (back[i].r.soc != INVALID_SOCKET) {
                deletehttp(&back[i].r);
              }
              back_slot_fail(opt, sback, i, STATUSCODE_SLOW,
                             "Transfer Rate Too Low");
            }
          }
        }
      }
    }
  }
}

void back_wait(struct_back *sback, httrackp *opt, cache_back *cache,
               TStamp stat_timestart) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  int i;
  back_wait_state w;
  int max_loop; // maximum passes over the slots
  int max_loop_chk = 0;
  const unsigned int mod_random =
      (unsigned int) (time_local() + hts_stat_recv_get());
  const int start = back_max > 0 ? (int) (mod_random % back_max) : 0;

  // max. number of loops
  max_loop = 8;

#if 1
  // Cleanup the stack to save space!
  back_clean(opt, cache, sback);
#endif

  if (hts_load_acquire_int(&opt->state.stop)) {
    const int aborted = back_abort_stopped(opt, sback);

    if (aborted > 0)
      hts_log_print(opt, LOG_WARNING,
                    "Mirror stopped by user, %d transfer(s) aborted", aborted);
  }

  /* Time/size limit exceeded past grace: abort in-flight transfers so no wait
     loop starves (#481, #77). */
  if (!back_checkmirror(opt)) {
    const hts_mirror_limit limit = back_mirror_limit(opt);
    const char *const reason =
        (limit == HTS_MIRROR_LIMIT_SIZE) ? "size limit" : "time limit";
    const int aborted = back_abort_limit(opt, sback, limit);

    if (aborted > 0)
      hts_log_print(opt, LOG_WARNING, "%s reached, %d transfer(s) aborted",
                    reason, aborted);
    return;
  }

  // receive while data arrives, for at most max_loop passes
  w.do_wait = 0;
  w.check_timeouts = 0;
  do {
    w.busy_state = w.busy_recv = 0;
    w.dns_wait = 0;

    FD_ZERO(&w.fds);
    FD_ZERO(&w.fds_c);
    FD_ZERO(&w.fds_e);
    w.nsockets = 0;
    w.max_read_bytes = TAILLE_BUFFER; // maximum bytes that can be read
    w.nfds = INVALID_SOCKET;

    back_wait_register_sockets(&w, opt, sback, start);
    if (w.do_wait)
      back_wait_select(&w);
    back_wait_read_budget(&w, opt);

    BACK_FOR_EACH_BUSY_FROM(sback, start, i) {
      back_wait_reap_socket_error(&w, opt, cache, sback, i);
      // One status read serves every branch below.
      const int st = back_status(&back[i]);
      if (st == STATUS_CONNECTING) {
        back_wait_connect(&w, opt, sback, i);
      }
#if HTS_USEOPENSSL
      else if (st == STATUS_SSL_WAIT_HANDSHAKE) {
        back_wait_ssl_handshake(&w, opt, sback, i);
      }
#endif
      else if (back_ftp_handed_back(&back[i])) {
        back_ftp_reap(opt, cache, sback, i);
      } else if (st > 0 && st < 1000 && st != STATUS_WAIT_DNS) {
        back_wait_receive(&w, opt, cache, sback, i);
      }
    }

    if (w.check_timeouts)
      back_wait_check_timeouts(opt, sback, start);
    max_loop--;
    max_loop_chk++;
  } while ((w.busy_state || sback->debug_greedy_recv) && (w.busy_recv) &&
           (max_loop > 0));
  if ((!w.busy_recv) && (!w.busy_state)) {
    if (max_loop_chk >= 1) {
      Sleep(10); // a short pause, so an idle loop does not spin
    }
  }
}

/* Does a size rule (RULES) or -m (MAX) refuse b's body r at bytes? A rule
   judges only a 200 body, so a redirect or an error page is never filtered by
   size; -m bounds every body. */
static hts_boolean back_size_refused(httrackp *opt, const lien_back *b,
                                     const htsblk *r, LLint bytes,
                                     back_size_check which) {
  if (bytes < 0)
    return HTS_FALSE;
  if ((which & BACK_SIZE_RULES) != 0 && r->statuscode == HTTP_OK &&
      hts_size_rules_refuse(opt, b->url_adr, b->url_fil, bytes))
    return HTS_TRUE;
  return (which & BACK_SIZE_MAX) != 0 &&
         istoobig(opt, bytes, b->maxfile_html, b->maxfile_nonhtml,
                  r->contenttype);
}

/* Do the size rules or -m refuse the length the headers announce? A 206 is
   judged as the whole 200 file it completes. */
static hts_boolean back_headers_too_big(httrackp *opt, const lien_back *eback,
                                        hts_boolean only_totalsize) {
  const hts_boolean partial =
      eback->r.statuscode == HTTP_PARTIAL_CONTENT && eback->r.crange > 0;
  /* the announced length wins over a total that understates it */
  const LLint size = partial ? hts_max_i64(eback->r.crange, eback->r.totalsize)
                     : only_totalsize
                         ? eback->r.totalsize
                         : hts_max_i64(eback->r.totalsize, eback->r.size);
  /* A 200 body to decode is judged once decoded, by back_unpack_checked() */
  const hts_boolean decoded_later =
      size > 0 && !eback->testmode && back_decodes_body(eback);
  htsblk whole;

  if (!partial)
    return back_size_refused(opt, eback, &eback->r, size,
                             decoded_later ? BACK_SIZE_MAX : BACK_SIZE_ALL);
  whole = eback->r;
  whole.statuscode = HTTP_OK;
  return back_size_refused(opt, eback, &whole, size,
                           decoded_later ? BACK_SIZE_MAX : BACK_SIZE_ALL);
}

/* Grace left to the smooth stop before in-flight transfers are aborted. */
static int back_maxtime_grace(const int maxtime) {
  return hts_max_int(5, hts_min_int(30, maxtime / 10));
}

TStamp back_maxtime_deadline_ms(const int maxtime, const TStamp from_ms) {
  if (maxtime <= 0)
    return 0;
  return hts_max_i64((TStamp) maxtime * 1000, from_ms) +
         (TStamp) back_maxtime_grace(maxtime) * 1000;
}

/* Bytes the smooth stop may overrun before in-flight transfers are aborted. */
static LLint back_maxsize_grace(const LLint maxsite) { return maxsite / 10; }

/* Which cap must hard-stop the mirror (#77, #481)? -M counts received bytes,
   because saved bytes undercount redirect-heavy crawls (#520). */
static hts_boolean back_maxsize_reached(const httrackp *opt) {
  return opt->maxsite > 0 && hts_stat_recv_get() >= opt->maxsite;
}

static hts_boolean back_maxtime_reached(const httrackp *opt) {
  return opt->maxtime > 0 &&
         hts_mirror_elapsed_ms() >= (TStamp) opt->maxtime * 1000;
}

/* Has a cap been reached? */
static hts_boolean back_mirror_capped(const httrackp *opt) {
  return back_maxsize_reached(opt) || back_maxtime_reached(opt);
}

/* Did the user stop the run, rather than a cap or a crashed worker? A cut is
   always the user's, even under a cap. */
static hts_boolean back_user_stopped(const httrackp *opt) {
  const int stop = hts_load_acquire_int(&opt->state.stop);

  return (stop >= HTS_STOP_CUT ||
          (stop == HTS_STOP_FINISH && !back_mirror_capped(opt))) &&
         hts_load_acquire_int(&opt->state.exit_xh) != -1;
}

/* See htsback.h. */
hts_mirror_limit back_stop_cap(const httrackp *opt) {
  if (back_user_stopped(opt))
    return HTS_MIRROR_LIMIT_NONE;
  if (back_maxsize_reached(opt))
    return HTS_MIRROR_LIMIT_SIZE;
  if (back_maxtime_reached(opt))
    return HTS_MIRROR_LIMIT_TIME;
  return HTS_MIRROR_LIMIT_NONE;
}

/* Why the run is stopping, as hts-run.json names it. */
static hts_run_reason back_stop_reason(const httrackp *opt) {
  if (back_user_stopped(opt))
    return HTS_RUN_REASON_STOPPED;
  switch (back_stop_cap(opt)) {
  case HTS_MIRROR_LIMIT_SIZE:
    return HTS_RUN_REASON_MAX_SIZE;
  case HTS_MIRROR_LIMIT_TIME:
    return HTS_RUN_REASON_MAX_TIME;
  case HTS_MIRROR_LIMIT_NONE:
    break;
  }
  return HTS_RUN_REASON_ABORTED;
}

/* The message of a slot a stop ends, which names a cap rather than the user. */
static const char *back_stop_msg(const httrackp *opt) {
  const hts_run_reason why = back_stop_reason(opt);

  if (why == HTS_RUN_REASON_STOPPED)
    return "mirror stopped by user";
  if (why == HTS_RUN_REASON_MAX_SIZE)
    return "Mirror Size Limit";
  if (why == HTS_RUN_REASON_MAX_TIME)
    return "Mirror Time Out";
  return "mirror stopped";
}

/* See htsback.h. */
void back_mark_stopped(const httrackp *opt, htsblk *r, hts_fetch_end *end) {
  r->statuscode = STATUSCODE_INVALID;
  htsblk_failf(r, "%s", back_stop_msg(opt));
  if (end != NULL)
    end->stop_reason = back_stop_reason(opt);
}

/* This warns for the first refused link, and back_delete_all() counts the
   others. */
static void back_note_cancel_refusal(httrackp *opt, struct_back *sback,
                                     const char *adr, const char *fil) {
  hts_log_print(opt, sback->cancel_refused++ == 0 ? LOG_WARNING : LOG_DEBUG,
                "File not added due to mirror cancel: %s%s",
                adr_nologin(opt, adr), fil);
}

/* Fail slot p, not yet started, because the run is stopping. */
static void back_stop_slot(httrackp *opt, struct_back *sback, int p) {
  back_slot_fail(opt, sback, p, STATUSCODE_INVALID, back_stop_msg(opt));
  sback->end[p].stop_reason = back_stop_reason(opt);
  if (back_user_stopped(opt))
    sback->cancelled[p] = HTS_TRUE;
}

static hts_mirror_limit back_mirror_limit(httrackp *opt) {
  if (back_maxsize_reached(opt)) {
    const LLint over = hts_stat_recv_get() - opt->maxsite;

    if (over >= back_maxsize_grace(opt->maxsite))
      return HTS_MIRROR_LIMIT_SIZE;
  }
  if (back_maxtime_reached(opt)) {
    const TStamp over = hts_mirror_elapsed_ms() - (TStamp) opt->maxtime * 1000;

    if (over >= (TStamp) back_maxtime_grace(opt->maxtime) * 1000)
      return HTS_MIRROR_LIMIT_TIME;
  }
  return HTS_MIRROR_LIMIT_NONE;
}

/* See htsback.h. */
void back_check_worker_fault(httrackp *opt) {
  /* -1 means already aborted. It outranks a user stop, which exits 0. */
  if (!hts_worker_faulted() || hts_load_acquire_int(&opt->state.exit_xh) == -1)
    return;
  hts_log_print(opt, LOG_ERROR,
                "Mirror aborted: a worker thread crashed and the front end "
                "recovered it, so the mirror cannot be trusted");
  hts_mutexlock(&opt->state.lock);
  (void) hts_raise_int(&opt->state.stop, HTS_STOP_ENGINE);
  hts_store_release_int(&opt->state.exit_xh, -1);
  hts_mutexrelease(&opt->state.lock);
}

int back_checkmirror(httrackp *opt) {
  /* Request a smooth stop the first time a cap is reached. It is the engine's
     stop, so a user's Stop that follows is still the first one. */
  if (back_maxsize_reached(opt) &&
      hts_cas_int(&opt->state.stop, 0, HTS_STOP_ENGINE)) {
    hts_log_print(opt, LOG_ERROR,
                  "More than " LLintP
                  " bytes have been transferred.. giving up",
                  (LLint) opt->maxsite);
  }
  if (back_maxtime_reached(opt) &&
      hts_cas_int(&opt->state.stop, 0, HTS_STOP_ENGINE)) {
    hts_log_print(opt, LOG_ERROR, "More than %d seconds passed.. giving up",
                  opt->maxtime);
  }
  back_check_worker_fault(opt);
  /* hard stop once a cap overruns its grace (callers must stop waiting) */
  return back_mirror_limit(opt) == HTS_MIRROR_LIMIT_NONE;
}

// octets transférés + add
LLint back_transferred(LLint nb, struct_back * sback) {
  lien_back *const back = sback->lnk;
  int i;

  /* bytes of transfers in progress */
  BACK_FOR_EACH_BUSY(sback, i) {
    const int st = back_status(&back[i]);

    if ((st > 0) && (st < 99 || st >= 1000))
      nb += hts_load_relaxed_llint(&back[i].r.size);
  }
  // stored (ready) slots
  if (sback->ready != NULL) {
    nb += sback->ready_size_bytes;
  }
  return nb;
}

// backing info
// j: 1=show sockets 2=show others 3=show all
void back_info(struct_back * sback, int i, int j, FILE * fp) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(i >= 0 && i < back_max);
  if (back_holds_transfer(&back[i])) {
    // Size s for url_adr and url_fil (HTS_URLMAXSIZE*2 each) plus framing,
    // or back_infostr's bounded appends abort on a long URL.
    char BIGSTK s[HTS_URLMAXSIZE * 4 + 1024];

    s[0] = '\0';
    back_infostr(sback, i, j, HTS_BUF(s));
    strcatbuff(s, LF);
    fprintf(fp, "%s", s);
  }
}

// backing info
// j: 1=show sockets 2=show others 3=show all
void back_infostr(struct_back *sback, int i, int j, hts_buf s) {
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;

  assertf(i >= 0 && i < back_max);
  if (back_holds_transfer(&back[i])) {
    int aff = 0;

    if (j & 1) {
      const int status = back_status(&back[i]);
      const char *tag = NULL;

      /* the connect tag is not shown with the URL, and INFOSC has no space */
      if (status == STATUS_CONNECTING || status == STATUS_WAIT_DNS) {
        hts_buf_cat(s, "CONNECT ");
      } else if (status == STATUS_WAIT_HEADERS) {
        tag = "INFOS ";
      } else if (status == STATUS_CHUNK_WAIT || status == STATUS_CHUNK_CR) {
        tag = "INFOSC";
      } else if (status > 0) {
        tag = "RECEIVE ";
      }
      if (tag != NULL) {
        hts_buf_cat(s, tag);
        aff = 1;
      }
    }
    if ((j & 2) && back_status(&back[i]) == STATUS_READY) {
      static const struct {
        int code;
        const char *text;
      } names[] = {
          {200, "READY "},     {-1, "ERROR "},       {-2, "TIMEOUT "},
          {-3, "TOOSLOW "},    {400, "BADREQUEST "}, {401, "FORBIDDEN "},
          {403, "FORBIDDEN "}, {404, "NOT FOUND "},  {500, "SERVERROR "}};

      size_t k;

      for (k = 0; k < sizeof(names) / sizeof(names[0]); k++) {
        if (names[k].code == back[i].r.statuscode) {
          hts_buf_cat(s, names[k].text);
          break;
        }
      }
      if (k == sizeof(names) / sizeof(names[0])) {
        char s2[256];

        snprintf(s2, sizeof(s2), "ERROR(%d)", back[i].r.statuscode);
        hts_buf_cat(s, s2);
      }
      aff = 1;
    }

    if (aff) {
      {
        char BIGSTK s2[HTS_URLMAXSIZE * 2 + 1024];

        snprintf(s2, sizeof(s2), "\"%s", back[i].url_adr);
        hts_buf_cat(s, s2);

        if (back[i].url_fil[0] != '/')
          hts_buf_cat(s, "/");
        snprintf(s2, sizeof(s2), "%s\" ", back[i].url_fil);
        hts_buf_cat(s, s2);
        snprintf(s2, sizeof(s2), LLintP " " LLintP " ",
                 hts_load_relaxed_llint(&back[i].r.size),
                 hts_load_relaxed_llint(&back[i].r.totalsize));
        hts_buf_cat(s, s2);
      }
    }
  }
}

// -- backing --

/* Smallest accepted row: up to the last v1 field. */
#define HTS_TRANSFER_SIZE_V1                                                   \
  (offsetof(hts_transfer, chunk_size) + sizeof(LLint))

/* hts_cancel_transfer() requests held at once; a GUI sends one per click. */
#define TRANSFER_CANCEL_MAX 64

typedef struct transfer_cancel {
  int slot;
  unsigned int id;
} transfer_cancel;

/* opt->transfers: the rows hts_get_transfers() hands out, and the cancels
   hts_cancel_transfer() queued for the crawl thread. */
typedef struct transfer_copy {
  TypedArray(hts_transfer) rows;
  transfer_cancel cancel[TRANSFER_CANCEL_MAX];
  size_t ncancel;
} transfer_copy;

static hts_transfer_state back_transfer_state(int status) {
  switch ((HTTrackStatus) status) {
  case STATUS_ALIVE:
    return HTS_TRANSFER_KEEPALIVE;
  case STATUS_FREE:
    return HTS_TRANSFER_OTHER;
  case STATUS_READY:
    return HTS_TRANSFER_DONE;
  case STATUS_TRANSFER:
  case STATUS_CHUNK_CR:
  case STATUS_CHUNK_WAIT:
    return HTS_TRANSFER_RECEIVE;
  case STATUS_WAIT_HEADERS:
    return HTS_TRANSFER_REQUEST;
  case STATUS_CONNECTING:
    return HTS_TRANSFER_CONNECTING;
  case STATUS_WAIT_DNS:
    return HTS_TRANSFER_DNS;
  case STATUS_SSL_WAIT_HANDSHAKE:
    return HTS_TRANSFER_TLS;
  case STATUS_FTP_TRANSFER:
  case STATUS_FTP_READY:
    return HTS_TRANSFER_FTP;
  }
  /* the engine reads the whole range below the request as a body read */
  return status > STATUS_READY && status < STATUS_WAIT_HEADERS
             ? HTS_TRANSFER_RECEIVE
             : HTS_TRANSFER_OTHER;
}

/* An FTP worker may be rewriting src, so stop at its end even with no NUL. */
static void transfer_text(hts_buf dst, const char *src, size_t srcsize) {
  /* clipping is the contract, so a short copy is no error */
  (void) !hts_buf_put_span_clip(dst, hts_span_at(src, strnlen(src, srcsize)));
}

static void transfer_fill(hts_transfer *t, const lien_back *b, int slot,
                          int status, hts_boolean current) {
  memset(t, 0, sizeof(*t));
  t->struct_size = sizeof(*t);
  t->slot = slot;
  t->current = current;
  t->state = back_transfer_state(status);
  t->statuscode = b->r.statuscode;
  t->size_done = hts_load_relaxed_llint(&b->r.size);
  t->size_total = hts_load_relaxed_llint(&b->r.totalsize);
  transfer_text(HTS_BUF(t->url_adr), b->url_adr, sizeof(b->url_adr));
  transfer_text(HTS_BUF(t->url_fil), b->url_fil, sizeof(b->url_fil));
  transfer_text(HTS_BUF(t->url_sav), b->url_sav, sizeof(b->url_sav));
  transfer_text(HTS_BUF(t->location), b->location_buffer,
                sizeof(b->location_buffer));
  transfer_text(HTS_BUF(t->mime), b->r.contenttype, sizeof(b->r.contenttype));
  transfer_text(HTS_BUF(t->charset), b->r.charset, sizeof(b->r.charset));
  transfer_text(HTS_BUF(t->msg), b->r.msg, sizeof(b->r.msg));
  transfer_text(HTS_BUF(t->info), b->info, sizeof(b->info));
  t->http11 = b->r.req.http11 != 0;
  t->chunked = b->r.is_chunk != 0;
  t->in_chunk = b->is_chunk != 0;
  t->is_update = b->is_update != 0;
  t->not_modified = b->r.notmodified != 0;
  t->compressed = b->r.compressed != 0;
  t->is_write = b->r.is_write != 0;
  t->is_file = b->r.is_file != 0;
  t->test_mode = b->testmode != 0;
  t->head_request = b->head_request != 0;
  t->chunk_size = b->chunk_size;
}

int back_transfers_collect(const lien_back *back, int back_max, int back_index,
                           hts_transfer *out, size_t n) {
  const int start = back_index >= 0 && back_index < back_max ? back_index : 0;
  int count = 0;
  int i;

  if (back == NULL || back_max <= 0)
    return 0;
  for (i = 0; i < back_max; i++) {
    /* (start + i) % back_max, with no sum that could wrap */
    const int slot = i < back_max - start ? start + i : i - (back_max - start);
    const lien_back *const b = &back[slot];
    const int status = hts_load_acquire_int(&b->status);

    if (status == STATUS_FREE)
      continue;
    if ((size_t) count < n)
      transfer_fill(&out[count], b, slot, status, slot == back_index);
    count++;
  }
  return count;
}

void back_transfers_publish(httrackp *opt, const struct_back *sback,
                            int back_index) {
  transfer_copy *copy;

  hts_mutexlock(&opt->state.lock);
  copy = (transfer_copy *) opt->transfers;
  if (copy != NULL) {
    TypedArraySize(copy->rows) = 0;
    /* no memory leaves the copy empty, which the next tick retries */
    if (sback != NULL && sback->lnk != NULL && sback->count > 0 &&
        TypedArrayReserve(copy->rows, (size_t) sback->count)) {
      size_t i;

      TypedArraySize(copy->rows) = (size_t) back_transfers_collect(
          sback->lnk, sback->count, back_index, TypedArrayElts(copy->rows),
          (size_t) sback->count);
      for (i = 0; i < TypedArraySize(copy->rows); i++) {
        hts_transfer *const t = &TypedArrayAt(copy->rows, i);

        t->id = sback->ids[t->slot];
      }
    }
    /* a mirror that ended applies no cancel */
    if (sback == NULL)
      copy->ncancel = 0;
  }
  hts_mutexrelease(&opt->state.lock);
}

/* Cancel slot i, a transfer in flight. The caller reads the slot's status once
   and passes it as status. An FTP slot is only flagged, because its worker
   owns it. */
static void back_cancel_slot(httrackp *opt, struct_back *sback, int i,
                             int status) {
  lien_back *const b = &sback->lnk[i];

  /* matters only if the transfer then fails */
  sback->cancelled[i] = HTS_TRUE;
  if (status == STATUS_FTP_TRANSFER) {
    /* a cap's reason, set first, stays */
    (void) !ftp_flag_stop(b, FTP_STOP_USER);
    return;
  }
  if (b->r.soc != INVALID_SOCKET)
    deletehttp(&b->r);
  b->r.soc = INVALID_SOCKET;
  back_slot_fail(opt, sback, i, STATUSCODE_INVALID, "Cancelled by User");
}

void back_transfers_cancel(httrackp *opt, struct_back *sback) {
  transfer_cancel todo[TRANSFER_CANCEL_MAX];
  size_t n = 0;
  size_t k;
  transfer_copy *copy;

  hts_mutexlock(&opt->state.lock);
  copy = (transfer_copy *) opt->transfers;
  if (copy != NULL) {
    n = copy->ncancel;
    memcpy(todo, copy->cancel, n * sizeof(todo[0]));
    copy->ncancel = 0;
  }
  hts_mutexrelease(&opt->state.lock);
  for (k = 0; k < n; k++) {
    const int slot = todo[k].slot;
    /* read once, as the path cancel in htsmirror.c does for FTP slots */
    const int status = slot >= 0 && slot < sback->count
                           ? hts_load_acquire_int(&sback->lnk[slot].status)
                           : STATUS_FREE;

    if (status > STATUS_READY && sback->ids[slot] == todo[k].id) {
      back_cancel_slot(opt, sback, slot, status);
    } else {
      hts_log_print(opt, LOG_DEBUG,
                    "Cancel ignored, transfer %u in slot %d is over",
                    todo[k].id, slot);
    }
  }
}

void back_apply_cancels(httrackp *opt, struct_back *sback) {
  char *s;
  int i;

  while ((s = hts_cancel_file_pop(opt)) != NULL) {
    if (strnotempty(s)) {
      hts_boolean matched = HTS_FALSE;

      for (i = 0; i < sback->count; i++) {
        /* Once, and with the acquire matching ftp_worker_release(): two
           reads can straddle a worker publishing STATUS_FTP_READY and
           take the teardown arm for a slot it still owned. */
        const int status = hts_load_acquire_int(&sback->lnk[i].status);

        if (status > STATUS_READY && strcmp(sback->lnk[i].url_sav, s) == 0) {
          matched = HTS_TRUE;
          back_cancel_slot(opt, sback, i, status);
        }
      }
      if (!matched) {
        hts_log_print(opt, LOG_WARNING,
                      "Cancel ignored, no transfer in progress has this "
                      "save path (finished, or a URL was passed): %s",
                      s);
      }
      s[0] = '\0';
    }
    freet(s);
  }
  back_transfers_cancel(opt, sback);
}

HTSEXT_API hts_boolean hts_cancel_transfer(httrackp *opt, int slot,
                                           unsigned int id) {
  hts_boolean queued = HTS_FALSE;
  transfer_copy *copy;

  if (opt == NULL || id == 0)
    return HTS_FALSE;
  hts_mutexlock(&opt->state.lock);
  copy = (transfer_copy *) opt->transfers;
  if (copy != NULL) {
    hts_boolean shown = HTS_FALSE;
    size_t i;

    /* only a row the caller could have read names a transfer */
    for (i = 0; i < TypedArraySize(copy->rows) && !shown; i++) {
      const hts_transfer *const t = &TypedArrayAt(copy->rows, i);

      shown = t->slot == slot && t->id == id;
    }
    for (i = 0; shown && !queued && i < copy->ncancel; i++)
      queued = copy->cancel[i].slot == slot && copy->cancel[i].id == id;
    if (shown && !queued && copy->ncancel < TRANSFER_CANCEL_MAX) {
      copy->cancel[copy->ncancel].slot = slot;
      copy->cancel[copy->ncancel].id = id;
      copy->ncancel++;
      queued = HTS_TRUE;
    }
  }
  hts_mutexrelease(&opt->state.lock);
  return queued;
}

void back_transfers_free(httrackp *opt) {
  transfer_copy *const copy = (transfer_copy *) opt->transfers;

  if (copy != NULL) {
    TypedArrayFree(copy->rows);
    freet(opt->transfers);
  }
}

HTSEXT_API int hts_get_transfers(httrackp *opt, hts_transfer *out, size_t n,
                                 size_t elem_size) {
  const size_t fill =
      elem_size < sizeof(hts_transfer) ? elem_size : sizeof(hts_transfer);
  transfer_copy *copy;
  int count;

  if (opt == NULL || (out == NULL && n != 0) ||
      elem_size < HTS_TRANSFER_SIZE_V1)
    return -1;
  hts_mutexlock(&opt->state.lock);
  copy = (transfer_copy *) opt->transfers;
  if (copy == NULL) {
    /* the first call only turns the copy on */
    copy = (transfer_copy *) calloct(1, sizeof(*copy));
    opt->transfers = copy;
    count = copy != NULL ? 0 : -1;
  } else {
    const size_t size = TypedArraySize(copy->rows);
    size_t i;

    for (i = 0; i < n && i < size; i++) {
      char *const row = (char *) out + i * elem_size;

      memcpy(row, &TypedArrayAt(copy->rows, i), fill);
      memset(row + fill, 0, elem_size - fill);
      ((hts_transfer *) (void *) row)->struct_size = fill;
    }
    count = (int) size;
  }
  hts_mutexrelease(&opt->state.lock);
  return count;
}
