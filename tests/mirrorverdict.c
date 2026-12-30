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

/* Reads hts_mirror_completed() the way an embedding GUI does: around one real
   mirror driven through hts_main2(), and from inside the end callback, which
   is where WinHTTrack reads it. 465_local-mirror-completed.test runs it once
   per case named by argv[1]: finish, stop, why or refuse. 2678 runs caps,
   2684 linkfailed, 2703 ftp-stop, ftp-cut and ftp-skip, 2706 http-cut, 2801
   parse-quit and parse-fault, 2802 ready-quit, 2810 wait-stop (stop during a
   -#u wait), 2812 and 2844 challenge, 2817 outcome-reuse,
   2831 robots-quit and robots-allow, 3193 slot-quit, slot-fault, drain-quit
   and drain-fault. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "httrack-library.h"
#include "htsopt.h"
#include "htsdefines.h"

static int stop_asked = 0;
static hts_boolean outcome_mode = HTS_FALSE;
static int skip_mode = 0;
static hts_boolean cut_mode = HTS_FALSE;
static hts_boolean fault_mode = HTS_FALSE;

/* The highest stat_transport_failures the loop callback was handed, which is
   the only reading covering hts_loop_tick's own refresh. */
static int tick_failures = 0;
static int tick_count = 0;

static int watch_failures(t_hts_callbackarg *carg, httrackp *opt,
                          lien_back *back, int back_max, int back_index,
                          int lien_tot, int lien_ntot, int stat_time,
                          hts_stat_struct *stats) {
  (void) carg;
  (void) opt;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  tick_count++;
  if (stats != NULL && stats->stat_transport_failures > tick_failures)
    tick_failures = stats->stat_transport_failures;
  return 1;
}

/* The Stop button, pushed at the engine's first progress tick. */
static int stop_now(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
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
  if (!stop_asked) {
    stop_asked = 1;
    printf("stop: requested\n"); /* the run really reached a progress tick */
  }
  hts_request_stop(opt, HTS_FALSE);
  return 1; /* keep going; the stop request is what ends the mirror */
}

/* WebHTTrack's Stop: a link found asks the parser to poll, and the loop
   callback it then runs returns 0. */
static int poll_on_link(t_hts_callbackarg *carg, httrackp *opt, char *link) {
  (void) carg;
  (void) link;
  (void) hts_is_parsing(opt, 1);
  return 1;
}

static int quit_in_parse(t_hts_callbackarg *carg, httrackp *opt,
                         lien_back *back, int back_max, int back_index,
                         int lien_tot, int lien_ntot, int stat_time,
                         hts_stat_struct *stats) {
  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  /* Page 0 would quit in the start URL's probe, before any page came in. A
     type probe ticks with the poll flag set, and parse_poll() clears it. */
  if (opt->state._hts_in_html_parsing != 1 || lien_tot < 1 ||
      opt->state._hts_in_html_poll)
    return 1;
  if (!stop_asked) {
    stop_asked = 1;
    /* 2801 requires state 1: a page being parsed */
    printf("quit: requested in state %d\n", opt->state._hts_in_html_parsing);
  }
  /* parse-fault: a fatal write in the same poll, as a full disk sets it */
  if (fault_mode)
    opt->state.exit_xh = -1;
  return 0;
}

/* Quit once, while the parser waits for a new host's robots.txt. */
static int quit_in_robots_wait(t_hts_callbackarg *carg, httrackp *opt,
                               lien_back *back, int back_max, int back_index,
                               int lien_tot, int lien_ntot, int stat_time,
                               hts_stat_struct *stats) {
  (void) carg;
  (void) back_max;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (stop_asked || back_index < 0 || opt->state._hts_in_html_parsing != 1 ||
      strcmp(back[back_index].url_fil, "/robots.txt") != 0)
    return 1;
  stop_asked = 1;
  printf("quit: requested in the robots.txt wait\n");
  return 0;
}

/* slot-quit, slot-fault: queue $MIRRORVERDICT_ADD, then quit once on the slot
   ending with $MIRRORVERDICT_QUIT_FIL. slot-fault also sets a fault. A set
   $MIRRORVERDICT_QUIT_STATE picks the parse state, and otherwise the slot must
   be in flight. A QUIT_FIL of "-" picks a tick that names no slot. */
static int quit_at_slot(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
                        int back_max, int back_index, int lien_tot,
                        int lien_ntot, int stat_time, hts_stat_struct *stats) {
  static int added = 0;
  const char *const add = getenv("MIRRORVERDICT_ADD");
  const char *const fil = getenv("MIRRORVERDICT_QUIT_FIL");
  const char *const state = getenv("MIRRORVERDICT_QUIT_STATE");
  size_t len, flen;

  (void) carg;
  (void) back_max;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (add != NULL && !added) {
    char url[1024];
    char *urls[] = {url, NULL};

    added = 1;
    snprintf(url, sizeof(url), "%s", add);
    if (!hts_addurl(opt, urls))
      printf("add: refused\n");
    return 1;
  }
  if (stop_asked || fil == NULL)
    return 1;
  if (state != NULL && opt->state._hts_in_html_parsing != atoi(state))
    return 1;
  if (strcmp(fil, "-") == 0) {
    if (back != NULL && back_index >= 0)
      return 1;
  } else {
    if (back == NULL || back_index < 0)
      return 1;
    if (state == NULL && back[back_index].status <= 0)
      return 1;
    len = strlen(back[back_index].url_fil);
    flen = strlen(fil);
    if (len < flen || strcmp(back[back_index].url_fil + len - flen, fil) != 0)
      return 1;
  }
  stop_asked = 1;
  printf("quit: slot %s in state %d\n",
         back != NULL && back_index >= 0 ? back[back_index].url_fil : "-",
         opt->state._hts_in_html_parsing);
  if (fault_mode)
    opt->state.exit_xh = -1;
  return 0;
}

/* drain-quit, drain-fault: pause by the lock $MIRRORVERDICT_PAUSE_LOCK in a
   transfer, then quit in the drain tick after the engine took the lock.
   drain-fault also sets a fault. */
static int quit_in_drain(t_hts_callbackarg *carg, httrackp *opt,
                         lien_back *back, int back_max, int back_index,
                         int lien_tot, int lien_ntot, int stat_time,
                         hts_stat_struct *stats) {
  static int locked = 0;
  const char *const lock = getenv("MIRRORVERDICT_PAUSE_LOCK");
  struct stat st;

  (void) carg;
  (void) back_max;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (stop_asked || lock == NULL)
    return 1;
  if (!locked) {
    FILE *fp;

    if (back == NULL || back_index < 0 || back[back_index].status <= 0 ||
        (fp = fopen(lock, "wb")) == NULL)
      return 1;
    fclose(fp);
    locked = 1;
    return 1;
  }
  if (stat(lock, &st) == 0)
    return 1;
  stop_asked = 1;
  printf("quit: in the drain, slot %d\n", back_index);
  if (fault_mode)
    opt->state.exit_xh = -1;
  return 0;
}

/* A wrapper that allows every /nobots/ link, whatever robots.txt says. */
static int allow_nobots(t_hts_callbackarg *carg, httrackp *opt, const char *adr,
                        const char *fil, int status) {
  (void) carg;
  (void) opt;
  (void) adr;
  return strncmp(fil, "/nobots/", 8) == 0 ? 0 : status;
}

/* Quit once a transfer has fully arrived, before the parser takes it. */
static int quit_when_ready(t_hts_callbackarg *carg, httrackp *opt,
                           lien_back *back, int back_max, int back_index,
                           int lien_tot, int lien_ntot, int stat_time,
                           hts_stat_struct *stats) {
  int i;

  (void) carg;
  (void) opt;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  for (i = 0; back != NULL && i < back_max; i++) {
    if (back[i].status == 0 && back[i].r.statuscode == 200) {
      if (!stop_asked) {
        stop_asked = 1;
        printf("quit: ready\n");
      }
      return 0;
    }
  }
  return 1;
}

/* Once the file $MIRRORVERDICT_TRIGGER names appears, push Stop (ftp-stop),
   or cancel the save path it holds (ftp-skip). ftp-cut and http-cut push a
   first Stop without resume there, and the second once "<trigger>.second"
   appears. */
static int trigger_cancel(t_hts_callbackarg *carg, httrackp *opt,
                          lien_back *back, int back_max, int back_index,
                          int lien_tot, int lien_ntot, int stat_time,
                          hts_stat_struct *stats) {
  static int fired = 0;
  const char *const trigger = getenv("MIRRORVERDICT_TRIGGER");
  char line[2048];
  FILE *fp;

  if (fired == 1 && cut_mode && trigger != NULL &&
      snprintf(line, sizeof(line), "%s.second", trigger) < (int) sizeof(line) &&
      (fp = fopen(line, "rb")) != NULL) {
    fclose(fp);
    fired = 2;
    hts_request_stop(opt, HTS_FALSE);
    printf("cut: requested\n");
    fflush(stdout);
    return 1;
  }

  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (fired || trigger == NULL || (fp = fopen(trigger, "rb")) == NULL)
    return 1;
  if (fgets(line, (int) sizeof(line), fp) != NULL) {
    line[strcspn(line, "\n")] = '\0';
    fired = 1;
    if (skip_mode) {
      hts_cancel_file_push(opt, line);
    } else {
      hts_request_stop(opt, !cut_mode);
    }
    printf("%s: requested\n", skip_mode  ? "skip"
                              : cut_mode ? "finish"
                                         : "stop");
    fflush(stdout);
  }
  fclose(fp);
  return 1;
}

/* A GUI raising -c past the cap mid-crawl, as WinHTTrack's option dialog does
   through copy_htsopt(). */
static int raise_sockets(t_hts_callbackarg *carg, httrackp *opt,
                         lien_back *back, int back_max, int back_index,
                         int lien_tot, int lien_ntot, int stat_time,
                         hts_stat_struct *stats) {
  static int raised = 0;

  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (!raised) {
    httrackp *from = hts_create_opt();

    raised = 1;
    if (from == NULL)
      return 0;
    from->maxsoc = 1000;
    copy_htsopt(from, opt);
    hts_free_opt(from);
    printf("caps: raised\n");
  }
  return 1;
}

/* The Refuse case: a start callback saying no makes httpmirror() give up
   before its crawl, which is a mirror that started and failed. */
static int refuse_start(t_hts_callbackarg *carg, httrackp *opt) {
  (void) carg;
  (void) opt;
  printf("start: refused\n");
  return 0; /* 0 aborts the mirror */
}

static const char *verdict_name(hts_tristate verdict) {
  if (verdict == HTS_DEFAULT)
    return "default";
  if (verdict == HTS_TRUE)
    return "true";
  if (verdict == HTS_FALSE)
    return "false";
  return "bogus";
}

static int linkfailed_calls = 0;

static void print_linkfailed(t_hts_callbackarg *carg, httrackp *opt,
                             const char *adr, const char *fil, int statuscode,
                             const char *msg) {
  (void) carg;
  (void) opt;
  linkfailed_calls++;
  printf("linkfailed: %s%s %d %s\n", adr, fil, statuscode,
         msg[0] != '\0' ? "msg" : "nomsg");
}

static int challenge_paused = 0;
static int quiet_resumes = 0;
static int paused_ticks = 0;
static int resumed = 0;
static long srvlog_at_pause = -1;
static int baseline_taken = 0; /* srvlog_at_pause is this pause's */
static int reloads_in_pause = 0;
static int reload_url_paused = 0; /* the $MIRRORVERDICT_RELOAD URL paused */
static int reload_asked = 0;
static unsigned int reloads_at_ask = 0;

/* Bytes in the server log $MIRRORVERDICT_SRVLOG, or -1. */
static long srvlog_size(void) {
  const char *const path = getenv("MIRRORVERDICT_SRVLOG");
  struct stat st;

  return path != NULL && stat(path, &st) == 0 ? (long) st.st_size : -1;
}

/* Pauses on a bot challenge and on a redirect the engine takes for a login
   page, as a GUI that reopens a browser there would. */
static hts_challenge_action on_challenge(t_hts_callbackarg *carg, httrackp *opt,
                                         const hts_challenge *challenge) {
  (void) carg;
  printf("challenge: %s %d %s %s %s\n",
         challenge->reason == HTS_CHALLENGE_BOT        ? "bot"
         : challenge->reason == HTS_CHALLENGE_REDIRECT ? "redirect"
                                                       : "bogus",
         challenge->status, challenge->url,
         challenge->location[0] != '\0' ? challenge->location : "-",
         challenge->looks_like_login ? "login" : "-");
  if (challenge->bundle != NULL)
    printf("challenge-bundle: %s %s %s %s\n", challenge->url, challenge->bundle,
           challenge->login != NULL ? challenge->login : "-",
           challenge->hits_login ? "hits" : "-");
  printf("challenge-target: %s %s %s\n", challenge->url, challenge->target,
         challenge->bundle_url != NULL ? challenge->bundle_url : "-");
  if (challenge->reason != HTS_CHALLENGE_BOT && !challenge->looks_like_login)
    return HTS_CHALLENGE_CONTINUE;
  challenge_paused++;
  if (!reload_asked && getenv("MIRRORVERDICT_RELOAD") != NULL &&
      strcmp(challenge->url, getenv("MIRRORVERDICT_RELOAD")) == 0)
    reload_url_paused = 1;
  /* the hook runs paused, so a flag keeps the first challenge's baseline */
  if (!baseline_taken) {
    baseline_taken = 1;
    srvlog_at_pause = srvlog_size();
  }
  return HTS_CHALLENGE_PAUSE;
}

/* Resumes the first pause after 30 ticks, as a leaked request reached the
   server by tick 22, and the rest after 3. Counts the resumes before which
   the server saw no request. */
static int resume_challenge(t_hts_callbackarg *carg, httrackp *opt,
                            lien_back *back, int back_max, int back_index,
                            int lien_tot, int lien_ntot, int stat_time,
                            hts_stat_struct *stats) {
  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  /* a GUI's re-login: reload during that one pause, and count it only if it
     is done before the resume */
  if (reload_url_paused && hts_setpause(opt, -1)) {
    unsigned int done = 0;

    if (!reload_asked) {
      reload_asked = 1;
      (void) !hts_reload_status(opt, &reloads_at_ask, NULL, 0);
      if (hts_reload_bundles(opt) != HTS_LIVE_OK)
        printf("reload: not queued\n");
    } else if (hts_reload_status(opt, &done, NULL, 0) &&
               done > reloads_at_ask) {
      reloads_in_pause = (int) (done - reloads_at_ask);
    }
  }
  if (hts_setpause(opt, -1) && ++paused_ticks >= (resumed ? 3 : 30)) {
    resumed = 1;
    if (srvlog_at_pause >= 0 && srvlog_size() == srvlog_at_pause)
      quiet_resumes++;
    paused_ticks = 0;
    baseline_taken = 0;
    reload_url_paused = 0;
    (void) hts_setpause(opt, 0);
  }
  return 1;
}

/* WinHTTrack reads the verdict here: its end callback raises a flag and its
   polling loop then calls hts_mirror_completed(). */
static int end_verdict(t_hts_callbackarg *carg, httrackp *opt) {
  (void) carg;
  printf("end: %s\n", verdict_name(hts_mirror_completed(opt)));
  if (outcome_mode)
    printf("end-outcome: %d\n", (int) hts_get_mirror_outcome(opt, NULL));
  return 1;
}

int main(int argc, char **argv) {
  /* Arrays rather than string literals: hts_main2() takes a writable argv.
     av[0..2] are placed by hand below, the rest appended by the loop. */
  static char av[][16] = {"mirrorverdict", "-O",  "--why",         "--quiet",
                          "--robots=0",    "-c1", "--max-time=120"};
  const size_t av_loop_from = 3;
  httrackp *opt;
  char *args[16];
  size_t i;
  int argn = 0;
  int rc;
  hts_boolean triggered;

  if (argc < 4) {
    fprintf(stderr,
            "usage: mirrorverdict"
            " finish|stop|why|refuse|transport|transport-twice|caps|linkfailed|"
            "ftp-stop|ftp-cut|ftp-skip|http-cut|wait-stop|parse-quit|"
            "parse-fault|ready-quit|challenge|outcome-reuse|robots-quit|"
            "robots-allow|slot-quit|slot-fault|drain-quit|drain-fault"
            " <url>"
            " <outdir>"
            " [url...]\n");
    return 2;
  }
  triggered =
      strncmp(argv[1], "ftp-", 4) == 0 || strncmp(argv[1], "http-", 5) == 0;
  hts_init();
  opt = hts_create_opt();
  if (opt == NULL) {
    fprintf(stderr, "hts_create_opt failed\n");
    return 2;
  }
  printf("before: %s\n", verdict_name(hts_mirror_completed(opt)));

  CHAIN_FUNCTION(opt, end, end_verdict, NULL);
  if (strcmp(argv[1], "stop") == 0 || strcmp(argv[1], "wait-stop") == 0)
    CHAIN_FUNCTION(opt, loop, stop_now, NULL);
  fault_mode = strcmp(argv[1], "parse-fault") == 0 ||
               strcmp(argv[1], "slot-fault") == 0 ||
               strcmp(argv[1], "drain-fault") == 0;
  outcome_mode = strcmp(argv[1], "outcome-reuse") == 0;
  if (strcmp(argv[1], "parse-quit") == 0 ||
      strcmp(argv[1], "parse-fault") == 0) {
    CHAIN_FUNCTION(opt, linkdetected, poll_on_link, NULL);
    CHAIN_FUNCTION(opt, loop, quit_in_parse, NULL);
  }
  if (strcmp(argv[1], "ready-quit") == 0)
    CHAIN_FUNCTION(opt, loop, quit_when_ready, NULL);
  if (strcmp(argv[1], "robots-quit") == 0)
    CHAIN_FUNCTION(opt, loop, quit_in_robots_wait, NULL);
  if (strncmp(argv[1], "slot-", 5) == 0)
    CHAIN_FUNCTION(opt, loop, quit_at_slot, NULL);
  if (strncmp(argv[1], "drain-", 6) == 0)
    CHAIN_FUNCTION(opt, loop, quit_in_drain, NULL);
  if (strcmp(argv[1], "robots-allow") == 0)
    CHAIN_FUNCTION(opt, check_link, allow_nobots, NULL);
  if (strcmp(argv[1], "refuse") == 0)
    CHAIN_FUNCTION(opt, start, refuse_start, NULL);
  if (strncmp(argv[1], "transport", 9) == 0)
    CHAIN_FUNCTION(opt, loop, watch_failures, NULL);
  if (strcmp(argv[1], "caps") == 0)
    CHAIN_FUNCTION(opt, loop, raise_sockets, NULL);
  if (strcmp(argv[1], "linkfailed") == 0 || triggered)
    CHAIN_FUNCTION(opt, linkfailed, print_linkfailed, NULL);
  if (strcmp(argv[1], "challenge") == 0) {
    CHAIN_FUNCTION(opt, challenge, on_challenge, NULL);
    CHAIN_FUNCTION(opt, loop, resume_challenge, NULL);
  }
  if (triggered) {
    skip_mode = strcmp(argv[1], "ftp-skip") == 0;
    cut_mode = strstr(argv[1], "-cut") != NULL;
    CHAIN_FUNCTION(opt, loop, trigger_cancel, NULL);
  }

  args[argn++] = av[0];
  args[argn++] = argv[2];
  args[argn++] = av[1];
  args[argn++] = argv[3];
  if (strcmp(argv[1], "why") == 0) {
    args[argn++] = av[2];
    args[argn++] = argv[2]; /* --why asks about the URL it was given */
  }
  for (i = av_loop_from; i < sizeof(av) / sizeof(av[0]); i++)
    args[argn++] = av[i];
  /* Extra URLs keep a crawl going past the first failure, which is what makes
     the loop callback fire again afterwards. */
  for (i = 4; (int) i < argc; i++) {
    if ((size_t) argn + 1 >= sizeof(args) / sizeof(args[0])) {
      fprintf(stderr, "too many URLs\n");
      return 2;
    }
    args[argn++] = argv[i];
  }
  args[argn] = NULL;
  rc = hts_main2(argn, args, opt);

  printf("rc: %d\n", rc);
  printf("exit_xh: %d\n", opt->state.exit_xh);
  if (strcmp(argv[1], "linkfailed") == 0 || triggered) {
    const hts_stat_struct *after = hts_get_stats(opt);

    printf("linkfailed-calls: %d failures: %d\n", linkfailed_calls,
           after != NULL ? after->stat_transport_failures : -1);
  }
  if (strcmp(argv[1], "challenge") == 0)
    printf("challenge-pauses: %d quiet: %d reloads-in-pause: %d\n",
           challenge_paused, quiet_resumes, reloads_in_pause);
  if (strncmp(argv[1], "transport", 9) == 0) {
    /* The count is zeroed only when the next mirror starts, so it survives
       past hts_main2()'s return. */
    const hts_stat_struct *after = hts_get_stats(opt);

    printf("tick-failures: %d ticks: %d\n", tick_failures, tick_count);
    printf("after-failures: %d\n",
           after != NULL ? after->stat_transport_failures : -1);
  }
  /* The URL list is the primary alone, so a count above zero here is a leak
     from the mirror before it. */
  if (strcmp(argv[1], "transport-twice") == 0) {
    char dir2[1024];
    const hts_stat_struct *again;
    int n = 0;

    if (snprintf(dir2, sizeof(dir2), "%s.second", argv[3]) >=
        (int) sizeof(dir2)) {
      fprintf(stderr, "outdir too long\n");
      return 2;
    }
    args[n++] = av[0];
    args[n++] = argv[2];
    args[n++] = av[1];
    args[n++] = dir2;
    for (i = av_loop_from; i < sizeof(av) / sizeof(av[0]); i++)
      args[n++] = av[i];
    args[n] = NULL;
    rc = hts_main2(n, args, opt);
    again = hts_get_stats(opt);
    printf("second-rc: %d\n", rc);
    printf("second-failures: %d\n",
           again != NULL ? again->stat_transport_failures : -1);
  }

  /* A second run on the same opt that fails before its mirror starts. */
  if (strcmp(argv[1], "outcome-reuse") == 0) {
    static char bad[][24] = {"mirrorverdict", "--no-such-option-at-all"};
    char *again[] = {bad[0], bad[1], NULL};
    const char *why = "unset";
    const int first = (int) hts_get_mirror_outcome(opt, &why);
    int second;

    printf("outcome: %d %s\n", first, why != NULL ? why : "(null)");
    why = "unset";
    rc = hts_main2(2, again, opt);
    printf("second-rc: %d\n", rc);
    second = (int) hts_get_mirror_outcome(opt, &why);
    printf("second-outcome: %d %s\n", second, why != NULL ? why : "(null)");
  }

  printf("after: %s\n", verdict_name(hts_mirror_completed(opt)));
  hts_free_opt(opt);
  hts_uninit();
  return 0;
}
