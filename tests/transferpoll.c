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

Please visit our Website: http://www.httrack.com
*/

/* Polls hts_get_transfers() from a second thread during one real mirror, the
   way a GUI timer does, for 2676_local-transfer-poll.test. It stops the mirror
   once the poller sees three files under argv[1] arrive at once.
   The loop callback also checks each tick's rows against back[].
   With --cancel, for 2688_local-cancel-transfer.test, it cancels the file
   argv[1] names once another file arrives beside it, and lets the mirror end.
   Every mode prints the linkfailed calls and stat_transport_failures.
   With --cancel-busy, for 2702_local-cancel-socket-wait.test, it cancels once
   every socket is receiving, then stops the mirror when the row goes.
   With --live-login, for 2814_local-live-login.test, it changes the login of
   the mirror through bundle-server.py's live.test chain, once at each place
   the engine applies hts_add_cookie() and hts_reload_bundles().
   With --pause LOG, for 2815_local-pause-holds-requests.test, it pauses a -%N
   mirror once a row under argv[1] shows, counts the requests the server LOG
   gains while paused, then resumes (--pause-stop LOG stops it instead, and
   --pause-abort LOG drops an hts-abort.lock in the project).
 */

#include <limits.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "httrack-library.h"
#include "htsopt.h"
#include "htsdefines.h"

#define POLL_ROWS 64
/* STATUS_FREE, which the installed headers hide from an embedder */
#define TP_STATUS_FREE -1
/* transfers seen at once before the stop, under -c4 */
#define POLL_PARALLEL 3

static httrackp *poll_opt = NULL;
static const char *poll_want = NULL;
static pthread_mutex_t poll_lock = PTHREAD_MUTEX_INITIALIZER;
static int poll_done = 0;
static int poll_calls = 0;
static int poll_rows = 0;
static int poll_seen = 0;
static int poll_bad = 0;
static int tick_checked = 0;
static int tick_bad = 0;
static int stats_bad = 0;
static int cancel_mode = 0;
static int cancel_slot = -1;
static unsigned int cancel_id = 0;
static int cancel_gone = 0;
static struct timespec cancel_at;
static int linkfailed_calls = 0;
static int pause_mode = 0; /* 1 resumes after the window, 2 stops, 3 aborts */
static const char *pause_outdir;
static const char *pause_log = NULL;
static int pause_done = 0;
static volatile int loop_calls = 0;

static int poll_is_done(void) {
  int done;

  pthread_mutex_lock(&poll_lock);
  done = poll_done;
  pthread_mutex_unlock(&poll_lock);
  return done;
}

/* Is the row well formed? Strings must end inside their buffer. */
static int row_ok(const hts_transfer *t) {
  return t->struct_size == sizeof(*t) && t->slot >= 0 &&
         t->state >= HTS_TRANSFER_OTHER && t->state <= HTS_TRANSFER_DONE &&
         memchr(t->url_adr, '\0', sizeof(t->url_adr)) != NULL &&
         memchr(t->url_fil, '\0', sizeof(t->url_fil)) != NULL &&
         memchr(t->url_sav, '\0', sizeof(t->url_sav)) != NULL &&
         memchr(t->info, '\0', sizeof(t->info)) != NULL;
}

/* A first stop lets the minute-long trickles run into --max-time, so cut them.
 */
static void stop_cut(void) {
  hts_request_stop(poll_opt, HTS_FALSE);
  hts_request_stop(poll_opt, HTS_FALSE);
}

/* --cancel: cancel the row of poll_want once another row is receiving too
   (every other socket with --cancel-busy), then note whether that row went
   while another was still receiving. */
static void cancel_step(const hts_transfer *rows, int n) {
  int i, want = -1, others = 0, still = 0;

  for (i = 0; i < n && i < POLL_ROWS; i++) {
    if (cancel_id != 0 && rows[i].slot == cancel_slot &&
        rows[i].id == cancel_id && rows[i].state != HTS_TRANSFER_DONE)
      still = 1;
    if (rows[i].state != HTS_TRANSFER_RECEIVE || rows[i].size_done <= 0)
      continue;
    if (strcmp(rows[i].url_fil, poll_want) == 0)
      want = i;
    else
      others++;
  }
  if (cancel_id == 0 && want >= 0 && others >= (cancel_mode == 2 ? 3 : 1)) {
    cancel_slot = rows[want].slot;
    cancel_id = rows[want].id;
    clock_gettime(CLOCK_MONOTONIC, &cancel_at);
    printf("cancel: %d\n",
           hts_cancel_transfer(poll_opt, cancel_slot, cancel_id) ? 1 : 0);
  } else if (cancel_id != 0 && !still && !cancel_gone) {
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    cancel_gone = 1;
    printf("gone: %d others receiving\n", others);
    printf("gone after: %ld ms\n",
           (long) ((now.tv_sec - cancel_at.tv_sec) * 1000 +
                   (now.tv_nsec - cancel_at.tv_nsec) / 1000000));
    if (cancel_mode == 2)
      stop_cut();
  }
}

/* Requests under poll_want the server LOG noted on arrival. From the skip-th
   on, those not in the n rows of inflight add to *fresh. */
static int count_requests(int skip, const hts_transfer *inflight, int n,
                          int *fresh) {
  char line[1024];
  int count = 0;
  FILE *const fp = fopen(pause_log, "r");

  if (fp == NULL)
    return -1;
  while (fgets(line, sizeof(line), fp) != NULL) {
    const char *const path = strchr(line, ' ');
    int i;

    if (strstr(line, poll_want) == NULL)
      continue;
    if (count++ < skip || path == NULL)
      continue;
    line[strcspn(line, "\r\n")] = '\0';
    for (i = 0; i < n; i++) {
      if (strcmp(inflight[i].url_fil, path + 1) == 0)
        break;
    }
    if (i == n)
      (*fresh)++;
  }
  fclose(fp);
  return count;
}

/* --pause: hold the mirror once a row shows, let the in-flight requests land,
   then count what reaches the server during a quiet window. */
static void pause_step(const hts_transfer *rows, int n) {
  static hts_transfer inflight[POLL_ROWS];
  int i, before, after, ticks, held, fresh = 0;

  for (i = 0; i < n && i < POLL_ROWS; i++) {
    if (strncmp(rows[i].url_fil, poll_want, strlen(poll_want)) == 0)
      break;
  }
  if (i == n || i == POLL_ROWS)
    return;
  pause_done = 1;
  /* Pausing 0.3s past a wall-clock second is what lets the old engine leak a
     request here: paused at a random moment, it sent none in most runs. */
  {
    const time_t now = time(NULL);

    while (time(NULL) == now)
      usleep(10000);
    usleep(300000);
  }
  hts_setpause(poll_opt, 1);
  /* The rows are published at a tick, and the second one from now starts
     after the pause, so a request sent before it is a row or already logged. */
  ticks = loop_calls;
  for (i = 0; loop_calls - ticks < 2 && i < 1000; i++)
    usleep(10000);
  held = HTS_GET_TRANSFERS(poll_opt, inflight, POLL_ROWS);
  if (held < 0)
    held = 0;
  else if (held > POLL_ROWS)
    held = POLL_ROWS;
  before = count_requests(INT_MAX, inflight, 0, &fresh);
  ticks = loop_calls;
  sleep(3);
  after = count_requests(before, inflight, held, &fresh);
  ticks = loop_calls - ticks;
  printf("paused: %d requests before, %d during the pause\n", after - fresh,
         fresh);
  printf("paused: %d late from before the pause\n", after - before - fresh);
  printf("paused ticks: %d\n", ticks);
  if (pause_mode == 2) {
    printf("stopping while paused\n");
    stop_cut();
  } else if (pause_mode == 3) {
    char lock[1024];
    FILE *fp;

    printf("aborting while paused\n");
    snprintf(lock, sizeof(lock), "%s/hts-abort.lock", pause_outdir);
    fp = fopen(lock, "wb");
    if (fp != NULL)
      fclose(fp);
  } else {
    printf("resuming\n");
    hts_setpause(poll_opt, 0);
  }
}

static void *poll_thread(void *unused) {
  static hts_transfer rows[POLL_ROWS];

  (void) unused;
  while (!poll_is_done()) {
    const int n = HTS_GET_TRANSFERS(poll_opt, rows, POLL_ROWS);
    int i, receiving;

    hts_mirror_stats st;
    const int got = HTS_GET_STATS_COPY(poll_opt, &st);

    poll_calls++;
    if (n < 0 || got < 0 || st.struct_size > sizeof(st) ||
        st.struct_size <= offsetof(hts_mirror_stats, stat)) {
      poll_bad++;
    }
    for (i = 0, receiving = 0; i < n && i < POLL_ROWS; i++) {
      poll_rows++;
      if (!row_ok(&rows[i])) {
        poll_bad++;
      } else if (rows[i].state == HTS_TRANSFER_RECEIVE &&
                 rows[i].size_done > 0 &&
                 strncmp(rows[i].url_fil, poll_want, strlen(poll_want)) == 0) {
        receiving++;
      }
    }
    if (pause_mode) {
      if (n >= 0 && !pause_done)
        pause_step(rows, n);
    } else if (cancel_mode) {
      if (n >= 0)
        cancel_step(rows, n);
    } else if (!poll_seen && receiving >= POLL_PARALLEL) {
      poll_seen = 1;
      printf("seen: %d receiving\n", receiving);
      stop_cut();
    }
    usleep(10000);
  }
  return NULL;
}

/* On the engine thread the rows are this tick's, so they match back[]. */
static int check_tick(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
                      int back_max, int back_index, int lien_tot, int lien_ntot,
                      int stat_time, hts_stat_struct *stats) {
  static hts_transfer rows[POLL_ROWS];
  hts_mirror_stats st;
  int n, i, active = 0;

  (void) carg;
  (void) stat_time;
  loop_calls++;
  /* a call with no stats is no tick, and a tick's copy matches its arguments */
  if (stats != NULL &&
      (HTS_GET_STATS_COPY(opt, &st) != 1 || st.lien_n != lien_tot ||
       st.lien_tot != lien_ntot || st.stat.stat_files != stats->stat_files ||
       st.stat.stat_bytes != stats->stat_bytes)) {
    stats_bad++;
  }
  if (back == NULL || back_max <= 0)
    return 1;
  n = HTS_GET_TRANSFERS(opt, rows, POLL_ROWS);
  for (i = 0; i < back_max; i++) {
    if (back[i].status != TP_STATUS_FREE)
      active++;
  }
  tick_checked++;
  if (n != active) {
    tick_bad++;
    return 1;
  }
  /* rows walk the slots upwards from back_index, wrapping once */
  for (i = 0; i < n && i < POLL_ROWS; i++) {
    const int slot = rows[i].slot;
    const int start = back_index >= 0 ? back_index : 0;

    if (slot < 0 || slot >= back_max || back[slot].status == TP_STATUS_FREE ||
        strcmp(rows[i].url_sav, back[slot].url_sav) != 0 ||
        rows[i].current != (slot == back_index) ||
        (i > 0 && (slot - start + back_max) % back_max <=
                      (rows[i - 1].slot - start + back_max) % back_max)) {
      tick_bad++;
    }
  }
  return 1;
}

static void count_linkfailed(t_hts_callbackarg *carg, httrackp *opt,
                             const char *adr, const char *fil, int statuscode,
                             const char *msg) {
  (void) carg;
  (void) opt;
  printf("linkfailed: %s%s %d %s\n", adr, fil, statuscode, msg);
  linkfailed_calls++;
}

/* A warning after the last tick, which only the end's publish can count. */
static int end_warn(t_hts_callbackarg *carg, httrackp *opt) {
  (void) carg;
  hts_log_print(opt, LOG_WARNING, "transferpoll: mirror ended");
  return 1;
}

/* --live-login: the bundle folder, and how far the login changes went. */
static const char *live_dir = NULL;
static volatile int live_stage = 0;

/* Write live.hts: agent ua, token tok and cookie B=b for live.test. */
static void live_bundle(const char *ua, const char *tok, const char *b) {
  char path[1024];
  FILE *fp;

  snprintf(path, sizeof(path), "%s/live.hts", live_dir);
  fp = fopen(path, "wb");
  if (fp == NULL) {
    perror(path);
    exit(2);
  }
  fprintf(fp,
          "# HTTrack bundle 1\nua %s\nheader Authorization: Bearer %s\n"
          "cookies\n.live.test\tTRUE\t/\tFALSE\t0\tB\t%s\n",
          ua, tok, b);
  fclose(fp);
}

static void live_cookie(httrackp *opt, const char *name, const char *value) {
  const hts_cookie c = {
      .size = sizeof(c), .name = name, .value = value, .domain = "live.test"};

  printf("add %s: %d\n", name, (int) hts_add_cookie(opt, &c));
}

/* Engine thread, at the end of each transfer. */
static int live_xfr(t_hts_callbackarg *carg, httrackp *opt, lien_back *back) {
  (void) carg;
  /* not paused, so only the pass's first drain stores it before /2.html */
  if (live_stage == 0 && strcmp(back->url_fil, "/") == 0) {
    live_cookie(opt, "A", "a1");
    live_stage = 1;
  }
  return 1;
}

/* Engine thread, before /2.html is parsed, so the link to /3.html waits. */
static int live_html(t_hts_callbackarg *carg, httrackp *opt, char *html,
                     int len, const char *adr, const char *fil) {
  (void) carg;
  (void) html;
  (void) len;
  (void) adr;
  if (live_stage == 1 && strcmp(fil, "/2.html") == 0) {
    hts_setpause(opt, 1);
    live_stage = 2;
  }
  return 1;
}

/* Engine thread. Phase 5 is the socket wait, where a pause holds the engine,
   past the drain of each loop turn. */
static int live_tick(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
                     int back_max, int back_index, int lien_tot, int lien_ntot,
                     int stat_time, hts_stat_struct *stats) {
  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  /* only the drain after the wait can store these before /3.html */
  if (live_stage == 3 && hts_setpause(opt, -1) && hts_is_testing(opt) == 5) {
    live_bundle("LiveUA/3", "tok3", "b3");
    printf("reload at resume: %d\n", (int) hts_reload_bundles(opt));
    live_cookie(opt, "C", "c3");
    hts_setpause(opt, 0);
    live_stage = 4;
  }
  return 1;
}

/* The GUI thread: reload while the engine waits in the pause, then let the
   loop callback resume it. */
static void *live_thread(void *unused) {
  unsigned int before = 0, done = 0;
  int i;

  (void) unused;
  for (i = 0; i < 2000 && !(live_stage == 2 && hts_is_testing(poll_opt) == 5);
       i++)
    usleep(10000);
  if (live_stage != 2) {
    printf("pause: never reached\n");
    return NULL;
  }
  /* only the count matters here */
  (void) !hts_reload_status(poll_opt, &before, NULL, 0);
  live_bundle("LiveUA/2", "tok2", "b2");
  printf("reload in pause: %d\n", (int) hts_reload_bundles(poll_opt));
  for (i = 0; i < 1000 && done == before; i++) {
    usleep(10000);
    (void) !hts_reload_status(poll_opt, &done, NULL, 0);
  }
  if (done == before) {
    printf("reload in pause: not applied\n");
    hts_setpause(poll_opt, 0);
    live_stage = 4;
  } else {
    char error[256];
    const hts_boolean ok =
        hts_reload_status(poll_opt, &done, error, sizeof(error));

    printf("reload in pause: done=%u ok=%d error=%s\n", done - before, ok,
           error);
    live_stage = 3;
  }
  return NULL;
}

static int live_main(int argc, char **argv) {
  static char av[][40] = {"transferpoll",
                          "http://live.test/#httrack-bundle=live",
                          "-O",
                          "--quiet",
                          "--robots=0",
                          "-c4",
                          "--max-time=60",
                          "-P",
                          "--bundle-dir",
                          "--disable-security-limits",
                          "-%c0",
                          "-%N1"};
  char *args[16];
  pthread_t thread;
  int argn = 0;
  int rc;

  if (argc != 4) {
    fprintf(stderr,
            "usage: transferpoll --live-login <bundle dir> <proxy> <outdir>\n");
    return 2;
  }
  live_dir = argv[1];
  live_bundle("LiveUA/1", "tok1", "b1");
  hts_init();
  poll_opt = hts_create_opt();
  if (poll_opt == NULL)
    return 2;
  CHAIN_FUNCTION(poll_opt, xfrstatus, live_xfr, NULL);
  CHAIN_FUNCTION(poll_opt, check_html, live_html, NULL);
  CHAIN_FUNCTION(poll_opt, loop, live_tick, NULL);
  args[argn++] = av[0];
  args[argn++] = av[1];
  args[argn++] = av[2];
  args[argn++] = argv[3];
  args[argn++] = av[3];
  args[argn++] = av[4];
  args[argn++] = av[5];
  args[argn++] = av[6];
  args[argn++] = av[7];
  args[argn++] = argv[2];
  args[argn++] = av[8];
  args[argn++] = argv[1];
  /* no connection pacing, so the socket wait runs only for the pause */
  args[argn++] = av[9];
  args[argn++] = av[10];
  args[argn++] = av[11];
  args[argn] = NULL;
  if (pthread_create(&thread, NULL, live_thread, NULL) != 0)
    return 2;
  rc = hts_main2(argn, args, poll_opt);
  live_stage = 5;
  pthread_join(thread, NULL);
  printf("rc: %d\n", rc);
  hts_free_opt(poll_opt);
  hts_uninit();
  return 0;
}

int main(int argc, char **argv) {
  static char av[][16] = {"transferpoll",  "-O", "--quiet", "--robots=0", "-c4",
                          "--max-time=60", "-%N"};
  char *args[16];
  pthread_t thread;
  time_t start;
  int argn = 0;
  int rc;

  if (argc > 1 && strcmp(argv[1], "--live-login") == 0)
    return live_main(argc - 1, argv + 1);
  if (argc == 5 && strcmp(argv[1], "--cancel") == 0) {
    cancel_mode = 1;
    argv++;
    argc--;
  } else if (argc == 5 && strcmp(argv[1], "--cancel-busy") == 0) {
    cancel_mode = 2;
    argv++;
    argc--;
  } else if (argc == 6 && (strcmp(argv[1], "--pause") == 0 ||
                           strcmp(argv[1], "--pause-stop") == 0 ||
                           strcmp(argv[1], "--pause-abort") == 0)) {
    pause_mode = strcmp(argv[1], "--pause") == 0        ? 1
                 : strcmp(argv[1], "--pause-stop") == 0 ? 2
                                                        : 3;
    pause_log = argv[2];
    argv += 2;
    argc -= 2;
  }
  if (argc != 4) {
    fprintf(stderr, "usage: transferpoll [--cancel|--cancel-busy|"
                    "--pause LOG|--pause-stop LOG|--pause-abort LOG] "
                    "<url_fil prefix> <url> <outdir>\n");
    return 2;
  }
  poll_want = argv[1];
  pause_outdir = argv[3];
  hts_init();
  poll_opt = hts_create_opt();
  if (poll_opt == NULL) {
    fprintf(stderr, "hts_create_opt failed\n");
    return 2;
  }
  CHAIN_FUNCTION(poll_opt, loop, check_tick, NULL);
  CHAIN_FUNCTION(poll_opt, end, end_warn, NULL);
  CHAIN_FUNCTION(poll_opt, linkfailed, count_linkfailed, NULL);
  args[argn++] = av[0];
  args[argn++] = argv[2];
  args[argn++] = av[1];
  args[argn++] = argv[3];
  args[argn++] = av[2];
  args[argn++] = av[3];
  args[argn++] = av[4];
  args[argn++] = av[5];
  if (pause_mode)
    args[argn++] = av[6];
  /* one more option, such as --stats-patterns */
  if (getenv("TRANSFERPOLL_ARG") != NULL)
    args[argn++] = getenv("TRANSFERPOLL_ARG");
  args[argn] = NULL;

  /* the first call only turns the copy on */
  printf("first: %d\n",
         hts_get_transfers(poll_opt, NULL, 0, sizeof(hts_transfer)));
  if (pthread_create(&thread, NULL, poll_thread, NULL) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    return 2;
  }
  start = time(NULL);
  rc = hts_main2(argn, args, poll_opt);
  pthread_mutex_lock(&poll_lock);
  poll_done = 1;
  pthread_mutex_unlock(&poll_lock);
  /* the join orders the poller's counters before the reads below */
  pthread_join(thread, NULL);

  printf("rc: %d\n", rc);
  printf("seconds: %ld\n", (long) (time(NULL) - start));
  printf("polls: %d rows: %d bad: %d\n", poll_calls, poll_rows, poll_bad);
  printf("ticks: %d bad: %d\n", tick_checked, tick_bad);
  printf("stats ticks bad: %d\n", stats_bad);
  /* the mirror is over, and its last stats stay readable */
  {
    hts_mirror_stats st;
    const int got = HTS_GET_STATS_COPY(poll_opt, &st);
    const hts_stat_struct *const live = hts_get_stats(poll_opt);

    printf("stats after: %d links: %d files: %d counters: %s\n", got,
           st.lien_tot, st.stat.stat_files,
           live != NULL && st.stat.stat_errors == live->stat_errors &&
                   st.stat.stat_warnings == live->stat_warnings &&
                   st.stat.stat_infos == live->stat_infos &&
                   st.stat.HTS_TOTAL_RECV == live->HTS_TOTAL_RECV &&
                   st.stat.stat_bytes == live->stat_bytes
               ? "same"
               : "differ");
    printf("linkfailed-calls: %d failures: %d\n", linkfailed_calls,
           got == 1 ? st.stat.stat_transport_failures : -1);
  }
  /* the mirror is over, so no row is left */
  printf("after: %d\n",
         hts_get_transfers(poll_opt, NULL, 0, sizeof(hts_transfer)));
  hts_free_opt(poll_opt);
  hts_uninit();
  return 0;
}
