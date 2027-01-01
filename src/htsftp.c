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
/* File: basic FTP protocol manager                             */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

// Gestion protocole ftp
// Version .05 (01/2000)

#include "htsftp.h"
#include "htscontrol.h"

#include "htscore.h"
#include "htsio.h"
#include "htsthread.h"
#include "htscrashtest.h"
#include "htsencoding.h"
#include "htsshared.h"

#include <limits.h>
#include <stdarg.h>
#include <stdint.h>

#ifdef _WIN32
#else
//inet_ntoa
#include <arpa/inet.h>
#endif

#ifdef _WIN32
#ifndef __cplusplus
// DOS
#include <process.h>            /* _beginthread, _endthread */
#endif
#endif

/* Passive FTP; overridable so CI can compile the active branch (#1091). */
#ifndef FTP_PASV
#define FTP_PASV 1
#endif

#define FTP_DEBUG 0

/* Wait up to timeout seconds for soc to become readable. Optional back ends the
   wait on a stop, opt clips it to --max-time. */
static hts_poll_result wait_socket_receive(lien_back *back, T_SOC soc,
                                           int timeout, const httrackp *opt);
static void run_launch_ftp(FTPDownloadStruct *pStruct);
static hts_boolean stop_ftp(lien_back *back);

/* Live FTP workers, registered at spawn. Do not free their slots or opt while
   the list is non-empty (#1051). */
static FTPDownloadStruct *ftp_workers = NULL;
static htsmutex ftp_workers_mutex = HTSMUTEX_INIT;

static void ftp_worker_register(FTPDownloadStruct *worker) {
  hts_mutexlock(&ftp_workers_mutex);
  worker->pNext = ftp_workers;
  ftp_workers = worker;
  hts_mutexrelease(&ftp_workers_mutex);
}

/* Leave the live list. The caller holds ftp_workers_mutex. */
static void ftp_worker_unlink(FTPDownloadStruct *worker) {
  FTPDownloadStruct **prev;

  for (prev = &ftp_workers; *prev != NULL; prev = &(*prev)->pNext) {
    if (*prev == worker) {
      *prev = worker->pNext;
      break;
    }
  }
}

/* Whether any worker is still registered, as ftp_stop_workers() sees it. That
   walk dereferences every entry, so one left behind is a use-after-free. */
static hts_boolean ftp_workers_live(void) {
  hts_boolean live;

  hts_mutexlock(&ftp_workers_mutex);
  live = ftp_workers != NULL;
  hts_mutexrelease(&ftp_workers_mutex);
  return live;
}

hts_boolean ftp_workers_hold(const httrackp *opt) {
  const FTPDownloadStruct *worker;
  hts_boolean held = HTS_FALSE;

  hts_mutexlock(&ftp_workers_mutex);
  for (worker = ftp_workers; worker != NULL && !held; worker = worker->pNext)
    held = worker->pOpt == opt;
  hts_mutexrelease(&ftp_workers_mutex);
  return held;
}

void ftp_stop_workers(void) {
  int wait;

  do {
    FTPDownloadStruct *worker;

    hts_mutexlock(&ftp_workers_mutex);
    /* Re-raise each pass to catch a worker registered meanwhile, keeping a
       cap's reason. Its slot is still live, because back_delete_all() drains
       before back_free(). */
    for (worker = ftp_workers; worker != NULL; worker = worker->pNext)
      (void) !ftp_flag_stop(worker->pBack, FTP_STOP_USER);
    wait = ftp_workers != NULL;
    hts_mutexrelease(&ftp_workers_mutex);
    if (wait)
      Sleep(100);
  } while (wait);
}

/* Hand the slot back to the crawl thread, as 'error' where the transfer did not
   finish. Nobody would ever reap one left in STATUS_FTP_TRANSFER. */
static void ftp_worker_release(FTPDownloadStruct *worker, const char *error) {
  if (error != NULL) {
    strcpybuff(worker->pBack->r.msg, error);
    worker->pBack->r.statuscode = STATUSCODE_INVALID;
  }
  /* Publish and unlink in one step, or a teardown could set stop_ftp on a slot
     the crawl thread owns again. */
  hts_mutexlock(&ftp_workers_mutex);
  hts_store_release_int(&worker->pBack->status, STATUS_FTP_READY);
  ftp_worker_unlink(worker);
  hts_mutexrelease(&ftp_workers_mutex);
  freet(worker);
}

/* Runs as every worker's tail, even where a recovered fault cut the body short
   (see hts_newthread_tail). */
static void ftp_worker_done(void *pP) {
  FTPDownloadStruct *const worker = (FTPDownloadStruct *) pP;

  ftp_worker_release(worker,
                     worker->body_returned ? NULL : "FTP transfer interrupted");
}

static void back_launch_ftp(void *pP) {
  FTPDownloadStruct *pStruct = (FTPDownloadStruct *) pP;

  if (pStruct == NULL) {
#if FTP_DEBUG
    printf("[ftp error: no args]\n");
#endif
    return;
  }

  hts_crash_test_worker(HTS_CRASH_WORKER_FTP);

  /* Initialize */
  hts_init();

  // lancer ftp
#if FTP_DEBUG
  printf("[Launching main ftp routine]\n");
#endif
  run_launch_ftp(pStruct);

  pStruct->body_returned = HTS_TRUE;
}

/* See htsftp.h. The tail is called here as the thread layer calls it, since a
   worker that faults for real cannot be had on demand. */
int ftp_worker_selftests(void) {
  static const char kept[] = "what the transfer said";
  int err = 0;
  int round;

  for (round = 0; round < 2; round++) {
    const hts_boolean returned = (round == 0) ? HTS_FALSE : HTS_TRUE;
    FTPDownloadStruct *const worker = calloct(1, sizeof(*worker));
    lien_back back;

    assertf(worker != NULL);
    memset(&back, 0, sizeof(back));
    back.status = STATUS_FTP_TRANSFER;
    back.r.statuscode = 200;
    strcpybuff(back.r.msg, kept);
    worker->pBack = &back;
    worker->body_returned = returned;
    ftp_worker_register(worker);
    ftp_worker_done(worker);

    if (ftp_workers != NULL) {
      fprintf(stderr, "ftp-worker-selftest: the tail left the worker "
                      "registered, so ftp_stop_workers() would never return\n");
      err++;
    }
    if (back_status(&back) != STATUS_FTP_READY) {
      fprintf(stderr, "ftp-worker-selftest: slot status %d, expected %d\n",
              back_status(&back), STATUS_FTP_READY);
      err++;
    }
    if (returned) {
      if (back.r.statuscode != 200 || strcmp(back.r.msg, kept) != 0) {
        fprintf(stderr,
                "ftp-worker-selftest: the tail overwrote a finished transfer "
                "with %d '%s'\n",
                back.r.statuscode, back.r.msg);
        err++;
      }
    } else if (back.r.statuscode != STATUSCODE_INVALID ||
               strcmp(back.r.msg, "FTP transfer interrupted") != 0) {
      fprintf(stderr,
              "ftp-worker-selftest: a cut-short transfer reads %d '%s'\n",
              back.r.statuscode, back.r.msg);
      err++;
    }
  }
  return err;
}

/* --- The slot handoff, across a real worker thread (see htsftp.h) --- */

/* Enough rounds for a publish to land between two back_wait() passes too. */
#define FTP_HANDOFF_ROUNDS 32
/* The settle tells a blocked tail from one the scheduler never ran. */
#define FTP_HANDOFF_SETTLE 500
/* Spins per wait, at 1ms each, sized to fit the 600s test guard. */
#define FTP_HANDOFF_SPINS 2000

/* A worker's payload, negative so back_wait()'s reap skips back_finalize().
   An unpublished slot reads 0 and "". */
#define FTP_HANDOFF_CODE STATUSCODE_INVALID
static const char ftp_handoff_msg[] = "Transfer complete";

/* Stands in for run_launch_ftp(), writing the payload back_wait() reads. */
static void ftp_handoff_body(void *pP) {
  FTPDownloadStruct *const worker = (FTPDownloadStruct *) pP;

  strcpybuff(worker->pBack->r.msg, ftp_handoff_msg);
  worker->pBack->r.statuscode = FTP_HANDOFF_CODE;
  worker->pBack->r.size = (LLint) sizeof(ftp_handoff_msg);
  worker->body_returned = HTS_TRUE;
}

static int ftp_handoff_at_tail = 0;

/* Raise the flag one call before ftp_worker_done() publishes the slot, so a
   test waiting on it gains no ordering over the publish that follows. */
static void ftp_handoff_tail(void *pP) {
  hts_store_release_int(&ftp_handoff_at_tail, 1);
  ftp_worker_done(pP);
}

/* Spawn a worker on the registered slot. The caller releases it on a refusal,
   since ftp_worker_release() wants a lock the second phase already holds. */
static hts_boolean ftp_handoff_spawn(FTPDownloadStruct *worker,
                                     void (*tail)(void *)) {
  if (hts_newthread_tail(ftp_handoff_body, worker, tail) == 0)
    return HTS_TRUE;
  fprintf(stderr, "ftp-handoff-selftest: cannot spawn a worker\n");
  return HTS_FALSE;
}

/* Wait for *flag to read 'value'. HTS_FALSE once the spin budget is out. */
static hts_boolean ftp_handoff_await(const int *flag, int value) {
  int spins;

  for (spins = 0; hts_load_acquire_int(flag) != value; spins++) {
    if (spins >= FTP_HANDOFF_SPINS)
      return HTS_FALSE;
    Sleep(1);
  }
  return HTS_TRUE;
}

/* Take slot 0, the only one, and put a fresh worker on it and on the live list,
   not yet running. The caller spawns it, because the second phase takes the
   list lock in between. */
static FTPDownloadStruct *ftp_handoff_register(struct_back *sback) {
  FTPDownloadStruct *const worker = calloct(1, sizeof(*worker));
  const int p = back_search_quick(sback);
  lien_back *slot;

  assertf(worker != NULL);
  assertf(p == 0);
  slot = &sback->lnk[p];
  slot->status = STATUS_FTP_TRANSFER;
  worker->pBack = slot;
  ftp_handoff_at_tail = 0;
  ftp_worker_register(worker);
  return worker;
}

/* Drive back_wait() until the worker has left the list, and once more:
   ftp_workers_live()'s lock carries nothing from the publish. */
static void ftp_handoff_drive(struct_back *sback, httrackp *opt,
                              cache_back *cache) {
  int spins;

  for (spins = 0; spins < FTP_HANDOFF_SPINS; spins++) {
    back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
    if (!ftp_workers_live())
      break;
    Sleep(1);
  }
  back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
}

/* back_wait() reaped the slot, carrying the payload its worker published. */
static int ftp_handoff_check_reaped(const lien_back *slot, int round) {
  if (back_status(slot) != STATUS_READY) {
    fprintf(stderr,
            "ftp-handoff-selftest: round %d left status %d, so back_wait() "
            "never reaped the slot\n",
            round, back_status(slot));
    return 1;
  }
  if (slot->r.statuscode != FTP_HANDOFF_CODE ||
      strcmp(slot->r.msg, ftp_handoff_msg) != 0 ||
      slot->r.size != (LLint) sizeof(ftp_handoff_msg)) {
    fprintf(stderr,
            "ftp-handoff-selftest: round %d read %d '%s' " LLintP
            " behind the status back_wait() reaped\n",
            round, slot->r.statuscode, slot->r.msg, (LLint) slot->r.size);
    return 1;
  }
  return 0;
}

/* See htsftp.h. */
int ftp_handoff_selftests(httrackp *opt) {
  struct_back *sback = back_new(opt, 1);
  cache_back cache;
  int err = 0;
  int round;

  if (sback == NULL) {
    fprintf(stderr, "ftp-handoff-selftest: no backing table\n");
    return 1;
  }
  memset(&cache, 0, sizeof(cache));

  /* url_sav stays empty for every round, which keeps back_clean()'s sweeps off
     the slot: they all want a save name. */
  for (round = 0; round < FTP_HANDOFF_ROUNDS && err == 0; round++) {
    lien_back *const slot = &sback->lnk[0];

    FTPDownloadStruct *const worker = ftp_handoff_register(sback);

    if (!ftp_handoff_spawn(worker, ftp_handoff_tail)) {
      ftp_worker_release(worker, "Unable to launch FTP thread");
      err++;
      break;
    }
    /* Wait on the tail's flag rather than on the slot, so the wait does not
       stand in for the acquire back_wait() has to bring itself. */
    if (!ftp_handoff_await(&ftp_handoff_at_tail, 1)) {
      fprintf(stderr, "ftp-handoff-selftest: round %d never reached the tail\n",
              round);
      err++;
    }
    ftp_handoff_drive(sback, opt, &cache);
    htsthread_wait();
    if (ftp_workers_live()) {
      fprintf(stderr,
              "ftp-handoff-selftest: round %d left a worker registered, so "
              "ftp_stop_workers() would walk a freed one\n",
              round);
      err++;
    } else {
      err += ftp_handoff_check_reaped(slot, round);
    }
    back_clear_entry(slot);
  }

  /* A teardown holding the live-worker list raises stop_ftp through the slot,
     so no worker may hand its slot back meanwhile. */
  {
    lien_back *const slot = &sback->lnk[0];
    FTPDownloadStruct *const worker = ftp_handoff_register(sback);

    /* Held before the worker exists, so its publish has nowhere to slip in. */
    hts_mutexlock(&ftp_workers_mutex);
    if (!ftp_handoff_spawn(worker, ftp_handoff_tail)) {
      hts_mutexrelease(&ftp_workers_mutex);
      ftp_worker_release(worker, "Unable to launch FTP thread");
      back_free(&sback);
      return err + 1;
    }
    if (!ftp_handoff_await(&ftp_handoff_at_tail, 1)) {
      fprintf(stderr, "ftp-handoff-selftest: the tail never ran\n");
      err++;
    } else {
      Sleep(FTP_HANDOFF_SETTLE);
      if (hts_load_acquire_int(&slot->status) != STATUS_FTP_TRANSFER) {
        fprintf(stderr, "ftp-handoff-selftest: a worker handed its slot back "
                        "while the live-worker list was held\n");
        err++;
      }
    }
    hts_mutexrelease(&ftp_workers_mutex);
    htsthread_wait();
    if (ftp_workers_live()) {
      fprintf(stderr, "ftp-handoff-selftest: the held round left a worker "
                      "registered\n");
      err++;
    }
    if (back_status(slot) != STATUS_FTP_READY) {
      fprintf(stderr,
              "ftp-handoff-selftest: the released list left status %d\n",
              back_status(slot));
      err++;
    }
    back_clear_entry(slot);
  }
  back_free(&sback);
  return err;
}

// lancer en back
void launch_ftp(FTPDownloadStruct * params) {
  // DOS
#if FTP_DEBUG
  printf("[Launching main ftp thread]\n");
#endif
  params->body_returned = HTS_FALSE;
  ftp_worker_register(params);
  if (hts_newthread_tail(back_launch_ftp, (void *) params, ftp_worker_done) !=
      0) {
    /* ftp_stop_workers() would never return on a slot left registered. */
    ftp_worker_release(params, "Unable to launch FTP thread");
  }
}

// closes and invalidates, for run_launch_ftp's single cleanup
static void soc_close(T_SOC *soc) {
  hts_closesocket(*soc);
  *soc = INVALID_SOCKET;
}

/* deletesoc() that also invalidates, so the cleanup at done: skips it. */
static void deletesoc_invalidate(T_SOC *soc) {
  deletesoc(*soc);
  *soc = INVALID_SOCKET;
}

/* htsblk_failf() for a permanent failure. */
#define ftp_fail(R, ...)                                                       \
  do {                                                                         \
    htsblk *const ftp_fail_r = (R);                                            \
    htsblk_failf(ftp_fail_r, __VA_ARGS__);                                     \
    ftp_fail_r->statuscode = STATUSCODE_INVALID;                               \
  } while (0)

/* Read a reply. A read failure fails the transfer, never reaching a parser. */
static HTS_CHECK_RESULT hts_boolean ftp_reply(lien_back *back, T_SOC soc,
                                              hts_buf line, int timeout,
                                              const httrackp *opt) {
  const hts_ftp_line_status st = get_ftp_line(back, soc, line, timeout, opt);

  if (st == HTS_FTP_LINE_OK)
    return HTS_TRUE;
  if (stop_ftp(back)) // the stop, not the wait it cut short, is the reason
    return HTS_FALSE;
  switch (st) {
  case HTS_FTP_LINE_TIMEOUT:
    ftp_fail(&back->r, "FTP read timeout (%d)", timeout);
    break;
  default:
    ftp_fail(&back->r, "FTP read error");
    break;
  }
  return HTS_FALSE;
}

/* Send cmd, which may be line itself, then read its reply into line. Fails
   the transfer as ftp_reply() does, or on a stop. */
static HTS_CHECK_RESULT hts_boolean ftp_exchange(lien_back *back, T_SOC soc,
                                                 const char *cmd, hts_buf line,
                                                 int timeout,
                                                 const httrackp *opt) {
  if (!send_line(back, soc, cmd, timeout, opt)) {
    if (!stop_ftp(back))
      ftp_fail(&back->r, "FTP write error");
    return HTS_FALSE;
  }
  return ftp_reply(back, soc, line, timeout, opt) && !stop_ftp(back);
}

/* Show INFO as the status, then exchange the command FMT formats into line. */
static HTS_CHECK_RESULT HTS_PRINTF_FUN(7, 8) hts_boolean
    ftp_send_command(lien_back *back, T_SOC soc, const char *info, hts_buf line,
                     int timeout, const httrackp *opt, const char *fmt, ...) {
  va_list args;

  strcpybuff(back->info, info);
  va_start(args, fmt);
  (void) vsnprintf(line.p, line.size, fmt, args);
  va_end(args);
  return ftp_exchange(back, soc, line.p, line, timeout, opt);
}

/* Start of the authority in a URL address (see htsftp.h). */
char *ftp_jump_authority(char *url_adr) {
  char *a = jump_protocol(url_adr);

  while (*a == '/')
    a++;
  return a;
}

/* Split "host[:port]" (see htsftp.h). */
hts_boolean ftp_split_hostport(const char *adr, hts_buf host, int *port,
                               hts_buf err) {
  const char *const a = jump_toport_const(adr);
  const size_t len = a != NULL ? (size_t) (a - adr) : strlen(adr);

  /* the caller owns err, so a size too small for either message is a bug */
  assertf(host.size > 0 && err.size > sizeof("Host name too long"));
  err.p[0] = '\0';
  /* no resolvable name is this long, and clipping would query another host */
  if (!hts_buf_put_span(host, hts_span_at(adr, len))) {
    hts_buf_cpy(err, "Host name too long");
    return HTS_FALSE;
  }
  /* folding a nonsense port into 1..65535 fetches one the link never named */
  if (a != NULL && a[1] != '\0' && !hts_parse_url_port(a + 1, port)) {
    host.p[0] = '\0';
    /* wire data: clip the echoed port rather than abort on an over-long one */
    hts_buf_printf_clip(err, "Invalid port: %s", a + 1);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Percent-decode src into dst; HTS_FALSE if it does not fit or decodes to
   a control byte, which would inject an FTP command. */
static hts_boolean ftp_decode(hts_span src, hts_buf dst) {
  size_t i, j = 0;

  for (i = 0; i < src.len; i++) {
    int h = -1;

    if (j >= dst.size - 1)
      return HTS_FALSE; /* a clipped name is another account's */
    if (src.p[i] == '%' && i + 2 < src.len) /* both hex digits in this field */
      h = hts_ehex(&src.p[i + 1]);
    if (h >= 0) {
      dst.p[j++] = (char) h;
      i += 2;
    } else {
      dst.p[j++] = src.p[i];
    }
  }
  dst.p[j] = '\0';
  return hts_span_is_control_free(hts_span_at(dst.p, j));
}

/* Decode a URL path into an FTP path (see htsftp.h). */
hts_boolean ftp_decode_path(const char *fil, hts_buf path) {
  if (!ftp_decode(hts_span_at(fil, strcspn(fil, "?")), path)) {
    path.p[0] = '\0';
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Split a hostile-URL "user[:pass]" userinfo (see htsftp.h). */
hts_boolean ftp_split_userpass(hts_span info, hts_buf user, hts_buf pass) {
  /* the raw colon, so %3A stays in the name */
  hts_span name = info, word;
  const hts_boolean has_pass = hts_span_split(info, ':', &name, &word);

  assertf(user.size > 0 && pass.size > 0); /* the size-1 math underflows on 0 */
  // fail safe for a caller that ignores the result
  user.p[0] = pass.p[0] = '\0';
  if (!ftp_decode(name, user) || (has_pass && !ftp_decode(word, pass))) {
    user.p[0] = pass.p[0] = '\0';
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* Build "<verb> <path>" (see htsftp.h). */
hts_boolean ftp_command(hts_buf line, const char *verb, const char *path) {
  /* A leading '-' would reach a server that shells out to ls as a flag. */
  const char *const quote =
      path[0] == '-' || strpbrk(path, " \"'") != NULL ? "\"" : "";

  if (hts_buf_printf(line, "%s %s%s%s", verb, quote, path, quote))
    return HTS_TRUE;
  line.p[0] = '\0'; // fail safe for a caller that ignores the result
  return HTS_FALSE;
}

/* Read 1..max_digits decimal digits at s into *value, if it is at most max.
   Returns the first byte past them, or NULL if it is empty, too long or over
   max. */
static const char *ftp_parse_decimal(const char *s, int max_digits, int max,
                                     int *value) {
  const char *end;
  LLint n;

  if (!hts_parse_llint(s, &end, 0, max, &n) || end - s > max_digits)
    return NULL;
  *value = (int) n;
  return end;
}

hts_boolean ftp_parse_pasv(const char *line, hts_buf ip, int *port) {
  const char *s = strchr(line, '(');
  int n[6];
  int i;

  if (s == NULL)
    return HTS_FALSE;
  s++;
  for (i = 0; i < 6; i++) {
    s = ftp_parse_decimal(s, 3, 255, &n[i]);
    if (s == NULL || *s != (i < 5 ? ',' : ')'))
      return HTS_FALSE;
    s++;
  }
  if ((n[4] | n[5]) == 0) // port 0 means no data connection
    return HTS_FALSE;
  if (!hts_buf_printf(ip, "%d.%d.%d.%d", n[0], n[1], n[2], n[3])) {
    ip.p[0] = '\0';
    return HTS_FALSE;
  }
  *port = (n[4] << 8) + n[5];
  return HTS_TRUE;
}

hts_boolean ftp_parse_epsv(const char *line, int *port) {
  const char *s = strchr(line, '(');
  char delim;
  int p;

  if (s == NULL)
    return HTS_FALSE;
  // RFC 2428: "(<d><d><d><port><d>)", d a printable non-digit
  delim = s[1];
  if (delim < 33 || delim > 126 || s[2] != delim || s[3] != delim)
    return HTS_FALSE;
  s = ftp_parse_decimal(s + 4, 5, 65535, &p);
  if (s == NULL || s[0] != delim || s[1] != ')' || p == 0)
    return HTS_FALSE;
  *port = p;
  return HTS_TRUE;
}

hts_boolean ftp_parse_size(const char *line, LLint *size) {
  const char *s = strchr(line, ' ');

  return s != NULL && hts_scan_llint(&s, 0, INT64_MAX, size) == HTS_SCAN_OK;
}

/* MDTM reply "213 YYYYMMDDHHMMSS[.frac]" (RFC 3659, UTC) into tm_time. */
hts_boolean ftp_parse_mdtm(const char *line, struct tm *tm_time) {
  int year, mon, mday, hour, min, sec;

  if (sscanf(line, "213 %4d%2d%2d%2d%2d%2d", &year, &mon, &mday, &hour, &min,
             &sec) != 6)
    return HTS_FALSE;
  if (year < 1900 || mon < 1 || mon > 12 || mday < 1 || mday > 31 || hour < 0 ||
      hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60)
    return HTS_FALSE;
  memset(tm_time, 0, sizeof(*tm_time));
  tm_time->tm_year = year - 1900;
  tm_time->tm_mon = mon - 1;
  tm_time->tm_mday = mday;
  tm_time->tm_hour = hour;
  tm_time->tm_min = min;
  tm_time->tm_sec = sec;
  tm_time->tm_isdst = 0;
  return HTS_TRUE;
}

/* Whether the local copy can still be a prefix of the remote file. FTP has no
   conditional fetch, so an unprovable answer has to be no (#823). */
static hts_boolean ftp_may_resume(httrackp *opt, const lien_back *back,
                                  time_t remote_mtime) {
  const time_t local_mtime = get_filetime(back->url_sav);
  /* a worker thread must not take a rotating buffer of opt */
  char masked[HTS_URLMAXSIZE * 2];

  if (back->r.totalsize <= back->range_req_size) {
    hts_log_print(opt, LOG_DEBUG,
                  "FTP: not resuming %s%s, the local copy is not shorter",
                  adr_nologin_r(HTS_BUF(masked), back->url_adr), back->url_fil);
    return HTS_FALSE;
  }
  /* Equality, not ordering: a copy this code did not stamp carries a local
     clock time newer than any MDTM, which "not newer" would wave through. */
  if (remote_mtime == (time_t) -1 || local_mtime == (time_t) -1 ||
      remote_mtime != local_mtime) {
    hts_log_print(opt, LOG_DEBUG,
                  "FTP: not resuming %s%s, the copy is not dated as the remote",
                  adr_nologin_r(HTS_BUF(masked), back->url_adr), back->url_fil);
    return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* See htsftp.h. */
int ftp_scratch_selftests(httrackp *opt) {
  const int before = opt->state.concat.index;
  lien_back *back = calloct(1, sizeof(lien_back));
  int err = 0;

  if (back == NULL)
    return 1;
  strcpybuff(back->url_adr, "ftp://user:secret@example.com");
  strcpybuff(back->url_fil, "/f");
  back->r.totalsize = 10;
  back->range_req_size = 5;
  /* both "not resuming" log lines name the address */
  (void) ftp_may_resume(opt, back, (time_t) -1);
  back->r.totalsize = 0;
  (void) ftp_may_resume(opt, back, (time_t) 1);
  if (opt->state.concat.index != before) {
    fprintf(stderr,
            "ftp-scratch-selftest: the worker took a rotating buffer of opt\n");
    err++;
  }
  freet(back);
  return err;
}

/* See htsftp.h. */
int ftp_exchange_selftests(lien_back *back, T_SOC soc, T_SOC peer) {
  char line[FTP_LINE_SIZE];
  char sent[16];
  int err = 0;

  assertf(send(peer, "200 OK\r\n", 8, HTS_MSG_NOSIGNAL) == 8);
  if (ftp_send_command(back, soc, "noop", HTS_BUF(line), 30, NULL, "NOOP %d",
                       42) ||
      back->r.statuscode != STATUSCODE_INVALID) {
    fprintf(stderr, "ftp-exchange-selftest: a stop let the exchange go on\n");
    err++;
  }
  if (recv(peer, sent, sizeof(sent), 0) != 9 ||
      memcmp(sent, "NOOP 42\r\n", 9) != 0 || strcmp(back->info, "noop") != 0) {
    fprintf(stderr, "ftp-exchange-selftest: wrong NOOP sent as '%s'\n",
            back->info);
    err++;
  }
  return err;
}

/* Hands the slot back after a delay, as a worker ending late would. */
static void ftp_wait_stopped_late(void *pP) {
  Sleep(100);
  ftp_worker_release((FTPDownloadStruct *) pP, NULL);
}

/* An ended opt with a worker registered on it, but no thread behind it. */
static FTPDownloadStruct *ftp_wait_stopped_fake(httrackp *opt,
                                                lien_back *slot) {
  FTPDownloadStruct *const worker = calloct(1, sizeof(*worker));

  assertf(worker != NULL);
  slot->status = STATUS_FTP_TRANSFER;
  worker->pBack = slot;
  worker->pOpt = opt;
  ftp_worker_register(worker);
  return worker;
}

/* See htsftp.h. */
int ftp_wait_stopped_selftests(void) {
  httrackp *const opt = hts_create_opt();
  httrackp *const other = hts_create_opt();
  lien_back slot;
  FTPDownloadStruct *worker;
  int err = 0;

  memset(&slot, 0, sizeof(slot));
  if (hts_wait_stopped(opt, 50)) {
    fprintf(stderr, "wait-stopped-selftest: a mirror that never ended counts "
                    "as stopped\n");
    err++;
  }
  hts_mutexlock(&opt->state.lock);
  opt->state.is_ended = 1;
  hts_mutexrelease(&opt->state.lock);
  if (!hts_wait_stopped(opt, 0)) {
    fprintf(stderr, "wait-stopped-selftest: an ended mirror with no worker "
                    "does not count as stopped\n");
    err++;
  }
  if (!hts_wait_stopped(NULL, 0)) {
    fprintf(stderr, "wait-stopped-selftest: a NULL opt does not count as "
                    "stopped\n");
    err++;
  }

  worker = ftp_wait_stopped_fake(opt, &slot);
  if (hts_wait_stopped(opt, 50)) {
    fprintf(stderr, "wait-stopped-selftest: stopped while an FTP worker still "
                    "reads opt\n");
    err++;
  }
  worker->pOpt = other;
  if (!hts_wait_stopped(opt, 0)) {
    fprintf(stderr, "wait-stopped-selftest: another opt's FTP worker blocks "
                    "this one\n");
    err++;
  }
  worker->pOpt = opt;
  if (hts_newthread_checked(ftp_wait_stopped_late, worker) != 0) {
    ftp_worker_release(worker, NULL);
    fprintf(stderr, "wait-stopped-selftest: cannot spawn a worker\n");
    err++;
  } else if (!hts_wait_stopped(opt, 60000)) {
    fprintf(stderr, "wait-stopped-selftest: still waiting after the last "
                    "worker left\n");
    err++;
  }
  htsthread_wait();

  /* Teardown flags a worker with no reason, and keeps a cap's. */
  {
    lien_back capped, plain;
    FTPDownloadStruct *late[2];
    int k;

    memset(&capped, 0, sizeof(capped));
    memset(&plain, 0, sizeof(plain));
    capped.stop_ftp = FTP_STOP_SIZE;
    late[0] = ftp_wait_stopped_fake(opt, &capped);
    late[1] = ftp_wait_stopped_fake(opt, &plain);
    for (k = 0; k < 2; k++)
      if (hts_newthread_checked(ftp_wait_stopped_late, late[k]) != 0)
        ftp_worker_release(late[k], NULL);
    ftp_stop_workers();
    htsthread_wait();
    if (capped.stop_ftp != FTP_STOP_SIZE || plain.stop_ftp != FTP_STOP_USER) {
      fprintf(stderr,
              "wait-stopped-selftest: teardown left reasons %d and %d, not "
              "the cap's and the user's\n",
              capped.stop_ftp, plain.stop_ftp);
      err++;
    }
  }
  hts_free_opt(other);
  hts_free_opt(opt);
  return err;
}

/* Has the mirror run past --max-time? */
static hts_boolean ftp_maxtime_passed(const httrackp *opt) {
  return opt != NULL && opt->maxtime > 0 &&
         hts_mirror_elapsed_ms() >= (TStamp) opt->maxtime * 1000;
}

/* Clip a wait to what is left of --max-time: back_wait() can't abort this slot
   the way it aborts an HTTP one. */
static int ftp_wait_left(const httrackp *opt, int timeout) {
  if (ftp_maxtime_passed(opt))
    return 0;
  if (opt != NULL && opt->maxtime > 0) {
    /* rounded up, so the wait ends at the cap rather than before it */
    const TStamp left_ms =
        (TStamp) opt->maxtime * 1000 - hts_mirror_elapsed_ms();
    const TStamp left = (left_ms + 999) / 1000;

    if (left < (TStamp) timeout)
      timeout = (int) left;
  }
  return timeout;
}

/* Connect honoring the stop flag, --timeout and --max-time (#1059). Flag
   unanswered, if not NULL, when the connect failed before the peer accepted. */
static hts_boolean ftp_connect(lien_back *back, T_SOC soc, SOCaddr *server,
                               int timeout, const httrackp *opt,
                               hts_boolean *unanswered) {
  const hts_mono started = hts_mono_now();
  hts_boolean pending;
  hts_boolean dummy;

  if (unanswered == NULL)
    unanswered = &dummy;
  *unanswered = HTS_FALSE;
  timeout = ftp_wait_left(opt, timeout);
  if (!hts_control_addr_ok(opt, server)) {
    htsblk_failf(&back->r, "%s", HTS_ADDR_REFUSED_MSG);
    back->r.statuscode = STATUSCODE_ADDR_REFUSED;
    return HTS_FALSE;
  }
  if (hts_addr_is_panel(server, ntohs(SOCaddr_sinport(*server)))) {
    htsblk_failf(&back->r, "%s", HTS_ADDR_PANEL_MSG);
    back->r.statuscode = STATUSCODE_ADDR_REFUSED;
    return HTS_FALSE;
  }
  if (!socket_set_nonblocking(soc, HTS_TRUE))
    return HTS_FALSE;
  if (!hts_socket_connect_started(soc, server, opt, &pending)) {
    *unanswered = hts_connect_error_is_unanswered(hts_socket_errno());
    return HTS_FALSE;
  }
  if (pending) {
    hts_poll_result ready;
    int soerr;

    /* state.stop counts here, unlike in the waits below: a mirror the user
       stopped has nothing to finish on a connection never established. */
    while ((ready = check_socket_connect(soc)) == HTS_POLL_NONE) {
      if (hts_load_acquire_int(&back->stop_ftp) ||
          (opt != NULL && hts_load_acquire_int(&opt->state.stop)))
        return HTS_FALSE;
      if (hts_timeout_elapsed(started, hts_mono_now(), timeout)) {
        *unanswered = HTS_TRUE;
        return HTS_FALSE;
      }
      Sleep(100);
    }
    soerr = connect_socket_error(soc);
    if (ready == HTS_POLL_ERROR || soerr != 0) {
      *unanswered = hts_connect_error_is_unanswered(soerr);
      return HTS_FALSE;
    }
  }
  /* the rest of the session reads this socket blocking; send_line() switches
     it for each write */
  return socket_set_nonblocking(soc, HTS_FALSE);
}

#if !FTP_PASV
static hts_poll_result check_socket(T_SOC soc);

/* The active-mode counterpart: an unbounded accept() waits for a data
   connection the server may never make (#1074). */
static T_SOC ftp_accept(lien_back *back, T_SOC soc, int timeout,
                        const httrackp *opt) {
  const hts_mono started = hts_mono_now();
  T_SOC soc_dat;

  timeout = ftp_wait_left(opt, timeout);
  if (!socket_set_nonblocking(soc, HTS_TRUE))
    return INVALID_SOCKET;
  /* state.stop counts as in ftp_connect: nothing is established yet */
  while (check_socket(soc) == HTS_POLL_NONE) {
    if (hts_load_acquire_int(&back->stop_ftp) ||
        (opt != NULL && hts_load_acquire_int(&opt->state.stop)) ||
        hts_timeout_elapsed(started, hts_mono_now(), timeout))
      return INVALID_SOCKET;
    Sleep(100);
  }
  soc_dat = accept(soc, NULL, NULL);
  /* BSD hands the listener's non-blocking flag down to the accepted socket,
     which the transfer below reads blocking. */
  if (soc_dat != INVALID_SOCKET &&
      !socket_set_nonblocking(soc_dat, HTS_FALSE)) {
    deletesoc(soc_dat);
    return INVALID_SOCKET;
  }
  return soc_dat;
}
#endif

/* Resolve, likewise: the shared resolver bounds itself by opt->timeout alone
   and takes no stop flag. */
static SOCaddr *ftp_dns_resolve(httrackp *opt, lien_back *back,
                                const char *host, SOCaddr *addr, int timeout,
                                const char **error) {
  const int left = ftp_wait_left(opt, timeout);
  hts_dns_result dns;

  SOCaddr_clear(*addr);
  if (left <= 0) {
    *error = "mirror deadline reached";
    return NULL;
  }
  if (hts_dns_resolve(opt, host, left, &back->stop_ftp, &dns) == HTS_DNS_OK)
    SOCaddr_copy_SOCaddr(*addr, dns.addr[0]);
  else
    *error = hts_dns_strerror(&dns);
  return SOCaddr_is_valid(*addr) ? addr : NULL;
}

// la véritable fonction une fois lancées les routines thread/fork
static void run_launch_ftp(FTPDownloadStruct *pStruct) {
  lien_back *back = pStruct->pBack;
  httrackp *opt = pStruct->pOpt;
  char user[256] = "anonymous";
  char pass[256] = "user@";
  char line_retr[FTP_LINE_SIZE];
  int port = 21;

#if FTP_PASV
  int port_pasv = 0;
#endif
  char *adr, *real_adr;
  char BIGSTK ftp_path[CATBUFF_SIZE]; // the decoded URL path, screened once
  /* opt->timeout == 0 means unlimited; use INT_MAX so 0 doesn't make the read
     return instantly. */
  const int timeout = opt->timeout > 0 ? opt->timeout : INT_MAX;
  int timeout_onfly = 8;        // attente réponse supplémentaire
  int transfer_list = 0;        // directory
  int rest_understood = 0;      // rest command understood

  //
  T_SOC soc_ctl = INVALID_SOCKET;
  T_SOC soc_servdat = INVALID_SOCKET;
  T_SOC soc_dat = INVALID_SOCKET;
  SOCaddr server_data;

  //
  line_retr[0] = ftp_path[0] = '\0';

  // effacer
  strcpybuff(back->r.msg, "");
  back->r.statuscode = 0;
  hts_store_relaxed_llint(&back->r.size, 0);
  back->r.lastmodified[0] = '\0'; // a retry must not stamp the previous MDTM

  real_adr = ftp_jump_authority(back->url_adr);
  if ((adr = jump_identification(real_adr)) != real_adr) {      // user
    if (!ftp_split_userpass_buf(hts_span_between(real_adr, adr - 1), user,
                                pass)) {
      ftp_fail(&back->r, "FTP user name or password too long or invalid");
      goto done;
    }
  }
  // Calculer RETR <nom>
  {
    char *a;

    a = back->url_fil;
    if (a != NULL && *a != '\0') {
      if (strnotempty(a)) {
        size_t len_a;
        hts_boolean fits;

        /* a url_fil always fits, so only a control byte fails the decode */
        HTS_COMPILE_ASSERT(sizeof(back->url_fil) <= sizeof(ftp_path));
        if (!ftp_decode_path(a, HTS_BUF(ftp_path))) {
          ftp_fail(&back->r, "Invalid control character in FTP URL");
          goto done;
        }
        len_a = strlen(ftp_path);
        if (len_a > 0 &&
            ftp_path[len_a - 1] == '/') { /* obviously a directory listing */
          transfer_list = 1;
          fits = ftp_command_line(line_retr, "LIST -A", ftp_path);
        } else {
          fits = ftp_command_line(line_retr, "RETR", ftp_path);
        }
        if (!fits) {
          ftp_fail(&back->r, "FTP path too long");
          goto done;
        }
      } else {
        transfer_list = 1;
        snprintf(line_retr, sizeof(line_retr), "LIST -A");
      }
    } else {
      ftp_fail(&back->r, "Unexpected PORT error");
    }
  }

  // fail here, or send_line() drops the command as an FTP write error.
  // Every command below is a literal verb plus one of these three.
  if (!hts_is_control_free(user) || !hts_is_control_free(pass) ||
      !hts_is_control_free(ftp_path)) {
    ftp_fail(&back->r, "Invalid control character in FTP URL");
    goto done;
  }

#if FTP_DEBUG
  printf("Connecting to %s...\n", adr);
#endif

  // connexion
  {
    SOCaddr server;
    char _adr[256];
    char masked[sizeof(_adr)];
    char err[128];
    const char *error = "unknown error";
    hts_boolean unanswered;

    memset(&server, 0, sizeof(server));

    if (!ftp_split_hostport(adr, HTS_BUF(_adr), &port, HTS_BUF(err))) {
      ftp_fail(&back->r, "%s", err); // permanent, unlike a DNS miss
      goto done;
    }

    // récupérer adresse résolue
    strcpybuff(back->info, "host name");
    if (ftp_dns_resolve(opt, back, _adr, &server, timeout, &error) == NULL) {
      htsblk_failf(&back->r, HTS_DNS_FAIL_PREFIX "%s", error);
      back->r.statuscode = STATUSCODE_NON_FATAL;
      goto done;
    }
    if (stop_ftp(back))
      goto done;

    // copie adresse pour cnx data
    SOCaddr_copy_SOCaddr(server_data, server);

    // créer ("attachement") une socket (point d'accès) internet,en flot
    soc_ctl = hts_socket_client(SOCaddr_sinfamily(server), opt, HTS_FALSE);
    if (soc_ctl == INVALID_SOCKET) {
      ftp_fail(&back->r, "Unable to create a socket");
      goto done;
    }

    SOCaddr_initport(server, port);

    strcpybuff(back->info, "connect");
    hts_log_print(opt, LOG_DEBUG, "FTP: connecting to %s:%d",
                  adr_nologin_r(HTS_BUF(masked), _adr), port);

    if (!ftp_connect(back, soc_ctl, &server, timeout, opt, &unanswered)) {
      if (back->r.statuscode != STATUSCODE_ADDR_REFUSED) {
        ftp_fail(&back->r, "Unable to connect to the server");
        pStruct->pEnd->connect_failed = unanswered;
      }
      goto done;
    }
    if (stop_ftp(back))
      goto done;

    {
      char BIGSTK line[FTP_LINE_SIZE];

      /* line_retr is copied here verbatim; a narrower line[] would clip it. */
      HTS_COMPILE_ASSERT(sizeof(line) == sizeof(line_retr));

      // envoi du login

      // --USER--
      if (!ftp_reply(back, soc_ctl, HTS_BUF(line), timeout, opt) ||
          stop_ftp(back))
        goto done;

      if (line[0] == '2') {     // ok, connecté
        if (!ftp_send_command(back, soc_ctl, "login: user", HTS_BUF(line),
                              timeout, opt, "USER %s", user))
          goto done;
        if ((line[0] == '3') || (line[0] == '2')) {
          // --PASS--
          if (line[0] == '3') {
            if (!ftp_send_command(back, soc_ctl, "login: pass", HTS_BUF(line),
                                  timeout, opt, "PASS %s", pass))
              goto done;
          }
          if (line[0] == '2') { // ok
            if (!ftp_exchange(back, soc_ctl, "TYPE I", HTS_BUF(line), timeout,
                              opt))
              goto done;
            if (line[0] == '2') {
              // ok
            } else {
              ftp_fail(&back->r, "TYPE I error");
            }

          } else {
            ftp_fail(&back->r, "Bad password: %s", linejmp(line));
          }
        } else {
          ftp_fail(&back->r, "Bad user name: %s", linejmp(line));
        }
      } else {
        ftp_fail(&back->r, "Connection refused: %s", linejmp(line));
      }

      // ok, si on est prêts on écoute sur un port et on demande la sauce
      if (back->r.statuscode != -1) {

        //
        // Pré-REST
        //
#if FTP_PASV
        if (SOCaddr_getproto(server) == '1') {
          if (!ftp_send_command(back, soc_ctl, "pasv", HTS_BUF(line), timeout,
                                opt, "PASV"))
            goto done;
        } else {                /* ipv6 */
          line[0] = '\0';
        }
        if (stop_ftp(back))
          goto done;
        if (line[0] == '2') {
          // e.g. 227 Entering Passive Mode (123,45,67,89,177,27)
          char ignored_ip[64]; // data goes to the control peer

          if (!ftp_parse_pasv(line, HTS_BUF(ignored_ip), &port_pasv)) {
            ftp_fail(&back->r, "PASV incorrect: %s", linejmp(line));
          }
        } else {
          /*
           * try epsv (ipv6) *
           */
          if (!ftp_send_command(back, soc_ctl, "pasv", HTS_BUF(line), timeout,
                                opt, "EPSV"))
            goto done;
          if (line[0] == '2') { /* got it */
            // e.g. 229 Entering Extended Passive Mode (|||6446|)
            if (!ftp_parse_epsv(line, &port_pasv)) {
              ftp_fail(&back->r, "EPSV incorrect: %s", linejmp(line));
            }
          } else {
            ftp_fail(&back->r, "PASV/EPSV error: %s", linejmp(line));
          }
        }
#else
        // rien à faire avant
#endif

#if FTP_PASV
        if (port_pasv) {
#endif
          // SIZE
          if (back->r.statuscode != -1) {
            // a clipped probe would size and date a different file
            if (!transfer_list && ftp_command_line(line, "SIZE", ftp_path)) {
              // SIZE?
              strcpybuff(back->info, "size");
              if (!ftp_exchange(back, soc_ctl, line, HTS_BUF(line), timeout,
                                opt))
                goto done;
              if (line[0] == '2') {     // SIZE compris, ALORS tester REST (sinon pas tester: cf probleme des txt.gz decompresses a la volee)
                LLint size;
                time_t remote_mtime = (time_t) -1;
                struct tm remote_tm;

                if (ftp_parse_size(line, &size)) {
                  hts_store_relaxed_llint(&back->r.totalsize, size);
                }

                // MDTM?
                if (ftp_command_line(line, "MDTM", ftp_path)) {
                  strcpybuff(back->info, "mdtm");
                  if (!ftp_exchange(back, soc_ctl, line, HTS_BUF(line), timeout,
                                    opt))
                    goto done;
                  if (ftp_parse_mdtm(line, &remote_tm)) {
                    char date[256];

                    time_rfc822(HTS_BUF(date), &remote_tm);
                    /* Stamp the mirror as the HTTP path does, so a later pass
                       compares server-clock times instead of crossing clocks.
                     */
                    strclipbuff(back->r.lastmodified,
                                sizeof(back->r.lastmodified), date);
                    // a clipped date cannot prove the copy matches
                    if (!hts_time_exact(hts_utc_seconds(&remote_tm),
                                        &remote_mtime))
                      remote_mtime = (time_t) -1;
                  }
                }

                /* Only over a copy back_add() judged partial: on --update every
                   mirrored file exists, and resuming a complete one splices the
                   old body into the new (#798). */
                if (back->range_req_size > 0 && (transfer_list == 0) &&
                    ftp_may_resume(opt, back, remote_mtime)) {
                  if (!ftp_send_command(back, soc_ctl, "rest", HTS_BUF(line),
                                        timeout, opt, "REST " LLintP,
                                        (LLint) back->range_req_size))
                    goto done;
                  if ((line[0] == '3') || (line[0] == '2')) {   // ok
                    rest_understood = 1;
                  } // else never mind
                }
              } // sinon tant pis
            }
          }
#if FTP_PASV
        }
#endif

        //
        // Post-REST
        //
#if FTP_PASV
        // Ok, se connecter
        if (port_pasv) {
          SOCaddr server;

          // effacer structure
          memset(&server, 0, sizeof(server));

          // infos
          strcpybuff(back->info, "resolv");

          SOCaddr_copy_SOCaddr(server, server_data);

          // infos
          strcpybuff(back->info, "cnxdata");
          // socket
          soc_dat =
              hts_socket_client(SOCaddr_sinfamily(server), opt, HTS_FALSE);
          if (soc_dat != INVALID_SOCKET) {
            // structure: connexion au domaine internet, port 80 (ou autre)
            SOCaddr_initport(server, port_pasv);
            if (ftp_connect(back, soc_dat, &server, timeout, opt, NULL)) {
              strcpybuff(back->info, "retr");
              // clip, never abort: this line is built from a crawled URL
              strclipbuff(line, sizeof(line), line_retr);
              if (!ftp_exchange(back, soc_ctl, line, HTS_BUF(line), timeout,
                                opt))
                goto done;
              if (line[0] == '1') {
                // OK
              } else {
                deletesoc_invalidate(&soc_dat);
                //
                ftp_fail(&back->r, "RETR command error: %s", linejmp(line));
              }
            } else {
#if FTP_DEBUG
              printf("Data: unable to connect\n");
#endif
              deletesoc_invalidate(&soc_dat);
              // the end of the transfer would turn a refusal into a 200
              if (back->r.statuscode == STATUSCODE_ADDR_REFUSED)
                goto done;
              ftp_fail(&back->r, "Unable to connect");
            }
          } else {
            ftp_fail(&back->r, "Unable to create a socket");
          }
        } else {
          ftp_fail(&back->r, "PASV incorrect: %s", linejmp(line));
        }
#else
        //T_SOC soc_servdat;
        strcpybuff(back->info, "listening");
        if ((soc_servdat = get_datasocket(HTS_BUF(line))) != INVALID_SOCKET) {
          if (stop_ftp(back))
            goto done;
          if (!ftp_exchange(back, soc_ctl, line, HTS_BUF(line), timeout, opt))
            goto done;
          if (line[0] == '2') { // ok
            strcpybuff(back->info, "retr");
            // clip, never abort: this line is built from a crawled URL
            strclipbuff(line, sizeof(line), line_retr);
            if (!ftp_exchange(back, soc_ctl, line, HTS_BUF(line), timeout, opt))
              goto done;
            if (line[0] == '1') {
              if ((soc_dat = ftp_accept(back, soc_servdat, timeout, opt)) ==
                  INVALID_SOCKET) {
                ftp_fail(&back->r, "Unable to accept connection");
              }
            } else {
              ftp_fail(&back->r, "RETR command error: %s", linejmp(line));
            }
          } else {
            ftp_fail(&back->r, "PORT command error: %s", linejmp(line));
          }
          deletesoc_invalidate(&soc_servdat);
        } else {
          ftp_fail(&back->r, "Unable to listen to a port");
        }
#endif

        //
        // Ok, connexion initiée
        //
        if (soc_dat != INVALID_SOCKET) {
          if (rest_understood) { // REST sent and understood
            file_notify(opt, back->url_adr, back->url_fil, back->url_sav, 0, 1,
                        0);
            /* The bytes already on disk count too, or the completeness check
               below rejects every resumed transfer (#798). */
            hts_store_relaxed_llint(&back->r.size, back->range_req_size);
            back->r.fp = fileappend(&opt->state.strc, back->url_sav);
          } else {
            file_notify(opt, back->url_adr, back->url_fil, back->url_sav, 1, 1,
                        0);
            /* Every failure exit below would else leave the mirror truncated
               (#771); the resume branch appends and needs no backup. */
            back_refetch_backup(opt, back, pStruct->pEnd->foreign_copy);
            back->r.fp = filecreate(&opt->state.strc, back->url_sav);
          }
          if (back->r.fp != NULL)
            pStruct->pEnd->wrote = HTS_TRUE;
          strcpybuff(back->info, "receiving");
          if (back->r.fp != NULL) {
            char BIGSTK buff[1024];
            int len = 1;
            int read_len = 1024;

            while((len > 0) && (!stop_ftp(back))) {
              // attendre les données
              len = 1;          // pas d'erreur pour le moment
              switch (wait_socket_receive(back, soc_dat, timeout, opt)) {
              case HTS_POLL_ERROR:
                ftp_fail(&back->r, "FTP read error");
                len = 0;        // fin
                break;
              case HTS_POLL_NONE:
                /* a stop, or a wait --max-time clipped, names its own reason */
                if (ftp_maxtime_passed(opt))
                  (void) !ftp_flag_stop(back, FTP_STOP_TIME);
                if (!stop_ftp(back)) {
                  htsblk_failf(&back->r, "Time out (%d)", timeout);
                  back->r.statuscode = STATUSCODE_INVALID;
                }
                len = 0;        // fin
                break;
              case HTS_POLL_READY:
                break;
              }

              // réception
              if (len) {
                len = (int) recv(soc_dat, buff, read_len, 0);
                if (len > 0) {
                  /* Bytes past the SIZE are dropped, as http_xfread1() does.
                     r.size still counts them, so back_finalize() warns. */
                  const LLint room =
                      back->r.totalsize >= 0
                          ? hts_max_i64(back->r.totalsize - back->r.size, 0)
                          : len;
                  const size_t keep = (size_t) hts_min_i64(len, room);

                  /* This worker is the only writer, so its read is safe. */
                  hts_store_relaxed_llint(&back->r.size, back->r.size + len);
                  hts_stat_recv_add(len);
                  if (back->r.fp) {
                    if (keep > 0 && !hts_fwrite_exact(buff, keep, back->r.fp)) {
                      /*
                         int fcheck;
                         if ((fcheck=check_fatal_io_errno())) {
                         opt->state.exit_xh=-1;
                         }
                       */
                      ftp_fail(&back->r, "Write error");
                      len = 0;  // error
                    }
                  } else {
                    ftp_fail(&back->r, "Unexpected write error");
                  }
                } else { // Erreur ou terminé
                  back->r.statuscode = 0;
                  /* a resumed body must end exactly at SIZE, or it was not
                     the tail of the local copy */
                  if (back->r.totalsize > 0 &&
                      (back->r.size < back->r.totalsize ||
                       (rest_understood &&
                        back->r.size != back->r.totalsize))) {
                    ftp_fail(&back->r, "FTP file incomplete");
                    pStruct->pEnd->cut_short = HTS_TRUE;
                  }
                }
                read_len = 1024;
              }
            }
            if (back->r.fp) {
              fclose(back->r.fp);
              back->r.fp = NULL;
            }
            /* back_flush_output() stamps only r.is_write transfers, which FTP
               never is; a partial needs the remote's date too (#823). */
            if (strnotempty(back->r.lastmodified))
              hts_stamp_filetime(opt, back->url_sav, back->r.lastmodified);
          } else {
            hts_owned_withdraw(opt, back->url_sav);
            ftp_fail(&back->r, "Unable to write file");
          }
          deletesoc_invalidate(&soc_dat);

          /* 226 Transfer complete? Never after a failure or a stop, which a
             200 would hide. */
          if (back->r.statuscode >= 0) {
            if (wait_socket_receive(back, soc_ctl, timeout_onfly, opt) ==
                HTS_POLL_READY) {
              // récupérer 226 transfer complete
              if (!ftp_reply(back, soc_ctl, HTS_BUF(line), timeout, opt))
                goto done;
              if (line[0] == '2') {     // OK
                strcpybuff(back->r.msg, "OK");
                back->r.statuscode = HTTP_OK;
              } else {
                ftp_fail(&back->r, "RETR incorrect: %s", linejmp(line));
              }
            } else {
              ftp_fail(&back->r, "FTP read error");
            }
          }
        }

      }

    }

    if (stop_ftp(back))
      goto done;
    strcpybuff(back->info, "quit");
    // bye bye; an unsent QUIT changes nothing, the transfer is over
    (void) !send_line(back, soc_ctl, "QUIT", timeout, opt);
    /* A stopped mirror skips the second --timeout window this courtesy reply
       costs on a silent server; its text is discarded anyway (#1096). */
    if (!hts_load_acquire_int(&opt->state.stop) &&
        get_ftp_line(back, soc_ctl, hts_buf_none(), timeout, opt) !=
            HTS_FTP_LINE_OK)
      hts_log_print(opt, LOG_DEBUG, "FTP: no reply to QUIT");
  }

  if (back->r.statuscode != -1) {
    back->r.statuscode = HTTP_OK;
    strcpybuff(back->r.msg, "OK");
  }
done:
  if (soc_ctl != INVALID_SOCKET)
    soc_close(&soc_ctl);
  if (soc_servdat != INVALID_SOCKET)
    soc_close(&soc_servdat);
  if (soc_dat != INVALID_SOCKET)
    soc_close(&soc_dat);
}

/* Listen on this host's own address for an active-mode data connection, and
   write the PORT or EPRT command naming it into to_send. */
T_SOC get_datasocket(hts_buf to_send) {
  T_SOC soc = INVALID_SOCKET;
  char h_loc[256 + 2];
  SOCaddr server, server2;

  to_send.p[0] = '\0';
  if (gethostname(h_loc, 256) == 0 &&
      hts_dns_resolve_nocache(h_loc, &server) != NULL &&
      (soc = hts_shared_listen(&server, SOCK_STREAM, 1, &server2, NULL)) !=
          INVALID_SOCKET) {
    const unsigned int port = ntohs(SOCaddr_sinport(server2));
    char dot[256 + 2];

    SOCaddr_inetntoa(dot, 256, server2);
#if HTS_INET6 == 0
    {
      char *a;

      for (a = dot; *a != '\0'; a++) {
        if (*a == '.' || *a == ':')
          *a = ',';
      }
      hts_buf_printf_clip(to_send, "PORT %s,%u,%u", dot, port >> 8,
                          port & 0xff);
    }
#else
    /* EPRT |1|132.235.1.2|6275| or EPRT |2|1080::8:800:200C:417A|5282| */
    hts_buf_printf_clip(to_send, "EPRT |%c|%s|%u|", SOCaddr_getproto(server2),
                        dot, port);
#endif
  }
  return soc;
}

#if FTP_DEBUG
FILE *dd = NULL;
#endif

/* Write all len bytes of buf to the non-blocking soc. A stop on back, the
   timeout or --max-time ends a peer that stops reading. */
static hts_boolean ftp_send_all(lien_back *back, T_SOC soc, const char *buf,
                                size_t len, int timeout, const httrackp *opt) {
  const hts_mono started = hts_mono_now();

  timeout = ftp_wait_left(opt, timeout);
  while (len > 0) {
    const int n = hts_send_nosignal(soc, buf, len);

    if (n > 0) {
      buf += n;
      len -= (size_t) n;
    } else if (n < 0 && hts_socket_would_block()) {
      // a sleep, not a select: a socket can poll writable and still refuse
      if ((back != NULL && hts_load_acquire_int(&back->stop_ftp)) ||
          hts_timeout_elapsed(started, hts_mono_now(), timeout))
        return HTS_FALSE;
      Sleep(100);
    } else {
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

hts_boolean send_line(lien_back *back, T_SOC soc, const char *data, int timeout,
                      const httrackp *opt) {
  char BIGSTK line[FTP_LINE_SIZE + 2]; // room for the CRLF of a maximal command
  int n;
  hts_boolean sent;

  // backstop: the driver fails earlier, but no injected byte reaches the wire
  if (!hts_is_control_free(data))
    return HTS_FALSE;

  if (_DEBUG_HEAD) {
    if (ioinfo) {
      if (strncmp(data, "PASS ", 5) == 0) {
        fprintf(ioinfo, "---> PASS ");
        fprint_redacted(ioinfo, strlen(data + 5));
        fprintf(ioinfo, "\x0d\x0a");
      } else
        fprintf(ioinfo, "---> %s\x0d\x0a", data);
      fflush(ioinfo);
    }
  }
#if FTP_DEBUG
  if (dd == NULL)
    dd = fopen("toto.txt", "w");
  fprintf(dd, "---> %s\x0d\x0a", data);
  fflush(dd);
  printf("---> %s", data);
  fflush(stdout);
#endif
  // an unterminated command would blend into whatever the server reads next
  n = snprintf(line, sizeof(line), "%s\x0d\x0a", data);
  if (n < 0 || n >= (int) sizeof(line))
    return HTS_FALSE;
  if (!socket_set_nonblocking(soc, HTS_TRUE))
    return HTS_FALSE;
  sent = ftp_send_all(back, soc, line, (size_t) n, timeout, opt);
#if FTP_DEBUG
  printf("%s\x0d\x0a", data);
  fflush(stdout);
#endif
  // replies are read blocking
  if (!socket_set_nonblocking(soc, HTS_FALSE))
    sent = HTS_FALSE;
  return sent;
}

/* Does this line start with a reply code, 3 digits then a space, a '-' or the
   end of the line (RFC 959)? */
static hts_boolean ftp_reply_code(const char *data, int len) {
  return len >= 3 && hts_isdigit((unsigned char) data[0]) &&
         hts_isdigit((unsigned char) data[1]) &&
         hts_isdigit((unsigned char) data[2]) &&
         (len == 3 || data[3] == ' ' || data[3] == '-');
}

/* One reply may take this many --timeout periods, so a drip feed ends. */
#define FTP_REPLY_TIMEOUTS 2

hts_ftp_line_status get_ftp_line(lien_back *back, T_SOC soc, hts_buf line,
                                 int timeout, const httrackp *opt) {
  char BIGSTK data[1024];
  char code[3] = {0, 0, 0}; // the multiline opener's code
  int i = 0;
  hts_boolean ok = HTS_FALSE, multiline = HTS_FALSE;
  const TStamp start = mtime_monotonic();
  const TStamp budget = (TStamp) timeout * FTP_REPLY_TIMEOUTS * 1000;

#if FTP_DEBUG
  if (dd == NULL)
    dd = fopen("toto.txt", "w");
#endif

  if (line.size != 0)
    line.p[0] = '\0';
  // wait_socket_receive() refuses it too, but the analyzer does not follow it
  if (!hts_soc_selectable(soc))
    return HTS_FTP_LINE_ERROR;
  do {
    char b;
    int wait = timeout;

    if (timeout > 0) {
      const TStamp spent = mtime_monotonic() - start;
      TStamp left;

      if (spent >= budget)
        return HTS_FTP_LINE_TIMEOUT;
      left = (budget - spent + 999) / 1000; // rounded up
      if (left < (TStamp) wait)
        wait = (int) left;
    }
    switch (wait_socket_receive(back, soc, wait, opt)) {
    case HTS_POLL_ERROR:
      return HTS_FTP_LINE_ERROR;
    case HTS_POLL_NONE:
      return HTS_FTP_LINE_TIMEOUT;
    case HTS_POLL_READY:
      break;
    }

    if (recv(soc, &b, 1, 0) != 1)
      return HTS_FTP_LINE_ERROR;
    hts_stat_recv_add(1); // count incoming bytes
    if ((b != 10) && (b != 13)) {
      if (i < (int) sizeof(data) - 1)
        data[i++] = b; // a path echoed in a reply can run past the bound
    } else if (i > 0) {
      if (!multiline) {
        if (!ftp_reply_code(data, i)) // out of step with the commands
          return HTS_FTP_LINE_ERROR;
        if (i > 3 && data[3] == '-') {
          memcpy(code, data, sizeof(code));
          multiline = HTS_TRUE;
        } else
          ok = HTS_TRUE;
      } else if (i >= 3 && memcmp(data, code, sizeof(code)) == 0 &&
                 (i == 3 || data[3] == ' '))
        ok = HTS_TRUE; // any other line of a multiline reply is text
      if (!ok)
        i = 0;
    }
  } while(!ok);
  data[i] = '\0';
  escape_remove_control(data); // this text reaches the log and the terminal

  if (_DEBUG_HEAD) {
    if (ioinfo) {
      fprintf(ioinfo, "<--- %s\x0d\x0a", data);
      fflush(ioinfo);
    }
  }
#if FTP_DEBUG
  fprintf(dd, "<--- %s\n", data);
  fflush(dd);
  printf("<--- %s\n", data);
#endif
  if (line.size != 0)
    hts_buf_printf_clip(line, "%s", data);
  return HTS_FTP_LINE_OK;
}

// sauter NNN
char *linejmp(char *line) {
  if (strlen(line) > 4)
    return line + 4;
  else
    return line;
}

static hts_poll_result check_socket(T_SOC soc) {
  fd_set fds, fds_e;            // poll structures
  struct timeval tv;            // structure for select

  if (!hts_soc_selectable(soc))
    return HTS_POLL_ERROR;
  FD_ZERO(&fds);
  FD_ZERO(&fds_e);
  // socket read 
  FD_SET(soc, &fds);
  // socket error
  FD_SET(soc, &fds_e);
  tv.tv_sec = 0;
  tv.tv_usec = 0;
  // poll!     
  select((int) soc + 1, &fds, NULL, &fds_e, &tv);
  if (FD_ISSET(soc, &fds_e)) {  // error detected
    return HTS_POLL_ERROR;
  } else if (FD_ISSET(soc, &fds)) {
    return HTS_POLL_READY;
  }
  return HTS_POLL_NONE;
}

// check if connected
hts_poll_result check_socket_connect(T_SOC soc) {
  fd_set fds, fds_e;            // poll structures
  struct timeval tv;            // structure for select

  if (!hts_soc_selectable(soc))
    return HTS_POLL_ERROR;
  FD_ZERO(&fds);
  FD_ZERO(&fds_e);
  // socket write 
  FD_SET(soc, &fds);
  // socket error
  FD_SET(soc, &fds_e);
  tv.tv_sec = 0;
  tv.tv_usec = 0;
  // poll!     
  select((int) soc + 1, NULL, &fds, &fds_e, &tv);
  if (FD_ISSET(soc, &fds_e)) {  // error detected
    return HTS_POLL_ERROR;
  } else if (FD_ISSET(soc, &fds)) {
    return HTS_POLL_READY;
  }
  return HTS_POLL_NONE;
}

static hts_poll_result wait_socket_receive(lien_back *back, T_SOC soc,
                                           int timeout, const httrackp *opt) {
  const hts_mono ltime = hts_mono_now();
  hts_poll_result r;

  timeout = ftp_wait_left(opt, timeout);

#if FTP_DEBUG
  printf("\x0dWaiting for data ");
  fflush(stdout);
#endif
  /* A stop raised by the engine ends the wait on the next 100ms tick instead of
     after the full timeout, so teardown does not sit on a silent server. */
  while ((r = check_socket(soc)) == HTS_POLL_NONE &&
         (back == NULL || !hts_load_acquire_int(&back->stop_ftp)) &&
         !hts_timeout_elapsed(ltime, hts_mono_now(), timeout)) {
    Sleep(100);
#if FTP_DEBUG
    printf(".");
    fflush(stdout);
#endif
  }
#if FTP_DEBUG
  printf("\x0dreturn: %d\x0d", r);
  fflush(stdout);
#endif
  return r;
}

/* See htsftp.h. */
hts_boolean ftp_flag_stop(lien_back *back, ftp_stop_reason why) {
  return hts_cas_int(&back->stop_ftp, 0, (int) why);
}

// Was a cancel received?
static hts_boolean stop_ftp(lien_back *back) {
  const int why = hts_load_acquire_int(&back->stop_ftp);

  if (why == 0)
    return HTS_FALSE;
  if (why == FTP_STOP_TIME || why == FTP_STOP_SIZE) {
    strcpybuff(back->r.msg,
               why == FTP_STOP_SIZE ? "Mirror Size Limit" : "Mirror Time Out");
    back->r.statuscode = STATUSCODE_TIMEOUT;
  } else {
    strcpybuff(back->r.msg, "Cancelled by User");
    back->r.statuscode = STATUSCODE_INVALID;
  }
  return HTS_TRUE;
}
