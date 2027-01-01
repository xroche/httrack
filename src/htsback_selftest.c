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
/* File: htsback_selftest.c subroutines:                        */
/*       self-tests for the backlog and its worker threads      */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include <limits.h> /* INT_MAX, the backing count back_new() must refuse */
#include <stdint.h> /* SIZE_MAX */

#include "htsselftest_int.h"
#include "htsstats.h"
#include "htsrun.h"
#include "htsbundle.h"
#include "htsfetch.h"
#include "htsmirror.h"

/* The verdict is HTS_DEFAULT until a mirror runs, so a GUI does not read an
   early exit as an abort. copy_htsopt() must not copy it. */
static int st_mirrorcompleted(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  int err = 0;

  ST_FAIL_IF(err, hts_mirror_completed(from) != HTS_DEFAULT);
  ST_FAIL_IF(err, hts_mirror_completed(to) != HTS_DEFAULT);

  /* A verdict never travels onto an opt that has none. */
  from->mirror_completed = HTS_TRUE;
  to->mirror_completed = HTS_DEFAULT;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, hts_mirror_completed(to) != HTS_DEFAULT);
  /* A verdict never overwrites one the target earned itself. */
  from->mirror_completed = HTS_FALSE;
  to->mirror_completed = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, hts_mirror_completed(to) != HTS_TRUE);

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("mirror-completed", err);
}

/* copy_htsopt() sets --check-cert before a mirror, never during one. */
static int st_copycheckcert(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  hash_struct live;
  int err = 0;

  from->check_cert = HTS_TRUE;
  to->check_cert = HTS_DEFAULT;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->check_cert != HTS_TRUE);
  /* a running mirror has a table, and copy_htsopt() only tests the pointer */
  to->check_cert = HTS_DEFAULT;
  to->hash = &live;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->check_cert != HTS_DEFAULT);
  to->hash = NULL;

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("copy-check-cert", err);
}

/* Failed transfers count apart from stat_errors, which also counts a 404.
   copy_htsopt() must not copy the count. */
static int st_transportfailures(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  const hts_stat_struct *stats;
  int err = 0;

  ST_FAIL_IF(err, from->transport_failures != 0 || to->transport_failures != 0);

  /* Published beside stat_errors, which is where a front end reads it. */
  to->transport_failures = 7;
  stats = hts_get_stats(to);
  ST_FAIL_IF(err, stats == NULL || stats->stat_transport_failures != 7);

  /* A count never travels onto another opt. */
  from->transport_failures = 3;
  to->transport_failures = 0;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->transport_failures != 0);

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("transport-failures", err);
}

/* Each named range must split the statuses where the engine's tests did. */
static int st_slotranges(httrackp *opt, int argc, char **argv) {
  static const struct {
    int status;
    hts_boolean in_flight, holds, live;
  } slots[] = {{STATUS_ALIVE, HTS_FALSE, HTS_FALSE, HTS_FALSE},
               {STATUS_FREE, HTS_FALSE, HTS_FALSE, HTS_FALSE},
               {STATUS_READY, HTS_FALSE, HTS_TRUE, HTS_FALSE},
               {STATUS_TRANSFER, HTS_TRUE, HTS_TRUE, HTS_TRUE},
               {STATUS_SSL_WAIT_HANDSHAKE, HTS_TRUE, HTS_TRUE, HTS_TRUE},
               {STATUS_FTP_TRANSFER, HTS_TRUE, HTS_TRUE, HTS_FALSE},
               {STATUS_FTP_READY, HTS_TRUE, HTS_TRUE, HTS_FALSE}};

  static const struct {
    int code;
    hts_boolean http, internal;
  } codes[] = {{STATUSCODE_IO_ERROR, HTS_FALSE, HTS_TRUE},
               {STATUSCODE_INVALID, HTS_FALSE, HTS_TRUE},
               {0, HTS_FALSE, HTS_FALSE},
               {HTTP_OK, HTS_TRUE, HTS_FALSE},
               {HTTP_NOT_FOUND, HTS_TRUE, HTS_FALSE}};

  lien_back *b = calloct(1, sizeof(lien_back));
  int err = 0;
  size_t i;

  if (b == NULL)
    return 77;
  for (i = 0; i < sizeof(slots) / sizeof(slots[0]); i++) {
    b->status = slots[i].status;
    ST_FAIL_IF(err, back_in_flight(b) != slots[i].in_flight);
    ST_FAIL_IF(err, back_holds_transfer(b) != slots[i].holds);
    ST_FAIL_IF(err, back_is_live(slots[i].status) != slots[i].live);
  }
  for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
    ST_FAIL_IF(err, statuscode_is_http(codes[i].code) != codes[i].http);
    ST_FAIL_IF(err, statuscode_is_internal(codes[i].code) != codes[i].internal);
  }
  freet(b);
  return st_verdict("slot-ranges", err);
}

static int st_pause(httrackp *opt, int argc, char **argv) {
  int err = 0, i, seen_low = 0, seen_high = 0;

  /* Launches ms apart must spread out, which a weak low-bit mixer fails. */
  for (i = 0; i < 10000; i++) {
    int t = hts_pause_target_ms((TStamp) (1719500000000LL + i), 5000, 10000);

    ST_FAIL_IF(err, t < 5000 || t > 10000);
    seen_low |= (t < 6000);
    seen_high |= (t > 9000);
  }
  ST_FAIL_IF(err, !seen_low || !seen_high);
  if (hts_pause_target_ms(12345, 8000, 8000) != 8000) /* equal bounds = fixed */
    err = 1;
  /* deterministic: a seed yields the same target even after an intervening call
     with another seed (no global PRNG state to perturb it) */
  {
    int a = hts_pause_target_ms(99, 5000, 10000);

    (void) hts_pause_target_ms(54321, 5000, 10000);
    ST_FAIL_IF(err, hts_pause_target_ms(99, 5000, 10000) != a);
  }
  return st_verdict("pause", err);
}

/* #747: a thread is outstanding once hts_newthread() returns. One thread per
   round keeps the race open, because a batch lets earlier threads catch up. */
#define THREADWAIT_N 8
#define THREADWAIT_ROUNDS 16
#define THREADWAIT_SLEEP_MS 50
#define THREADWAIT_GATE_MS 10000

static htsmutex threadwait_lock = HTSMUTEX_INIT;
static int threadwait_done = 0;
static hts_boolean threadwait_gated = HTS_FALSE;

static int threadwait_count(void) {
  int n;

  hts_mutexlock(&threadwait_lock);
  n = threadwait_done;
  hts_mutexrelease(&threadwait_lock);
  return n;
}

static void threadwait_thread(void *arg) {
  (void) arg;
  Sleep(THREADWAIT_SLEEP_MS);
  hts_mutexlock(&threadwait_lock);
  threadwait_done++;
  hts_mutexrelease(&threadwait_lock);
}

/* The thread waits for the gate, and a bound turns a hang into a failure. */
static void threadwait_gated_thread(void *arg) {
  int waited;

  (void) arg;
  for (waited = 0; waited < THREADWAIT_GATE_MS; waited += 10) {
    hts_boolean gated;

    hts_mutexlock(&threadwait_lock);
    gated = threadwait_gated;
    hts_mutexrelease(&threadwait_lock);
    if (!gated)
      break;
    Sleep(10);
  }
  hts_mutexlock(&threadwait_lock);
  threadwait_done++;
  hts_mutexrelease(&threadwait_lock);
}

static void st_statsrows_slot(lien_back *b, int status, LLint size,
                              LLint totalsize, const char *fil) {
  b->status = status;
  b->r.size = size;
  b->r.totalsize = totalsize;
  b->r.statuscode = HTTP_OK;
  strcpybuff(b->url_adr, "http://example.com");
  strcpybuff(b->url_fil, fil);
}

/* stats_collect_rows() over back[0..back_max) as the engine publishes it. */
static int st_statsrows_collect(httrackp *opt, const lien_back *back,
                                int back_max, int back_index,
                                t_StatsBuffer *rows, int nrows, int maxurl) {
  hts_transfer *xfer = (hts_transfer *) calloct(
      back_max > 0 ? (size_t) back_max : 1, sizeof(hts_transfer));
  int filled;

  assertf(xfer != NULL);
  filled = stats_collect_rows(
      opt, xfer,
      back_transfers_collect(back, back_max, back_index, xfer,
                             back_max > 0 ? (size_t) back_max : 0),
      rows, nrows, maxurl);
  freet(xfer);
  return filled;
}

/* stats_collect_rows() survives an empty table and maps each slot to its row.
 */
static int st_statsrows(httrackp *opt, int argc, char **argv) {
  struct_back *sback = back_new(opt, 4);
  t_StatsBuffer rows[NStatsBuffer];
  lien_back *b;
  int i, err = 0;

  if (sback == NULL) {
    printf("statsrows: SKIP (no slot table)\n");
    return 77;
  }
  b = sback->lnk;
  for (i = 0; i < NStatsBuffer; i++)
    strcpybuff(rows[i].state, "stale");

  /* no backing table: no row, and no division by zero */
  ST_FAIL_IF(err,
             st_statsrows_collect(opt, b, 0, 0, rows, NStatsBuffer, 40) != 0);
  ST_FAIL_IF(err, rows[0].state[0] != '\0');
  ST_FAIL_IF(err, st_statsrows_collect(opt, b, 4, 0, rows, 0, 40) != 0);

  st_statsrows_slot(&b[0], STATUS_WAIT_HEADERS, 0, -1, "/a/b.html");
  st_statsrows_slot(&b[1], 50, 0, 0, "/empty");
  st_statsrows_slot(&b[2], STATUS_READY, 3, 3, "/done");
  st_statsrows_slot(&b[3], 50, 10000, -1, "/unknown");
  ST_FAIL_IF(err,
             st_statsrows_collect(opt, b, 4, 0, rows, NStatsBuffer, 40) != 4);
  /* the current slot first, then transfers, then finished slots */
  ST_FAIL_IF(err, strcmp(rows[0].state, "request") != 0 || rows[0].back != 0);
  ST_FAIL_IF(err, strcmp(rows[0].name, "http://example.com/a") != 0);
  ST_FAIL_IF(err, strcmp(rows[0].file, "/b.html") != 0);
  ST_FAIL_IF(err, strcmp(rows[1].state, "receive") != 0 || rows[1].back != 1);
  /* a known size of 0 is shown as 0, not as an 8 KB placeholder */
  ST_FAIL_IF(err, rows[1].sizetot != 0 || rows[1].size != 0);
  ST_FAIL_IF(err, rows[2].back != 3 || rows[2].sizetot != 8192);
  ST_FAIL_IF(err, rows[2].size != 10000 % 8192);
  ST_FAIL_IF(err, strcmp(rows[3].state, "ready") != 0 || rows[3].back != 2);
  ST_FAIL_IF(err, rows[4].state[0] != '\0');

  /* a URL as wide as both fields is clipped and shortened, never aborted */
  memset(b[0].url_adr, 'h', sizeof(b[0].url_adr) - 1);
  b[0].url_adr[sizeof(b[0].url_adr) - 1] = '\0';
  memset(b[0].url_fil, 'f', sizeof(b[0].url_fil) - 1);
  b[0].url_fil[sizeof(b[0].url_fil) - 1] = '\0';
  ST_FAIL_IF(err, st_statsrows_collect(opt, b, 4, 0, rows, 1, 40) != 1);
  ST_FAIL_IF(err, strlen(rows[0].name) >= 40);

  /* every label, from a rotated start, with the login and a secret hidden */
  for (i = 0; i < sback->count; i++)
    b[i].status = STATUS_FREE;
  back_free(&sback);
  sback = back_new(opt, 8);
  if (sback == NULL)
    return 1;
  b = sback->lnk;
  hts_secret_add(opt, hts_span_of("SECRETTOKEN1"), HTS_SECRET_HEADER);
  st_statsrows_slot(&b[0], STATUS_WAIT_DNS, 0, -1, "/dns");
  st_statsrows_slot(&b[1], STATUS_CONNECTING, 0, -1, "/conn");
  st_statsrows_slot(&b[2], STATUS_FTP_TRANSFER, 0, -1, "/pub/f");
  strcpybuff(b[2].url_adr, "FTP://up.example");
  strcpybuff(b[2].info, "RETR f");
  st_statsrows_slot(&b[3], STATUS_READY, 0, 0, "/missing");
  b[3].r.statuscode = 404;
  st_statsrows_slot(&b[4], STATUS_READY, 0, 0, "/odd");
  b[4].r.statuscode = 700;
  st_statsrows_slot(&b[5], STATUS_READY, 5, -1, "/short");
  st_statsrows_slot(&b[6], 50, 0, -1, "/in");
  strcpybuff(b[6].url_adr, "http://user:pw@example.com");
  st_statsrows_slot(&b[7], 98, 0, -1, "/q?t=SECRETTOKEN1");
  ST_FAIL_IF(err,
             st_statsrows_collect(opt, b, 8, 2, rows, NStatsBuffer, 40) != 8);
  ST_FAIL_IF(err,
             strcmp(rows[0].state, "FTP: RETR f") != 0 || rows[0].back != 2);
  ST_FAIL_IF(err, strcmp(rows[1].state, "receive") != 0 || rows[1].back != 6);
  ST_FAIL_IF(err, strcmp(rows[1].name, "http://example.com") != 0);
  ST_FAIL_IF(err, strcmp(rows[2].state, "receive") != 0 || rows[2].back != 7);
  ST_FAIL_IF(err, strstr(rows[2].file, "SECRETTOKEN1") != NULL);
  ST_FAIL_IF(err, strcmp(rows[3].state, "search") != 0 || rows[3].back != 0);
  ST_FAIL_IF(err, strcmp(rows[4].state, "connect") != 0 || rows[4].back != 1);
  {
    char notfound[256];

    notfound[0] = '\0';
    infostatuscode_sized(HTS_SIZED(notfound), 404);
    ST_FAIL_IF(err, strcmp(rows[5].state, notfound) != 0 || rows[5].back != 3);
  }
  ST_FAIL_IF(err, strcmp(rows[6].state, "error") != 0 || rows[6].back != 4);
  ST_FAIL_IF(err, strcmp(rows[7].state, "ready") != 0 || rows[7].back != 5);
  /* a finished slot of unknown size shows what it got */
  ST_FAIL_IF(err, rows[7].sizetot != 5 || rows[7].size != 5);

  for (i = 0; i < sback->count; i++)
    b[i].status = STATUS_FREE;
  back_free(&sback);
  if (!err)
    printf("statsrows: OK\n");
  return err;
}

/* Marks slot b as active with status, and nothing else. */
static void st_transfers_slot(lien_back *b, int status, const char *fil) {
  st_statsrows_slot(b, status, 0, -1, fil);
}

/* Is every byte of p[0..len) equal to c? */
static hts_boolean st_transfers_all(const void *p, size_t len, char c) {
  size_t i;

  for (i = 0; i < len; i++) {
    if (((const char *) p)[i] != c)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* A row as a newer caller's wider hts_transfer would lay it out. */
typedef struct st_wide_transfer {
  hts_transfer t;
  char extra[16];
} st_wide_transfer;

/* hts_get_transfers(): the state of each slot status, the slot order from the
   current slot, the row size contract, and the copy its first call turns on. */
static int st_transfers(httrackp *opt, int argc, char **argv) {
  static const struct {
    int status;
    hts_transfer_state state;
  } map[] = {
      {STATUS_ALIVE, HTS_TRANSFER_KEEPALIVE},
      {STATUS_READY, HTS_TRANSFER_DONE},
      {STATUS_TRANSFER, HTS_TRANSFER_RECEIVE},
      {STATUS_CHUNK_CR, HTS_TRANSFER_RECEIVE},
      {STATUS_CHUNK_WAIT, HTS_TRANSFER_RECEIVE},
      {STATUS_WAIT_HEADERS, HTS_TRANSFER_REQUEST},
      {STATUS_CONNECTING, HTS_TRANSFER_CONNECTING},
      {STATUS_WAIT_DNS, HTS_TRANSFER_DNS},
      {STATUS_SSL_WAIT_HANDSHAKE, HTS_TRANSFER_TLS},
      {STATUS_FTP_TRANSFER, HTS_TRANSFER_FTP},
      {STATUS_FTP_READY, HTS_TRANSFER_FTP},
      {50, HTS_TRANSFER_RECEIVE}, /* inside the engine's body-read range */
      {500, HTS_TRANSFER_OTHER},  /* a state this header does not name */
  };

  const size_t nmap = sizeof(map) / sizeof(map[0]);
  st_wide_transfer big[3];
  hts_transfer *xfer;
  struct_back *sback = back_new(opt, 16);
  lien_back *b;
  int last;
  int i, err = 0;

  (void) argc;
  (void) argv;
  if (sback == NULL) {
    printf("transfers: SKIP (no slot table)\n");
    return 77;
  }
  b = sback->lnk;
  last = sback->count - 1;
  assertf((size_t) sback->count > nmap);
  xfer = (hts_transfer *) calloct((size_t) sback->count, sizeof(*xfer));
  assertf(xfer != NULL);

  /* every status, one per slot; the free slots after them are skipped */
  for (i = 0; (size_t) i < nmap; i++)
    st_transfers_slot(&b[i], map[i].status, "/s");
  ST_FAIL_IF(err, back_transfers_collect(b, sback->count, 0, xfer,
                                         (size_t) sback->count) != (int) nmap);
  for (i = 0; (size_t) i < nmap; i++) {
    if (xfer[i].slot != i || xfer[i].state != map[i].state) {
      printf("transfers: status %d gave slot %d state %d\n", map[i].status,
             xfer[i].slot, (int) xfer[i].state);
      err = 1;
    }
  }
  for (i = 0; i < sback->count; i++)
    b[i].status = STATUS_FREE;

  /* every field, from a torn slot whose strings fill their whole buffer */
  st_transfers_slot(&b[1], STATUS_TRANSFER, "/one");
  memset(b[1].url_adr, 'h', sizeof(b[1].url_adr));
  strcpybuff(b[1].url_sav, "/tmp/one");
  strcpybuff(b[1].location_buffer, "http://example.com/moved");
  strcpybuff(b[1].r.contenttype, "text/html");
  strcpybuff(b[1].r.charset, "utf-8");
  strcpybuff(b[1].r.msg, "slow");
  memset(b[1].info, 'i', sizeof(b[1].info));
  b[1].r.statuscode = 206;
  b[1].r.size = 12;
  b[1].r.totalsize = 34;
  b[1].r.req.http11 = 1;
  b[1].r.is_chunk = 1;
  b[1].is_chunk = 0;
  b[1].chunk_size = 77;
  b[1].is_update = 1;
  b[1].r.notmodified = 0;
  b[1].r.compressed = 1;
  b[1].r.is_write = 1;
  b[1].r.is_file = 0;
  b[1].testmode = 1;
  b[1].head_request = 0;
  st_transfers_slot(&b[3], STATUS_WAIT_DNS, "/three");
  st_transfers_slot(&b[last], STATUS_READY, "/last");
  b[last].is_chunk = 1;

  /* row i is slot (back_index + i) % back_max: 3, last, then 1 */
  ST_FAIL_IF(err, back_transfers_collect(b, sback->count, 3, xfer,
                                         (size_t) sback->count) != 3);
  ST_FAIL_IF(err, xfer[0].slot != 3 || !xfer[0].current);
  ST_FAIL_IF(err, xfer[1].slot != last || xfer[1].current);
  ST_FAIL_IF(err, xfer[2].slot != 1 || xfer[2].current);
  ST_FAIL_IF(err, !xfer[1].in_chunk || xfer[1].chunked);
  /* with no current slot, from slot 0 */
  ST_FAIL_IF(err, back_transfers_collect(b, sback->count, -1, xfer,
                                         (size_t) sback->count) != 3);
  ST_FAIL_IF(err, xfer[0].slot != 1 || xfer[0].current);
  ST_FAIL_IF(err, xfer[1].slot != 3 || xfer[2].slot != last);
  ST_FAIL_IF(err, xfer[0].struct_size != sizeof(hts_transfer));
  ST_FAIL_IF(err, strlen(xfer[0].url_adr) != sizeof(xfer[0].url_adr) - 1);
  ST_FAIL_IF(err, strlen(xfer[0].info) != sizeof(xfer[0].info) - 1);
  ST_FAIL_IF(err, strcmp(xfer[0].url_fil, "/one") != 0);
  ST_FAIL_IF(err, strcmp(xfer[0].url_sav, "/tmp/one") != 0);
  ST_FAIL_IF(err, strcmp(xfer[0].location, "http://example.com/moved") != 0);
  ST_FAIL_IF(err, strcmp(xfer[0].mime, "text/html") != 0);
  ST_FAIL_IF(err, strcmp(xfer[0].charset, "utf-8") != 0);
  ST_FAIL_IF(err, strcmp(xfer[0].msg, "slow") != 0);
  ST_FAIL_IF(err, xfer[0].statuscode != 206);
  ST_FAIL_IF(err, xfer[0].size_done != 12 || xfer[0].size_total != 34);
  ST_FAIL_IF(err, !xfer[0].http11 || !xfer[0].chunked || xfer[0].in_chunk);
  ST_FAIL_IF(err, xfer[0].chunk_size != 77 || !xfer[0].is_update);
  ST_FAIL_IF(err, xfer[0].not_modified || !xfer[0].compressed);
  ST_FAIL_IF(err, !xfer[0].is_write || xfer[0].is_file);
  ST_FAIL_IF(err, !xfer[0].test_mode || xfer[0].head_request);
  /* n below the count fills n rows and still returns the count */
  memset(xfer, 'X', 2 * sizeof(*xfer));
  ST_FAIL_IF(err, back_transfers_collect(b, sback->count, 3, xfer, 1) != 3);
  ST_FAIL_IF(err, xfer[0].slot != 3);
  ST_FAIL_IF(err, !st_transfers_all(&xfer[1], sizeof(xfer[1]), 'X'));

  /* the public call: refused arguments, then the copy the first call enables */
  ST_FAIL_IF(err, hts_get_transfers(NULL, NULL, 0, sizeof(*xfer)) != -1);
  ST_FAIL_IF(err, hts_get_transfers(opt, NULL, 1, sizeof(*xfer)) != -1);
  /* the first published row ends at chunk_size */
  ST_FAIL_IF(err, hts_get_transfers(opt, xfer, 1,
                                    offsetof(hts_transfer, id) - 1) != -1);
  ST_FAIL_IF(err, opt->transfers != NULL);
  back_transfers_publish(opt, sback, 3); /* off: nothing to publish to */
  ST_FAIL_IF(err, hts_get_transfers(opt, NULL, 0, sizeof(*xfer)) != 0);
  ST_FAIL_IF(err, hts_get_transfers(opt, NULL, 0, sizeof(*xfer)) != 0);
  back_transfers_publish(opt, sback, 3);
  ST_FAIL_IF(err, hts_get_transfers(opt, NULL, 0, sizeof(*xfer)) != 3);
  /* a newer caller's wider rows: stepped by elem_size, the tail zeroed */
  memset(big, 'X', sizeof(big));
  ST_FAIL_IF(err, hts_get_transfers(opt, &big[0].t, 2, sizeof(big[0])) != 3);
  ST_FAIL_IF(err, big[0].t.slot != 3 || big[1].t.slot != last);
  ST_FAIL_IF(err, big[0].t.struct_size != sizeof(hts_transfer));
  ST_FAIL_IF(err, big[1].t.struct_size != sizeof(hts_transfer));
  ST_FAIL_IF(err, !st_transfers_all(big[0].extra, sizeof(big[0].extra), 0));
  ST_FAIL_IF(err, !st_transfers_all(big[1].extra, sizeof(big[1].extra), 0));
  ST_FAIL_IF(err, !st_transfers_all(&big[2], sizeof(big[2]), 'X'));
  /* an older caller's narrower rows get no id */
  memset(big, 'X', sizeof(big));
  ST_FAIL_IF(err, hts_get_transfers(opt, &big[0].t, 1,
                                    offsetof(hts_transfer, id)) != 3);
  ST_FAIL_IF(err, big[0].t.struct_size != offsetof(hts_transfer, id));
  ST_FAIL_IF(err, big[0].t.slot != 3 || big[0].t.chunk_size != 0);
  ST_FAIL_IF(err, !st_transfers_all(
                      (const char *) &big[0].t + offsetof(hts_transfer, id),
                      sizeof(big) - offsetof(hts_transfer, id), 'X'));
  /* the mirror's end empties it */
  back_transfers_publish(opt, NULL, -1);
  ST_FAIL_IF(err, HTS_GET_TRANSFERS(opt, xfer, 1) != 0);

  back_transfers_free(opt);
  ST_FAIL_IF(err, opt->transfers != NULL);
  freet(xfer);
  for (i = 0; i < sback->count; i++)
    b[i].status = STATUS_FREE;
  back_free(&sback);
  if (!err)
    printf("transfers: OK\n");
  return err;
}

/* Take a free slot for a transfer in flight, as back_add() does. */
static int st_cancel_take(struct_back *sback, const char *fil) {
  const int p = back_search_quick(sback);

  assertf(p >= 0);
  st_transfers_slot(&sback->lnk[p], STATUS_TRANSFER, fil);
  return p;
}

/* Is slot p cancelled, rather than still in flight? */
static hts_boolean st_cancel_done(const struct_back *sback, int p) {
  const lien_back *const b = &sback->lnk[p];

  return b->status == STATUS_READY && b->r.statuscode == STATUSCODE_INVALID &&
         strcmp(b->r.msg, "Cancelled by User") == 0;
}

/* hts_cancel_transfer(): it cancels the row's transfer and no other, refuses
   a row the last tick did not show or a full queue, and leaves alone a slot
   taken again since the row was read. */
static int st_canceltransfer(httrackp *opt, int argc, char **argv) {
  struct_back *sback = back_new(opt, 2);
  hts_transfer rows[2];
  unsigned int id_a, id_b, stale, old_id;
  int a, b, i, err = 0;

  (void) argc;
  (void) argv;
  if (sback == NULL) {
    printf("canceltransfer: SKIP (no slot table)\n");
    return 77;
  }
  /* an earlier mirror on this opt: its ids must not come back */
  ST_FAIL_IF(err, st_cancel_take(sback, "/old") != 0);
  old_id = sback->ids[0];
  for (i = 0; i < sback->count; i++)
    sback->lnk[i].status = STATUS_FREE;
  back_free(&sback);

  /* one slot past the queue, to fill it */
  sback = back_new(opt, 65);
  if (sback == NULL) {
    printf("canceltransfer: SKIP (no slot table)\n");
    return 77;
  }
  a = st_cancel_take(sback, "/a");
  b = st_cancel_take(sback, "/b");
  id_a = sback->ids[a];
  id_b = sback->ids[b];
  ST_FAIL_IF(err, id_a == 0 || id_b == 0 || id_a == id_b);
  ST_FAIL_IF(err, a != 0 || id_a == old_id);

  /* nothing is shown before the copy is on */
  ST_FAIL_IF(err, hts_cancel_transfer(opt, a, id_a));
  ST_FAIL_IF(err, HTS_GET_TRANSFERS(opt, rows, 2) != 0);
  back_transfers_publish(opt, sback, -1);
  ST_FAIL_IF(err, HTS_GET_TRANSFERS(opt, rows, 2) != 2);
  ST_FAIL_IF(err, rows[0].slot != a || rows[0].id != id_a);
  ST_FAIL_IF(err, rows[1].slot != b || rows[1].id != id_b);

  ST_FAIL_IF(err, hts_cancel_transfer(NULL, a, id_a));
  ST_FAIL_IF(err, hts_cancel_transfer(opt, a, 0));
  ST_FAIL_IF(err, hts_cancel_transfer(opt, a, id_b));
  ST_FAIL_IF(err, hts_cancel_transfer(opt, -1, id_a));
  ST_FAIL_IF(err, hts_cancel_transfer(opt, b + 1, id_a));
  ST_FAIL_IF(err, hts_cancel_transfer(opt, a, old_id));

  /* two transfers at once: only the one asked for stops */
  ST_FAIL_IF(err, !hts_cancel_transfer(opt, a, id_a));
  ST_FAIL_IF(err, !hts_cancel_transfer(opt, a, id_a)); /* queued once */
  ST_FAIL_IF(err, st_cancel_done(sback, a));           /* not before a tick */
  back_transfers_cancel(opt, sback);
  ST_FAIL_IF(err, !st_cancel_done(sback, a));
  ST_FAIL_IF(err, sback->lnk[b].status != STATUS_TRANSFER);

  /* b ends and its slot is taken again before the engine's next tick */
  ST_FAIL_IF(err, !hts_cancel_transfer(opt, b, id_b));
  sback->lnk[b].status = STATUS_FREE;
  sback->end[b].wrote = HTS_TRUE;
  sback->end[b].stop_reason = HTS_RUN_REASON_STOPPED;
  sback->end[b].cut_short = HTS_TRUE;
  ST_FAIL_IF(err, st_cancel_take(sback, "/b2") != b);
  stale = id_b;
  ST_FAIL_IF(err, sback->ids[b] == stale);
  /* nor does it inherit how the last transfer ended */
  ST_FAIL_IF(err, sback->end[b].wrote || sback->end[b].cut_short ||
                      sback->end[b].stop_reason != HTS_RUN_REASON_NONE);
  back_transfers_cancel(opt, sback);
  ST_FAIL_IF(err, sback->lnk[b].status != STATUS_TRANSFER);

  /* b ends with its socket kept alive, which a new transfer then takes */
  back_transfers_publish(opt, sback, -1);
  ST_FAIL_IF(err, !hts_cancel_transfer(opt, b, sback->ids[b]));
  stale = sback->ids[b];
  for (i = 0; i < sback->count; i++) {
    if (sback->lnk[i].status == STATUS_FREE)
      (void) st_cancel_take(sback, "/full");
  }
  sback->lnk[b].status = STATUS_ALIVE;
  ST_FAIL_IF(err, back_search(opt, sback) != b);
  st_transfers_slot(&sback->lnk[b], STATUS_TRANSFER, "/b3");
  ST_FAIL_IF(err, sback->ids[b] == stale);
  back_transfers_cancel(opt, sback);
  ST_FAIL_IF(err, sback->lnk[b].status != STATUS_TRANSFER);

  /* the queue holds 64 requests and refuses the next; a repeat takes none */
  sback->lnk[a].status = STATUS_FREE;
  (void) st_cancel_take(sback, "/q");
  back_transfers_publish(opt, sback, -1);
  for (i = 0; i < 64; i++) {
    ST_FAIL_IF(err, !hts_cancel_transfer(opt, i, sback->ids[i]));
    ST_FAIL_IF(err, !hts_cancel_transfer(opt, i, sback->ids[i]));
  }
  ST_FAIL_IF(err, hts_cancel_transfer(opt, i, sback->ids[i]));
  back_transfers_cancel(opt, sback);
  for (i = 0; i < 64; i++)
    ST_FAIL_IF(err, !st_cancel_done(sback, i));
  ST_FAIL_IF(err, sback->lnk[i].status != STATUS_TRANSFER);

  /* the mirror's end drops what is still queued */
  ST_FAIL_IF(err, !hts_cancel_transfer(opt, i, sback->ids[i]));
  back_transfers_publish(opt, NULL, -1);
  back_transfers_cancel(opt, sback);
  ST_FAIL_IF(err, sback->lnk[i].status != STATUS_TRANSFER);

  back_transfers_free(opt);
  for (i = 0; i < sback->count; i++)
    sback->lnk[i].status = STATUS_FREE;
  back_free(&sback);
  if (!err)
    printf("canceltransfer: OK\n");
  return err;
}

/* A slot finished or deleted while it waits for its resolve lets go of it. */
static int st_dnsdrop(httrackp *opt, int argc, char **argv) {
  struct_back *sback = back_new(opt, 2);
  int err = 0;
  int p;

  if (sback == NULL) {
    printf("dnsdrop: SKIP (no slot table)\n");
    return 77;
  }
  for (p = 0; p < 2; p++) {
    hts_dns_job *const job = hts_dns_start(opt, "localhost");

    if (job == NULL) {
      back_free(&sback);
      printf("dnsdrop: SKIP (no resolver worker)\n");
      return 77;
    }
    sback->lnk[p].status = STATUS_WAIT_DNS;
    sback->lnk[p].r.soc = INVALID_SOCKET;
    sback->connect_fallback[p].dns_job = job;
  }
  back_set_finished(opt, sback, 0);
  ST_FAIL_IF(err, sback->connect_fallback[0].dns_job != NULL);
  back_delete(opt, NULL, sback, 1);
  ST_FAIL_IF(err, sback->connect_fallback[1].dns_job != NULL);

  back_free(&sback);
  if (!err)
    printf("dnsdrop: OK\n");
  return err;
}

/* back_location_is_login(): which redirect targets look like a login wall. */
static int st_loginlocation(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *location;
    hts_boolean login;
  } cases[] = {
      {"/login", HTS_TRUE},
      {"/account/Login.php?next=/a", HTS_TRUE},
      {"https://example.com/user/sign-in", HTS_TRUE},
      {"//sso.example.com/SIGNIN/", HTS_TRUE},
      {"/wp-login.php?redirect_to=x", HTS_TRUE},
      {"login.aspx", HTS_TRUE},
      {"/a/logon.html#top", HTS_TRUE},
      {"/Log-In", HTS_TRUE},
      {"/auth/sign_in?x=1", HTS_TRUE},
      {"", HTS_FALSE},
      {"/", HTS_FALSE},
      {"/blog/login-tips.html", HTS_FALSE},
      {"/loginx", HTS_FALSE},
      {"/page?next=/login", HTS_FALSE},
      {"/page#/login", HTS_FALSE},
      {"http://login/page.html", HTS_FALSE},
      {"https://login.example.com/", HTS_FALSE},
      {"/session/new", HTS_FALSE},
  };

  size_t i;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    if (back_location_is_login(hts_span_of(cases[i].location)) !=
        cases[i].login) {
      fprintf(stderr, "loginlocation: %s should %sbe a login page\n",
              cases[i].location, cases[i].login ? "" : "not ");
      err = 1;
    }
  }
  return st_verdict("loginlocation", err);
}

/* The asked page is https://login.example.com/x unless a case sets adr or fil.
 */
static int st_loginhits(httrackp *opt, int argc, char **argv) {
#define HTTPS_HIT (HTS_USEOPENSSL ? HTS_TRUE : HTS_FALSE)
  static const char login[] = "https://Login.Example.com/account/login";

  static const struct {
    const char *login, *adr, *fil, *location;
    hts_boolean hit;
  } cases[] = {
      {login, NULL, NULL, "/account/login?next=/x", HTS_TRUE},
      {"http://login.example.com/account/login", NULL, NULL, "/account/login",
       HTS_TRUE},
      {login, NULL, "/account/x", "login", HTS_TRUE},
      {login, NULL, NULL, "/x/../account/login", HTS_TRUE},
      // a build without TLS cannot follow an https redirect
      {login, "http://login.example.com", NULL,
       "https://LOGIN.example.com:8443/account/login#f", HTTPS_HIT},
      {login, "https://example.com", NULL, "/account/login", HTS_FALSE},
      {login, NULL, NULL, "https://login.example.com@evil.test/account/login",
       HTS_FALSE},
      {login, NULL, NULL, "/account/Login", HTS_FALSE},
      {login, NULL, NULL, "/account/login/", HTS_FALSE},
      {login, NULL, NULL, "/account/log", HTS_FALSE},
      {login, NULL, NULL, "", HTS_FALSE},
      {login, NULL, "/account/login", "", HTS_FALSE},
      {login, NULL, "/account/login", "#top", HTS_TRUE},
      {"https://login.example.com/", NULL, NULL, "https://login.example.com?a",
       HTTPS_HIT},
      {"https://login.example.com/", NULL, NULL, "#top", HTS_FALSE},
      {"https://login.example.com/", NULL, NULL, "/a", HTS_FALSE},
      {login, NULL, NULL, "https://login.example.com.evil.test/account/login",
       HTS_FALSE},
      {"https://login.example.com:8443/account/login?a=1", NULL, NULL,
       "/account/login", HTS_TRUE},
      {"https://evil.test/account/login", NULL, "//evil.test/account/login",
       "#", HTS_FALSE},
      {login, NULL, "/account/login?a#b", "#top", HTS_TRUE},
      {login, NULL, NULL, "/zzz#/../account/login", HTS_FALSE},
      {NULL, NULL, NULL, "/account/login", HTS_FALSE},
  };

  size_t i;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *const adr =
        cases[i].adr != NULL ? cases[i].adr : "https://login.example.com";
    const char *const fil = cases[i].fil != NULL ? cases[i].fil : "/x";

    if (back_location_hits_login(cases[i].login, adr, fil, cases[i].location) !=
        cases[i].hit) {
      fprintf(stderr, "loginhits: case %d (%s from %s%s) is wrong\n", (int) i,
              cases[i].location, adr, fil);
      err = 1;
    }
  }
  return st_verdict("loginhits", err);
#undef HTTPS_HIT
}

/* back_challenge_target(): the page a browser opens, with no login. */
static int st_challengetarget(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *adr, *fil, *location;
    hts_boolean bot;
    const char *target;
  } cases[] = {
      {NULL, NULL, "/elsewhere", HTS_TRUE, "https://login.example.com/x"},
      {NULL, "/a/x?q", "", HTS_FALSE, "https://login.example.com/a/x?q"},
      {NULL, NULL, "/account/login?next=/x#f", HTS_FALSE,
       "https://login.example.com/account/login?next=/x"},
      {NULL, "/account/x", "login", HTS_FALSE,
       "https://login.example.com/account/login"},
      {NULL, "/a/b", "../c", HTS_FALSE, "https://login.example.com/c"},
      {NULL, "/a b/x", "", HTS_FALSE, "https://login.example.com/a%20b/x"},
      {NULL, "/a/b", "c d", HTS_FALSE, "https://login.example.com/a/c%20d"},
      {NULL, NULL, "#top", HTS_FALSE, "https://login.example.com/x"},
      {NULL, NULL, "https://sso.example.org/auth?a=1#f", HTS_FALSE,
       "https://sso.example.org/auth?a=1"},
      {NULL, NULL, "https://u:p@sso.example.org/a", HTS_FALSE,
       "https://sso.example.org/a"},
      {"u:p@a.example", NULL, "", HTS_FALSE, "http://a.example/x"},
      {"https://u:p@a.example", NULL, "/y", HTS_TRUE, "https://a.example/x"},
      {"u:p@a.example", NULL, "/y", HTS_FALSE, "http://a.example/y"},
      {"a.example", NULL, "//b.example/p", HTS_FALSE, "http://b.example/p"},
      {"https://a.example", "/d/x", "//b.example/p", HTS_FALSE,
       HTS_USEOPENSSL ? "https://b.example/p" : "https://a.example/d/x"},
      {"a.example", NULL, "http://b.example", HTS_FALSE, "http://b.example/"},
  };

  size_t i;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *const adr =
        cases[i].adr != NULL ? cases[i].adr : "https://login.example.com";
    const char *const fil = cases[i].fil != NULL ? cases[i].fil : "/x";
    char out[HTS_URLMAXSIZE * 2];

    back_challenge_target(adr, fil, cases[i].location, cases[i].bot,
                          HTS_BUF(out));
    if (strcmp(out, cases[i].target) != 0) {
      fprintf(stderr, "challengetarget: case %d (%s from %s%s) gave %s\n",
              (int) i, cases[i].location, adr, fil, out);
      err = 1;
    }
  }
  return st_verdict("challengetarget", err);
}

/* back_is_bot_challenge(): an error status with cf-mitigated, nothing else. */
static int st_botchallenge(httrackp *opt, int argc, char **argv) {
  static const struct {
    int status;
    const char *headers;
    hts_boolean bot;
  } cases[] = {
      {403, "HTTP/1.1 403 Forbidden\r\ncf-mitigated: challenge\r\n", HTS_TRUE},
      {503, "HTTP/1.1 503 x\r\nCF-Mitigated : challenge\r\n", HTS_TRUE},
      {200, "HTTP/1.1 200 OK\r\ncf-mitigated: challenge\r\n", HTS_FALSE},
      {302, "HTTP/1.1 302 x\r\ncf-mitigated: challenge\r\n", HTS_FALSE},
      {403, "HTTP/1.1 403 Forbidden\r\ncf-ray: 1\r\n", HTS_FALSE},
      {403, NULL, HTS_FALSE},
      /* refused by the engine (bad Content-Length), headers kept */
      {STATUSCODE_INVALID, "HTTP/1.1 403 x\r\ncf-mitigated: challenge\r\n",
       HTS_FALSE},
  };

  size_t i;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    htsblk r;

    memset(&r, 0, sizeof(r));
    r.statuscode = cases[i].status;
    r.headers = (char *) (uintptr_t) cases[i].headers;
    if (back_is_bot_challenge(&r) != cases[i].bot) {
      fprintf(stderr, "botchallenge: case %d (status %d) is wrong\n", (int) i,
              cases[i].status);
      err = 1;
    }
  }
  return st_verdict("botchallenge", err);
}

/* back_slot_fail() clips a reason too long for r.msg, where a copy aborted;
   back_slot_fail_nonfatal() closes and keeps a reason already set. */
static int st_slotfail(httrackp *opt, int argc, char **argv) {
  struct_back *sback = back_new(opt, 1);
  htsblk *r;
  char longmsg[sizeof(r->msg) + 1];
  int err = 0;

  if (sback == NULL) {
    printf("slotfail: SKIP (no slot table)\n");
    return 77;
  }
  r = &sback->lnk[0].r;
  r->soc = INVALID_SOCKET;
  /* poison so a stray NUL past msg shows */
  memset(r->contenttype, '#', sizeof(r->contenttype));

  /* one byte past capacity: the copy keeps all but the last 'x' */
  memset(longmsg, 'x', sizeof(longmsg) - 1);
  longmsg[sizeof(longmsg) - 1] = '\0';
  sback->lnk[0].status = STATUS_CONNECTING;
  back_slot_fail(opt, sback, 0, STATUSCODE_TIMEOUT, longmsg);
  ST_FAIL_IF(err, r->statuscode != STATUSCODE_TIMEOUT);
  ST_FAIL_IF(err, sback->lnk[0].status != STATUS_READY);
  ST_FAIL_IF(err, strlen(r->msg) != sizeof(r->msg) - 1);
  ST_FAIL_IF(err, strncmp(r->msg, longmsg, sizeof(r->msg) - 1) != 0);
  ST_FAIL_IF(err, r->contenttype[0] != '#');

  /* NULL keeps the reason already set */
  strcpybuff(r->msg, "kept");
  sback->lnk[0].status = STATUS_CONNECTING;
  back_slot_fail(opt, sback, 0, STATUSCODE_NON_FATAL, NULL);
  ST_FAIL_IF(err, r->statuscode != STATUSCODE_NON_FATAL);
  ST_FAIL_IF(err, sback->lnk[0].status != STATUS_READY);
  ST_FAIL_IF(err, strcmp(r->msg, "kept") != 0);

  /* the nonfatal close keeps a set reason, else takes the fallback */
  r->soc = LOCAL_SOCKET_ID;
  sback->lnk[0].status = STATUS_CONNECTING;
  back_slot_fail_nonfatal(opt, sback, 0, "fallback");
  ST_FAIL_IF(err, r->soc != INVALID_SOCKET);
  ST_FAIL_IF(err, r->statuscode != STATUSCODE_NON_FATAL);
  ST_FAIL_IF(err, sback->lnk[0].status != STATUS_READY);
  ST_FAIL_IF(err, strcmp(r->msg, "kept") != 0);
  r->msg[0] = '\0';
  r->soc = LOCAL_SOCKET_ID;
  sback->lnk[0].status = STATUS_CONNECTING;
  back_slot_fail_nonfatal(opt, sback, 0, "fallback");
  ST_FAIL_IF(err, r->soc != INVALID_SOCKET);
  ST_FAIL_IF(err, strcmp(r->msg, "fallback") != 0);

  back_free(&sback);
  if (!err)
    printf("slotfail: OK\n");
  return err;
}

/* Does the slot's disk cacheability match want? Reports a mismatch. */
static int st_swappable(const lien_back *back, hts_boolean want,
                        const char *why) {
  if (slot_can_be_cached_on_disk(back) == want)
    return 0;
  fprintf(stderr, "backswap: expected %d for %s\n", want, why);
  return 1;
}

static int st_backswap(httrackp *opt, int argc, char **argv) {
  lien_back back;
  int err = 0;

  memset(&back, 0, sizeof(back));
  back.status = STATUS_READY;
  strcpybuff(back.url_sav, "/tmp/httrack-selftest.bin");
  err |= st_swappable(&back, HTS_TRUE, "a plain ready slot");

  back.tmpfile = back.tmpfile_buffer;
  strcpybuff(back.tmpfile_buffer, "/tmp/httrack-selftest.bin.bak");
  err |=
      st_swappable(&back, HTS_FALSE, "a slot still holding a re-fetch backup");

  /* Callers clear a spent temporary by emptying the name, not the pointer. */
  back.tmpfile_buffer[0] = '\0';
  err |= st_swappable(&back, HTS_TRUE,
                      "a slot whose temporary was already dropped");

  back.tmpfile = NULL;
  back.locked = 1;
  err |= st_swappable(&back, HTS_FALSE, "a locked slot");
  back.locked = BACK_PINNED;
  err |= st_swappable(&back, HTS_FALSE, "a pinned slot");
  back.locked = 0;

  back.status = STATUS_TRANSFER;
  err |= st_swappable(&back, HTS_FALSE, "a slot still transferring");
  back.status = STATUS_READY;

  back.url_sav[0] = '\0';
  err |= st_swappable(&back, HTS_FALSE, "a slot with no save name");

  strcpybuff(back.url_sav, BACK_ADD_TEST);
  err |= st_swappable(&back, HTS_FALSE, "the dummy test slot");
  strcpybuff(back.url_sav, BACK_ADD_TEST2);
  err |= st_swappable(&back, HTS_FALSE, "the dummy GET test slot");
  strcpybuff(back.url_sav, "(dummy3)");
  err |= st_swappable(&back, HTS_TRUE, "a save name only close to a test name");

  /* The swap round-trip must not lose the size of a slot whose body is already
     at url_sav, or the link writer blanks the file (#797). */
  {
    static const char body[] = "swapped body";
    int c;

    for (c = 0; c < 2; c++) {
      const hts_boolean inmemory = c == 0 ? HTS_TRUE : HTS_FALSE;
      FILE *const fp = tmpfile();
      lien_back *copy = NULL;

      memset(&back, 0, sizeof(back));
      back.status = STATUS_READY;
      strcpybuff(back.url_sav, "/tmp/httrack-selftest.bin");
      back.r.size = (LLint) sizeof(body) - 1;
      if (inmemory) {
        back.r.adr = strdupt(body);
      }
      if (fp == NULL || !back_serialize(fp, &back) ||
          fseek(fp, 0, SEEK_SET) != 0 || !back_unserialize(fp, &copy)) {
        fprintf(stderr, "backswap: round-trip failed for a %s slot\n",
                inmemory ? "buffered" : "direct-to-disk");
        err = 1;
      } else {
        if (copy->r.size != back.r.size) {
          fprintf(stderr,
                  "backswap: %s slot came back with size " LLintP
                  ", expected " LLintP "\n",
                  inmemory ? "buffered" : "direct-to-disk", copy->r.size,
                  back.r.size);
          err = 1;
        }
        if (inmemory && (copy->r.adr == NULL ||
                         memcmp(copy->r.adr, body, sizeof(body) - 1) != 0)) {
          fprintf(stderr, "backswap: buffered slot lost its body\n");
          err = 1;
        }
        if (!inmemory && copy->r.adr != NULL) {
          fprintf(stderr, "backswap: direct-to-disk slot gained a body\n");
          err = 1;
        }
        back_clear_entry(copy);
        freet(copy);
      }
      if (fp != NULL)
        fclose(fp);
      freet(back.r.adr);
    }
  }

  /* Each buffer travels through a void *, so a truncated file must still come
     back as a NULL slot with nothing leaked. */
  {
    static const char body[] = "truncated body";
    static const char hdrs[] = "HTTP/1.1 200 OK\r\nX: 1\r\n";
    char *whole = NULL;
    long whole_len = 0;
    FILE *fp = tmpfile();

    memset(&back, 0, sizeof(back));
    back.status = STATUS_READY;
    strcpybuff(back.url_sav, "/tmp/httrack-selftest.bin");
    back.r.size = (LLint) sizeof(body) - 1;
    back.r.adr = strdupt(body);
    back.r.headers = strdupt(hdrs);
    if (fp == NULL || !back_serialize(fp, &back) ||
        (whole_len = ftell(fp)) <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
      fprintf(stderr, "backswap: could not serialize a slot with headers\n");
      err = 1;
      whole_len = 0;
    } else {
      whole = malloct((size_t) whole_len);
      if (whole == NULL ||
          fread(whole, 1, (size_t) whole_len, fp) != (size_t) whole_len) {
        fprintf(stderr, "backswap: could not read the serialized slot back\n");
        err = 1;
        whole_len = 0;
      }
    }
    if (fp != NULL)
      fclose(fp);

    if (whole_len > 0) {
      long cut;

      /* every cut, since each field of the record is a boundary */
      for (cut = 1; cut <= whole_len; cut++) {
        const hts_boolean complete = cut == whole_len;
        lien_back *copy = NULL;
        FILE *cfp;

        cfp = tmpfile();
        if (cfp == NULL ||
            fwrite(whole, 1, (size_t) cut, cfp) != (size_t) cut ||
            fseek(cfp, 0, SEEK_SET) != 0) {
          fprintf(stderr, "backswap: could not stage a %ld-byte slot\n", cut);
          err = 1;
        } else if (back_unserialize(cfp, &copy)) {
          if (!complete) {
            fprintf(stderr, "backswap: %ld of %ld bytes unserialized anyway\n",
                    cut, whole_len);
            err = 1;
          } else if (copy->r.headers == NULL ||
                     strcmp(copy->r.headers, hdrs) != 0) {
            fprintf(stderr,
                    "backswap: the slot came back without its headers\n");
            err = 1;
          }
          back_clear_entry(copy);
          freet(copy);
        } else {
          if (complete) {
            fprintf(stderr, "backswap: the whole slot failed to unserialize\n");
            err = 1;
          }
          if (copy != NULL) {
            fprintf(stderr, "backswap: a failed unserialize kept a slot\n");
            err = 1;
          }
        }
        if (cfp != NULL)
          fclose(cfp);
      }
    }

    /* A size field past the file's end is refused before it is allocated:
       a failed malloc would leave ENOMEM, which the caller logs. */
    if (whole_len > 0) {
      const struct {
        const char *data;
        size_t len;
      } fields[] = {{hdrs, sizeof(hdrs)}, {body, sizeof(body) - 1}};

      const size_t huge = SIZE_MAX / 2;
      size_t f;

      for (f = 0; f < sizeof(fields) / sizeof(fields[0]); f++) {
        const size_t need = sizeof(size_t) + fields[f].len;
        char *bad = malloct((size_t) whole_len);
        lien_back *copy = NULL;
        FILE *cfp = NULL;
        size_t at;

        for (at = 0; bad != NULL && need <= (size_t) whole_len - at; at++)
          if (memcmp(whole + at, &fields[f].len, sizeof(size_t)) == 0 &&
              memcmp(whole + at + sizeof(size_t), fields[f].data,
                     fields[f].len) == 0)
            break;
        if (bad == NULL || need > (size_t) whole_len - at) {
          fprintf(stderr, "backswap: no size field for field %lu\n",
                  (unsigned long) f);
          err = 1;
        } else {
          memcpy(bad, whole, (size_t) whole_len);
          memcpy(bad + at, &huge, sizeof(huge));
          cfp = tmpfile();
          if (cfp == NULL ||
              fwrite(bad, 1, (size_t) whole_len, cfp) != (size_t) whole_len ||
              fseek(cfp, 0, SEEK_SET) != 0) {
            fprintf(stderr, "backswap: could not stage a huge size\n");
            err = 1;
          } else if (back_unserialize(cfp, &copy) || copy != NULL ||
                     errno == ENOMEM) {
            fprintf(stderr,
                    "backswap: a huge size in field %lu was not "
                    "refused before its allocation\n",
                    (unsigned long) f);
            err = 1;
          }
        }
        if (copy != NULL) {
          back_clear_entry(copy);
          freet(copy);
        }
        if (cfp != NULL)
          fclose(cfp);
        freet(bad);
      }
    }
    if (whole != NULL)
      freet(whole);
    freet(back.r.adr);
    freet(back.r.headers);
  }

  /* A ready table is a file, so its size headers are hostile input. */
  {
    /* SIZE_MAX wraps the guard byte's allocation to zero, and 16 is a header
       of the wrong struct size. ASan aborts on a merely huge size. */
    const size_t bad[] = {(size_t) -1, 16};
    size_t c;

    for (c = 0; c < sizeof(bad) / sizeof(bad[0]); c++) {
      FILE *const cfp = tmpfile();
      lien_back *copy = NULL;
      char pad[16];

      memset(pad, 0, sizeof(pad));
      if (cfp == NULL || fwrite(&bad[c], sizeof(bad[c]), 1, cfp) != 1 ||
          (bad[c] == sizeof(pad) &&
           fwrite(pad, 1, sizeof(pad), cfp) != sizeof(pad)) ||
          fseek(cfp, 0, SEEK_SET) != 0) {
        fprintf(stderr, "backswap: could not stage a bad size header\n");
        err = 1;
      } else if (back_unserialize(cfp, &copy)) {
        fprintf(stderr, "backswap: a %lu-byte size header unserialized\n",
                (unsigned long) bad[c]);
        err = 1;
        back_clear_entry(copy);
        freet(copy);
      } else if (copy != NULL) {
        fprintf(stderr, "backswap: a rejected size header kept a slot\n");
        err = 1;
      }
      if (cfp != NULL)
        fclose(cfp);
    }
  }

  printf("backswap self-test: %s\n", err ? "FAIL" : "OK");
  return err;
}

/* Serialize a slot into a fresh buffer the caller frees, or NULL. */
static char *st_spool_record(const lien_back *back, long *len) {
  FILE *const fp = tmpfile();
  char *buf = NULL;

  *len = 0;
  if (fp != NULL && back_serialize(fp, back) && (*len = ftell(fp)) > 0 &&
      fseek(fp, 0, SEEK_SET) == 0 && (buf = malloct((size_t) *len)) != NULL &&
      fread(buf, 1, (size_t) *len, fp) != (size_t) *len) {
    freet(buf);
  }
  if (fp != NULL)
    fclose(fp);
  return buf;
}

static lien_back *st_spool_read(hts_span rec) {
  FILE *const fp = tmpfile();
  lien_back *copy = NULL;

  if (fp != NULL && fwrite(rec.p, 1, rec.len, fp) == rec.len &&
      fseek(fp, 0, SEEK_SET) == 0 && !back_unserialize(fp, &copy) &&
      copy != NULL) {
    fprintf(stderr, "spoolrecord: a refused record kept a slot\n");
    copy = NULL; /* leaked, but the test fails anyway */
  }
  if (fp != NULL)
    fclose(fp);
  return copy;
}

/* Fill a string field with a run of one letter, len bytes long. */
#define ST_FILL(field, len, ch)                                                \
  do {                                                                         \
    memset((field), (ch), (len));                                              \
    (field)[(len)] = '\0';                                                     \
  } while (0)

/* One string field of a slot, by address, capacity and name. */
typedef struct st_spool_field {
  char *field;
  size_t size;
  const char *name;
} st_spool_field;

#define ST_FIELD(b, f) ((st_spool_field) {(b)->f, sizeof((b)->f), #f})

/* The spool record carries only the used part of each string field, and gives
   back the slot byte for byte. */
static int st_spoolrecord(httrackp *opt, int argc, char **argv) {
  static const char body[] = "spooled body";
  static const char hdrs[] = "HTTP/1.1 200 OK\r\n";
  lien_back *back = calloct(1, sizeof(lien_back));
  lien_back *copy;
  char *rec = NULL;
  long len = 0;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  if (back == NULL)
    return 1;

  /* A small slot must spool far under the struct size. */
  strcpybuff(back->url_adr, "example.com");
  strcpybuff(back->url_fil, "/a.html");
  strcpybuff(back->url_sav, "/tmp/mirror/a.html");
  back->r.adr = strdupt(body);
  back->r.size = (LLint) sizeof(body) - 1;
  rec = st_spool_record(back, &len);
  if (rec == NULL) {
    fprintf(stderr, "spoolrecord: a small slot did not serialize\n");
    err = 1;
  } else if ((size_t) len >= sizeof(lien_back) / 8) {
    fprintf(stderr, "spoolrecord: a small slot took %ld bytes (struct: %lu)\n",
            len, (unsigned long) sizeof(lien_back));
    err = 1;
  }
  freet(rec);
  /* One more byte in any string field must cost one byte. */
  {
    const st_spool_field fields[] = {
        ST_FIELD(back, url_adr),        ST_FIELD(back, url_fil),
        ST_FIELD(back, url_sav),        ST_FIELD(back, referer_adr),
        ST_FIELD(back, referer_fil),    ST_FIELD(back, location_buffer),
        ST_FIELD(back, tmpfile_buffer), ST_FIELD(back, send_too),
        ST_FIELD(back, r.msg),          ST_FIELD(back, r.contenttype),
        ST_FIELD(back, r.charset),      ST_FIELD(back, r.contentencoding),
        ST_FIELD(back, r.lastmodified), ST_FIELD(back, r.etag),
        ST_FIELD(back, r.cdispo),       ST_FIELD(back, info)};

    size_t i;

    for (i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
      long shorter = 0, longer = 0;
      char saved[64];

      strlcpybuff(saved, fields[i].field, sizeof(saved));
      strlcpybuff(fields[i].field, "x", fields[i].size);
      freet(rec);
      rec = st_spool_record(back, &shorter);
      strlcpybuff(fields[i].field, "xx", fields[i].size);
      freet(rec);
      rec = st_spool_record(back, &longer);
      strlcpybuff(fields[i].field, saved, fields[i].size);
      if (shorter == 0 || longer != shorter + 1) {
        fprintf(stderr, "spoolrecord: %s is not spooled by its length\n",
                fields[i].name);
        err = 1;
      }
    }
    freet(rec);
  }
  freet(back->r.adr);

  /* The slot starts zeroed, because bytes past a terminator read back 0. */
  memset(back, 0, sizeof(lien_back));
  back->r.adr = strdupt(body);
  back->r.size = (LLint) sizeof(body) - 1;
  ST_FILL(back->url_adr, sizeof(back->url_adr) - 1, 'a');
  ST_FILL(back->url_fil, 1, 'b');
  ST_FILL(back->url_sav, sizeof(back->url_sav) - 1, 'c');
  ST_FILL(back->referer_adr, 7, 'd');
  ST_FILL(back->referer_fil, sizeof(back->referer_fil) - 1, 'e');
  ST_FILL(back->location_buffer, sizeof(back->location_buffer) - 1, 'f');
  ST_FILL(back->tmpfile_buffer, 3, 'g');
  ST_FILL(back->send_too, sizeof(back->send_too) - 1, 'h');
  ST_FILL(back->r.msg, sizeof(back->r.msg) - 1, 'i');
  ST_FILL(back->r.contenttype, 9, 'j');
  ST_FILL(back->r.charset, sizeof(back->r.charset) - 1, 'k');
  ST_FILL(back->r.contentencoding, 4, 'l');
  ST_FILL(back->r.lastmodified, sizeof(back->r.lastmodified) - 1, 'm');
  ST_FILL(back->r.etag, sizeof(back->r.etag) - 1, 'n');
  ST_FILL(back->r.cdispo, 5, 'o');
  ST_FILL(back->info, sizeof(back->info) - 1, 'p');
  back->status = STATUS_READY;
  back->locked = 2;
  back->timeout = 31;
  back->maxfile_html = 1234567;
  back->r.statuscode = 206;
  back->r.notmodified = 1;
  back->r.totalsize = 98765;
  back->r.crange_end = 4321;
  back->r.retry_after = 17;
  memset(&back->r.req, 0x5a, sizeof(back->r.req)); /* every byte must reset */
  back->http11 = 1;
  back->chunk_blocksize = 77;
  back->early_add = 1;
  back->r.headers = strdupt(hdrs);
  rec = st_spool_record(back, &len);
  copy = rec != NULL ? st_spool_read(hts_span_at(rec, (size_t) len)) : NULL;
  if (copy == NULL) {
    fprintf(stderr, "spoolrecord: a full slot did not round-trip\n");
    err = 1;
  } else {
    char *adr = copy->r.adr;
    char *headers = copy->r.headers;

    if (adr == NULL || copy->r.size != back->r.size ||
        memcmp(adr, body, sizeof(body) - 1) != 0 || headers == NULL ||
        strcmp(headers, hdrs) != 0) {
      fprintf(stderr, "spoolrecord: the body or headers came back wrong\n");
      err = 1;
    }
    if (copy->r.location != copy->location_buffer ||
        copy->r.soc != INVALID_SOCKET) {
      fprintf(stderr, "spoolrecord: the in-process pointers were not reset\n");
      err = 1;
    }
    {
      htsrequest zero;

      memset(&zero, 0, sizeof(zero));
      if (memcmp(&copy->r.req, &zero, sizeof(zero)) != 0) {
        fprintf(stderr, "spoolrecord: the request block was not reset\n");
        err = 1;
      }
    }
    /* compare the rest byte for byte, the reset pointers aside */
    {
      char *const want_adr = back->r.adr;
      char *const want_headers = back->r.headers;
      htsrequest want_req;

      memcpy(&want_req, &back->r.req, sizeof(want_req));

      back->r.adr = copy->r.adr = NULL;
      back->r.headers = copy->r.headers = NULL;
      back->r.location = copy->r.location = NULL;
      back->r.soc = copy->r.soc;
      memcpy(&back->r.req, &copy->r.req, sizeof(back->r.req));
      if (memcmp(back, copy, sizeof(lien_back)) != 0) {
        fprintf(stderr, "spoolrecord: the slot came back changed\n");
        err = 1;
      }
      back->r.adr = want_adr;
      back->r.headers = want_headers;
      memcpy(&back->r.req, &want_req, sizeof(want_req));
    }
    freet(adr);
    freet(headers);
    freet(copy);
  }

  /* Forge the first field's length as its room, one past, and a wrap. */
  {
    const size_t room = sizeof(back->url_adr);
    const size_t head = 2 * sizeof(size_t);
    const size_t bad[] = {room, room + 1, (size_t) -1};
    size_t c;

    for (c = 0; rec != NULL && c < sizeof(bad) / sizeof(bad[0]); c++) {
      const size_t claim = bad[c] <= room + 1 ? bad[c] : 0;
      const size_t rest = (size_t) len - head - (room - 1);
      const size_t size = head + claim + rest;
      char *forged = malloct(size);

      if (forged == NULL) {
        err = 1;
        continue;
      }
      memcpy(forged, rec, sizeof(size_t));
      memcpy(forged + sizeof(size_t), &bad[c], sizeof(size_t));
      memset(forged + head, 'a', claim);
      memcpy(forged + head + claim, rec + head + (room - 1), rest);
      copy = st_spool_read(hts_span_at(forged, size));
      if (copy != NULL) {
        fprintf(stderr, "spoolrecord: a %lu-byte field length was read\n",
                (unsigned long) bad[c]);
        err = 1;
        back_clear_entry(copy);
        freet(copy);
      }
      freet(forged);
    }
    /* a struct size of another build, the record otherwise intact */
    if (rec != NULL) {
      const size_t other = sizeof(lien_back) - 1;
      const size_t ours = sizeof(lien_back);

      memcpy(rec, &other, sizeof(other));
      copy = st_spool_read(hts_span_at(rec, (size_t) len));
      if (copy != NULL) {
        fprintf(stderr, "spoolrecord: a foreign struct size was read\n");
        err = 1;
        back_clear_entry(copy);
        freet(copy);
      }
      memcpy(rec, &ours, sizeof(ours));
    }
    /* the control: the record as written, at the longest legal length */
    if (rec != NULL) {
      copy = st_spool_read(hts_span_at(rec, (size_t) len));
      if (copy == NULL) {
        fprintf(stderr, "spoolrecord: the unforged record was refused\n");
        err = 1;
      } else {
        back_clear_entry(copy);
        freet(copy);
      }
    }
  }
  freet(rec);

  /* The write refuses an unterminated field. */
  memset(back->r.etag, 'z', sizeof(back->r.etag));
  {
    FILE *const fp = tmpfile();

    if (fp == NULL || back_serialize(fp, back) || ftell(fp) != 0) {
      fprintf(stderr, "spoolrecord: an unterminated field was serialized\n");
      err = 1;
    }
    if (fp != NULL)
      fclose(fp);
  }

  freet(back->r.adr);
  freet(back->r.headers);
  freet(back);
  printf("spoolrecord self-test: %s\n", err ? "FAIL" : "OK");
  return err;
}

#undef ST_FILL

typedef enum { ST_CAP_FAIL, ST_CAP_OK, ST_CAP_SKIPPED } st_cap_result;

/* Fail one spool write at a 4 KB file size cap, and check it left nothing. */
static st_cap_result st_spool_capped_write(httrackp *opt,
                                           const lien_back *back) {
#ifdef _WIN32
  (void) back;
  return ST_CAP_SKIPPED;
#else
  char name[HTS_URLMAXSIZE * 2];
  struct rlimit saved, tight;
  void (*oldxfsz)(int);
  hts_boolean written;

  if (!back_spoolname(opt, HTS_BUF(name))) {
    fprintf(stderr, "spoolwrite: naming failed\n");
    return ST_CAP_FAIL;
  }
  if (getrlimit(RLIMIT_FSIZE, &saved) != 0)
    return ST_CAP_SKIPPED;
  tight = saved;
  tight.rlim_cur = 4096;
  /* a capped write fails with EFBIG instead of killing us */
  oldxfsz = signal(SIGXFSZ, SIG_IGN);
  if (setrlimit(RLIMIT_FSIZE, &tight) != 0) {
    signal(SIGXFSZ, oldxfsz);
    return ST_CAP_SKIPPED;
  }
  written = back_spool_write(opt, name, back);
  (void) setrlimit(RLIMIT_FSIZE, &saved);
  signal(SIGXFSZ, oldxfsz);
  if (written) { /* the cap did not bite */
    (void) UNLINK(name);
    back_tmpdir_drop(name);
    return ST_CAP_SKIPPED;
  }
  if (fexist_utf8(name)) {
    fprintf(stderr, "spoolwrite: failed write left %s\n", name);
    return ST_CAP_FAIL;
  }
  if (dir_exists(name)) { /* checks name's parent directory */
    fprintf(stderr, "spoolwrite: failed write left the directory of %s\n",
            name);
    return ST_CAP_FAIL;
  }
  return ST_CAP_OK;
#endif
}

// -#test=spoolwrite <dir>: a spool write that fails leaves no partial file.
static int st_spoolwrite(httrackp *opt, int argc, char **argv) {
  char base[HTS_URLMAXSIZE];
  char name[HTS_URLMAXSIZE * 2];
  const size_t bodysize = 256 * 1024;
  lien_back back;
  int err = 0;

  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
  memset(&back, 0, sizeof(back));
  back.status = STATUS_READY;
  strcpybuff(back.url_adr, "example.com");
  strcpybuff(back.url_fil, "/spool.html");
  back.r.adr = calloct(1, bodysize);
  back.r.size = (LLint) bodysize;
  if (back.r.adr == NULL) {
    fprintf(stderr, "spoolwrite: no memory\n");
    return 1;
  }

  switch (st_spool_capped_write(opt, &back)) {
  case ST_CAP_FAIL:
    err++;
    break;
  case ST_CAP_OK:
    printf("spoolwrite: failed write cleaned up\n");
    break;
  case ST_CAP_SKIPPED:
    printf("spoolwrite: no file size cap here, failure case skipped\n");
    break;
  }

  /* control: an unhindered write keeps its file */
  if (!back_spoolname(opt, HTS_BUF(name)) ||
      !back_spool_write(opt, name, &back) || !fexist_utf8(name)) {
    fprintf(stderr, "spoolwrite: a good write did not keep %s\n", name);
    err++;
  }
  (void) UNLINK(name);
  back_tmpdir_drop(name);
  freet(back.r.adr);
  return st_verdict("spoolwrite", err);
}

/* A finished slot whose page is held in memory, as the spool takes it. */
static hts_boolean st_spooldir_slot(lien_back *back, const char *dir,
                                    const char *name) {
  back->status = STATUS_READY;
  strcpybuff(back->url_adr, "example.com");
  snprintf(back->url_fil, sizeof(back->url_fil), "/%s", name);
  snprintf(back->url_sav, sizeof(back->url_sav), "%s/%s", dir, name);
  back->r.adr = calloct(1, 100);
  back->r.size = 100;
  return back->r.adr != NULL ? HTS_TRUE : HTS_FALSE;
}

/* Spools a.html and b.html, then takes them back in that order. With vanish,
   b's spool file is deleted first, so taking a empties the directory early.
   Returns the number of failed checks. */
static int st_spooldir_round(httrackp *opt, const char *dir,
                             hts_boolean vanish) {
  FILE *const saved_log = opt->log;
  char tmpdir[HTS_URLMAXSIZE * 2];
  char sava[HTS_URLMAXSIZE * 2];
  char savb[HTS_URLMAXSIZE * 2];
  struct_back *sback = back_new(opt, 4);
  cache_back cache;
  void *spooled = NULL;
  int err = 0;
  int i;

  if (sback == NULL)
    return 1;
  sback->ready_mem_max = 0; /* this test is about the disk spool */
  /* dir_exists() tests the directory a name is in */
  snprintf(tmpdir, sizeof(tmpdir), "%s/~hts-tmp/x", dir);
  snprintf(sava, sizeof(sava), "%s/a.html", dir);
  snprintf(savb, sizeof(savb), "%s/b.html", dir);
  memset(&cache, 0, sizeof(cache));
  ST_CHECK(err, st_spooldir_slot(&sback->lnk[0], dir, "a.html") &&
                    st_spooldir_slot(&sback->lnk[1], dir, "b.html"));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 2);
  ST_CHECK(err, dir_exists(tmpdir));
  if (vanish) {
    ST_CHECK(err, coucal_read_pvoid(sback->ready, savb, &spooled) &&
                      spooled != NULL);
    if (back_spooled_file(spooled) != NULL)
      (void) UNLINK(back_spooled_file(spooled));
  }
  ST_CHECK(err, back_index(opt, sback, "example.com", "/a.html", sava) >= 0);
  ST_CHECK(err, dir_exists(tmpdir));
  opt->log = NULL; /* so a vanished file logs nothing */
  /* a vanished b is not found, but its lookup still removes the directory */
  ST_CHECK(err, (back_index(opt, sback, "example.com", "/b.html", savb) >= 0) ==
                    !vanish);
  opt->log = saved_log;
  ST_CHECK(err, !dir_exists(tmpdir));

  for (i = 0; i < sback->count; i++)
    back_clear_entry(&sback->lnk[i]);
  back_free(&sback);
  return err;
}

// -#test=spooldir <dir>: ~hts-tmp goes with the last spool entry, not before.
static int st_spooldir(httrackp *opt, int argc, char **argv) {
  char base[HTS_URLMAXSIZE];
  int err;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=spooldir <writable directory>\n");
    return 1;
  }
  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
  err = st_spooldir_round(opt, argv[0], HTS_FALSE);
  err += st_spooldir_round(opt, argv[0], HTS_TRUE);
  return st_verdict("spooldir", err);
}

// -#test=spoolfull <dir>: a spooled entry waits for a free slot, kept whole.
static int st_spoolfull(httrackp *opt, int argc, char **argv) {
  static const char body[] = "spooled page";
  char base[HTS_URLMAXSIZE];
  FILE *const saved_log = opt->log;
  char sav[HTS_URLMAXSIZE * 2];
  char savc[HTS_URLMAXSIZE * 2];
  struct_back *sback;
  cache_back cache;
  void *spooled = NULL;
  void *again = NULL;
  int err = 0;
  int i, b;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=spoolfull <writable directory>\n");
    return 1;
  }
  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
  snprintf(sav, sizeof(sav), "%s/a.html", argv[0]);
  snprintf(savc, sizeof(savc), "%s/c.html", argv[0]);
  memset(&cache, 0, sizeof(cache));
  if ((sback = back_new(opt, 4)) == NULL)
    return 1;
  sback->ready_mem_max = 0; /* the wait must keep a spool file whole */
  ST_CHECK(err, st_spooldir_slot(&sback->lnk[0], argv[0], "a.html"));
  if (sback->lnk[0].r.adr != NULL)
    memcpy(sback->lnk[0].r.adr, body, sizeof(body));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
  ST_CHECK(err,
           coucal_read_pvoid(sback->ready, sav, &spooled) && spooled != NULL);
  /* every slot busy: the wake-up must fail and keep the spool file */
  while ((i = back_search_quick(sback)) != -1)
    sback->lnk[i].status = STATUS_CONNECTING;
  ST_CHECK(err, back_index(opt, sback, "example.com", "/a.html", sav) < 0);
  ST_CHECK(err, back_spooled_file(spooled) != NULL &&
                    fexist_utf8(back_spooled_file(spooled)));
  /* a duplicate of it must stay in memory rather than replace it */
  back_clear_entry(&sback->lnk[2]);
  ST_CHECK(err, st_spooldir_slot(&sback->lnk[2], argv[0], "a.html"));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 0);
  ST_CHECK(err, coucal_nitems(sback->ready) == 1 &&
                    coucal_read_pvoid(sback->ready, sav, &again) &&
                    again == spooled);
  back_clear_entry(&sback->lnk[2]);
  sback->lnk[2].status = STATUS_CONNECTING;
  sback->lnk[1].status = STATUS_FREE;
  b = back_index(opt, sback, "example.com", "/a.html", sav);
  ST_CHECK(err, b == 1);
  ST_CHECK(err, b >= 0 && sback->lnk[b].r.adr != NULL &&
                    sback->lnk[b].r.size == 100 &&
                    strcmp(sback->lnk[b].r.adr, body) == 0);
  /* an unreadable spool file drops its entry, so nothing waits on it */
  back_clear_entry(&sback->lnk[3]);
  ST_CHECK(err, st_spooldir_slot(&sback->lnk[3], argv[0], "c.html"));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
  ST_CHECK(err, coucal_read_pvoid(sback->ready, savc, &again) && again != NULL);
  if (back_spooled_file(again) != NULL)
    (void) UNLINK(back_spooled_file(again));
  opt->log = NULL; /* the vanished file logs a warning */
  ST_CHECK(err, back_index(opt, sback, "example.com", "/c.html", savc) < 0);
  opt->log = saved_log;
  ST_CHECK(err, coucal_nitems(sback->ready) == 0);

  for (i = 0; i < sback->count; i++)
    back_clear_entry(&sback->lnk[i]);
  back_free(&sback);
  return st_verdict("spoolfull", err);
}

/* A finished slot sK.html whose 100-byte body is all 'a' + k. */
static hts_boolean st_spoolmem_slot(lien_back *back, const char *dir, int k) {
  char name[32];

  snprintf(name, sizeof(name), "s%d.html", k);
  if (!st_spooldir_slot(back, dir, name))
    return HTS_FALSE;
  memset(back->r.adr, 'a' + k, 100);
  back->r.statuscode = 200;
  memset(&back->r.req, 0x5a, sizeof(back->r.req)); /* must come back zeroed */
  back->r.headers = strdupt("HTTP/1.1 200 OK\r\n");
  return back->r.headers != NULL ? HTS_TRUE : HTS_FALSE;
}

/* Wakes sK.html and checks it came back whole. Returns the failed checks. */
static int st_spoolmem_wake(httrackp *opt, struct_back *sback, const char *dir,
                            int k) {
  char fil[32];
  char sav[HTS_URLMAXSIZE * 2];
  char body[100];
  htsrequest zero;
  int err = 0;
  int q;

  snprintf(fil, sizeof(fil), "/s%d.html", k);
  snprintf(sav, sizeof(sav), "%s%s", dir, fil);
  memset(body, 'a' + k, sizeof(body));
  memset(&zero, 0, sizeof(zero));
  q = back_index(opt, sback, "example.com", fil, sav);
  ST_CHECK(err, q >= 0);
  if (q >= 0) {
    const lien_back *const b = &sback->lnk[q];

    ST_CHECK(err, strcmp(b->url_sav, sav) == 0 && b->r.statuscode == 200);
    ST_CHECK(err, b->r.adr != NULL && b->r.size == 100 &&
                      memcmp(b->r.adr, body, sizeof(body)) == 0);
    ST_CHECK(err, b->r.headers != NULL &&
                      strcmp(b->r.headers, "HTTP/1.1 200 OK\r\n") == 0);
    ST_CHECK(err, memcmp(&b->r.req, &zero, sizeof(zero)) == 0);
    back_clear_entry(&sback->lnk[q]);
  }
  return err;
}

/* Is slot k's bit set in the in_memory mask? */
static hts_boolean st_in_memory(int in_memory, int k) {
  return ((in_memory >> k) & 1) != 0;
}

/* Spools s0..s2 under a budget of max bytes, expecting in memory those whose
   bit is set in in_memory. It then checks the wake, the reuse of freed room,
   and back_delete_all. unit is one record's memory cost. */
static int st_spoolmem_round(httrackp *opt, const char *dir, LLint max,
                             int in_memory, size_t unit) {
  char tmpdir[HTS_URLMAXSIZE * 2];
  char sav[HTS_URLMAXSIZE * 2];
  struct_back *sback = back_new(opt, 4);
  cache_back cache;
  const int held =
      (in_memory & 1) + ((in_memory >> 1) & 1) + ((in_memory >> 2) & 1);
  int err = 0;
  int k;

  if (sback == NULL)
    return 1;
  sback->ready_mem_max = max;
  snprintf(tmpdir, sizeof(tmpdir), "%s/~hts-tmp/x", dir);
  memset(&cache, 0, sizeof(cache));
  for (k = 0; k < 3; k++)
    ST_CHECK(err, st_spoolmem_slot(&sback->lnk[k], dir, k));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 3);
  ST_CHECK(err, coucal_nitems(sback->ready) == 3);
  ST_CHECK(err, sback->ready_mem_bytes == (size_t) held * unit);
  ST_CHECK(err, sback->ready_files == 3 - held);
  ST_CHECK(err, dir_exists(tmpdir) == (held < 3));
  for (k = 0; k < 3; k++) {
    void *spooled = NULL;

    snprintf(sav, sizeof(sav), "%s/s%d.html", dir, k);
    ST_CHECK(err,
             coucal_read_pvoid(sback->ready, sav, &spooled) && spooled != NULL);
    ST_CHECK(err, (back_spooled_file(spooled) == NULL) ==
                      st_in_memory(in_memory, k));
    ST_CHECK(err, st_in_memory(in_memory, k) ||
                      fexist_utf8(back_spooled_file(spooled)));
#ifndef _WIN32
    /* the record holds the URL with its login */
    if (!st_in_memory(in_memory, k)) {
      struct stat st;

      ST_CHECK(err, stat(back_spooled_file(spooled), &st) == 0 &&
                        (st.st_mode & 0777) == 0600);
    }
#endif
  }
  for (k = 0; k < 3; k++)
    err += st_spoolmem_wake(opt, sback, dir, k);
  ST_CHECK(err, coucal_nitems(sback->ready) == 0);
  ST_CHECK(err, sback->ready_mem_bytes == 0 && sback->ready_files == 0);
  ST_CHECK(err, !dir_exists(tmpdir));
  if (st_in_memory(in_memory, 0)) {
    /* the room a woken entry left takes the next one */
    for (k = 0; k < 3; k++)
      ST_CHECK(err, st_spoolmem_slot(&sback->lnk[k], dir, k));
    ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 3);
    err += st_spoolmem_wake(opt, sback, dir, 0);
    ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], dir, 3));
    ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
    ST_CHECK(err, sback->ready_mem_bytes == (size_t) held * unit);
    ST_CHECK(err, sback->ready_files == 3 - held);
    /* the last file empties ~hts-tmp while entries wait in memory */
    for (k = 1; k < 3; k++)
      if (!st_in_memory(in_memory, k))
        err += st_spoolmem_wake(opt, sback, dir, k);
    ST_CHECK(err, coucal_nitems(sback->ready) == (size_t) held);
    ST_CHECK(err, !dir_exists(tmpdir));
  }
  /* the end of the mirror frees both kinds */
  for (k = 1; k < 3; k++)
    if (!st_in_memory(in_memory, k) || !st_in_memory(in_memory, 0))
      ST_CHECK(err, st_spoolmem_slot(&sback->lnk[k], dir, k));
  if (!st_in_memory(in_memory, 0))
    ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], dir, 0));
  (void) back_cleanup_background(opt, &cache, sback);
  ST_CHECK(err, sback->ready_files > 0 || held == 3);
  back_delete_all(opt, &cache, sback);
  ST_CHECK(err, sback->ready == NULL || coucal_nitems(sback->ready) == 0);
  ST_CHECK(err, sback->ready_mem_bytes == 0 && sback->ready_files == 0);
  ST_CHECK(err, !dir_exists(tmpdir));

  for (k = 0; k < sback->count; k++)
    back_clear_entry(&sback->lnk[k]);
  back_free(&sback);
  return err;
}

/* A bodyless slot spooled where only room bytes of the budget are left. */
static int st_spoolmem_tiny(httrackp *opt, const char *dir, LLint room) {
  struct_back *sback = back_new(opt, 4);
  cache_back cache;
  void *spooled = NULL;
  char sav[HTS_URLMAXSIZE * 2];
  int err = 0;

  if (sback == NULL)
    return 1;
  sback->ready_mem_max = room;
  memset(&cache, 0, sizeof(cache));
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], dir, 0));
  freet(sback->lnk[0].r.adr);
  sback->lnk[0].r.size = 0;
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
  snprintf(sav, sizeof(sav), "%s/s0.html", dir);
  ST_CHECK(err, coucal_read_pvoid(sback->ready, sav, &spooled) &&
                    back_spooled_file(spooled) != NULL);
  ST_CHECK(err, sback->ready_mem_bytes == 0);
  back_delete_all(opt, &cache, sback);
  back_free(&sback);
  return err;
}

/* With s0 held in memory, a busy slot's body grows until the budget left is
   below what is held, so s1 must go to disk. */
static int st_spoolmem_grown(httrackp *opt, const char *dir, size_t unit) {
  struct_back *sback = back_new(opt, 4);
  cache_back cache;
  int err = 0;
  int k;

  if (sback == NULL)
    return 1;
  sback->ready_mem_max = (LLint) unit + 150;
  memset(&cache, 0, sizeof(cache));
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], dir, 0));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
  ST_CHECK(err, sback->ready_mem_bytes == unit && sback->ready_files == 0);
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[1], dir, 1));
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[2], dir, 2));
  sback->lnk[2].status = STATUS_TRANSFER;
  sback->lnk[2].r.totalsize = 200;
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
  ST_CHECK(err, sback->ready_mem_bytes == unit && sback->ready_files == 1);
  back_clear_entry(&sback->lnk[2]);
  back_delete_all(opt, &cache, sback);
  for (k = 0; k < sback->count; k++)
    back_clear_entry(&sback->lnk[k]);
  back_free(&sback);
  return err;
}

// -#test=spoolmem <dir>: spooled slots stay in memory within the budget.
/* Run hts_mirror_wait_for_next_file() on link ptr. A page it hands over
   must be sK.html with its body whole. */
static hts_next_file st_offstack_wait(httrackp *opt, struct_back *sback,
                                      cache_back *cache, int ptr, int k,
                                      int *err) {
  htsmoduleStruct str;
  htsmoduleStructExtended stre;
  htsblk r;
  char loc[HTS_URLMAXSIZE * 2];
  char body[100];
  volatile int exit_xh = 0;
  hts_fetch_end end;
  LLint frag = 0, total = 0;
  TStamp stat_time = 0, info_time = 0;
  int lnk = 0, info = 0;
  hts_next_file next;

  memset(&str, 0, sizeof(str));
  memset(&stre, 0, sizeof(stre));
  memset(&r, 0, sizeof(r));
  memset(&end, 0, sizeof(end));
  str.opt = opt;
  str.sback = sback;
  str.cache = cache;
  str.hashptr = opt->hash;
  str.ptr_ = &ptr;
  stre.r_ = &r;
  stre.exit_xh_ = &exit_xh;
  stre.end_ = &end;
  stre.loc_ = loc;
  stre.stat_fragment_ = &frag;
  stre.makestat_total_ = &total;
  stre.makestat_time_ = &stat_time;
  stre.makestat_lnk_ = &lnk;
  stre.last_info_shell_ = &info_time;
  stre.info_shell_ = &info;
  next = hts_mirror_wait_for_next_file(&str, &stre);
  if (next == HTS_NEXT_FILE_CONTINUE) {
    memset(body, 'a' + k, sizeof(body));
    ST_CHECK(*err, r.statuscode == 200 && r.adr != NULL && r.size == 100 &&
                       memcmp(r.adr, body, sizeof(body)) == 0);
  }
  freet(r.adr);
  return next;
}

/* Is sK.html still in the ready store? */
static hts_boolean st_offstack_stored(httrackp *opt, struct_back *sback,
                                      const char *dir, int k) {
  char fil[32];
  char sav[HTS_URLMAXSIZE * 2];

  snprintf(fil, sizeof(fil), "/s%d.html", k);
  snprintf(sav, sizeof(sav), "%s%s", dir, fil);
  return back_index_peek(opt, sback, "example.com", fil, sav) >= 0;
}

/* Take every slot from i on with a finished, locked slot of another link. */
static void st_offstack_pin(struct_back *sback, int i) {
  for (; i < sback->count; i++) {
    back_clear_entry(&sback->lnk[i]);
    sback->lnk[i].status = STATUS_READY;
    sback->lnk[i].locked = 1;
    strcpybuff(sback->lnk[i].url_adr, "other.example.com");
    snprintf(sback->lnk[i].url_fil, sizeof(sback->lnk[i].url_fil), "/p%d", i);
  }
}

/* Store sK.html in the ready store, through slot 0. */
static void st_offstack_store(httrackp *opt, struct_back *sback,
                              cache_back *cache, const char *dir, int k,
                              int *err) {
  back_clear_entry(&sback->lnk[0]);
  ST_CHECK(*err, st_spoolmem_slot(&sback->lnk[0], dir, k));
  ST_CHECK(*err, back_cleanup_background(opt, cache, sback) == 1);
}

/* hts_mirror_wait_for_next_file() on a stored page that finds no free slot:
   it waits for one, and only a page it must skip holds the update purge. */
static int st_offstack(httrackp *opt, int argc, char **argv) {
  char base[HTS_URLMAXSIZE];
  struct_back *sback = NULL;
  struct_back *wired = NULL;
  hash_struct hash;
  cache_back cache;
  int err = 0;
  int k;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=offstack <writable directory>\n");
    return 1;
  }
  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
  StringCopy(opt->path_log, base);
  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &wired, &hash, HTS_FALSE);
  if ((sback = back_new(opt, 2)) == NULL)
    return 1;
  for (k = 0; k < 6; k++) {
    char fil[32];
    char sav[HTS_URLMAXSIZE * 2];

    snprintf(fil, sizeof(fil), "/s%d.html", k);
    snprintf(sav, sizeof(sav), "%s%s", argv[0], fil);
    assertf(hts_record_link(opt, "example.com", fil, sav, "", "", NULL));
  }
  opt->links_unqueued = HTS_FALSE;

  /* a finished slot the wait stores away makes room: s0 comes back whole */
  st_offstack_store(opt, sback, &cache, argv[0], 0, &err);
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], argv[0], 5));
  st_offstack_pin(sback, 1);
  ST_CHECK(err, st_offstack_wait(opt, sback, &cache, 0, 0, &err) ==
                    HTS_NEXT_FILE_CONTINUE);
  ST_CHECK(err, !opt->links_unqueued);

  /* no room at all: s1 stays stored, skipped, and holds the purge */
  st_offstack_store(opt, sback, &cache, argv[0], 1, &err);
  st_offstack_pin(sback, 0);
  ST_CHECK(err, st_offstack_wait(opt, sback, &cache, 1, 1, &err) ==
                    HTS_NEXT_FILE_DONE);
  ST_CHECK(err, opt->links_unqueued);
  ST_CHECK(err, st_offstack_stored(opt, sback, argv[0], 1));

  /* s2 is never fetched: no slot to queue it either */
  opt->links_unqueued = HTS_FALSE;
  ST_CHECK(err, st_offstack_wait(opt, sback, &cache, 2, 2, &err) ==
                    HTS_NEXT_FILE_DONE);
  ST_CHECK(err, opt->links_unqueued);

  /* a probe has no links to lose */
  opt->links_unqueued = HTS_FALSE;
  assertf(hts_record_probe(opt, "example.com", "/probe.html"));
  ST_CHECK(err, st_offstack_wait(opt, sback, &cache, 6, 6, &err) ==
                    HTS_NEXT_FILE_DONE);
  {
    char sav[HTS_URLMAXSIZE * 2];

    snprintf(sav, sizeof(sav), "%s/s1.html", argv[0]);
    ST_CHECK(err,
             hts_mirror_link_off_stack(opt, sback, &cache, 0, "example.com",
                                       "/s1.html", sav, HTS_TRUE) == -1);
  }
  ST_CHECK(err, !opt->links_unqueued);

  /* s4's spool file is lost: once the wait makes room, it holds the purge */
  opt->links_unqueued = HTS_FALSE;
  sback->ready_mem_max = 0;
  st_offstack_store(opt, sback, &cache, argv[0], 4, &err);
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], argv[0], 7));
  {
    char sav[HTS_URLMAXSIZE * 2];
    void *spooled = NULL;

    snprintf(sav, sizeof(sav), "%s/s4.html", argv[0]);
    ST_CHECK(err, coucal_read_pvoid(sback->ready, sav, &spooled) &&
                      spooled != NULL && back_spooled_file(spooled) != NULL);
    if (spooled != NULL && back_spooled_file(spooled) != NULL)
      (void) UNLINK(back_spooled_file(spooled));
  }
  ST_CHECK(err, st_offstack_wait(opt, sback, &cache, 4, 4, &err) ==
                    HTS_NEXT_FILE_DONE);
  ST_CHECK(err, opt->links_unqueued);
  opt->links_unqueued = HTS_FALSE;

  back_delete_all(opt, &cache, sback);
  for (k = 0; k < sback->count; k++)
    back_clear_entry(&sback->lnk[k]);
  back_free(&sback);
  st_mirror_wiring_free(opt, &cache, &wired, &hash);
  return st_verdict("offstack", err);
}

static int st_spoolmem(httrackp *opt, int argc, char **argv) {
  char base[HTS_URLMAXSIZE];
  struct_back *sback;
  cache_back cache;
  size_t unit = 0;
  LLint u;
  int err = 0;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=spoolmem <writable directory>\n");
    return 1;
  }
  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
#ifndef _WIN32
  /* so that a spool file that is not owner-only shows */
  (void) umask(022);
#endif
  memset(&cache, 0, sizeof(cache));
  /* one entry's cost, under opt->maxcache */
  if ((sback = back_new(opt, 4)) == NULL)
    return 1;
  ST_CHECK(err, st_spoolmem_slot(&sback->lnk[0], argv[0], 0));
  ST_CHECK(err, back_cleanup_background(opt, &cache, sback) == 1);
  unit = sback->ready_mem_bytes;
  ST_CHECK(err, unit > 200 && sback->ready_files == 0);
  err += st_spoolmem_wake(opt, sback, argv[0], 0);
  back_free(&sback);
  if (unit <= 200)
    return st_verdict("spoolmem", err + 1);
  u = (LLint) unit;
  /* While sK spools, the bodies of the slots after it (100 bytes each) still
     count against the budget, and its own does not. */
  err += st_spoolmem_round(opt, argv[0], -1, 7, unit);
  err += st_spoolmem_round(opt, argv[0], 2 * u + 100, 3, unit);
  err += st_spoolmem_round(opt, argv[0], 2 * u + 99, 5, unit);
  err += st_spoolmem_round(opt, argv[0], u + 150, 2, unit); /* s0 by bodies */
  err += st_spoolmem_round(opt, argv[0], 0, 0, unit);
  {
    const int saved = opt->maxcache;

    opt->maxcache = (int) (2 * u + 99); /* the default budget is maxcache */
    err += st_spoolmem_round(opt, argv[0], -1, 5, unit);
    opt->maxcache = saved;
  }
  err += st_spoolmem_grown(opt, argv[0], unit);
  {
    LLint room;

    for (room = 1; room < (LLint) sizeof(size_t); room++)
      err += st_spoolmem_tiny(opt, argv[0], room);
  }
  return st_verdict("spoolmem", err);
}

static hts_boolean st_spool_plant(const char *path) {
  FILE *const fp = filecreate(NULL, path);

  if (fp == NULL) {
    fprintf(stderr, "spoolsweep: could not plant %s\n", path);
    return HTS_FALSE;
  }
  return fclose(fp) == 0 ? HTS_TRUE : HTS_FALSE;
}

/* As pid 1, init's file is our own, so the sweep rightly removes it. */
static hts_boolean st_spool_keep_applies(const char *name) {
#ifndef _WIN32
  if (getpid() == 1 && strcmp(name, "tmpfile1-0.tmp") == 0)
    return HTS_FALSE;
#endif
  (void) name;
  return HTS_TRUE;
}

// -#test=spoolsweep <dir>: startup removes the spool of a dead process only.
static int st_spoolsweep(httrackp *opt, int argc, char **argv) {
  /* no process has this pid on any platform */
  static const char *const dead = "tmpfile2147483646-3.tmp";
  /* the sweep must keep each of these */
  static const char *const keep[] = {
      "tmpfile2147483646-3.tmpx", /* suffix */
      "tmpfile7.tmp",             /* no pid */
      "tmp2147483646-1.tmp",      /* prefix */
      "tmpfile2147483646-.tmp",   /* no counter */
#if ULONG_MAX == 0xfffffffful
      "tmpfile6442450942-1.tmp", /* would wrap to 2147483646 */
#else
      "tmpfile18446744075857035262-1.tmp", /* would wrap to 2147483646 */
#endif
#ifdef _WIN32
      "tmpfile4-0.tmp", /* System: always running */
#else
      "tmpfile1-0.tmp",          /* init: alive, and EPERM unless root */
      "tmpfile3000000000-1.tmp", /* a negative pid_t */
#endif
  };
  char base[HTS_URLMAXSIZE];
  char path[HTS_URLMAXSIZE * 2];
  char own[HTS_URLMAXSIZE * 2];
  char live[HTS_URLMAXSIZE * 2];
  lien_back back;
  size_t i;
  int err = 0;

  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
  /* a file of our own pid predates this run, so it is stale */
  memset(&back, 0, sizeof(back));
  back.status = STATUS_READY;
  if (!back_spoolname(opt, HTS_BUF(own)) ||
      !back_spool_write(opt, own, &back)) {
    fprintf(stderr, "spoolsweep: could not plant %s\n", own);
    return 1;
  }
  live[0] = '\0';
#ifndef _WIN32
  snprintf(live, sizeof(live), "%s~hts-tmp/tmpfile%lu-0.tmp", base,
           (unsigned long) getppid());
  if (!st_spool_plant(live))
    return 1;
#endif
  snprintf(path, sizeof(path), "%s~hts-tmp/%s", base, dead);
  if (!st_spool_plant(path))
    return 1;
  for (i = 0; i < sizeof(keep) / sizeof(keep[0]); i++) {
    if (!st_spool_keep_applies(keep[i]))
      continue;
    snprintf(path, sizeof(path), "%s~hts-tmp/%s", base, keep[i]);
    if (!st_spool_plant(path))
      return 1;
  }

  back_spool_sweep(opt);

  snprintf(path, sizeof(path), "%s~hts-tmp/%s", base, dead);
  if (fexist_utf8(path)) {
    fprintf(stderr, "spoolsweep: dead process's %s survived\n", dead);
    err++;
  }
  if (fexist_utf8(own)) {
    fprintf(stderr, "spoolsweep: earlier run's %s survived\n", own);
    err++;
  }
  if (live[0] != '\0' && !fexist_utf8(live)) {
    fprintf(stderr, "spoolsweep: live parent's %s was removed\n", live);
    err++;
  }
  for (i = 0; i < sizeof(keep) / sizeof(keep[0]); i++) {
    if (!st_spool_keep_applies(keep[i]))
      continue;
    snprintf(path, sizeof(path), "%s~hts-tmp/%s", base, keep[i]);
    if (!fexist_utf8(path)) {
      fprintf(stderr, "spoolsweep: %s was removed\n", keep[i]);
      err++;
    }
    (void) UNLINK(path);
  }
  if (live[0] != '\0')
    (void) UNLINK(live);

  /* the empty directory goes too */
  snprintf(path, sizeof(path), "%s~hts-tmp/%s", base, dead);
  if (!st_spool_plant(path))
    return 1;
  back_spool_sweep(opt);
  if (dir_exists(path)) {
    fprintf(stderr, "spoolsweep: emptied ~hts-tmp was kept\n");
    err++;
  }
  return st_verdict("spoolsweep", err);
}

/* TEST-NET-1: routed nowhere, so a connect to it stays pending. */
#define ST_BACKSTOP_DEADHOST "192.0.2.1"

/* Open a connect that is still in flight, or INVALID_SOCKET where the network
   answers for the blackhole instead of dropping. */
static T_SOC st_backstop_pending(httrackp *opt, htsblk *r) {
  T_SOC soc;

  hts_init_htsblk(r);
  soc = newhttp_addr(opt, ST_BACKSTOP_DEADHOST, r, 80, 0, NULL);
  if (soc == INVALID_SOCKET)
    return INVALID_SOCKET;
  r->soc = soc;
  if (check_socket_connect(soc) != HTS_POLL_NONE) {
    strcpybuff(r->msg, "the network answers for this address");
    deletehttp(r);
    return INVALID_SOCKET;
  }
  return soc;
}

/* Is the descriptor still an open socket? Clearing r.soc proves nothing about
   the connection: an abort that forgets deletehttp() leaks one fd per slot. */
static hts_boolean st_backstop_soc_open(T_SOC soc) {
  int type = 0;
  socklen_t len = (socklen_t) sizeof(type);

  return getsockopt(soc, SOL_SOCKET, SO_TYPE, (char *) &type, &len) == 0
             ? HTS_TRUE
             : HTS_FALSE;
}

static void st_backstop_slot(struct_back *sback, int p, int status,
                             const htsblk *r) {
  lien_back *const back = &sback->lnk[p];

  /* no timeout, so only the stop may end these slots */
  back_slot_attach(sback, p, status, r, ST_BACKSTOP_DEADHOST, "/stalled.html");
  /* poisoned, so the expected outcome cannot be the value the slot came with */
  back->r.statuscode = STATUSCODE_TIMEOUT;
  strcpybuff(back->r.msg, "untouched");
  back->stop_ftp = 0;
  sback->cancelled[p] = HTS_FALSE;
}

/* A network that rejects TEST-NET-1 instead of dropping it answers in ms. */
#define ST_BACKSTOP_SETTLE_MS 500

/* Bytes the size cap allows. back_maxsize_grace() spares running transfers a
   further tenth, so the past-grace case below doubles it. */
#define ST_BACKSTOP_CAP 1000

/* Refill every slot: a fresh pending connect for each state that owns a socket,
   plus the poison the assertions read back. False if the blackhole answered. */
static hts_boolean st_backstop_arm(httrackp *opt, struct_back *sback,
                                   const int *status, htsblk *r, int slots) {
  int i;

  for (i = 0; i < slots; i++) {
    deletehttp(&sback->lnk[i].r); /* whatever the previous round left */
    if (st_backstop_pending(opt, &r[i]) == INVALID_SOCKET) {
      printf("backstop: SKIP (no stalled connect to " ST_BACKSTOP_DEADHOST
             ": %s)\n",
             r[i].msg);
      return HTS_FALSE;
    }
    st_backstop_slot(sback, i, status[i], &r[i]);
  }
  /* The readback above is too early to see a refusal, and back_wait() then
     ends slots the caller asserts are intact (the powerpc buildds). */
  Sleep(ST_BACKSTOP_SETTLE_MS);
  for (i = 0; i < slots; i++) {
    if (check_socket_connect(sback->lnk[i].r.soc) != HTS_POLL_NONE) {
      printf("backstop: SKIP (the network answered for " ST_BACKSTOP_DEADHOST
             " within %d ms)\n",
             ST_BACKSTOP_SETTLE_MS);
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

/* Checks back_delete_all(), which a capped mirror reaches before any sweep.
   Returns 77 on an allocation failure, as st_backstop() does. */
static int st_backstop_check_shutdown(httrackp *opt) {
  /* back_is_live() is 0 < status < STATUS_FTP_TRANSFER. Two rows inside
     catch a range narrowed to its first status. */
  static const struct {
    const char *what;
    int status;
    hts_boolean is_write;
    const char *url_sav;
    hts_boolean kept;
  } shutdown[] = {{"a free slot", STATUS_FREE, HTS_TRUE,
                   "hts-backstop-selftest.tmp", HTS_FALSE},
                  {"a slot already finished", STATUS_READY, HTS_TRUE,
                   "hts-backstop-selftest.tmp", HTS_FALSE},
                  {"an FTP slot", STATUS_FTP_TRANSFER, HTS_TRUE,
                   "hts-backstop-selftest.tmp", HTS_FALSE},
                  {"a slot writing nothing to disk", STATUS_TRANSFER, HTS_FALSE,
                   "", HTS_FALSE},
                  {"a .delayed placeholder", STATUS_TRANSFER, HTS_TRUE,
                   "hts-backstop-selftest.tmp." DELAYED_EXT, HTS_FALSE},
                  {"a partial file", STATUS_TRANSFER, HTS_TRUE,
                   "hts-backstop-selftest.tmp", HTS_TRUE},
                  {"a partial file awaiting its next chunk", STATUS_CHUNK_WAIT,
                   HTS_TRUE, "hts-backstop-selftest.tmp", HTS_TRUE}};

  int err = 0;
  size_t c;

  for (c = 0; c < sizeof(shutdown) / sizeof(shutdown[0]) && !err; c++) {
    struct_back *shut = back_new(opt, 1);
    cache_back shutcache;

    if (shut == NULL) {
      printf("backstop: SKIP (no slot table for the shutdown cases)\n");
      return 77;
    }
    memset(&shutcache, 0, sizeof(shutcache));
    shutcache.hashtable = coucal_new(0);
    shut->lnk[0].status = shutdown[c].status;
    shut->lnk[0].r.soc = INVALID_SOCKET;
    shut->lnk[0].r.is_write = shutdown[c].is_write;
    strcpybuff(shut->lnk[0].url_sav, shutdown[c].url_sav);
    opt->abort_left_partial = HTS_FALSE;

    back_delete_all(opt, &shutcache, shut);

    if (opt->abort_left_partial != shutdown[c].kept) {
      printf("  FAIL line %d: %s must %s the resume data at shutdown\n",
             __LINE__, shutdown[c].what, shutdown[c].kept ? "keep" : "drop");
      err = 1;
    }
    back_free(&shut);
    coucal_delete(&shutcache.hashtable);
  }
  return err;
}

/* A first user stop drops only the slots still connecting (#1073), and a
   second one every slot, flagging the FTP one (#1110). */
static int st_backstop(httrackp *opt, int argc, char **argv) {
  /* the states a stop sweeps, pre-connect then receive, and last the FTP one
     whose socket another thread owns */
  enum {
    SLOT_CONNECT = 0,
    SLOT_SSL,
    SLOT_HEADERS,
    SLOT_XFER,
    SLOT_CHUNK,
    SLOT_FTP,
    SLOTS
  };

  static const int status[SLOTS] = {
      STATUS_CONNECTING, STATUS_SSL_WAIT_HANDSHAKE, STATUS_WAIT_HEADERS,
      STATUS_TRANSFER,   STATUS_CHUNK_WAIT,         STATUS_FTP_TRANSFER};
  T_SOC swept[SLOTS];
  htsblk r[SLOTS];
  struct_back *sback = NULL;
  cache_back cache;
  lien_back *back;
  int err = 0;
  int skipped = 0;
  int round;
  int i;

  /* no quota may fire instead of the stop, and no slot may time out */
  opt->maxtime = 0;
  opt->maxsite = 0;
  opt->timeout = 0;
  opt->state.stop = 0;

  memset(&cache, 0, sizeof(cache));

  /* before the cleanup label has anything to free */
  sback = back_new(opt, SLOTS);
  if (sback == NULL)
    return 77;
  cache.hashtable = coucal_new(0);
  back = sback->lnk;
  if (!st_backstop_arm(opt, sback, status, r, SLOTS)) {
    skipped = 1;
    goto cleanup;
  }

  /* Control: with the mirror running, back_wait ends nothing. Only states it
     does not advance by itself are checked. */
  back_wait(sback, opt, &cache, 0);
  ST_CHECK(err, back[SLOT_CONNECT].status == STATUS_CONNECTING);
  for (i = SLOT_HEADERS; i < SLOTS; i++)
    ST_CHECK(err, back[i].status == status[i]);
  for (i = SLOT_CONNECT; i < SLOTS; i++) {
    if (i == SLOT_SSL)
      continue;
    ST_CHECK(err, back[i].r.statuscode == STATUSCODE_TIMEOUT);
    ST_CHECK(err, strcmp(back[i].r.msg, "untouched") == 0);
  }

  /* Wait twice, re-arming between. The flag goes up after the slots are in
     place, as a ^C mid-connect does. */
  for (round = 0; round < 2 && !err; round++) {
    opt->state.stop = 0;
    if (!st_backstop_arm(opt, sback, status, r, SLOTS)) {
      skipped = 1;
      goto cleanup;
    }
    for (i = 0; i < SLOTS; i++)
      swept[i] = r[i].soc;
    hts_request_stop(opt, 0);

    back_wait(sback, opt, &cache, 0);

    /* a first stop ends only the slots still connecting */
    for (i = SLOT_CONNECT; i < SLOT_HEADERS; i++) {
      ST_CHECK(err, back[i].status == STATUS_READY);
      ST_CHECK(err, strcmp(back[i].r.msg, "mirror stopped by user") == 0);
      ST_CHECK(err, sback->cancelled[i]);
    }
    for (i = SLOT_HEADERS; i < SLOTS; i++) {
      ST_CHECK(err, back[i].status == status[i]);
      ST_CHECK(err, back[i].r.soc == swept[i]);
      ST_CHECK(err, strcmp(back[i].r.msg, "untouched") == 0);
    }
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == 0);

    hts_request_stop(opt, 0);
    back_wait(sback, opt, &cache, 0);

    /* a second one closes every slot but FTP, fatal so no link is requeued */
    for (i = SLOT_CONNECT; i < SLOT_FTP; i++) {
      ST_CHECK(err, back[i].status == STATUS_READY);
      ST_CHECK(err, back[i].r.soc == INVALID_SOCKET);
      ST_CHECK(err, back[i].r.statuscode == STATUSCODE_INVALID);
      ST_CHECK(err, strcmp(back[i].r.msg, "mirror stopped by user") == 0);
      ST_CHECK(err, sback->cancelled[i]);
      if (swept[i] != INVALID_SOCKET)
        ST_CHECK(err, !st_backstop_soc_open(swept[i]));
    }
    /* An FTP worker still writes through its slot, and freeing its socket or
       buffer would be a use-after-free, so the slot is only flagged. */
    ST_CHECK(err, back[SLOT_FTP].status == status[SLOT_FTP]);
    ST_CHECK(err, back[SLOT_FTP].r.soc == swept[SLOT_FTP]);
    ST_CHECK(err, st_backstop_soc_open(back[SLOT_FTP].r.soc));
    ST_CHECK(err, back[SLOT_FTP].r.statuscode == STATUSCODE_TIMEOUT);
    ST_CHECK(err, strcmp(back[SLOT_FTP].r.msg, "untouched") == 0);
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == FTP_STOP_USER);
    ST_CHECK(err, sback->cancelled[SLOT_FTP]);
  }

  /* A cap gives running transfers a grace (#77, #481), so its stop takes only
     pre-connect slots. It is the engine's stop, so a user's Stop after it is
     the user's first, which cuts nothing more, and only a second one cuts. */
  if (!err) {
    const LLint recv_was = hts_stat_recv_get();

    opt->state.stop = 0;
    if (!st_backstop_arm(opt, sback, status, r, SLOTS)) {
      skipped = 1;
      goto cleanup;
    }
    for (i = 0; i < SLOTS; i++)
      swept[i] = r[i].soc;
    /* the cap is reached but its grace has not run out */
    hts_stat_recv_set(ST_BACKSTOP_CAP);
    opt->maxsite = ST_BACKSTOP_CAP;
    /* already false here, but it keeps the check below local to this block */
    opt->abort_left_partial = HTS_FALSE;

    /* the first wait raises the cap's stop, the second sweeps */
    back_wait(sback, opt, &cache, 0);
    ST_CHECK(err, opt->state.stop == HTS_STOP_ENGINE);
    back_wait(sback, opt, &cache, 0);

    /* nothing it swept was writing, so there is no partial to describe */
    ST_CHECK(err, !opt->abort_left_partial);
    for (i = SLOT_CONNECT; i < SLOT_HEADERS; i++) {
      ST_CHECK(err, back[i].status == STATUS_READY);
      ST_CHECK(err, !sback->cancelled[i]);
    }
    /* the wait that raised the stop already ran the SSL slot, as above */
    ST_CHECK(err, back[SLOT_CONNECT].r.statuscode == STATUSCODE_INVALID);
    ST_CHECK(err, strcmp(back[SLOT_CONNECT].r.msg, "Mirror Size Limit") == 0);

    /* the user's first Stop under the cap: still no cut, still the cap's */
    hts_request_stop(opt, 0);
    ST_CHECK(err, opt->state.stop == HTS_STOP_FINISH);
    back_wait(sback, opt, &cache, 0);
    for (i = SLOT_HEADERS; i < SLOTS; i++) {
      ST_CHECK(err, back[i].status == status[i]);
      ST_CHECK(err, back[i].r.soc == swept[i]);
      ST_CHECK(err, st_backstop_soc_open(back[i].r.soc));
      ST_CHECK(err, back[i].r.statuscode == STATUSCODE_TIMEOUT);
      ST_CHECK(err, strcmp(back[i].r.msg, "untouched") == 0);
    }
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == 0);

    /* the user's second Stop cuts, and the cut is the user's */
    hts_request_stop(opt, 0);
    ST_CHECK(err, opt->state.stop == HTS_STOP_CUT);
    back_wait(sback, opt, &cache, 0);
    for (i = SLOT_HEADERS; i < SLOT_FTP; i++) {
      ST_CHECK(err, back[i].status == STATUS_READY);
      ST_CHECK(err, strcmp(back[i].r.msg, "mirror stopped by user") == 0);
      ST_CHECK(err, sback->cancelled[i]);
    }
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == FTP_STOP_USER);
    ST_CHECK(err, sback->cancelled[SLOT_FTP]);
    /* the cap's grace running out later keeps the first reason */
    hts_stat_recv_set(ST_BACKSTOP_CAP * 2);
    back_wait(sback, opt, &cache, 0);
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == FTP_STOP_USER);
    opt->maxsite = 0;
    hts_stat_recv_set(recv_was);
  }

  /* Only a partial that outlives the stop keeps hts-cache/ref (#1595). */
  {
    static const struct {
      const char *what;
      hts_boolean is_write;
      const char *url_sav;
      hts_boolean kept;
    } partial[] = {
        {"a slot writing nothing to disk", HTS_FALSE, "", HTS_FALSE},
        {"a .delayed placeholder", HTS_TRUE,
         "hts-backstop-selftest.tmp." DELAYED_EXT, HTS_FALSE},
        {"a partial file", HTS_TRUE, "hts-backstop-selftest.tmp", HTS_TRUE}};

    int c;

    for (c = 0; c < (int) (sizeof(partial) / sizeof(partial[0])) && !err; c++) {
      opt->state.stop = 0;
      if (!st_backstop_arm(opt, sback, status, r, SLOTS)) {
        skipped = 1;
        goto cleanup;
      }
      back[SLOT_XFER].r.is_write = partial[c].is_write;
      strcpybuff(back[SLOT_XFER].url_sav, partial[c].url_sav);
      opt->abort_left_partial = HTS_FALSE;
      /* the second stop is the one that cuts the transfer */
      hts_request_stop(opt, 0);
      hts_request_stop(opt, 0);

      back_wait(sback, opt, &cache, 0);

      if (opt->abort_left_partial != partial[c].kept) {
        printf("  FAIL line %d: %s must %s the resume data\n", __LINE__,
               partial[c].what, partial[c].kept ? "keep" : "drop");
        err = 1;
      }
      back[SLOT_XFER].r.is_write = 0;
      back[SLOT_XFER].url_sav[0] = '\0';
    }
  }

  /* back_abort_limit(), past the grace. It tears down the transfers the grace
     spared, through the same back_abort_slot(), so the partial it cuts keeps
     its resume data like any other (#1595). */
  if (!err) {
    const LLint recv_was = hts_stat_recv_get();

    opt->state.stop = 0;
    if (!st_backstop_arm(opt, sback, status, r, SLOTS)) {
      skipped = 1;
      goto cleanup;
    }
    back[SLOT_XFER].r.is_write = 1;
    strcpybuff(back[SLOT_XFER].url_sav, "hts-backstop-selftest.tmp");
    opt->abort_left_partial = HTS_FALSE;
    /* this is past any grace, so the limit block ends every live slot */
    opt->maxsite = ST_BACKSTOP_CAP;
    hts_stat_recv_set(ST_BACKSTOP_CAP * 2);

    back_wait(sback, opt, &cache, 0);

    ST_CHECK(err, back[SLOT_XFER].status == STATUS_READY);
    /* the arming poison is STATUSCODE_TIMEOUT too, so check the message */
    ST_CHECK(err, strcmp(back[SLOT_XFER].r.msg, "Mirror Size Limit") == 0);
    ST_CHECK(err, opt->abort_left_partial);
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == FTP_STOP_SIZE);
    /* a Skip of that FTP transfer keeps the cap's reason */
    strcpybuff(back[SLOT_FTP].url_sav, "hts-backstop-selftest.ftp");
    hts_cancel_file_push(opt, back[SLOT_FTP].url_sav);
    back_apply_cancels(opt, sback);
    ST_CHECK(err, back[SLOT_FTP].stop_ftp == FTP_STOP_SIZE);
    ST_CHECK(err, sback->cancelled[SLOT_FTP]);
    back[SLOT_FTP].url_sav[0] = '\0';
    back[SLOT_XFER].r.is_write = 0;
    back[SLOT_XFER].url_sav[0] = '\0';
    opt->maxsite = 0;
    hts_stat_recv_set(recv_was);
  }
  if (!err) {
    const int rc = st_backstop_check_shutdown(opt);

    if (rc == 77) {
      skipped = 1;
      goto cleanup;
    }
    err = rc;
  }

cleanup:
  opt->maxsite = 0;
  opt->state.stop = 0;
  opt->abort_left_partial = HTS_FALSE;
  for (i = 0; i < SLOTS; i++)
    deletehttp(&back[i].r);
  back_free(&sback);
  coucal_delete(&cache.hashtable);
  if (skipped)
    return 77;

  return st_verdict("backstop self-test", err);
}

/* back_new() returns NULL when -cN does not fit, so httpmirror() can log. */
static int st_backnew(httrackp *opt, int argc, char **argv) {
  /* Too big to serve without the allocator asking the kernel for more. */
  enum { slots = 4096 };

  struct_back *sback;

  /* Control: with memory available the same call hands back a whole table, so
     a NULL below cannot be back_new refusing every size. */
  sback = back_new(opt, slots);
  if (sback == NULL || sback->count != slots || sback->lnk == NULL ||
      sback->connect_fallback == NULL || sback->ready == NULL) {
    printf("backnew: FAILED (control table incomplete)\n");
    back_free(&sback);
    return 1;
  }
  back_free(&sback);

  /* A count whose back_max + 1 is not an int is refused before allocating. */
  if (back_new(opt, INT_MAX) != NULL || back_new(opt, -1) != NULL) {
    printf("backnew: FAILED (a count it cannot express was accepted)\n");
    return 1;
  }

  /* Check the clamp, because platforms refuse a huge table differently. */
  {
    static const int maxsocs[] = {
        -1, 0, 1, 8, 67108830, 67108831, 67108832, 2000000000, INT_MAX};
    size_t i;

    for (i = 0; i < sizeof(maxsocs) / sizeof(maxsocs[0]); i++) {
      const int slots = back_max_slots(maxsocs[i]);

      if (slots <= 0 || slots == INT_MAX) {
        printf("backnew: FAILED (-c%d yields %d slots)\n", maxsocs[i], slots);
        return 1;
      }
    }
    /* Narrowing control: an ordinary -c is still sized from it, not capped. */
    if (back_max_slots(8) != 8 * 32 + 1024) {
      printf("backnew: FAILED (-c8 is capped: %d)\n", back_max_slots(8));
      return 1;
    }
  }
#ifndef _WIN32
  {
    struct rlimit saved, tight;

    if (getrlimit(RLIMIT_AS, &saved) != 0) {
      printf("backnew: cannot cap memory, skipped\n");
      return 0;
    }
    tight = saved;
    tight.rlim_cur = 1024 * 1024;
    if (setrlimit(RLIMIT_AS, &tight) != 0) {
      printf("backnew: cannot cap memory, skipped\n");
      return 0;
    }
    sback = back_new(opt, slots);
    (void) setrlimit(RLIMIT_AS, &saved);
    if (sback != NULL) {
      /* The cap is advisory here, so the run says nothing either way. */
      back_free(&sback);
      printf("backnew: cap did not bite, skipped\n");
      return 0;
    }
    printf("backnew: oom OK\n");
    return 0;
  }
#else
  printf("backnew: cannot cap memory, skipped\n");
  return 0;
#endif
}

typedef enum st_probewait_quit {
  PROBEWAIT_RESUME,
  PROBEWAIT_QUIT,
  PROBEWAIT_FAULT_QUIT /* sets a fault's -1, then quits */
} st_probewait_quit;

/* What st_probewait's loop callback does, and what it saw. */
typedef struct st_probewait_cb {
  st_probewait_quit quit;
  hts_boolean queued; /* the front end's rule was still queued */
} st_probewait_cb;

static int __cdecl st_probewait_loop(t_hts_callbackarg *carg, httrackp *opt,
                                     lien_back *back, int back_max,
                                     int back_index, int lien_tot,
                                     int lien_ntot, int stat_time,
                                     hts_stat_struct *stats) {
  st_probewait_cb *const cb = (st_probewait_cb *) CALLBACKARG_USERDEF(carg);

  assertf(cb != NULL);
  cb->queued = opt->live_filters != NULL;
  if (cb->quit == PROBEWAIT_FAULT_QUIT)
    opt->state.exit_xh = -1;
  if (cb->quit != PROBEWAIT_RESUME)
    return 0;
  opt->state._hts_setpause = 0;
  return 1;
}

/* Run one paused socket wait whose loop callback acts as quit says. */
static int st_probewait_leg(httrackp *opt, st_probewait_cb *cb,
                            st_probewait_quit quit, int want_exit) {
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  char **filters = NULL;
  int filptr = 0;
  hts_boolean waited;
  int err;

  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &sback, &hash, HTS_TRUE);
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  filters_bind(opt, &filters, &filptr);
  assertf(hts_record_link(opt, "www.example.com", "/a.html", "/p/a.html", "",
                          "", NULL));
  assertf(hts_addfilter(opt, "-*.zip"));
  cb->quit = quit;
  cb->queued = HTS_FALSE;
  opt->state._hts_setpause = 1;
  opt->state.exit_xh = 0;
  waited = hts_wait_available_socket(sback, opt, &cache, 0);
  err = waited != (quit == PROBEWAIT_RESUME) || !cb->queued ||
        opt->live_filters == NULL || filptr != 0 ||
        opt->state.exit_xh != want_exit;
  if (err)
    printf("probewait: quit %d exit_xh %d\n", (int) quit, opt->state.exit_xh);
  opt->state.exit_xh = 0;
  opt->state._hts_setpause = 0;
  hts_addurl_free(hts_addfilter_take(opt));
  freet(filters[0]);
  freet(filters);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return err;
}

/* A type probe's paused socket wait leaves the front end's rules queued, and
   a quit from the loop callback sets exit_xh to 1 unless a fault set -1. */
static int st_probewait(httrackp *opt, int argc, char **argv) {
  st_probewait_cb cb;
  int err;

  CHAIN_FUNCTION(opt, loop, st_probewait_loop, &cb);
  err = st_probewait_leg(opt, &cb, PROBEWAIT_RESUME, 0);
  err |= st_probewait_leg(opt, &cb, PROBEWAIT_QUIT, 1);
  err |= st_probewait_leg(opt, &cb, PROBEWAIT_FAULT_QUIT, -1);
  return st_verdict("probewait", err);
}

/* What st_challengepause's hook does, and what it saw. */
typedef struct st_challenge_hook {
  int set; /* hts_setpause() value the hook writes, or -1 */
  hts_challenge_action answer;
  int seen; /* the pause flag while the hook ran */
} st_challenge_hook;

static hts_challenge_action __cdecl st_challenge_hook_fn(
    t_hts_callbackarg *carg, httrackp *opt, const hts_challenge *challenge) {
  st_challenge_hook *const h = (st_challenge_hook *) CALLBACKARG_USERDEF(carg);

  assertf(h != NULL);
  (void) challenge;
  h->seen = hts_setpause(opt, -1);
  if (h->set >= 0)
    (void) hts_setpause(opt, h->set);
  return h->answer;
}

/* The crawl is paused while the challenge hook runs, and a hts_setpause()
   made meanwhile, by the hook too, wins over the hook's answer. */
static int st_challengepause(httrackp *opt, int argc, char **argv) {
  static const struct {
    int before, set;
    hts_challenge_action answer;
    int after;
  } cases[] = {
      {0, -1, HTS_CHALLENGE_PAUSE, 1},
      {0, 0, HTS_CHALLENGE_PAUSE, 0}, /* a resume from inside the hook */
      {0, -1, HTS_CHALLENGE_CONTINUE, 0},
      {0, 1, HTS_CHALLENGE_CONTINUE, 1},
      {0, 2, HTS_CHALLENGE_CONTINUE, 1}, /* any nonzero pause is 1 */
      {1, -1, HTS_CHALLENGE_CONTINUE, 1},
      {1, 0, HTS_CHALLENGE_CONTINUE, 0},
      {1, -1, HTS_CHALLENGE_PAUSE, 1},
      {1, 0, HTS_CHALLENGE_PAUSE, 0},
  };

  struct_back *sback = back_new(opt, 1);
  st_challenge_hook h;
  size_t i;
  int err = 0;

  (void) argc;
  (void) argv;
  if (sback == NULL) {
    printf("challengepause: SKIP (no slot table)\n");
    return 77;
  }
  opt->log = NULL; /* each pause logs, and the verdict line must be alone */
  CHAIN_FUNCTION(opt, challenge, st_challenge_hook_fn, &h);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    lien_back *const back = &sback->lnk[0];
    const hts_boolean paused = cases[i].answer == HTS_CHALLENGE_PAUSE;

    back->r.soc = INVALID_SOCKET;
    back->r.statuscode = 403;
    back->status = STATUS_CONNECTING;
    strcpybuff(back->url_adr, "www.example.com");
    strcpybuff(back->url_fil, "/a.html");
    h.set = cases[i].set;
    h.answer = cases[i].answer;
    h.seen = 0;
    (void) hts_setpause(opt, cases[i].before);
    if (back_wait_challenge(opt, sback, 0, HTS_TRUE) != paused || h.seen != 1 ||
        hts_setpause(opt, -1) != cases[i].after) {
      fprintf(stderr, "challengepause: case %d: hook saw %d, pause now %d\n",
              (int) i, h.seen, hts_setpause(opt, -1));
      err = 1;
    }
  }
  (void) hts_setpause(opt, 0);
  back_free(&sback);
  return st_verdict("challengepause", err);
}

/* The bundle and bundle_url st_challengebundle's hook saw, "-" for NULL. */
static hts_challenge_action __cdecl st_challenge_bundle_fn(
    t_hts_callbackarg *carg, httrackp *opt, const hts_challenge *challenge) {
  char *const seen = (char *) CALLBACKARG_USERDEF(carg);

  (void) opt;
  snprintf(seen, HTS_URLMAXSIZE * 2, "%s %s",
           challenge->bundle != NULL ? challenge->bundle : "-",
           challenge->bundle_url != NULL ? challenge->bundle_url : "-");
  return HTS_CHALLENGE_CONTINUE;
}

/* -#test=challengebundle <dir>: the hook gets a bundle's start URL, and NULL
   for a host no bundle holds or a bundle whose start URL is empty. <dir>
   holds site.hts and bare.hts, the latter scoped to b.example. */
static int st_challengebundle(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *host, *want;
  } cases[] = {{"a.example", "site http://a.example/"},
               {"b.example", "bare -"},
               {"c.example", "- -"}};

  struct_back *sback;
  char site[] = "http://a.example/#httrack-bundle=site";
  char bare[] = "#httrack-bundle=bare";
  char why[1024];
  char seen[HTS_URLMAXSIZE * 2];
  size_t i;
  int err = 0;

  assertf(argc == 1);
  sback = back_new(opt, 1);
  if (sback == NULL) {
    printf("challengebundle: SKIP (no slot table)\n");
    return 77;
  }
  opt->log = NULL;
  StringCopy(opt->bundle_dir, argv[0]);
  assertf(hts_bundle_take(opt, site) == NULL);
  assertf(hts_bundle_take(opt, bare) == NULL);
  assertf(hts_bundle_load_all(opt, NULL, HTS_BUF(why)));
  CHAIN_FUNCTION(opt, challenge, st_challenge_bundle_fn, seen);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    lien_back *const back = &sback->lnk[0];

    back->r.soc = INVALID_SOCKET;
    back->r.statuscode = 403;
    back->status = STATUS_CONNECTING;
    strcpybuff(back->url_adr, cases[i].host);
    strcpybuff(back->url_fil, "/a.html");
    strcpybuff(seen, "(not called)");
    /* The hook answers CONTINUE, so nothing pauses. */
    if (back_wait_challenge(opt, sback, 0, HTS_TRUE)) {
      fprintf(stderr, "challengebundle: %s paused\n", cases[i].host);
      err = 1;
    }
    if (strcmp(seen, cases[i].want) != 0) {
      fprintf(stderr, "challengebundle: %s gave %s\n", cases[i].host, seen);
      err = 1;
    }
  }
  back_free(&sback);
  hts_bundle_free(opt);
  StringCopy(opt->bundle_dir, "");
  return st_verdict("challengebundle", err);
}

/* Reloads the loop callback saw done. st_pausedreload reads it. */
static int __cdecl st_pausedreload_loop(t_hts_callbackarg *carg, httrackp *opt,
                                        lien_back *back, int back_max,
                                        int back_index, int lien_tot,
                                        int lien_ntot, int stat_time,
                                        hts_stat_struct *stats) {
  unsigned int *const done = (unsigned int *) CALLBACKARG_USERDEF(carg);

  (void) !hts_reload_status(opt, done, NULL, 0);
  return 1;
}

/* A loop tick applies a reload queued while paused, so every wait a pause
   parks in (the wait for headers, a type probe) applies it before resume. */
static int st_pausedreload(httrackp *opt, int argc, char **argv) {
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  unsigned int before = 0, queued = 0, done = 0;
  int err;

  (void) argc;
  (void) argv;
  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &sback, &hash, HTS_TRUE);
  assertf(hts_record_link(opt, "www.example.com", "/a.html", "/p/a.html", "",
                          "", NULL));
  opt->log = NULL; /* a reload with no bundle logs an error */
  CHAIN_FUNCTION(opt, loop, st_pausedreload_loop, &done);
  opt->state._hts_in_mirror = 1;
  (void) hts_setpause(opt, 1);
  (void) !hts_reload_status(opt, &before, NULL, 0); /* only the count matters */
  err = hts_reload_bundles(opt) != HTS_LIVE_OK;
  (void) !hts_reload_status(opt, &queued, NULL, 0);
  err |= queued != before; /* queued, not applied yet */
  err |= !hts_loop_tick(sback, opt, -1, 0);
  err |= done != before + 1 || hts_setpause(opt, -1) == 0;
  if (err)
    fprintf(stderr, "pausedreload: %u reloads done before the tick, %u after\n",
            before, done);
  (void) hts_setpause(opt, 0);
  opt->state._hts_in_mirror = 0;
  hts_live_login_free(opt);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return st_verdict("pausedreload", err);
}

/* -#test=reloadidentity <old> <new> <bare>: a slot added before a login
   reload sends the UA and headers of the reloaded bundle, read from <new>,
   and the global UA when the reloaded bundle, read from <bare>, has none. */
static int st_reloadidentity(httrackp *opt, int argc, char **argv) {
#ifndef _WIN32
  static const struct {
    const char *ua, *header;
  } want[] = {{"User-Agent: New/2\r\n", "X-New: 1\r\n"},
              {"User-Agent: Global/1\r\n", NULL}};

  size_t k;
  int err = 0;

  assertf(argc == 3);
  opt->log = NULL; /* a reload logs a notice */
  opt->maxsoc = 2;
  opt->timeout = 0;
  opt->rateout = 0;
  opt->state.stop = 0;
  opt->state._hts_in_mirror = 1;
  StringCopy(opt->user_agent, "Global/1");
  for (k = 0; k < sizeof(want) / sizeof(want[0]); k++) {
    char url[] = "http://www.example.com/#httrack-bundle=site";
    char why[1024], head[8192];
    struct_back *sback;
    cache_back cache;
    hash_struct hash;
    htsblk live;
    int sv[2], b;
    ssize_t n;

    hts_bundle_free(opt);
    StringCopy(opt->bundle_dir, argv[0]);
    assertf(hts_bundle_take(opt, url) == NULL);
    assertf(hts_bundle_load_all(opt, NULL, HTS_BUF(why)));
    memset(&cache, 0, sizeof(cache));
    cache.hashtable = coucal_new(0);
    st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);
    sback = back_new(opt, 2);
    assertf(sback != NULL);
    assertf(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    memset(&live, 0, sizeof(live));
    live.soc = sv[0];
    live.keep_alive = 1;
    live.keep_alive_max = 10;
    live.keep_alive_t = 1000;
    back_slot_attach(sback, 0, STATUS_ALIVE, &live, "www.example.com", "/");
    sback->lnk[0].ka_time_start = time_local();
    sback->lnk[0].finalized = 1;
    assertf(back_add(sback, opt, &cache, "www.example.com", "/a.html", "a.html",
                     NULL, NULL, 0, HTS_FALSE, HTS_FALSE, NULL) == 0);
    b = back_index(opt, sback, "www.example.com", "/a.html", "a.html");
    assertf(b >= 0);
    ST_CHECK(err, strcmp(sback->lnk[b].r.req.user_agent, "Old/1") == 0);
    sback->connect_fallback[b].addr_count = 0; /* no DNS for a socketpair */

    StringCopy(opt->bundle_dir, argv[1 + k]);
    ST_CHECK(err, hts_reload_bundles(opt) == HTS_LIVE_OK);
    hts_live_login_apply(opt);
    back_wait(sback, opt, &cache, 0);
    ST_CHECK(err, sback->lnk[b].status == STATUS_WAIT_HEADERS);
    n = recv(sv[1], head, sizeof(head) - 1, MSG_DONTWAIT);
    head[n > 0 ? (size_t) n : 0] = '\0';
    ST_CHECK(err, strstr(head, want[k].ua) != NULL);
    ST_CHECK(err,
             want[k].header == NULL || strstr(head, want[k].header) != NULL);
    ST_CHECK(err, strstr(head, "Old") == NULL);
    if (err)
      fprintf(stderr, "reloadidentity: case %u sent:\n%s\n", (unsigned) k,
              head);

    back_delete(opt, &cache, sback, b);
    close(sv[1]);
    st_mirror_wiring_free(opt, &cache, &sback, &hash);
  }
  opt->state._hts_in_mirror = 0;
  hts_live_login_free(opt);
  hts_bundle_free(opt);
  StringCopy(opt->bundle_dir, "");
  return st_verdict("reloadidentity", err);
#else
  (void) opt;
  (void) argc;
  (void) argv;
  return 77;
#endif
}

/* An answer replayed from cached_tests is stored again only where it gets a
   save name, so a page naming a redirect loop many times stores it once. */
static int st_cachedreplay(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *fil;
    int code;
    const char *save; /* under <dir>, or NULL for a test probe */
    hts_boolean stored;
  } cases[] = {
      {"/r", 302, "r.delayed", HTS_FALSE},
      {"/r", 302, NULL, HTS_FALSE},
      {"/r", 302, "r.html", HTS_TRUE},
      /* hts_wait_delayed() names an error and stores it */
      {"/e", 404, "e.delayed", HTS_TRUE},
  };

  static const char *const seeded[] = {"/r", "/e"};
  const char *const adr = "example.com";
  struct_back *sback;
  cache_back cache;
  char location[] = "http://example.com/r2";
  unzFile zip;
  unz_global_info64 gi;
  int err = 0;
  size_t i;

  if (argc < 1)
    return 1;
  StringCopy(opt->path_log, argv[0]);
  memset(&cache, 0, sizeof(cache));
  cache.type = 1;
  cache.log = cache.errlog = stderr;
  cache.hashtable = coucal_new(0);
  cache.cached_tests = coucal_new(0);
  assertf(cache.hashtable != NULL && cache.cached_tests != NULL);
  coucal_value_is_malloc(cache.cached_tests, 1);
  cache_init(&cache, opt);
  assertf(cache.zipOutput != NULL && cache.txt != NULL);

  /* the first answer to each URL, stored as back_finalize() does */
  for (i = 0; i < sizeof(seeded) / sizeof(seeded[0]); i++) {
    htsblk r;

    hts_init_htsblk(&r);
    r.statuscode = i == 0 ? 302 : 404;
    strcpybuff(r.msg, "seeded");
    r.location = i == 0 ? location : NULL;
    cache_mayadd(opt, &cache, &r, adr, seeded[i], NULL);
  }

  sback = back_new(opt, 2);
  assertf(sback != NULL);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char save[HTS_URLMAXSIZE];
    const int test = cases[i].save == NULL;
    long before;
    int b;

    if (test)
      strcpybuff(save, BACK_ADD_TEST);
    else
      assertf(hts_path_join(HTS_BUF(save), argv[0], cases[i].save));
    assertf(back_add(sback, opt, &cache, adr, cases[i].fil, save, NULL, NULL,
                     test, HTS_FALSE, HTS_FALSE, NULL) == 0);
    b = back_index(opt, sback, adr, cases[i].fil, save);
    assertf(b >= 0);
    ST_CHECK_MSG(err,
                 sback->lnk[b].r.statuscode == cases[i].code &&
                     back_status(&sback->lnk[b]) == STATUS_READY,
                 cases[i].fil);
    ST_CHECK_MSG(err, (sback->lnk[b].finalized == 0) == cases[i].stored, save);
    fflush(cache.txt);
    before = ftell(cache.txt);
    back_delete(opt, &cache, sback, b);
    fflush(cache.txt);
    if (!test)
      ST_CHECK_MSG(err, (ftell(cache.txt) > before) == cases[i].stored, save);
  }
  back_free(&sback);

  /* seeded twice, plus the two replays that have a real name */
  zipClose(cache.zipOutput, NULL);
  cache.zipOutput = NULL;
  zip = hts_unzOpen_utf8(hts_logpath(opt, "hts-cache/new.zip"));
  ST_CHECK(err, zip != NULL && unzGetGlobalInfo64(zip, &gi) == UNZ_OK &&
                    gi.number_entry == 4);
  if (zip != NULL)
    unzClose(zip);
  st_cache_close(opt, &cache);
  coucal_delete(&cache.cached_tests);
  StringCopy(opt->path_log, "");
  return st_verdict("cachedreplay", err);
}

/* A robots.txt is queued once per host, in its link's pass, under that link. */
static int st_robotsrecord(httrackp *opt, int argc, char **argv) {
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  robots_wizard robots;
  const lien_url *top;
  int err = 0;
  int i, before;

  memset(&cache, 0, sizeof(cache));
  memset(&robots, 0, sizeof(robots));
  st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);
  opt->robotsptr = &robots;
  for (i = 0; i < 3; i++)
    assertf(hts_record_link(opt, "www.example.com", "/a.html", "/p/a.html", "",
                            "", NULL));
  assertf(hts_record_robots_txt(opt, "www.example.com", "/", 1, 1, NULL, NULL));
  top = heap_top(opt);
  err |= strcmp(top->fil, "/robots.txt") != 0 || top->precedent != 1 ||
         top->pass2 != 1 || top->premier != heap_top_index(opt) ||
         top->depth != 0 || top->testmode != 0;
  before = opt->lien_tot;
  assertf(hts_record_robots_txt(opt, "www.example.com", "/", 2, 0, NULL, NULL));
  err |= opt->lien_tot != before;
  /* only a start URL as typed keeps its login */
  assertf(hts_record_robots_txt(opt, "u:p@www.example.com", "/a.html", 2, 0,
                                NULL, NULL));
  err |= opt->lien_tot != before ||
         strcmp(robots_probe(&robots, "www.example.com"), "www.example.com");
  assertf(hts_record_robots_txt(opt, "u:p@www.example.com", "/", 0, 0,
                                "u:p@www.example.com", "/"));
  err |= opt->lien_tot != before + 1 ||
         strcmp(heap_top(opt)->adr, "u:p@www.example.com") != 0;
  /* a link from a page never claims a host with its login */
  assertf(hts_record_robots_txt(opt, "u:p@new.example.com", "/top.html", 2, 0,
                                NULL, NULL));
  err |= strcmp(heap_top(opt)->adr, "new.example.com") != 0;
  /* a start URL that moved is judged as typed, on its own host only */
  assertf(hts_record_robots_txt(opt, "u:p@m1.example.com", "/app/", 0, 0,
                                "u:p@m1.example.com", "/app"));
  err |= strcmp(heap_top(opt)->adr, "u:p@m1.example.com") != 0;
  assertf(hts_record_robots_txt(opt, "u:p@m2.example.com", "/top.html", 0, 0,
                                "u:p@m2.example.com", "/folder/r.html"));
  err |= strcmp(heap_top(opt)->adr, "m2.example.com") != 0;
  assertf(hts_record_robots_txt(opt, "u:p@m3.example.com", "/", 0, 0,
                                "u:p@other.example.com", "/"));
  err |= strcmp(heap_top(opt)->adr, "m3.example.com") != 0;
  /* the first probe's answer leaves the upgraded one pending */
  robots_answered(&robots, "www.example.com");
  err |= !robots_awaitable(&robots, "www.example.com");
  robots_answered(&robots, "u:p@www.example.com");
  err |= robots_awaitable(&robots, "www.example.com");
  /* a negative pass, before the crawl starts, counts as the first */
  assertf(
      hts_record_robots_txt(opt, "other.example.com", "/", 2, -1, NULL, NULL));
  err |= heap_top(opt)->precedent != 2 || heap_top(opt)->pass2 != 0;
  checkrobots_free(&robots);
  opt->robotsptr = NULL;
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return st_verdict("robotsrecord", err);
}

/* A link whose strings cannot be copied is dropped whole, not left half-built.
 */
static int st_recordoom(httrackp *opt, int argc, char **argv) {
  static const size_t huge = 64 * 1024 * 1024;
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  char *big = NULL;
  int rc = 1;
  int before;
  int recorded = 0, recorded_cod = 0, after = -1, after_cod = -1;

  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);
  if (!hts_record_link(opt, "www.example.com", "/a.html", "/p/a.html", "", "",
                       NULL)) {
    printf("recordoom: FAILED (no first link)\n");
    goto done;
  }
  before = opt->lien_tot;
  big = malloct(huge);
  assertf(big != NULL);
  memset(big, 'x', huge - 1);
  big[huge - 1] = '\0';
#ifndef _WIN32
  {
    struct rlimit saved, tight;

    if (getrlimit(RLIMIT_AS, &saved) != 0) {
      printf("recordoom: cannot cap memory, skipped\n");
      rc = 0;
      goto done;
    }
    tight = saved;
    tight.rlim_cur = 1024 * 1024;
    if (setrlimit(RLIMIT_AS, &tight) != 0) {
      printf("recordoom: cannot cap memory, skipped\n");
      rc = 0;
      goto done;
    }
    /* the address, then the codebase of a .class: the first and last copy */
    recorded = hts_record_link(opt, big, "/b.html", "/p/b.html", "", "", NULL);
    after = opt->lien_tot;
    recorded_cod = hts_record_link(opt, "www.example.com", "/d.class",
                                   "/p/d.class", "", "", big);
    after_cod = opt->lien_tot;
    (void) setrlimit(RLIMIT_AS, &saved);
  }
#else
  printf("recordoom: cannot cap memory, skipped\n");
  rc = 0;
  goto done;
#endif
  if (recorded || recorded_cod) {
    printf("recordoom: cap did not bite, skipped\n");
    rc = 0;
    goto done;
  }
  if (after != before || after_cod != before || opt->liens[before] != NULL) {
    printf("recordoom: FAILED (refused links left %d then %d entries, want "
           "%d)\n",
           after, after_cod, before);
    goto done;
  }
  if (!hts_record_link(opt, "www.example.com", "/c.html", "/p/c.html", "", "",
                       NULL) ||
      opt->lien_tot != before + 1 ||
      strcmp(opt->liens[before]->fil, "/c.html") != 0) {
    printf("recordoom: FAILED (no link recorded after the refusal)\n");
    goto done;
  }
  printf("recordoom: oom OK\n");
  rc = 0;

done:
  freet(big);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return rc;
}

/* Both 32-bit halves carry the step, so a torn read has unequal halves. */
#define RELAXED_STEPS 100000
#define RELAXED_VALUE(i) ((LLint) (i) * (LLint) 0x100000001)

static volatile LLint relaxed_counter = 0;

static void relaxed_writer(void *arg) {
  int i;

  (void) arg;
  for (i = 1; i <= RELAXED_STEPS; i++)
    hts_store_relaxed_llint(&relaxed_counter, RELAXED_VALUE(i));
}

static int st_relaxedcounter(httrackp *opt, int argc, char **argv) {
  LLint last = 0;
  long spins;
  int err = 0;

  hts_store_relaxed_llint(&relaxed_counter, 0);
  if (hts_newthread_checked(relaxed_writer, NULL) != 0) {
    fprintf(stderr, "relaxedcounter: cannot spawn\n");
    return 1;
  }
  /* Read while the writer runs, as the progress display reads an FTP slot. */
  for (spins = 0; last != RELAXED_VALUE(RELAXED_STEPS) && spins < 100000000L;
       spins++) {
    const LLint v = hts_load_relaxed_llint(&relaxed_counter);

#ifdef HTS_LLINT_ATOMIC
    const hts_boolean bad = v < last || (v >> 32) != (v & 0xffffffff);
#else
    const hts_boolean bad = HTS_FALSE; /* This host's plain access may tear. */
#endif

    if (bad) {
      fprintf(stderr, "relaxedcounter: read " LLintP " after " LLintP "\n", v,
              last);
      err = 1;
      break;
    }
    last = v;
  }
  htsthread_wait();
  if (hts_load_relaxed_llint(&relaxed_counter) !=
      RELAXED_VALUE(RELAXED_STEPS)) {
    fprintf(stderr, "relaxedcounter: final value " LLintP "\n",
            hts_load_relaxed_llint(&relaxed_counter));
    err = 1;
  }
  return st_verdict("relaxedcounter self-test", err);
}

static int st_threadwait(httrackp *opt, int argc, char **argv) {
  int err = 0;
  int i, round;

  /* htsthread_wait() joins a thread spawned just before it */
  for (round = 0; round < THREADWAIT_ROUNDS && !err; round++) {
    hts_mutexlock(&threadwait_lock);
    threadwait_done = 0;
    hts_mutexrelease(&threadwait_lock);
    if (hts_newthread_checked(threadwait_thread, NULL) != 0) {
      fprintf(stderr, "threadwait: cannot spawn\n");
      return 1;
    }
    htsthread_wait();
    if (threadwait_count() != 1) {
      fprintf(stderr, "threadwait: round %d returned before the thread ran\n",
              round);
      err = 1;
    }
  }

  /* htsthread_wait_n(n) leaves n behind rather than draining everything */
  hts_mutexlock(&threadwait_lock);
  threadwait_done = 0;
  threadwait_gated = HTS_TRUE;
  hts_mutexrelease(&threadwait_lock);
  for (i = 0; i < THREADWAIT_N; i++) {
    if (hts_newthread_checked(threadwait_gated_thread, NULL) != 0) {
      fprintf(stderr, "threadwait: cannot spawn a gated thread\n");
      return 1;
    }
  }
  htsthread_wait_n(THREADWAIT_N);
  if (threadwait_count() != 0) {
    fprintf(stderr, "threadwait: wait_n(%d) joined %d gated threads\n",
            THREADWAIT_N, threadwait_count());
    err = 1;
  }
  hts_mutexlock(&threadwait_lock);
  threadwait_gated = HTS_FALSE;
  hts_mutexrelease(&threadwait_lock);
  htsthread_wait();
  if (threadwait_count() != THREADWAIT_N) {
    fprintf(stderr, "threadwait: wait left %d/%d gated threads running\n",
            THREADWAIT_N - threadwait_count(), THREADWAIT_N);
    err = 1;
  }

  return st_verdict("threadwait self-test", err);
}

/* Calls the deprecated form on purpose. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
static int st_newthread_legacy(void (*fun)(void *arg)) {
  return hts_newthread(fun, NULL);
}
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

#ifndef _WIN32
static void *newthread_probe(void *arg) { return arg; }

/* Can this process still start a thread? */
static hts_boolean newthread_probe_spawns(void) {
  pthread_t t;

  if (pthread_create(&t, NULL, newthread_probe, NULL) != 0)
    return HTS_FALSE;
  pthread_join(t, NULL);
  return HTS_TRUE;
}
#endif

/* -#test=newthread: both spawn forms run fun, and report a refused spawn as
   -1 without running fun, which RLIMIT_NPROC provokes for a non-root user. */
static int st_newthread(httrackp *opt, int argc, char **argv) {
  hts_mutexlock(&threadwait_lock);
  threadwait_done = 0;
  hts_mutexrelease(&threadwait_lock);
  if (hts_newthread_checked(threadwait_thread, NULL) != 0 ||
      st_newthread_legacy(threadwait_thread) != 0) {
    printf("newthread: cannot spawn\n");
    return 1;
  }
  htsthread_wait();
  printf("granted: ran %d\n", threadwait_count());
#ifndef _WIN32
  {
    struct rlimit saved, none;
    int checked, legacy;

    if (getrlimit(RLIMIT_NPROC, &saved) != 0) {
      printf("refused: not provoked\n");
      return 0;
    }
    none = saved;
    none.rlim_cur = 0;
    if (setrlimit(RLIMIT_NPROC, &none) != 0 || newthread_probe_spawns()) {
      (void) setrlimit(RLIMIT_NPROC, &saved);
      printf("refused: not provoked\n");
      return 0;
    }
    checked = hts_newthread_checked(threadwait_thread, NULL);
    legacy = st_newthread_legacy(threadwait_thread);
    (void) setrlimit(RLIMIT_NPROC, &saved);
    htsthread_wait();
    printf("refused: checked=%d legacy=%d ran %d\n", checked, legacy,
           threadwait_count());
  }
#else
  printf("refused: not provoked\n");
#endif
  return 0;
}

/* Confirms the runner encloses the body once, on the worker. */
#ifdef _WIN32
typedef DWORD threadrunner_id;
#define threadrunner_self() GetCurrentThreadId()
#define threadrunner_same(a, b) ((a) == (b))
#else
typedef pthread_t threadrunner_id;
#define threadrunner_self() pthread_self()
#define threadrunner_same(a, b) (pthread_equal((a), (b)) != 0)
#endif

static htsmutex threadrunner_lock = HTSMUTEX_INIT;
static int threadrunner_before = 0;
static int threadrunner_after = 0;
static int threadrunner_body = 0;
/* The body records what the runner had done, expecting 1 and 0. */
static int threadrunner_seen_before = 0;
static int threadrunner_seen_after = 0;
static threadrunner_id threadrunner_body_thread;
static threadrunner_id threadrunner_runner_thread;
static int threadrunner_tail = 0;
static int threadrunner_body_at_tail = 0;
static threadrunner_id threadrunner_tail_thread;
/* Its address is the worker's arg, so a tail handed another pointer shows. */
static int threadrunner_owner;
static void *threadrunner_tail_arg = NULL;
static jmp_buf threadrunner_jmp;

static void threadrunner_count(int *what) {
  hts_mutexlock(&threadrunner_lock);
  (*what)++;
  hts_mutexrelease(&threadrunner_lock);
}

static void threadrunner_reset(void) {
  threadrunner_before = 0;
  threadrunner_after = 0;
  threadrunner_body = 0;
  threadrunner_seen_before = 0;
  threadrunner_seen_after = 0;
  threadrunner_tail = 0;
  threadrunner_body_at_tail = 0;
  threadrunner_tail_arg = NULL;
}

static void threadrunner_body_fn(void *arg) {
  (void) arg;
  hts_mutexlock(&threadrunner_lock);
  threadrunner_seen_before = threadrunner_before;
  threadrunner_seen_after = threadrunner_after;
  threadrunner_body_thread = threadrunner_self();
  threadrunner_body++;
  hts_mutexrelease(&threadrunner_lock);
}

/* Leaves the body as a fault recovery does, so nothing after the jump runs. */
static void threadrunner_cut_fn(void *arg) {
  (void) arg;
  hts_mutexlock(&threadrunner_lock);
  threadrunner_body_thread = threadrunner_self();
  threadrunner_body++;
  hts_mutexrelease(&threadrunner_lock);
  longjmp(threadrunner_jmp, 1);
}

/* A worker an earlier mirror abandoned: the round moves on before the fault, so
   the fault belongs to a mirror that is over. */
static void threadrunner_stale_fn(void *arg) {
  (void) arg;
  hts_mutexlock(&threadrunner_lock);
  threadrunner_body_thread = threadrunner_self();
  threadrunner_body++;
  hts_mutexrelease(&threadrunner_lock);
  hts_worker_fault_clear(); /* as the next mirror does when it starts */
  longjmp(threadrunner_jmp, 1);
}

static void threadrunner_tail_fn(void *arg) {
  hts_mutexlock(&threadrunner_lock);
  threadrunner_tail_arg = arg;
  threadrunner_body_at_tail = threadrunner_body;
  threadrunner_tail_thread = threadrunner_self();
  threadrunner_tail++;
  hts_mutexrelease(&threadrunner_lock);
}

static void threadrunner_runner(void (*fun)(void *arg), void *arg) {
  threadrunner_runner_thread = threadrunner_self();
  threadrunner_count(&threadrunner_before);
  /* Stands in for a fault handler's own jump buffer. */
  if (setjmp(threadrunner_jmp) == 0)
    fun(arg);
  threadrunner_count(&threadrunner_after);
}

static hts_boolean threadrunner_spawn_body(void (*fun)(void *arg),
                                           void (*tail)(void *arg)) {
  if (hts_newthread_tail(fun, &threadrunner_owner, tail) != 0) {
    fprintf(stderr, "threadrunner: cannot spawn\n");
    return HTS_FALSE;
  }
  htsthread_wait();
  return HTS_TRUE;
}

static hts_boolean threadrunner_spawn(void) {
  return threadrunner_spawn_body(threadrunner_body_fn, NULL);
}

static int st_threadrunner(httrackp *opt, int argc, char **argv) {
  const threadrunner_id caller = threadrunner_self();
  hts_boolean spawned;
  int err = 0;

  /* Unlocked, because htsthread_wait() published the worker's writes. */
  threadrunner_reset();
  if (hts_set_thread_runner(threadrunner_runner) != NULL) {
    fprintf(stderr, "threadrunner: a runner was installed already\n");
    return 1;
  }
  spawned = threadrunner_spawn();
  /* Process-global, so clear it before any check can return early. */
  if (hts_set_thread_runner(NULL) != threadrunner_runner) {
    fprintf(stderr, "threadrunner: the setter did not hand back the runner\n");
    err = 1;
  }
  if (!spawned)
    return 1;

  if (threadrunner_before != 1 || threadrunner_after != 1) {
    fprintf(stderr, "threadrunner: runner entered %d time(s), left %d\n",
            threadrunner_before, threadrunner_after);
    err = 1;
  }
  if (threadrunner_body != 1) {
    fprintf(stderr, "threadrunner: the body ran %d time(s), expected once\n",
            threadrunner_body);
    err = 1;
  }
  if (threadrunner_seen_before != 1 || threadrunner_seen_after != 0) {
    fprintf(stderr, "threadrunner: the body saw the runner at %d/%d, not 1/0\n",
            threadrunner_seen_before, threadrunner_seen_after);
    err = 1;
  }
  /* A sigsetjmp on the caller's stack would catch nothing the worker does. */
  if (threadrunner_same(threadrunner_body_thread, caller) ||
      !threadrunner_same(threadrunner_body_thread,
                         threadrunner_runner_thread)) {
    fprintf(stderr,
            "threadrunner: the body did not run on the runner's worker\n");
    err = 1;
  }

  /* NULL restores the plain call. */
  threadrunner_reset();
  if (!threadrunner_spawn())
    return 1;
  if (threadrunner_body != 1) {
    fprintf(stderr, "threadrunner: no runner, the body ran %d time(s)\n",
            threadrunner_body);
    err = 1;
  }
  if (threadrunner_before != 0 || threadrunner_after != 0) {
    fprintf(stderr, "threadrunner: a cleared runner still entered %d time(s)\n",
            threadrunner_before);
    err = 1;
  }
  if (threadrunner_same(threadrunner_body_thread, caller)) {
    fprintf(stderr, "threadrunner: the body ran on the caller's thread\n");
    err = 1;
  }

  /* A tail runs on the worker once the body is over, whether or not the body
     reached its own end. The FTP worker list is released there. */
  threadrunner_reset();
  if (!threadrunner_spawn_body(threadrunner_body_fn, threadrunner_tail_fn))
    return 1;
  if (threadrunner_body != 1 || threadrunner_tail != 1) {
    fprintf(stderr, "threadrunner: body %d time(s) and tail %d, expected 1/1\n",
            threadrunner_body, threadrunner_tail);
    err = 1;
  }
  if (threadrunner_body_at_tail != 1) {
    fprintf(stderr, "threadrunner: the tail ran before the body\n");
    err = 1;
  }
  if (threadrunner_tail_arg != &threadrunner_owner) {
    fprintf(stderr, "threadrunner: the tail got another worker's arg\n");
    err = 1;
  }
  if (hts_worker_faulted()) {
    fprintf(stderr, "threadrunner: a body that finished reads as a fault\n");
    err = 1;
  }

  /* The body jumps out of threadrunner_cut_fn, so only the tail can reap the
     worker. */
  threadrunner_reset();
  if (hts_set_thread_runner(threadrunner_runner) != NULL) {
    fprintf(stderr, "threadrunner: a runner was installed already\n");
    return 1;
  }
  spawned = threadrunner_spawn_body(threadrunner_cut_fn, threadrunner_tail_fn);
  hts_set_thread_runner(NULL);
  if (!spawned)
    return 1;
  /* The runner left normally, so the engine saw a worker whose body stopped
     halfway and nothing else. */
  if (threadrunner_body != 1 || threadrunner_after != 1) {
    fprintf(stderr, "threadrunner: recovery ran the body %d time(s), left %d\n",
            threadrunner_body, threadrunner_after);
    err = 1;
  }
  if (threadrunner_tail != 1 || threadrunner_body_at_tail != 1) {
    fprintf(stderr,
            "threadrunner: a cut-short body ran the tail %d time(s), at %d\n",
            threadrunner_tail, threadrunner_body_at_tail);
    err = 1;
  } else if (!threadrunner_same(threadrunner_tail_thread,
                                threadrunner_body_thread)) {
    fprintf(stderr, "threadrunner: the tail ran off the worker thread\n");
    err = 1;
  }
  if (threadrunner_tail_arg != &threadrunner_owner) {
    fprintf(stderr,
            "threadrunner: a cut-short body gave the tail another arg\n");
    err = 1;
  }

  /* The mirror gives up on it, and says so through the exit status rather than
     reading as a stop the user asked for. */
  if (!hts_worker_faulted()) {
    fprintf(stderr, "threadrunner: a cut-short body raised no fault\n");
    err = 1;
  }
  {
    FILE *const saved_log = opt->log;

    opt->log = NULL; /* the abort logs, and this test's own output is exact */
    opt->state.stop = 0;
    opt->state.exit_xh = 0;
    back_checkmirror(opt);
    if (opt->state.stop != HTS_STOP_ENGINE || opt->state.exit_xh != -1) {
      fprintf(stderr, "threadrunner: the mirror read the fault as stop %d/%d\n",
              opt->state.stop, opt->state.exit_xh);
      err = 1;
    }
    /* a stop the user asked for exits 0, so the fault's verdict outranks it */
    opt->state.stop = HTS_STOP_FINISH;
    opt->state.exit_xh = 1;
    back_check_worker_fault(opt);
    if (opt->state.exit_xh != -1) {
      fprintf(stderr, "threadrunner: a user stop swallowed the fault (%d)\n",
              opt->state.exit_xh);
      err = 1;
    }
    /* but the fault never lowers the stop level a user's cut set */
    opt->state.stop = HTS_STOP_CUT;
    opt->state.exit_xh = 1;
    back_check_worker_fault(opt);
    if (opt->state.stop != HTS_STOP_CUT) {
      fprintf(stderr, "threadrunner: the fault lowered a cut to stop %d\n",
              opt->state.stop);
      err = 1;
    }
    /* a user's Stop with resume keeps a fault already recorded */
    opt->state.stop = 0;
    opt->state.exit_xh = -1;
    (void) hts_request_stop(opt, HTS_TRUE);
    if (opt->state.exit_xh != -1) {
      fprintf(stderr, "threadrunner: a Stop overwrote the fault (%d)\n",
              opt->state.exit_xh);
      err = 1;
    }
    opt->state.stop = 0;
    opt->state.exit_xh = 0;
    hts_worker_fault_clear();
    back_checkmirror(opt);
    if (opt->state.exit_xh != 0) {
      fprintf(stderr,
              "threadrunner: a cleared fault still aborted the mirror\n");
      err = 1;
    }
    opt->log = saved_log;
  }

  /* Round 0 is the only round the cases above ran in, and no mirror uses it:
     each one takes the next round as it starts. */
  hts_worker_fault_clear();
  threadrunner_reset();
  if (hts_set_thread_runner(threadrunner_runner) != NULL) {
    fprintf(stderr, "threadrunner: a runner was installed already\n");
    return 1;
  }
  spawned = threadrunner_spawn_body(threadrunner_cut_fn, threadrunner_tail_fn);
  hts_set_thread_runner(NULL);
  if (!spawned)
    return 1;
  if (!hts_worker_faulted()) {
    fprintf(stderr, "threadrunner: no fault past the first round\n");
    err = 1;
  }
  hts_worker_fault_clear();

  /* A fault raised after its own mirror ended aborts nothing. */
  threadrunner_reset();
  if (hts_set_thread_runner(threadrunner_runner) != NULL) {
    fprintf(stderr, "threadrunner: a runner was installed already\n");
    return 1;
  }
  spawned =
      threadrunner_spawn_body(threadrunner_stale_fn, threadrunner_tail_fn);
  hts_set_thread_runner(NULL);
  if (!spawned)
    return 1;
  if (threadrunner_body != 1 || threadrunner_tail != 1) {
    fprintf(stderr, "threadrunner: the stale round ran %d body and %d tail\n",
            threadrunner_body, threadrunner_tail);
    err = 1;
  }
  if (hts_worker_faulted()) {
    fprintf(stderr, "threadrunner: a fault from a finished mirror was kept\n");
    err = 1;
  }

  return st_verdict("threadrunner self-test", err);
}

static int st_ftpworker(httrackp *opt, int argc, char **argv) {
  const int err = ftp_worker_selftests();

  return st_verdict("ftp-worker-selftest", err);
}

static int st_ftphandoff(httrackp *opt, int argc, char **argv) {
  const int err = ftp_handoff_selftests(opt);

  return st_verdict("ftp-handoff-selftest", err);
}

static int st_waitstopped(httrackp *opt, int argc, char **argv) {
  return st_verdict("wait-stopped-selftest", ftp_wait_stopped_selftests());
}

static int st_ftpscratch(httrackp *opt, int argc, char **argv) {
  return st_verdict("ftp-scratch-selftest", ftp_scratch_selftests(opt));
}

/* #1697: hts_strerror() must own its output. strerror() answers with a buffer
   the next call in that thread reuses and thread exit frees, and POSIX lets it
   be one static shared by every thread. */
#define STRERROR_THREADS 8
#define STRERROR_ROUNDS 20000

/* Every libc names the first four codes, and none names the last four. */
static const int strerror_codes[STRERROR_THREADS] = {
    EACCES, ENOENT, EINVAL, EPERM, 4001, 4002, 4003, 4004};

static char strerror_expected[STRERROR_THREADS][HTS_STRERROR_SIZE];
static htsmutex strerror_lock = HTSMUTEX_INIT;
static int strerror_bad = 0;

static void strerror_thread(void *arg) {
  const int i = *(const int *) arg;
  int bad = 0, round;

  for (round = 0; round < STRERROR_ROUNDS; round++) {
    char buf[HTS_STRERROR_SIZE];

    if (strcmp(hts_strerror(strerror_codes[i], HTS_BUF(buf)),
               strerror_expected[i]) != 0)
      bad++;
  }
  hts_mutexlock(&strerror_lock);
  strerror_bad += bad;
  hts_mutexrelease(&strerror_lock);
}

static int st_strerror(httrackp *opt, int argc, char **argv) {
  static int idx[STRERROR_THREADS];
  char first[HTS_STRERROR_SIZE], second[HTS_STRERROR_SIZE];
  const char *kept;
  int err = 0, i;

  for (i = 0; i < STRERROR_THREADS; i++) {
    const char *const msg =
        hts_strerror(strerror_codes[i], HTS_BUF(strerror_expected[i]));

    if (msg != strerror_expected[i] || *msg == '\0') {
      fprintf(stderr, "strerror: code %d gave no message of its own\n",
              strerror_codes[i]);
      err = 1;
    }
  }

  /* Two messages must coexist. Use the named codes at index 0 and 1, because
     musl prints every unknown code alike. */
  kept = hts_strerror(strerror_codes[0], HTS_BUF(first));
  (void) hts_strerror(strerror_codes[1], HTS_BUF(second));
  if (strcmp(kept, strerror_expected[0]) != 0) {
    fprintf(stderr,
            "strerror: the next call changed an earlier message to \"%s\"\n",
            kept);
    err = 1;
  }
  if (strcmp(first, second) == 0) {
    fprintf(stderr, "strerror: two different codes gave one message \"%s\"\n",
            first);
    err = 1;
  }

  /* Every capacity fills, terminates, and writes nothing past its end. The
     bytes above it are poisoned non-zero, so a stray NUL shows up too. */
  {
    static const size_t sizes[] = {1, 2, 4, 20};

    struct {
      char dst[20];
      char tail[8];
    } s;

    char ref[sizeof(s)];
    size_t k;

    memset(ref, '#', sizeof(ref));
    for (k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
      const size_t cap = sizes[k];

      memset(&s, '#', sizeof(s));
      if (hts_strerror(EACCES, hts_buf_at(s.dst, cap)) != s.dst ||
          memchr(s.dst, '\0', cap) == NULL || (cap > 1 && s.dst[0] == '\0')) {
        fprintf(stderr, "strerror: capacity %d was not filled and terminated\n",
                (int) cap);
        err = 1;
      }
      if (memcmp((const char *) &s + cap, ref, sizeof(s) - cap) != 0) {
        fprintf(stderr, "strerror: capacity %d wrote past its end\n",
                (int) cap);
        err = 1;
      }
    }
  }

#if !HTS_STRERROR_REENTRANT
  printf("strerror: this build kept plain strerror(), so the concurrent phase "
         "below proves nothing here\n");
#endif
  for (i = 0; i < STRERROR_THREADS; i++) {
    idx[i] = i;
    if (hts_newthread_checked(strerror_thread, &idx[i]) != 0) {
      fprintf(stderr, "strerror: cannot spawn\n");
      return 1;
    }
  }
  htsthread_wait();
  if (strerror_bad != 0) {
    fprintf(stderr, "strerror: %d/%d concurrent messages were wrong\n",
            strerror_bad, STRERROR_THREADS * STRERROR_ROUNDS);
    err = 1;
  }

  return st_verdict("strerror self-test", err);
}

/* hts_mutexlock() builds a lock on first use, so threads meet an empty slot. */
#define MUTEXLAZY_THREADS 8
#define MUTEXLAZY_LOCKS 64
#define MUTEXLAZY_ROUNDS 40

/* Never initialized here: the first pass of every thread is what races. */
static htsmutex mutexlazy_lock[MUTEXLAZY_LOCKS];

/* Bumped under the lock, so a plain int is what proves the lock excluded. */
static int mutexlazy_count[MUTEXLAZY_LOCKS];

static void mutexlazy_thread(void *arg) {
  int round, i;

  (void) arg;
  for (round = 0; round < MUTEXLAZY_ROUNDS; round++) {
    for (i = 0; i < MUTEXLAZY_LOCKS; i++) {
      hts_mutexlock(&mutexlazy_lock[i]);
      mutexlazy_count[i]++;
      hts_mutexrelease(&mutexlazy_lock[i]);
    }
  }
}

/* The ordering half only shows where loads are reordered: arm64, or any build
   under ThreadSanitizer. What it pins everywhere is that the race yields one
   working lock. */
static int st_mutexlazyinit(httrackp *opt, int argc, char **argv) {
  const int want = MUTEXLAZY_THREADS * MUTEXLAZY_ROUNDS;
  int err = 0;
  int i;

  for (i = 0; i < MUTEXLAZY_THREADS; i++) {
    if (hts_newthread_checked(mutexlazy_thread, NULL) != 0) {
      fprintf(stderr, "mutexlazyinit: cannot spawn\n");
      return 1;
    }
  }
  htsthread_wait();

  for (i = 0; i < MUTEXLAZY_LOCKS; i++) {
    if (mutexlazy_lock[i] == HTSMUTEX_INIT) {
      fprintf(stderr, "mutexlazyinit: lock %d was never built\n", i);
      err = 1;
    } else if (mutexlazy_count[i] != want) {
      fprintf(stderr, "mutexlazyinit: lock %d counted %d of %d\n", i,
              mutexlazy_count[i], want);
      err = 1;
    }
    hts_mutexfree(&mutexlazy_lock[i]);
    if (mutexlazy_lock[i] != HTSMUTEX_INIT) {
      fprintf(stderr, "mutexlazyinit: lock %d survived the free\n", i);
      err = 1;
    }
    mutexlazy_count[i] = 0;
  }

  return st_verdict("mutexlazyinit self-test", err);
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

/* host_ban() must never end an FTP slot, which its worker thread is still
 * writing. */
#define ST_HOSTBAN_HOST "ftp.example.invalid"
#define ST_HOSTBAN_POISON 4242

static void st_hostban_slot(struct_back *sback, int p, int status,
                            const char *adr) {
  lien_back *const back = &sback->lnk[p];

  back->status = status;
  back->timeout = -1;
  back->rateout = -1;
  back->stop_ftp = HTS_FALSE;
  back->r.soc = INVALID_SOCKET; /* or host_ban() would deletehttp() fd 0 */
  /* open, so a wrong teardown is caught by the fclose it performs */
  back->r.fp = tmpfile();
  assertf(back->r.fp != NULL);
  back->r.statuscode = ST_HOSTBAN_POISON;
  strcpybuff(back->r.msg, "untouched");
  strcpybuff(back->url_adr, adr);
  strcpybuff(back->url_fil, "/pub/big.iso");
}

static int st_hostban(httrackp *opt, int argc, char **argv) {
  enum { SLOT_FTP = 0, SLOT_HTTP, SLOTS };

  struct_back *sback;
  cache_back cache;
  char **filters = NULL;
  int filptr = 0;
  int err = 0;

  memset(&cache, 0, sizeof(cache));
  opt->maxfilter = 128;
  if (filters_init(&filters, opt->maxfilter, 0) == 0) {
    fprintf(stderr, "hostban: cannot allocate filters\n");
    return 77;
  }
  filters_bind(opt, &filters, &filptr);
  sback = back_new(opt, SLOTS);
  if (sback == NULL) {
    fprintf(stderr, "hostban: cannot allocate the backing table\n");
    return 77;
  }
  /* An FTP slot's url_adr carries its scheme (htsback.c, on "ftp://"), an
     http one does not, and host_ban() is handed a bare host. */
  st_hostban_slot(sback, SLOT_FTP, STATUS_FTP_TRANSFER,
                  "ftp://" ST_HOSTBAN_HOST);
  st_hostban_slot(sback, SLOT_HTTP, STATUS_TRANSFER, ST_HOSTBAN_HOST);

  host_ban(opt, &cache, 0, sback, ST_HOSTBAN_HOST);
  /* a '*' of a crawled host name bans that byte, not every host */
  host_ban(opt, &cache, 0, sback, "st*r.example.invalid");
  if (filptr != 2 || strcmp(filters[1], "-st*(\\*)r.example.invalid/*") != 0) {
    fprintf(stderr, "hostban: %d rules, the last '%s'\n", filptr,
            filters[filptr - 1]);
    err++;
  }

  /* The worker's slot keeps its poison and its open file. */
  if (sback->lnk[SLOT_FTP].status != STATUS_FTP_TRANSFER) {
    fprintf(stderr, "hostban: the worker's slot went to status %d\n",
            sback->lnk[SLOT_FTP].status);
    err++;
  }
  if (sback->lnk[SLOT_FTP].r.fp == NULL) {
    fprintf(stderr, "hostban: the worker's file was closed under it\n");
    err++;
  }
  if (sback->lnk[SLOT_FTP].r.statuscode != ST_HOSTBAN_POISON ||
      strcmp(sback->lnk[SLOT_FTP].r.msg, "untouched") != 0) {
    fprintf(stderr, "hostban: the worker's slot was rewritten as %d '%s'\n",
            sback->lnk[SLOT_FTP].r.statuscode, sback->lnk[SLOT_FTP].r.msg);
    err++;
  }
  /* Control: an http slot of the same host IS ended. */
  if (sback->lnk[SLOT_HTTP].status != STATUS_READY) {
    fprintf(stderr, "hostban: the http slot was left at status %d\n",
            sback->lnk[SLOT_HTTP].status);
    err++;
  }
  if (sback->lnk[SLOT_HTTP].r.fp != NULL) {
    fprintf(stderr, "hostban: the http slot's file was left open\n");
    err++;
  }
  if (strcmp(sback->lnk[SLOT_HTTP].r.msg, "Link Cancelled by host control") !=
      0) {
    fprintf(stderr, "hostban: the http slot reads '%s'\n",
            sback->lnk[SLOT_HTTP].r.msg);
    err++;
  }

  if (sback->lnk[SLOT_FTP].r.fp != NULL) {
    fclose(sback->lnk[SLOT_FTP].r.fp);
    sback->lnk[SLOT_FTP].r.fp = NULL;
  }
  back_free(&sback);
  freet(filters[0]);
  freet(filters);
  return st_verdict("hostban self-test", err);
}

/* host_ban() cancels every link of the host, whatever its address length. */
#define ST_HOSTBAN_LONG 1100

static char *st_hostban_long(const char *prefix, char fill,
                             const char *suffix) {
  const size_t lp = strlen(prefix), ls = strlen(suffix);
  char *const s = malloct(lp + ST_HOSTBAN_LONG + ls + 1);

  assertf(s != NULL);
  memcpy(s, prefix, lp);
  memset(s + lp, fill, ST_HOSTBAN_LONG);
  memcpy(s + lp + ST_HOSTBAN_LONG, suffix, ls + 1);
  return s;
}

static int st_hostbanlinks(httrackp *opt, int argc, char **argv) {
  enum {
    LNK_SHORT = 0,
    LNK_LONGLOGIN,
    LNK_LONGHOST,
    LNK_OTHER,
    LNK_OTHERLONGHOST,
    LINKS
  };

  static const int banned[LINKS] = {1, 1, 1, 0, 0};
  FILE *const saved_log = opt->log;
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  char **filters = NULL;
  int filptr = 0;
  int err = 0;
  int i;
  char *login = st_hostban_long("user:", 'p', "@" ST_HOSTBAN_HOST);
  char *longhost = st_hostban_long("", 'h', ".example.invalid");
  char *otherlong = st_hostban_long("", 'o', ".example.invalid");
  const char *const adr[LINKS] = {ST_HOSTBAN_HOST, login, longhost,
                                  "other.example.invalid", otherlong};

  opt->log = NULL;
  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &sback, &hash, HTS_TRUE);
  opt->maxfilter = 128;
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  filters_bind(opt, &filters, &filptr);
  for (i = 0; i < LINKS; i++)
    assertf(hts_record_link(opt, adr[i], "/a.html", "/p/a.html", "", "", NULL));

  host_ban(opt, &cache, 0, sback, ST_HOSTBAN_HOST);
  /* a host of 1020+ bytes, banned by its own name */
  host_ban(opt, &cache, 0, sback, longhost);

  for (i = 0; i < LINKS; i++) {
    if ((opt->liens[i]->pass2 == -1) != banned[i]) {
      fprintf(stderr, "hostbanlinks: link %d (adr length %d) %s\n", i,
              (int) strlen(adr[i]),
              banned[i] ? "was left valid" : "was cancelled");
      err++;
    }
  }

  opt->log = saved_log;
  freet(filters[0]);
  freet(filters);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  freet(otherlong);
  freet(longhost);
  freet(login);
  return st_verdict("hostbanlinks self-test", err);
}

/* Does a ban of host hold the update purge, with cache as the previous index?
 */
static hts_boolean st_hostban_holds_purge(httrackp *opt, cache_back *cache,
                                          struct_back *sback,
                                          const char *host) {
  opt->links_unqueued = HTS_FALSE;
  host_ban(opt, cache, 0, sback, host);
  return !hts_purge_deletes(opt);
}

/* A ban leaves the host's pages out of new.lst, so an update must not purge
   them when the previous mirror holds that host, and only then. */
static int st_hostbanpurge(httrackp *opt, int argc, char **argv) {
  static const char *const keys[] = {
      "https://user:pass@FTP.example.invalid/a.html",
      "other.example.invalid/hidden.example.invalid/b.html",
      "port.example.invalid:8080/c.html",
      "longer.example.invalid.test/d.html",
  };

  static const struct {
    const char *host;
    hts_boolean held;
  } cases[] = {
      {ST_HOSTBAN_HOST, HTS_TRUE},
      {"other.example.invalid", HTS_TRUE},
      {"port.example.invalid:8080", HTS_TRUE},
      {"port.example.invalid", HTS_FALSE},
      {"hidden.example.invalid", HTS_FALSE},
      {"longer.example.invalid", HTS_FALSE},
      {"example.invalid", HTS_FALSE},
      {"never.example.invalid", HTS_FALSE},
  };

  FILE *const saved_log = opt->log;
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  char **filters = NULL;
  int filptr = 0;
  int err = 0;
  size_t i;

  opt->log = NULL;
  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &sback, &hash, HTS_TRUE);
  opt->maxfilter = 128;
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  filters_bind(opt, &filters, &filptr);
  opt->delete_old = 1;
  opt->getmode = HTS_GETMODE_HTML | HTS_GETMODE_NONHTML;

  /* control: the purge runs when nothing was banned */
  opt->links_unqueued = HTS_FALSE;
  if (!hts_purge_deletes(opt)) {
    fprintf(stderr, "hostbanpurge: the purge is off before any ban\n");
    err++;
  }
  /* no index to look into, then an empty one: keep the files */
  if (!st_hostban_holds_purge(opt, &cache, sback, "never.example.invalid")) {
    fprintf(stderr, "hostbanpurge: no index, yet the purge ran\n");
    err++;
  }
  cache.hashtable = coucal_new(0);
  assertf(cache.hashtable != NULL);
  if (!st_hostban_holds_purge(opt, &cache, sback, "never.example.invalid")) {
    fprintf(stderr, "hostbanpurge: an empty index, yet the purge ran\n");
    err++;
  }
  for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
    coucal_add(cache.hashtable, keys[i], (intptr_t) i);
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    if (st_hostban_holds_purge(opt, &cache, sback, cases[i].host) !=
        cases[i].held) {
      fprintf(stderr, "hostbanpurge: a ban of %s %s the purge\n", cases[i].host,
              cases[i].held ? "let through" : "held");
      err++;
    }
  }

  opt->links_unqueued = HTS_FALSE;
  opt->log = saved_log;
  freet(filters[0]);
  freet(filters);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return st_verdict("hostbanpurge self-test", err);
}

/* The clock starts just before a wall-clock second ends, so a whole-second
   -E count would stop 200ms in. */
static int st_maxtime(httrackp *opt, int argc, char **argv) {
  FILE *const saved_log = opt->log;
  int err = 0;
  int tries;
  TStamp t0 = 0, elapsed = 0;

  opt->log = NULL; /* the stop logs, and this test's own output is exact */
  opt->maxtime = 1;
  /* A starved host can oversleep past the cap, so retry. The window is timed
     here, never through the clock under test. */
  for (tries = 0; tries < 5; tries++) {
    while (mtime_local() % 1000 < 850 || mtime_local() % 1000 >= 900)
      Sleep(5);
    hts_mirror_clock_start();
    t0 = mtime_monotonic();
    Sleep(200);
    opt->state.stop = 0;
    back_checkmirror(opt);
    elapsed = mtime_monotonic() - t0;
    if (elapsed < 1000)
      break;
  }
  if (opt->state.stop && elapsed < 1000) {
    fprintf(stderr, "maxtime: -E1 stopped %d ms in\n", (int) elapsed);
    err = 1;
  }
  while (mtime_monotonic() - t0 < 1000)
    Sleep(10);
  back_checkmirror(opt);
  if (!opt->state.stop) {
    fprintf(stderr, "maxtime: -E1 had not stopped %d ms in\n",
            (int) (mtime_monotonic() - t0));
    err = 1;
  }
  opt->state.stop = 0;
  opt->maxtime = 0;
  opt->log = saved_log;
  return st_verdict("maxtime self-test", err);
}

/* A disk-full abort logs its line and stops the mirror. */
static int st_iofatal(httrackp *opt, int argc, char **argv) {
  FILE *const saved_log = opt->log;
  int err = 0;

  if (argc < 1) {
    fprintf(stderr, "iofatal: needs a log file\n");
    return 1;
  }
  opt->log = fopen(argv[0], "wb");
  if (opt->log == NULL) {
    opt->log = saved_log;
    fprintf(stderr, "iofatal: cannot open %s\n", argv[0]);
    return 1;
  }
  hts_store_release_int(&opt->state.exit_xh, 0);
  hts_io_fatal_abort(opt);
  fclose(opt->log);
  opt->log = saved_log;
  if (hts_load_acquire_int(&opt->state.exit_xh) != -1) {
    fprintf(stderr, "iofatal: the mirror was not stopped\n");
    err = 1;
  }
  return st_verdict("iofatal self-test", err);
}

/* Make slot i one back_clean() finalizes and frees: READY, on disk, not HTML.
 */
static void st_busy_finalizable(lien_back *slot, int i) {
  slot->status = STATUS_READY;
  slot->finalized = 1;
  slot->locked = 0;
  slot->testmode = 0;
  slot->early_add = 0;
  slot->r.is_write = 1;
  slot->r.statuscode = HTTP_OK;
  slot->r.size = 0;
  slot->r.keep_alive = 0;
  strcpybuff(slot->r.contenttype, "image/png");
  snprintf(slot->url_fil, sizeof(slot->url_fil), "/busy%d.png", i);
  snprintf(slot->url_sav, sizeof(slot->url_sav), "busyslots-none/%d.png", i);
}

/* Which live slot holds adr/fil, found by a scan of every slot? */
static int st_busy_rescan_index(const struct_back *sback, const char *adr,
                                const char *fil) {
  int i;

  for (i = 0; i < sback->count; i++) {
    const lien_back *const slot = &sback->lnk[i];

    if (slot->status >= 0 && strcmp(slot->url_adr, adr) == 0 &&
        strcmp(slot->url_fil, fil) == 0)
      return i;
  }
  return -1;
}

/* The busy bitmap covers every slot in use through each status change, and
   back_wait() still reaches a slot past a bitmap word boundary. */
static int st_busyslots(httrackp *opt, int argc, char **argv) {
  /* three bitmap words, with slots on both sides of each boundary */
  enum { SLOTS = 130 };

  static const int probe[] = {0, 1, 63, 64, 65, 127, 128, SLOTS - 1};
  const int nprobe = (int) (sizeof(probe) / sizeof(probe[0]));
  struct_back *sback = back_new(opt, SLOTS);
  cache_back cache;
  hash_struct hash;
  htsblk r;
  int err = 0;
  int i, k, round;

  if (sback == NULL)
    return 77;
  opt->maxtime = 0;
  opt->maxsite = 0;
  opt->timeout = 0;
  opt->state.stop = 0;
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  memset(&r, 0, sizeof(r));
  r.soc = INVALID_SOCKET;
  /* back_clean() looks a finalized slot up on the heap */
  hash_init(opt, &hash, opt->urlhack);
  opt->hash = &hash;

  ST_CHECK(err, back_busy_consistent(sback, HTS_FALSE));
  back_clean(opt, &cache, sback);
  ST_CHECK(err, back_busy_consistent(sback, HTS_TRUE));
  ST_CHECK(err, back_available(sback) == SLOTS);

  for (round = 0; round < 4 && !err; round++) {
    /* take every slot, by search or by attach, then free the probes */
    for (i = 0; i < SLOTS; i++) {
      if ((i + round) % 2 == 0) {
        const int p = back_search_quick(sback);

        ST_CHECK(err, p == i);
        sback->lnk[p].status = STATUS_WAIT_HEADERS;
      } else {
        back_slot_attach(sback, i, STATUS_CONNECTING, &r, "example.com", "/");
      }
      ST_CHECK(err, back_busy_consistent(sback, HTS_FALSE));
    }
    ST_CHECK(err, back_search_quick(sback) == -1);
    ST_CHECK(err, back_available(sback) == 0);
    for (i = 0; i < SLOTS; i++)
      back_clear_entry(&sback->lnk[i]);
    /* freed slots keep their bit until the next prune, and count as free */
    ST_CHECK(err, back_available(sback) == SLOTS);
    back_clean(opt, &cache, sback);
    ST_CHECK(err, back_busy_consistent(sback, HTS_TRUE));
    ST_CHECK(err, back_available(sback) == SLOTS);
    ST_CHECK(err, back_nsoc(sback) == 0);

    /* receiving slots with no socket: back_wait() must end each one */
    for (k = 0; k < nprobe; k++) {
      back_slot_attach(sback, probe[k], STATUS_TRANSFER, &r, "example.com",
                       "/");
    }
    ST_CHECK(err, back_busy_consistent(sback, HTS_FALSE));
    ST_CHECK(err, back_nsoc(sback) == nprobe);
    ST_CHECK(err, back_available(sback) == SLOTS - nprobe);
    back_wait(sback, opt, &cache, 0);
    for (k = 0; k < nprobe; k++)
      ST_CHECK(err, sback->lnk[probe[k]].status == STATUS_READY);
    ST_CHECK(err, back_busy_consistent(sback, HTS_FALSE));
    for (k = 0; k < nprobe; k++)
      st_busy_finalizable(&sback->lnk[probe[k]], probe[k]);
    back_clean(opt, &cache, sback);
    ST_CHECK(err, back_available(sback) == SLOTS);
    ST_CHECK(err, back_busy_consistent(sback, HTS_TRUE));

    /* past an empty first word, the scan lands on the first slot of the next */
    back_slot_attach(sback, 64, STATUS_TRANSFER, &r, "example.com", "/");
    back_slot_attach(sback, 128, STATUS_TRANSFER, &r, "example.com", "/");
    ST_CHECK(err, back_nsoc(sback) == 2);
    back_clear_entry(&sback->lnk[64]);
    back_clear_entry(&sback->lnk[128]);
    back_clean(opt, &cache, sback);
  }

  /* Each scan below must reach the last slot and the last bitmap word. */
  if (!err) {
    char fil[32];
    const int maxsoc = opt->maxsoc;
    const int background = HTS_STAT.stat_background;

    /* back_index_peek() finds every live slot, as a full rescan does */
    for (k = 0; k < nprobe; k++) {
      snprintf(fil, sizeof(fil), "/p%d", probe[k]);
      back_slot_attach(sback, probe[k], STATUS_TRANSFER, &r, "example.com",
                       fil);
    }
    for (k = 0; k < nprobe; k++) {
      snprintf(fil, sizeof(fil), "/p%d", probe[k]);
      ST_CHECK(err,
               back_index_peek(opt, sback, "example.com", fil, "") == probe[k]);
      ST_CHECK(err,
               st_busy_rescan_index(sback, "example.com", fil) == probe[k]);
    }
    ST_CHECK(err,
             back_index_peek(opt, sback, "example.com", "/none", "") == -1);

    /* back_wait() times out each expired connect, and arms that check from
       the last slot alone */
    for (k = 0; k < nprobe; k++) {
      lien_back *const slot = &sback->lnk[probe[k]];

      slot->status = STATUS_CONNECTING;
      slot->timeout = probe[k] == SLOTS - 1 ? 1 : -1;
      sback->connect_fallback[probe[k]].timeout_since =
          hts_mono_add_ms(hts_mono_now(), -10000);
    }
    back_wait(sback, opt, &cache, 0);
    for (k = 0; k < nprobe; k++) {
      ST_CHECK(err,
               sback->lnk[probe[k]].status ==
                   (probe[k] == SLOTS - 1 ? STATUS_READY : STATUS_CONNECTING));
      sback->lnk[probe[k]].timeout = 1;
    }
    back_wait(sback, opt, &cache, 0);
    for (k = 0; k < nprobe; k++) {
      ST_CHECK(err, sback->lnk[probe[k]].status == STATUS_READY);
      ST_CHECK(err, sback->lnk[probe[k]].r.statuscode == STATUSCODE_TIMEOUT);
    }

    /* back_clean() finalizes every finished slot */
    for (k = 0; k < nprobe; k++)
      st_busy_finalizable(&sback->lnk[probe[k]], probe[k]);
    back_clean(opt, &cache, sback);
    ST_CHECK(err, HTS_STAT.stat_background == background + nprobe);
    ST_CHECK(err, back_available(sback) == SLOTS);
    ST_CHECK(err, back_busy_consistent(sback, HTS_TRUE));

    /* back_clean() ends every keep-alive slot with no connection */
    opt->maxsoc = 0;
    for (k = 0; k < nprobe; k++) {
      back_slot_attach(sback, probe[k], STATUS_ALIVE, &r, "example.com", "/");
      sback->lnk[probe[k]].finalized = 1; /* nothing to store */
    }
    back_clean(opt, &cache, sback);
    ST_CHECK(err, back_available(sback) == SLOTS);

    /* back_clean() closes the connection of every ready slot */
    for (k = 0; k < nprobe; k++) {
      htsblk live = r;

      live.soc = (T_SOC) socket(AF_INET, SOCK_STREAM, 0);
      ST_CHECK(err, live.soc != INVALID_SOCKET);
      back_slot_attach(sback, probe[k], STATUS_READY, &live, "example.com",
                       "/");
    }
    back_clean(opt, &cache, sback);
    for (k = 0; k < nprobe; k++) {
      ST_CHECK(err, sback->lnk[probe[k]].status == STATUS_READY);
      ST_CHECK(err, sback->lnk[probe[k]].r.soc == INVALID_SOCKET);
      st_busy_finalizable(&sback->lnk[probe[k]], probe[k]);
    }
    back_clean(opt, &cache, sback);
    ST_CHECK(err, back_available(sback) == SLOTS);

    /* Past -c2, back_clean() drops keep-alive slots, here only the last two,
       until two connections are left: back_nsoc_overall() must count all
       four, and the cull must reach the last slot. */
    opt->maxsoc = 2;
    back_slot_attach(sback, 0, STATUS_TRANSFER, &r, "example.com", "/");
    back_slot_attach(sback, 64, STATUS_TRANSFER, &r, "example.com", "/");
    for (i = SLOTS - 2; i < SLOTS; i++) {
      htsblk live = r;
      lien_back *const slot = &sback->lnk[i];

      live.soc = (T_SOC) socket(AF_INET, SOCK_STREAM, 0);
      ST_CHECK(err, live.soc != INVALID_SOCKET);
      live.keep_alive = 1;
      live.keep_alive_max = 10;
      live.keep_alive_t = 1000;
      back_slot_attach(sback, i, STATUS_ALIVE, &live, "example.com", "/");
      slot->ka_time_start = time_local();
      slot->finalized = 1;
    }
    back_clean(opt, &cache, sback);
    ST_CHECK(err, sback->lnk[SLOTS - 2].status == STATUS_FREE);
    ST_CHECK(err, sback->lnk[SLOTS - 1].status == STATUS_FREE);
    ST_CHECK(err, back_nsoc(sback) == 2);
    st_busy_finalizable(&sback->lnk[0], 0);
    st_busy_finalizable(&sback->lnk[64], 64);
    back_clean(opt, &cache, sback);
    ST_CHECK(err, back_available(sback) == SLOTS);
    ST_CHECK(err, back_busy_consistent(sback, HTS_TRUE));
    opt->maxsoc = maxsoc;
  }
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  printf("busyslots self-test: %s\n", err ? "FAILED" : "OK");
  return err ? 1 : 0;
}

/* Attach slot p, with file and save name derived from p. */
static lien_back *st_busyscans_attach(struct_back *sback, int p, int status,
                                      const htsblk *r) {
  char fil[32];

  snprintf(fil, sizeof(fil), "/s%d.html", p);
  back_slot_attach(sback, p, status, r, "example.com", fil);
  snprintf(sback->lnk[p].url_sav, sizeof(sback->lnk[p].url_sav),
           "busyscans/s%d.html", p);
  return &sback->lnk[p];
}

/* Free every slot and prune the bitmap. */
static void st_busyscans_reset(httrackp *opt, cache_back *cache,
                               struct_back *sback) {
  int i;

  for (i = 0; i < sback->count; i++)
    back_clear_entry(&sback->lnk[i]);
  back_clean(opt, cache, sback);
}

/* Attach a keep-alive slot for host, still within its keep-alive time. */
static lien_back *st_busyscans_idle(struct_back *sback, int p, const char *host,
                                    const htsblk *r) {
  lien_back *const slot = st_busyscans_attach(sback, p, STATUS_ALIVE, r);

  strcpybuff(slot->url_adr, host);
  slot->r.keep_alive_t = 1000;
  slot->ka_time_start = time_local();
  return slot;
}

/* -#test=busyscans <dir>: every scan the busy bitmap drives reaches each slot
   in use, through the last slot and the last bitmap word. */
static int st_busyscans(httrackp *opt, int argc, char **argv) {
  /* three bitmap words, with slots on both sides of each boundary */
  enum { SLOTS = 130 };

  /* a busy slot outside probe[] that each scan must skip by its status */
  enum { BYSTANDER = 2 };

  static const int probe[] = {0, 1, 63, 64, 65, 127, 128, SLOTS - 1};
  const int nprobe = (int) (sizeof(probe) / sizeof(probe[0]));
  static char body[] = "x";
  char base[HTS_URLMAXSIZE];
  char host[32];
  struct_back *sback;
  cache_back cache;
  hash_struct hash;
  htsblk r;
  LLint want = 0;
  int err = 0;
  int i, k;

  if (argc < 1)
    return 1;
  snprintf(base, sizeof(base), "%s/", argv[0]);
  StringCopy(opt->path_html_utf8, base);
  sback = back_new(opt, SLOTS);
  if (sback == NULL)
    return 77;
  opt->maxtime = 0;
  opt->maxsite = 0;
  opt->timeout = 0;
  opt->state.stop = 0;
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  memset(&r, 0, sizeof(r));
  r.soc = INVALID_SOCKET;
  hash_init(opt, &hash, opt->urlhack);
  opt->hash = &hash;

  /* back_done_incache(), back_incache() and back_transferred() add up every
     slot, each weighted by its index so a missed one shows */
  for (k = 0; k < nprobe; k++) {
    lien_back *const slot =
        st_busyscans_attach(sback, probe[k], STATUS_READY, &r);

    slot->r.adr = body;
    slot->r.size = probe[k] + 1;
    want += probe[k] + 1;
  }
  ST_CHECK(err, back_done_incache(sback) == nprobe);
  ST_CHECK(err, back_incache(sback) == want);
  ST_CHECK(err, back_transferred(0, sback) == 0);
  for (k = 0; k < nprobe; k++)
    sback->lnk[probe[k]].status = STATUS_TRANSFER;
  ST_CHECK(err, back_done_incache(sback) == 0);
  ST_CHECK(err, back_transferred(0, sback) == want);
  for (k = 0; k < nprobe; k++)
    sback->lnk[probe[k]].r.adr = NULL;
  ST_CHECK(err, back_incache(sback) == 0);
  st_busyscans_reset(opt, &cache, sback);

  /* back_searchlive() finds the keep-alive slot of each host */
  for (k = 0; k < nprobe; k++) {
    snprintf(host, sizeof(host), "h%d.example", probe[k]);
    (void) st_busyscans_idle(sback, probe[k], host, &r);
  }
  st_busyscans_idle(sback, BYSTANDER, "h63.example", &r)->status =
      STATUS_TRANSFER;
  for (k = 0; k < nprobe; k++) {
    snprintf(host, sizeof(host), "h%d.example", probe[k]);
    ST_CHECK(err, back_searchlive(opt, sback, host) == probe[k]);
  }
  ST_CHECK(err, back_searchlive(opt, sback, "none.example") == -1);
  st_busyscans_reset(opt, &cache, sback);

  /* back_clean() spools every finished page it may not finalize */
  for (k = 0; k < nprobe; k++) {
    (void) st_busyscans_attach(sback, probe[k], STATUS_READY, &r);
  }
  back_clean(opt, &cache, sback);
  ST_CHECK(err, coucal_nitems(sback->ready) == (size_t) nprobe);
  ST_CHECK(err, back_done_incache(sback) == nprobe);

  /* When every slot is busy, back_index() takes the keep-alive slot at the end
   */
  for (i = 0; i < SLOTS - 1; i++) {
    ST_CHECK(err, back_search_quick(sback) == i);
    sback->lnk[i].status = STATUS_WAIT_HEADERS;
  }
  st_busyscans_attach(sback, SLOTS - 1, STATUS_ALIVE, &r);
  ST_CHECK(err, back_index(opt, sback, "example.com", "/s0.html",
                           "busyscans/s0.html") == SLOTS - 1);
  st_busyscans_reset(opt, &cache, sback);

  /* a second user stop aborts every transfer */
  for (k = 0; k < nprobe; k++)
    st_busyscans_attach(sback, probe[k], STATUS_TRANSFER, &r);
  st_busyscans_attach(sback, BYSTANDER, STATUS_READY, &r)->locked = 1;
  hts_request_stop(opt, 0);
  hts_request_stop(opt, 0);
  back_wait(sback, opt, &cache, 0);
  opt->state.stop = 0;
  for (k = 0; k < nprobe; k++)
    ST_CHECK(err,
             strcmp(sback->lnk[probe[k]].r.msg, "mirror stopped by user") == 0);
  ST_CHECK(err, sback->lnk[BYSTANDER].r.msg[0] == '\0');
  st_busyscans_reset(opt, &cache, sback);

  /* a size cap past its grace aborts every transfer */
  {
    const LLint recv_was = hts_stat_recv_get();

    for (k = 0; k < nprobe; k++)
      st_busyscans_attach(sback, probe[k], STATUS_TRANSFER, &r);
    st_busyscans_attach(sback, BYSTANDER, STATUS_READY, &r)->locked = 1;
    opt->maxsite = 1000;
    hts_stat_recv_set(100000);
    back_wait(sback, opt, &cache, 0);
    opt->maxsite = 0;
    hts_stat_recv_set(recv_was);
    opt->state.stop = 0;
    for (k = 0; k < nprobe; k++)
      ST_CHECK(err,
               strcmp(sback->lnk[probe[k]].r.msg, "Mirror Size Limit") == 0);
    ST_CHECK(err, sback->lnk[BYSTANDER].r.msg[0] == '\0');
    st_busyscans_reset(opt, &cache, sback);
  }

  /* back_delete_all() sees a partial still being written in the last slot */
  {
    lien_back *const slot =
        st_busyscans_attach(sback, SLOTS - 1, STATUS_TRANSFER, &r);

    slot->r.is_write = 1;
    opt->abort_left_partial = HTS_FALSE;
    back_delete_all(opt, &cache, sback);
    ST_CHECK(err, opt->abort_left_partial);
    opt->abort_left_partial = HTS_FALSE;
  }
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  printf("busyscans self-test: %s\n", err ? "FAILED" : "OK");
  return err ? 1 : 0;
}

/* Plant a placeholder, rename the slot over it, and report whether it went. */
static hts_boolean stale_removed(httrackp *opt, lien_back *back,
                                 const char *dir) {
  char final[HTS_URLMAXSIZE];
  FILE *const fp = FOPEN(back->url_sav, "wb");

  assertf(fp != NULL);
  (void) fclose(fp);
  snprintf(final, sizeof(final), "%s/p.html", dir);
  back_delayed_drop_stale(opt, back, final);
  return !fexist_utf8(back->url_sav);
}

/* -#test=delayedstale <dir>: a placeholder an earlier run may have left is
   removed, and only a new tree with an unfinalized slot skips the unlink. */
static int st_delayedstale(httrackp *opt, int argc, char **argv) {
  char path[HTS_URLMAXSIZE];
  lien_back *back = calloct(1, sizeof(lien_back));
  int err = 0;

  assertf(argc >= 1 && back != NULL);
  errno = ENOENT;
  ST_CHECK(err, !hts_path_absent(argv[0]));
  snprintf(path, sizeof(path), "%s/", argv[0]);
  ST_CHECK(err, !hts_path_absent(path));
  ST_CHECK(err, !hts_path_absent(""));
  snprintf(path, sizeof(path), "%s/none/", argv[0]);
  ST_CHECK(err, hts_path_absent(path));
  snprintf(path, sizeof(path), "%s/none", argv[0]);
  ST_CHECK(err, hts_path_absent(path));
#ifndef _WIN32
  /* ENOTDIR is a doubt, not an absence (Windows answers ENOENT) */
  snprintf(path, sizeof(path), "%s/reg", argv[0]);
  FILE *const fp = FOPEN(path, "wb");
  assertf(fp != NULL);
  (void) fclose(fp);
  snprintf(path, sizeof(path), "%s/reg/sub", argv[0]);
  ST_CHECK(err, !hts_path_absent(path));
#endif

  snprintf(back->url_sav, sizeof(back->url_sav), "%s/p.html.3.delayed",
           argv[0]);
  opt->html_tree_new = HTS_FALSE;
  ST_CHECK(err, stale_removed(opt, back, argv[0]));
  back->finalized = 1;
  opt->html_tree_new = HTS_TRUE;
  ST_CHECK(err, stale_removed(opt, back, argv[0]));
  back->finalized = 0;
  ST_CHECK(err, !stale_removed(opt, back, argv[0]));
  opt->html_tree_new = HTS_FALSE;
  (void) UNLINK(back->url_sav);
  freet(back);
  printf("delayedstale self-test: %s\n", err ? "FAILED" : "OK");
  return err ? 1 : 0;
}

/* -#test=delayedsettled: only a finished, empty slot counts as settled. */
static int st_delayedsettled(httrackp *opt, int argc, char **argv) {
  enum { SLOTS = 8, LIVE = 5 };

  static const int busy[] = {
      STATUS_ALIVE,        STATUS_FREE,       STATUS_TRANSFER,
      STATUS_CHUNK_CR,     STATUS_CHUNK_WAIT, STATUS_WAIT_HEADERS,
      STATUS_CONNECTING,   STATUS_WAIT_DNS,   STATUS_SSL_WAIT_HANDSHAKE,
      STATUS_FTP_TRANSFER, STATUS_FTP_READY};
  struct_back *sback;
  cache_back cache;
  hash_struct hash;
  htsblk live;
  T_SOC sv[2];
  lien_back *slot;
  int b, k;
  int err = 0;

  (void) argc;
  (void) argv;
  sback = back_new(opt, SLOTS);
  if (sback == NULL)
    return 77;
  opt->maxsoc = SLOTS;
  opt->timeout = 0;
  opt->rateout = 0;
  opt->state.stop = 0;
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  hash_init(opt, &hash, opt->urlhack);
  opt->hash = &hash;

  /* a reused socket: the slot waits for its reply, which is no cache hit */
  memset(&live, 0, sizeof(live));
  assertf(st_socketpair(sv)); /* idle, as a kept connection must be */
  live.soc = sv[0];
  live.keep_alive = 1;
  live.keep_alive_max = 10;
  live.keep_alive_t = 1000;
  back_slot_attach(sback, LIVE, STATUS_ALIVE, &live, "example.com", "/");
  sback->lnk[LIVE].ka_time_start = time_local();
  sback->lnk[LIVE].finalized = 1;
  ST_CHECK(err, back_add(sback, opt, &cache, "example.com", "/ka.png",
                         "ka.png.1.delayed", NULL, NULL, 0, HTS_FALSE,
                         HTS_FALSE, NULL) == 0);
  b = back_index(opt, sback, "example.com", "/ka.png", "ka.png.1.delayed");
  ST_CHECK(err, b >= 0 && b != LIVE);
  if (b >= 0) {
    slot = &sback->lnk[b];
    ST_CHECK(err, back_status(&sback->lnk[LIVE]) == STATUS_FREE);
    ST_CHECK(err, slot->status == STATUS_CONNECTING);
    ST_CHECK(err, slot->r.soc != INVALID_SOCKET);
    ST_CHECK(err, slot->r.statuscode == STATUSCODE_INVALID);
    ST_CHECK(err, !back_delayed_settled_empty(slot));
    back_delete(opt, &cache, sback, b);
  }

  /* a slot back_add() settled with no reply and no body */
  hts_request_stop(opt, 0);
  ST_CHECK(err, back_add(sback, opt, &cache, "example.com", "/st.png",
                         "st.png.2.delayed", NULL, NULL, 0, HTS_FALSE,
                         HTS_FALSE, NULL) == 0);
  opt->state.stop = 0;
  b = back_index(opt, sback, "example.com", "/st.png", "st.png.2.delayed");
  ST_CHECK(err, b >= 0);
  if (b >= 0) {
    static char body[] = "x";

    slot = &sback->lnk[b];
    ST_CHECK(err, slot->status == STATUS_READY);
    ST_CHECK(err, back_delayed_settled_empty(slot));

    slot->r.adr = body;
    ST_CHECK(err, !back_delayed_settled_empty(slot));
    slot->r.adr = NULL;
    slot->r.statuscode = HTTP_OK;
    ST_CHECK(err, !back_delayed_settled_empty(slot));
    slot->r.statuscode = STATUSCODE_INVALID;
    for (k = 0; k < (int) (sizeof(busy) / sizeof(busy[0])); k++) {
      slot->status = busy[k];
      ST_CHECK(err, !back_delayed_settled_empty(slot));
    }
    slot->status = STATUS_READY;
    back_delete(opt, &cache, sback, b);
  }
  deletesoc(sv[1]);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  printf("delayedsettled self-test: %s\n", err ? "FAILED" : "OK");
  return err ? 1 : 0;
}

/* -#test=reqstrings: requests keep their User-Agent, Accept and
   Accept-Language, and the hash its strip-query and host-alias rules, when a
   front end's copy_htsopt() rewrites them. */
static int st_reqstrings(httrackp *opt, int argc, char **argv) {
  enum { SLOTS = 4, LONG = 4096 };

  httrackp *const from = hts_create_opt();
  char *big = malloct(LONG + 1);
  struct_back *sback = back_new(opt, SLOTS);
  cache_back cache;
  hash_struct hash;
  htsblk live;
  T_SOC sv[2] = {INVALID_SOCKET, INVALID_SOCKET};
  T_SOC kv[2];
  int b, b2 = -1;
  int err = 0;

  (void) argc;
  (void) argv;
  if (sback == NULL || from == NULL || big == NULL) {
    back_free(&sback);
    hts_free_opt(from);
    freet(big);
    return 77;
  }
  opt->maxsoc = SLOTS;
  opt->timeout = 0;
  opt->rateout = 0;
  opt->state.stop = 0;
  StringCopy(opt->user_agent, "Old/1.0");
  StringCopy(opt->accept, "old/accept");
  StringCopy(opt->lang_iso, "xx");
  StringCopy(opt->strip_query, "utm");
  StringCopy(opt->host_alias, "b.com=a.com");
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  hash_init(opt, &hash, opt->urlhack);
  opt->hash = &hash;
  ST_CHECK(err, hash.strip_query != StringBuff(opt->strip_query));
  ST_CHECK(err, hash.host_alias != StringBuff(opt->host_alias));

#ifndef _WIN32
  ST_CHECK(err, socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
#else
  sv[0] = (T_SOC) socket(AF_INET, SOCK_STREAM, 0);
#endif
  ST_CHECK(err, sv[0] != INVALID_SOCKET);
  memset(&live, 0, sizeof(live));
  live.soc = sv[0];
  live.keep_alive = 1;
  live.keep_alive_max = 10;
  live.keep_alive_t = 1000;
  back_slot_attach(sback, 2, STATUS_ALIVE, &live, "example.com", "/");
  sback->lnk[2].ka_time_start = time_local();
  sback->lnk[2].finalized = 1;
  ST_CHECK(err, back_add(sback, opt, &cache, "example.com", "/ua.png", "ua.png",
                         NULL, NULL, 0, HTS_FALSE, HTS_FALSE, NULL) == 0);
  b = back_index(opt, sback, "example.com", "/ua.png", "ua.png");
  ST_CHECK(err, b >= 0);
  if (b >= 0) {
    htsblk *const r = &sback->lnk[b].r;

    ST_CHECK(err, r->req.user_agent != StringBuff(opt->user_agent));
    ST_CHECK(err, r->req.accept != StringBuff(opt->accept));
    ST_CHECK(err, r->req.lang_iso != StringBuff(opt->lang_iso));

    /* longer values move every buffer the slot could still point into */
    memset(big, 'z', LONG);
    big[LONG] = '\0';
    StringCopy(from->user_agent, big);
    StringCopy(from->accept, big);
    from->accept_given = HTS_TRUE;
    StringCopy(from->lang_iso, big);
    from->lang_given = HTS_TRUE;
    StringCopy(from->strip_query, big);
    StringCopy(from->host_alias, big);
    copy_htsopt(from, opt);
    ST_CHECK(err, strcmp(StringBuff(opt->user_agent), big) == 0);

    ST_CHECK(err, http_sendhead(opt, NULL, 0, NULL, "example.com", "/ua.png",
                                NULL, NULL, NULL, r) == 0);
    ST_CHECK(err, strcmp(r->req.user_agent, "Old/1.0") == 0);
    ST_CHECK(err, strcmp(r->req.accept, "old/accept") == 0);
    ST_CHECK(err, strcmp(r->req.lang_iso, "xx") == 0);
#ifndef _WIN32
    {
      char head[8192];
      const ssize_t n = recv(sv[1], head, sizeof(head) - 1, MSG_DONTWAIT);

      ST_CHECK(err, n > 0);
      head[n > 0 ? n : 0] = '\0';
      ST_CHECK(err, strstr(head, "User-Agent: Old/1.0\r\n") != NULL);
    }
#endif

    /* a request launched after the change takes the new values */
    memset(&live, 0, sizeof(live));
    assertf(st_socketpair(kv)); /* idle, as a kept connection must be */
    live.soc = kv[0];
    live.keep_alive = 1;
    live.keep_alive_max = 10;
    live.keep_alive_t = 1000;
    back_slot_attach(sback, 3, STATUS_ALIVE, &live, "example.com", "/");
    sback->lnk[3].ka_time_start = time_local();
    sback->lnk[3].finalized = 1;
    ST_CHECK(err,
             back_add(sback, opt, &cache, "example.com", "/ua2.png", "ua2.png",
                      NULL, NULL, 0, HTS_FALSE, HTS_FALSE, NULL) == 0);
    b2 = back_index(opt, sback, "example.com", "/ua2.png", "ua2.png");
    ST_CHECK(err, b2 >= 0 && b2 != b);
    if (b2 >= 0) {
      ST_CHECK(err, strcmp(sback->lnk[b2].r.req.user_agent, big) == 0);
      ST_CHECK(err, strcmp(sback->lnk[b2].r.req.accept, big) == 0);
      ST_CHECK(err, strcmp(sback->lnk[b2].r.req.lang_iso, big) == 0);
    }
    ST_CHECK(err, strcmp(r->req.user_agent, "Old/1.0") == 0);
    ST_CHECK(err, strcmp(r->req.accept, "old/accept") == 0);
    ST_CHECK(err, strcmp(r->req.lang_iso, "xx") == 0);
    if (b2 >= 0)
      back_delete(opt, &cache, sback, b2);
    deletesoc(kv[1]);
    back_delete(opt, &cache, sback, b);
  }
  /* save names read the hash's snapshot, so they agree with its keys */
  ST_CHECK(err, strcmp(hash.strip_query, "utm") == 0);
  ST_CHECK(err, strcmp(hash.host_alias, "b.com=a.com") == 0);
  ST_CHECK(err, hts_strip_query_rules(opt) == hash.strip_query);
  ST_CHECK(err, hts_host_alias_rules(opt) == hash.host_alias);
#ifndef _WIN32
  if (sv[1] != INVALID_SOCKET)
    close(sv[1]);
#endif
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  hts_free_opt(from);
  freet(big);
  printf("reqstrings self-test: %s\n", err ? "FAILED" : "OK");
  return err ? 1 : 0;
}

/* Park soc, with its TLS session ssl_con if not NULL, as a kept connection to
   adr in slot 0, then queue fil as save. */
static int st_kaunread_add(httrackp *opt, struct_back *sback, cache_back *cache,
                           T_SOC soc, void *ssl_con, const char *adr,
                           const char *fil, const char *save) {
  htsblk live;
  int b;

  memset(&live, 0, sizeof(live));
  live.soc = soc;
#if HTS_USEOPENSSL
  live.ssl = ssl_con != NULL;
  live.ssl_con = (SSL *) ssl_con;
#else
  assertf(ssl_con == NULL);
#endif
  live.keep_alive = 1;
  live.keep_alive_max = 10;
  live.keep_alive_t = 1000;
  back_slot_attach(sback, 0, STATUS_ALIVE, &live, adr, "/");
  sback->lnk[0].ka_time_start = time_local();
  sback->lnk[0].finalized = 1;
  assertf(back_add(sback, opt, cache, adr, fil, save, NULL, NULL,
                   save[0] == '(', HTS_FALSE, HTS_FALSE, NULL) == 0);
  b = back_index(opt, sback, adr, fil, save);
  assertf(b > 0);
  sback->connect_fallback[b].addr_count = 0; /* no DNS for a socket pair */
  return b;
}

#if HTS_USEOPENSSL
/* Send at most max bytes (all if max < 0) of what the server wrote, drop the
   rest. */
static void st_tls_send(BIO *out, T_SOC soc, int max) {
  char buf[4096];
  int n;

  while (max != 0 &&
         (n = BIO_read(out, buf,
                       max < 0 ? (int) sizeof(buf)
                               : hts_min_int(max, (int) sizeof(buf)))) > 0) {
    assertf(send(soc, buf, n, 0) == n);
    if (max > 0)
      max -= n;
  }
  (void) BIO_reset(out);
}

/* Handshake a client SSL on sv[0] with a server SSL whose output goes through
   the memory BIO *out, so a test can send part of a record to sv[1]. */
static SSL *st_tls_pair(SSL_CTX *cctx, SSL_CTX *sctx, const T_SOC sv[2],
                        SSL **srv, BIO **out) {
  SSL *const cli = SSL_new(cctx);
  SSL *const s = SSL_new(sctx);
  BIO *const in = BIO_new(BIO_s_mem());
  char buf[4096];
  int n, k;

  *out = BIO_new(BIO_s_mem());
  assertf(cli != NULL && s != NULL && in != NULL && *out != NULL);
  SSL_set_bio(s, in, *out);
  assertf(SSL_set_fd(cli, (int) sv[0]) == 1);
  assertf(socket_set_nonblocking(sv[0], HTS_TRUE));
  assertf(socket_set_nonblocking(sv[1], HTS_TRUE));
  SSL_set_connect_state(cli);
  SSL_set_accept_state(s);
  for (n = 0; n < 50 && !(SSL_is_init_finished(cli) && SSL_is_init_finished(s));
       n++) {
    (void) SSL_do_handshake(cli);
    if (check_readinput_t(sv[1], 1))
      while ((k = (int) recv(sv[1], buf, sizeof(buf), 0)) > 0)
        assertf(BIO_write(in, buf, k) == k);
    (void) SSL_do_handshake(s);
    st_tls_send(*out, sv[1], -1);
    (void) !check_readinput_t(sv[0], 1);
  }
  assertf(SSL_is_init_finished(cli) && SSL_is_init_finished(s));
  /* read the session tickets, as the first reply would */
  for (n = 0; n < 10 && check_readinput_t(sv[0], 0); n++)
    (void) SSL_peek(cli, buf, 1);
  assertf(!check_readinput_t(sv[0], 0));
  ERR_clear_error();
  *srv = s;
  return cli;
}

/* The TLS cases of kaunread: a stale error on this thread's queue does not
   refuse an idle connection, and the start of a record does. */
static int st_kaunread_tls(httrackp *opt, struct_back *sback, cache_back *cache,
                           const char *adr, const char *cert, const char *key) {
  /* KT_BUFFERED: an earlier read left part of a record inside OpenSSL */
  enum {
    KT_IDLE,
    KT_STALE,
    KT_RECORD,
    KT_PARTIAL,
    KT_HEADER,
    KT_BUFFERED,
    KT_CASES
  };

  /* extra-record bytes sent: -1 all, 8 a header and 3 bytes, 5 a header */
  static const int sent[KT_CASES] = {0, 0, -1, 8, 5, 8};
  SSL_CTX *const cctx = SSL_CTX_new(TLS_client_method());
  SSL_CTX *const sctx = SSL_CTX_new(TLS_server_method());
  int k, b;
  int err = 0;

  assertf(cctx != NULL && sctx != NULL);
  assertf(SSL_CTX_use_certificate_file(sctx, cert, SSL_FILETYPE_PEM) == 1);
  assertf(SSL_CTX_use_PrivateKey_file(sctx, key, SSL_FILETYPE_PEM) == 1);
  for (k = 0; k < KT_CASES; k++) {
    T_SOC sv[2];
    SSL *srv;
    BIO *out;
    SSL *cli;
    int bad = 0;

    assertf(st_socketpair(sv));
    cli = st_tls_pair(cctx, sctx, sv, &srv, &out);
    if (k == KT_STALE) {
      BIO *const junk = BIO_new_mem_buf("x", 1);

      assertf(PEM_read_bio_X509(junk, NULL, NULL, NULL) == NULL);
      BIO_free(junk);
      assertf(ERR_peek_error() != 0);
    } else if (k >= KT_RECORD) {
      assertf(SSL_write(srv, "EXTRA", 5) == 5);
      st_tls_send(out, sv[1], sent[k]);
      assertf(check_readinput_t(sv[0], 10));
      if (k == KT_BUFFERED) {
        char c;

        assertf(SSL_peek(cli, &c, 1) <= 0);
        assertf(!check_readinput_t(sv[0], 0));
      }
    }
    b = st_kaunread_add(opt, sback, cache, sv[0], cli, adr, "/k.html",
                        "k.html");
    ST_CHECK(bad, back_status(&sback->lnk[0]) == STATUS_FREE);
    ST_CHECK(bad, sback->connect_fallback[b].reused == (k <= KT_STALE));
    if (bad)
      fprintf(stderr, "kaunread: tls case %d\n", k);
    err |= bad;
    back_delete(opt, cache, sback, b);
    ERR_clear_error();
    SSL_free(srv);
    deletesoc(sv[1]);
  }
  SSL_CTX_free(cctx);
  SSL_CTX_free(sctx);
  return err;
}
#endif

/* -#test=kaunread: a kept connection is reused only when nothing waits on it,
   and a type test sent as a GET, whose body nobody reads, closes its socket. */
static int st_kaunread(httrackp *opt, int argc, char **argv) {
  /* what the peer leaves on the parked socket before the next request */
  enum { KA_IDLE, KA_BYTES, KA_CLOSED, KA_CASES };

  static const char reply[] = "HTTP/1.1 200 OK\r\n"
                              "Content-Type: text/plain\r\n"
                              "Content-Length: 9\r\n\r\n"
                              "NOT-READ\n";
  /* 127.0.0.1:1 so a refused reuse connects nowhere */
  static const char adr[] = "127.0.0.1:1";
  struct_back *sback;
  cache_back cache;
  hash_struct hash;
  T_SOC sv[2];
  char **filters = NULL;
  int filptr = 0;
  int k, b, n;
  int err = 0;

  (void) argc; /* the TLS cases need a certificate and its key */
  (void) argv;
  opt->maxfilter = 1;
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  filters_bind(opt, &filters, &filptr); /* the size rules read them */
  opt->maxsoc = 4;
  opt->timeout = 0;
  opt->rateout = 0;
  opt->state.stop = 0;
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);
  st_mirror_wiring(opt, &sback, &hash, HTS_FALSE);
  sback = back_new(opt, 4);
  assertf(sback != NULL);

  for (k = 0; k < KA_CASES; k++) {
    assertf(st_socketpair(sv));
    if (k == KA_BYTES)
      assertf(send(sv[1], reply, 1, 0) == 1);
    else if (k == KA_CLOSED) {
      deletesoc(sv[1]);
      sv[1] = INVALID_SOCKET;
    }
    if (k != KA_IDLE)
      assertf(check_readinput_t(sv[0], 10));
    b = st_kaunread_add(opt, sback, &cache, sv[0], NULL, adr, "/k.html",
                        "k.html");
    ST_CHECK(err, back_status(&sback->lnk[0]) == STATUS_FREE);
    ST_CHECK(err, sback->connect_fallback[b].reused == (k == KA_IDLE));
    if (err)
      fprintf(stderr, "kaunread: reuse case %d\n", k);
    back_delete(opt, &cache, sback, b);
    if (sv[1] != INVALID_SOCKET)
      deletesoc(sv[1]);
  }

  /* a HEAD test keeps its socket, a GET test does not */
  for (k = 0; k < 2; k++) {
    const char *const save = k == 0 ? BACK_ADD_TEST : BACK_ADD_TEST2;

    assertf(st_socketpair(sv));
    b = st_kaunread_add(opt, sback, &cache, sv[0], NULL, adr, "/t.foo", save);
    ST_CHECK(err, sback->lnk[b].head_request == 1 + k);
    ST_CHECK(err, sback->lnk[b].http11);
    for (n = 0; n < 100 && back_status(&sback->lnk[b]) != STATUS_WAIT_HEADERS;
         n++)
      back_wait(sback, opt, &cache, 0);
    ST_CHECK(err, back_status(&sback->lnk[b]) == STATUS_WAIT_HEADERS);
    /* a HEAD reply has no body: send headers only */
    n = k == 0 ? (int) (strstr(reply, "\r\n\r\n") + 4 - reply)
               : (int) sizeof(reply) - 1;
    assertf(send(sv[1], reply, n, 0) == n);
    for (n = 0; n < 100 && back_status(&sback->lnk[b]) != STATUS_READY; n++) {
      (void) !check_readinput_t(sback->lnk[b].r.soc, 1);
      back_wait(sback, opt, &cache, 0);
    }
    ST_CHECK(err, back_status(&sback->lnk[b]) == STATUS_READY);
    ST_CHECK(err, (sback->lnk[b].r.soc != INVALID_SOCKET) == (k == 0));
    if (err)
      fprintf(stderr, "kaunread: test %s\n", save);
    back_delete(opt, &cache, sback, b);
    deletesoc(sv[1]);
  }
#if HTS_USEOPENSSL
  if (argc >= 2)
    err |= st_kaunread_tls(opt, sback, &cache, adr, argv[0], argv[1]);
#endif
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  freet(filters[0]);
  freet(filters);
  return st_verdict("kaunread", err);
}

/* What a start URL is fetched with, the only request that obeys a post token */
static const hts_fetch_meta st_typed_fetch = {.dest = HTS_FETCH_DEST_DOCUMENT,
                                              .site = HTS_FETCH_SITE_NONE,
                                              .user = HTS_TRUE};

/* -#test=postfilewire <dir>: a >postfile: request clips at the request block,
   one byte short of its capacity for the NUL. */
static int st_postfilewire(httrackp *opt, int argc, char **argv) {
#ifndef _WIN32
  static const struct {
    size_t body, wire;
  } cases[] = {{16364, 16382}, {16365, 16383}, {16366, 16383}};

  static char wire[65536];
  size_t k, i;
  int err = 0;

  assertf(argc >= 1);
  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    char path[HTS_URLMAXSIZE], fil[HTS_URLMAXSIZE * 2];
    const int sz = 1 << 20;
    htsblk r;
    int sv[2];
    ssize_t n;
    FILE *fp;

    snprintf(path, sizeof(path), "%s/hts-post%u", argv[0], (unsigned) k);
    fp = FOPEN(path, "wb");
    assertf(fp != NULL);
    fputs("POST /x HTTP/1.0\n", fp);
    for (i = 0; i < cases[k].body; i++)
      fputc('a' + (int) (i % 26), fp);
    (void) fclose(fp);
    snprintf(fil, sizeof(fil), "/p?>postfile:%s", path);
    assertf(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    (void) setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
    (void) setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &sz, sizeof(sz));
    memset(&r, 0, sizeof(r));
    r.soc = sv[0];
    if (http_sendhead(opt, NULL, 0, NULL, "example.com", fil, NULL, NULL,
                      &st_typed_fetch, &r) != 0) {
      printf("postfilewire: body %u refused\n", (unsigned) cases[k].body);
      err = 1;
    }
    n = recv(sv[1], wire, sizeof(wire), MSG_DONTWAIT);
    if (n != (ssize_t) cases[k].wire) {
      printf("postfilewire: body %u put %d bytes on the wire, want %u\n",
             (unsigned) cases[k].body, (int) n, (unsigned) cases[k].wire);
      err = 1;
    }
    close(sv[0]);
    close(sv[1]);
  }
  printf("postfilewire self-test: %s\n", err ? "FAILED" : "OK");
  return err;
#else
  (void) opt;
  (void) argc;
  (void) argv;
  return 77;
#endif
}

#ifndef _WIN32
/* Send fil through http_sendhead() in mode (0 GET, 1 HEAD) into a socketpair,
   as fetched with fm, and read back the wire into buf. Returns
   http_sendhead()'s result. */
static int st_postname_send_as(httrackp *opt, int mode, const char *fil,
                               const hts_fetch_meta *fm, htsblk *r,
                               hts_buf buf) {
  int sv[2];
  ssize_t n;
  int ret;

  assertf(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  memset(r, 0, sizeof(*r));
  r->soc = sv[0];
  ret = http_sendhead(opt, NULL, mode, NULL, "example.com", fil, NULL, NULL, fm,
                      r);
  n = recv(sv[1], buf.p, buf.size - 1, MSG_DONTWAIT);
  buf.p[n > 0 ? (size_t) n : 0] = '\0';
  if (r->soc != INVALID_SOCKET)
    close(sv[0]);
  close(sv[1]);
  return ret;
}

/* st_postname_send_as() for a start URL */
static int st_postname_send(httrackp *opt, const char *fil, htsblk *r,
                            hts_buf buf) {
  return st_postname_send_as(opt, 0, fil, &st_typed_fetch, r, buf);
}
#endif

/* -#test=postfilename <dir>: >postfile: sends only a file named hts-post<N>,
   the name --catchurl writes, judged after the path is percent-decoded. */
static int st_postfilename(httrackp *opt, int argc, char **argv) {
#ifndef _WIN32
  static const char canary[] = "GET /canary HTTP/1.0\nX-Canary: leaked\n\n";
  static const char post[] = "POST /echo HTTP/1.0\nX-Post: catch\n\nq=1";
  /* the file each refused name points at holds the canary */
  static const char *const refused[] = {"canary",
                                        "hts-post",
                                        "hts-postX",
                                        "hts-post1.txt",
                                        "hts-post7/../canary",
                                        "hts-post7%2f..%2fcanary",
                                        "hts-post7%2F..%2Fcanary",
                                        "hts-post1\\..\\canary",
                                        "hts-post-1"};
  static const char *const plain[] = {"canary", "hts-post", "hts-postX",
                                      "hts-post1.txt", "hts-post-1"};
  char path[HTS_URLMAXSIZE], fil[HTS_URLMAXSIZE * 2];
  char wire[4096];
  htsblk r;
  size_t k;
  int err = 0;

  assertf(argc >= 1);
  for (k = 0; k < sizeof(plain) / sizeof(plain[0]); k++) {
    snprintf(path, sizeof(path), "%s/%s", argv[0], plain[k]);
    st_put_file(path, hts_span_of(canary));
  }
  snprintf(path, sizeof(path), "%s/hts-post7", argv[0]);
  ST_CHECK(err, st_mkdir_at(path, strlen(path), "postfilename"));
  snprintf(path, sizeof(path), "%s/hts-post0", argv[0]);
  st_put_file(path, hts_span_of(post));

  for (k = 0; k < sizeof(refused) / sizeof(refused[0]); k++) {
    snprintf(fil, sizeof(fil), "/p?>postfile:%s/%s", argv[0], refused[k]);
    if (st_postname_send(opt, fil, &r, HTS_BUF(wire)) != -1 ||
        r.soc != INVALID_SOCKET || strcmp(r.msg, "Post file refused") != 0 ||
        wire[0] != '\0') {
      printf("postfilename: %s was not refused (wire \"%s\")\n", refused[k],
             wire);
      err = 1;
    }
  }

  /* an allowed name that is missing or has no request line fails too */
  snprintf(path, sizeof(path), "%s/hts-post5", argv[0]);
  st_put_file(path, hts_span_of("garbage\n"));
  {
    static const char *const unreadable[] = {"hts-post99", "hts-post5"};

    for (k = 0; k < sizeof(unreadable) / sizeof(unreadable[0]); k++) {
      snprintf(fil, sizeof(fil), "/p?>postfile:%s/%s", argv[0], unreadable[k]);
      if (st_postname_send(opt, fil, &r, HTS_BUF(wire)) != -1 ||
          r.soc != INVALID_SOCKET ||
          strcmp(r.msg, "Post file unreadable") != 0 || wire[0] != '\0') {
        printf("postfilename: %s did not fail (wire \"%s\")\n", unreadable[k],
               wire);
        err = 1;
      }
    }
  }

  /* the catch-url name, plain and percent-encoded, still goes out */
  {
    static const char *const sent[] = {"hts-post0", "hts-p%6fst%30"};

    for (k = 0; k < sizeof(sent) / sizeof(sent[0]); k++) {
      snprintf(fil, sizeof(fil), "/p?>postfile:%s/%s", argv[0], sent[k]);
      if (st_postname_send(opt, fil, &r, HTS_BUF(wire)) != 0 ||
          strncmp(wire, "POST /echo HTTP/1.0\r\n", 21) != 0 ||
          strstr(wire, "X-Post: catch") == NULL ||
          strstr(wire, "q=1") == NULL) {
        printf("postfilename: %s not sent (wire \"%s\")\n", sent[k], wire);
        err = 1;
      }
    }
  }

  /* A link the crawl found, from a page, a sitemap or a module, is no start
     URL even without a referer, so its tokens stay part of the query. */
  {
    static const hts_fetch_meta crawled = {.dest = HTS_FETCH_DEST_DOCUMENT,
                                           .site = HTS_FETCH_SITE_SAME_ORIGIN};
    const hts_fetch_meta *const metas[] = {NULL, &crawled};
    size_t m, t;

    for (m = 0; m < sizeof(metas) / sizeof(metas[0]); m++) {
      for (t = 0; t < 2; t++) {
        char tok[HTS_URLMAXSIZE];

        if (t == 0)
          snprintf(tok, sizeof(tok), ">postfile:%s/hts-post0", argv[0]);
        else
          snprintf(tok, sizeof(tok), ">post:a=1");
        snprintf(fil, sizeof(fil), "/p?%s", tok);
        if (st_postname_send_as(opt, 0, fil, metas[m], &r, HTS_BUF(wire)) !=
                0 ||
            strncmp(wire, "GET /p?>post", 12) != 0) {
          printf("postfilename: crawled %s obeyed (wire \"%s\")\n", tok, wire);
          err = 1;
        }
      }
    }
  }

  /* A start URL's type probe has no metadata, and its HEAD still hides the
     form while posting nothing. */
  if (st_postname_send_as(opt, 1, "/p?>post:a=1", NULL, &r, HTS_BUF(wire)) !=
          0 ||
      strstr(wire, "a=1") != NULL || strstr(wire, " /p HTTP/") == NULL) {
    printf("postfilename: a HEAD probe showed its form (wire \"%s\")\n", wire);
    err = 1;
  }

  /* >post: carries its body inline and reads no file */
  if (st_postname_send(opt, "/p?>post:a=1&b=2", &r, HTS_BUF(wire)) != 0 ||
      strncmp(wire, "POST /p", 7) != 0 ||
      strstr(wire, "Content-length: 7\r\n") == NULL ||
      strcmp(wire + strlen(wire) - 7, "a=1&b=2") != 0) {
    printf("postfilename: >post: not sent (wire \"%s\")\n", wire);
    err = 1;
  }
  return st_verdict("postfilename self-test", err);
#else
  (void) opt;
  (void) argc;
  (void) argv;
  return 77;
#endif
}

// -#test=clearentry <dir>: clearing a slot releases what it holds and frees it.
static int st_clearentry(httrackp *opt, int argc, char **argv) {
  struct_back *sback;
  lien_back *slot;
  char name[HTS_URLMAXSIZE * 2];
  FILE *fp;
  int err = 0;
#ifndef _WIN32
  int sv[2];
#endif

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=clearentry <writable directory>\n");
    return 1;
  }
  if ((sback = back_new(opt, 2)) == NULL)
    return 1;
  slot = &sback->lnk[1];
  slot->status = STATUS_READY;
  strcpybuff(slot->url_adr, "example.com");
  slot->r.adr = malloct(16);
  slot->chunk_adr = malloct(16);
  slot->chunk_size = 16;
  slot->is_chunk = HTS_TRUE;
  slot->r.location = NULL;
  ST_FAIL_IF(err, !sprintfbuff(name, "%s/clearentry.tmp", argv[0]));
  if ((fp = FOPEN(name, "wb")) != NULL)
    fclose(fp);
  ST_FAIL_IF(err, !fexist(name));
  strcpybuff(slot->tmpfile_buffer, name);
  slot->tmpfile = slot->tmpfile_buffer;
#ifndef _WIN32
  ST_FAIL_IF(err, socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0);
  slot->r.soc = sv[0];
#endif
  back_clear_entry(slot);
  ST_FAIL_IF(err, slot->status != STATUS_FREE);
  ST_FAIL_IF(err, slot->r.adr != NULL || slot->chunk_adr != NULL);
  ST_FAIL_IF(err, slot->chunk_size != 0 || slot->is_chunk);
  ST_FAIL_IF(err, slot->url_adr[0] != '\0' || slot->tmpfile != NULL);
  ST_FAIL_IF(err, slot->r.soc != INVALID_SOCKET);
  ST_FAIL_IF(err, slot->r.location != slot->location_buffer);
  ST_FAIL_IF(err, fexist(name));
#ifndef _WIN32
  ST_FAIL_IF(err, fcntl(sv[0], F_GETFD) != -1); /* the socket was closed */
  close(sv[1]);
#endif
  back_clear_entry(NULL);
  back_free(&sback);
  return st_verdict("clearentry", err);
}

/* Make slot p a finished, unlocked slot of a link hts_wait_delayed() added,
   saved as dir/name and holding a pending temporary file. */
static lien_back *st_refused_slot(struct_back *sback, int p, const char *dir,
                                  const char *name, int statuscode) {
  lien_back *const slot = &sback->lnk[p];
  FILE *fp;

  slot->status = STATUS_READY;
  slot->early_add = 1;
  slot->r.statuscode = statuscode;
  strcpybuff(slot->url_adr, "example.com");
  snprintf(slot->url_fil, sizeof(slot->url_fil), "/%s", name);
  snprintf(slot->url_sav, sizeof(slot->url_sav), "%s/%s", dir, name);
  snprintf(slot->tmpfile_buffer, sizeof(slot->tmpfile_buffer), "%s/%d.z", dir,
           p);
  slot->tmpfile = slot->tmpfile_buffer;
  if ((fp = FOPEN(slot->tmpfile, "wb")) != NULL)
    fclose(fp);
  return slot;
}

/* back_clean() frees the slot of a link refused with its type unknown, and
   leaves every slot someone may still claim. */
static int st_refusedslot(httrackp *opt, int argc, char **argv) {
  struct_back *sback;
  cache_back cache;
  hash_struct hash;
  char cut[HTS_URLMAXSIZE];
  int err = 0;
  int i;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=refusedslot <writable directory>\n");
    return 1;
  }
  st_mirror_wiring(opt, &sback, &hash, HTS_TRUE);
  opt->state.stop = 0;
  memset(&cache, 0, sizeof(cache));
  cache.hashtable = coucal_new(0);

  /* refused: a whole body, and a cut one also written under its name */
  st_refused_slot(sback, 0, argv[0], "0.delayed", HTTP_OK);
  st_refused_slot(sback, 1, argv[0], "1.delayed", HTTP_OK)->r.is_write = 1;
  {
    FILE *const fp = FOPEN(sback->lnk[1].url_sav, "wb");

    if (fp != NULL)
      fclose(fp);
  }
  /* kept: hts_wait_delayed() holds it, reads the hop, a real name, still
     running, or a link saved under that very name */
  st_refused_slot(sback, 2, argv[0], "2.delayed", HTTP_OK)->locked = 1;
  st_refused_slot(sback, 3, argv[0], "3.delayed", HTTP_FOUND);
  st_refused_slot(sback, 4, argv[0], "4.html", HTTP_OK);
  st_refused_slot(sback, 5, argv[0], "5.delayed", HTTP_OK)->early_add = 0;
  st_refused_slot(sback, 6, argv[0], "6.delayed", HTTP_OK)->testmode = 1;
  st_refused_slot(sback, 7, argv[0], "7.delayed", HTTP_OK)->status =
      STATUS_TRANSFER;
  st_refused_slot(sback, 8, argv[0], "8.delayed", HTTP_OK);
  assertf(hts_record_link(opt, "example.com", "/8.delayed",
                          sback->lnk[8].url_sav, "", "", NULL));
  strcpybuff(cut, sback->lnk[1].url_sav); /* back_clean() clears the slot */

  back_clean(opt, &cache, sback);
  for (i = 0; i < 2; i++) {
    char name[HTS_URLMAXSIZE];

    ST_CHECK(err, sback->lnk[i].status == STATUS_FREE);
    snprintf(name, sizeof(name), "%s/%d.z", argv[0], i);
    ST_CHECK(err, !fexist(name));
  }
  ST_CHECK(err, !fexist(cut));
  for (i = 2; i <= 8; i++) {
    ST_CHECK(err,
             sback->lnk[i].status == (i == 7 ? STATUS_TRANSFER : STATUS_READY));
    ST_CHECK(err, fexist(sback->lnk[i].tmpfile));
  }
  for (i = 0; i < sback->count; i++)
    back_clear_entry(&sback->lnk[i]);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return st_verdict("refusedslot", err);
}

const struct selftest_entry selftests_back[] = {
    {"clearentry", "<dir>",
     "clearing a slot releases its socket, buffers and temporary file",
     st_clearentry},
    {"refusedslot", "<dir>",
     "a link refused with its type unknown gives its backlog slot back",
     st_refusedslot},
    {"iofatal", "<logfile>",
     "a disk-full abort logs its line and stops the mirror", st_iofatal},
    {"strerror", "",
     "a thread's error message is its own, never another thread's (#1697)",
     st_strerror},
    {"maxtime", "",
     "-E stops at its cap to the millisecond, not up to 1s early", st_maxtime},
    {"threadrunner", "",
     "a registered thread runner encloses each worker body exactly once",
     st_threadrunner},
    {"ftpworker", "", "an FTP worker's tail hands its backlog slot back",
     st_ftpworker},
    {"ftphandoff", "",
     "an FTP worker's slot handoff is ordered against the crawl thread",
     st_ftphandoff},
    {"ftpscratch", "", "the FTP worker code takes no rotating buffer of opt",
     st_ftpscratch},
    {"waitstopped", "",
     "hts_wait_stopped() waits for the mirror and its own FTP workers only",
     st_waitstopped},
    {"backnew", "",
     "a backing table too big to allocate is a NULL, not an abort", st_backnew},
    {"probewait", "", "a paused type probe leaves the front end's rules queued",
     st_probewait},
    {"challengepause", "",
     "a pause or resume made during the challenge hook wins over its answer",
     st_challengepause},
    {"challengebundle", "<dir>",
     "the challenge hook gets a bundle's start URL, or NULL when it has none",
     st_challengebundle},
    {"pausedreload", "", "a loop tick applies a reload queued while paused",
     st_pausedreload},
    {"reloadidentity", "<old> <new> <bare>",
     "a slot added before a login reload sends the reloaded UA and headers",
     st_reloadidentity},
    {"cachedreplay", "<dir>",
     "a replayed redirect or test answer is not stored in the cache again",
     st_cachedreplay},
    {"robotsrecord", "",
     "a queued robots.txt takes its link's pass and referer, once per host",
     st_robotsrecord},
    {"recordoom", "",
     "a link whose strings cannot be allocated is dropped, not an abort",
     st_recordoom},
    {"mirrorcompleted", "",
     "a fresh opt has no mirror verdict, and copy_htsopt carries none",
     st_mirrorcompleted},
    {"slotranges", "",
     "the named slot and status-code ranges split where the engine expects",
     st_slotranges},
    {"copycheckcert", "",
     "copy_htsopt leaves --check-cert alone while a mirror runs",
     st_copycheckcert},
    {"transportfailures", "",
     "a failed transfer is counted apart from an answered error",
     st_transportfailures},
    {"threadwait", "", "htsthread_wait() joins threads spawned just before it",
     st_threadwait},
    {"newthread", "", "both spawn forms run fun or report a refused spawn",
     st_newthread},
    {"relaxedcounter", "",
     "a 64-bit counter another thread writes reads back whole and in order",
     st_relaxedcounter},
    {"mutexlazyinit", "",
     "a lock built on first use serves every thread that raced for it",
     st_mutexlazyinit},
    {"backswap", "", "which backlog slots may be swapped to the ready table",
     st_backswap},
    {"delayedstale", "<dir>",
     "an earlier run's placeholder is removed unless the tree is new",
     st_delayedstale},
    {"delayedsettled", "",
     "a link on a reused keep-alive socket is not re-added as a cache hit",
     st_delayedsettled},
    {"kaunread", "[<cert> <key>]",
     "a kept connection with unread bytes on it is closed, not reused",
     st_kaunread},
    {"reqstrings", "",
     "requests and the hash keep the option strings copy_htsopt() rewrites",
     st_reqstrings},
    {"postfilewire", "<dir>",
     "a >postfile: request clips one byte short of its block", st_postfilewire},
    {"postfilename", "<dir>",
     ">postfile: sends only the hts-post<N> files --catchurl writes",
     st_postfilename},
    {"busyscans", "<dir>",
     "each slot-table scan reaches every slot in use, up to the last one",
     st_busyscans},
    {"busyslots", "",
     "slot scans see every slot in use, through each status change",
     st_busyslots},
    {"spoolrecord", "",
     "a spooled slot keeps only its used bytes and refuses a bad length",
     st_spoolrecord},
    {"slotfail", "", "a failed slot clips a reason too long for its message",
     st_slotfail},
    {"loginlocation", "",
     "which redirect targets the challenge hook takes for a login page",
     st_loginlocation},
    {"loginhits", "", "which redirect targets are on a bundle's login page",
     st_loginhits},
    {"botchallenge", "",
     "a bot challenge is an error status with a cf-mitigated header",
     st_botchallenge},
    {"challengetarget", "",
     "the page a browser opens for a challenge, without a login",
     st_challengetarget},
    {"dnsdrop", "", "a slot that ends while it resolves lets go of the job",
     st_dnsdrop},
    {"transfers", "",
     "hts_get_transfers() maps each slot status and keeps the slot order",
     st_transfers},
    {"canceltransfer", "",
     "hts_cancel_transfer() stops the row's transfer, never a reused slot",
     st_canceltransfer},
    {"statsrows", "",
     "the progress rows survive an empty table and show a known size of 0",
     st_statsrows},
    {"spoolwrite", "<dir>", "a failed spool write leaves no partial file",
     st_spoolwrite},
    {"spooldir", "<dir>", "~hts-tmp goes with the last spool entry, not before",
     st_spooldir},
    {"spoolfull", "<dir>", "a spooled entry waits for a free slot, kept whole",
     st_spoolfull},
    {"spoolmem", "<dir>", "spooled slots stay in memory up to a byte cap",
     st_spoolmem},
    {"offstack", "<dir>",
     "a stored page waits for a free slot, and one skipped holds the purge",
     st_offstack},
    {"spoolsweep", "<dir>", "startup removes the spool of a dead process only",
     st_spoolsweep},
    {"backstop", "",
     "a user stop drops the slots still waiting to connect (#1073)",
     st_backstop},
    {"pause", "", "randomized inter-file pause target self-test", st_pause},
    {"hostban", "",
     "a banned host's FTP slot is left to its worker, never ended here",
     st_hostban},
    {"hostbanlinks", "",
     "a banned host's links are cancelled, even with an address of 1020+ bytes",
     st_hostbanlinks},
    {"hostbanpurge", "",
     "a ban of a host the previous mirror holds keeps the update purge off",
     st_hostbanpurge},
    {NULL, NULL, NULL, NULL},
};
