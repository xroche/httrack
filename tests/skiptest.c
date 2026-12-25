/* Presses Skip the way a front end would, at a moment the wrapper argument
 * picks:
 *   (none)      at the first loop call, as the cache opens and no page parses
 *   phase       never: prints the phase each detected link sees
 *   parse       during the link test of the page's link "d"
 *   add2=BASE   after adding BASE/u1 and BASE/u2, in the first link test
 *   add3=BASE   after adding BASE/u1 to u3, in the first wait for a socket
 *   nest=BASE   in a parse's socket wait, has --control ($SKIPTEST_CTL) add
 *               BASE/u1, then presses in u1's type wait
 *   robots=ROOT pauses after the start page, has --control add ROOT/hops/
 *               tolocalmap and ROOT/skipadd/u2, and presses in the first one's
 *               wait for localhost's robots.txt
 *   wait=BASE   in the main loop's socket wait for slow.gif, and adds BASE/u1
 *   hop         in a link test's wait for localhost's robots.txt */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "httrack-library.h"

static enum {
  MODE_FIRST,
  MODE_PHASE,
  MODE_PARSE,
  MODE_ADD2,
  MODE_ADD3,
  MODE_NEST,
  MODE_ROBOTS,
  MODE_WAIT,
  MODE_HOP
} mode;

static char base[256];
static int seen_d = 0, seen_n1 = 0;

static void press_skip(httrackp *opt) {
  printf("skiptest: Skip in phase %d\n", hts_is_testing(opt));
  hts_cancel_parsing(opt);
  (void) hts_is_parsing(opt, 0); /* asks the parse to poll, as a GUI does */
  fflush(stdout);
}

static void add_urls(httrackp *opt, int count) {
  static char u[3][300];
  static char *urls[4];
  int i;

  for (i = 0; i < count; i++) {
    snprintf(u[i], sizeof(u[i]), "%s/u%d", base, i + 1);
    urls[i] = u[i];
  }
  urls[count] = NULL;
  if (!hts_addurl(opt, urls))
    printf("skiptest: hts_addurl failed\n");
}

/* Appends to the --control file a resume, or the add of the mode's URLs. */
static void control_send(int add) {
  const char *const ctl = getenv("SKIPTEST_CTL");
  FILE *const fp = ctl != NULL ? fopen(ctl, "a") : NULL;

  if (fp == NULL) {
    printf("skiptest: cannot open SKIPTEST_CTL\n");
    return;
  }
  if (add && mode == MODE_ROBOTS)
    fprintf(fp,
            "{\"v\":1,\"id\":\"a\",\"cmd\":\"add_url\",\"urls\":"
            "[\"%s/hops/tolocalmap\",\"%s/skipadd/u2\"]}\n",
            base, base);
  else if (add)
    fprintf(fp,
            "{\"v\":1,\"id\":\"a\",\"cmd\":\"add_url\",\"urls\":[\"%s/u1\"]}\n",
            base);
  else
    fprintf(fp, "{\"v\":1,\"id\":\"r\",\"cmd\":\"resume\"}\n");
  fclose(fp);
}

static int on_loop(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
                   int back_max, int back_index, int lien_tot, int lien_ntot,
                   int stat_time, hts_stat_struct *stats) {
  static int added = 0, done = 0, resumed = 0, paused = 0;
  const int phase = hts_is_testing(opt);

  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (done)
    return 1;
  switch (mode) {
  case MODE_FIRST:
    done = 1;
    press_skip(opt);
    break;
  case MODE_PHASE:
    break;
  case MODE_PARSE:
    if (seen_d && phase == 1) {
      done = 1;
      press_skip(opt);
    }
    break;
  case MODE_ADD2:
  case MODE_ADD3:
    /* add3 waits for the start page's links, so their types are delayed */
    if (!added && phase == 0 && (mode == MODE_ADD2 || lien_tot >= 2)) {
      added = 1;
      add_urls(opt, mode == MODE_ADD2 ? 2 : 3);
    } else if (added && phase == (mode == MODE_ADD2 ? 1 : 5)) {
      done = 1;
      press_skip(opt);
    }
    break;
  case MODE_NEST:
    if (!resumed) { /* --control starts the crawl paused */
      resumed = 1;
      control_send(0);
    }
    /* engine phase 6 (5 here) with a slot: the wait of the user interaction
       that follows a link's type wait; with none: a wait for a socket */
    if (!paused) {
      if (seen_n1 && phase == 0 && back_index >= 0 &&
          strstr(back[back_index].url_fil, "/skipadd/n") != NULL) {
        paused = 1;
        hts_setpause(opt, 1);
      }
    } else if (phase != 5) {
      break;
    } else if (back_index < 0) {
      hts_setpause(opt, 0); /* a wait for a socket: retry, or let u1 start */
      paused = added;
    } else if (!added) {
      added = 1;
      control_send(1);
    } else if (strstr(back[back_index].url_fil, "/skipadd/u1") != NULL) {
      done = 1;
      press_skip(opt);
    }
    break;
  case MODE_ROBOTS:
    if (!resumed) {
      resumed = 1;
      control_send(0);
    }
    if (!added) {
      if (phase == 0 && lien_tot >= 3) { /* the start page is parsed */
        added = 1;
        hts_setpause(opt, 1);
        control_send(1);
      }
    } else if (phase == 5 && back_index < 0) {
      hts_setpause(opt, 0); /* the add waits for a socket */
    } else if (phase == 5 && back_index >= 0 && back[back_index].status > 0 &&
               strcmp(back[back_index].url_fil, "/robots.txt") == 0 &&
               strncmp(back[back_index].url_adr, "localhost", 9) == 0) {
      done = 1;
      press_skip(opt);
    }
    break;
  case MODE_WAIT:
    if (phase == 5 && back_index >= 0 &&
        strcmp(back[back_index].url_fil, "/skipadd/slow.gif") == 0) {
      done = 1;
      press_skip(opt);
      add_urls(opt, 1);
    }
    break;
  case MODE_HOP:
    if (phase == 1 && back_index >= 0 && back[back_index].status > 0 &&
        strcmp(back[back_index].url_fil, "/robots.txt") == 0 &&
        strncmp(back[back_index].url_adr, "localhost", 9) == 0) {
      done = 1;
      press_skip(opt);
    }
    break;
  }
  return 1;
}

static int link_detected(t_hts_callbackarg *carg, httrackp *opt, char *link) {
  (void) carg;
  if (mode == MODE_PHASE) {
    printf("skiptest: link %s in phase %d\n", link, hts_is_testing(opt));
    fflush(stdout);
  } else if (strcmp(link, "d") == 0) {
    seen_d = 1;
  } else if (strcmp(link, "n1") == 0) {
    seen_n1 = 1;
  }
  return 1;
}

/* Prototypes first: the tree builds with -Wmissing-prototypes as an error. */
EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv);

EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv) {
  const char *const comma = argv != NULL ? strchr(argv, ',') : NULL;
  const char *const arg = comma != NULL ? comma + 1 : "";

  if (strcmp(arg, "phase") == 0)
    mode = MODE_PHASE;
  else if (strcmp(arg, "parse") == 0)
    mode = MODE_PARSE;
  else if (strncmp(arg, "add2=", 5) == 0 || strncmp(arg, "add3=", 5) == 0)
    mode = arg[3] == '2' ? MODE_ADD2 : MODE_ADD3;
  else if (strncmp(arg, "nest=", 5) == 0)
    mode = MODE_NEST;
  else if (strncmp(arg, "robots=", 7) == 0)
    mode = MODE_ROBOTS;
  else if (strncmp(arg, "wait=", 5) == 0)
    mode = MODE_WAIT;
  else if (strcmp(arg, "hop") == 0)
    mode = MODE_HOP;
  else
    mode = MODE_FIRST;
  if (mode == MODE_ADD2 || mode == MODE_ADD3 || mode == MODE_NEST ||
      mode == MODE_WAIT)
    snprintf(base, sizeof(base), "%s", arg + 5);
  else if (mode == MODE_ROBOTS)
    snprintf(base, sizeof(base), "%s", arg + 7);
  CHAIN_FUNCTION(opt, loop, on_loop, NULL);
  CHAIN_FUNCTION(opt, linkdetected, link_detected, NULL);
  return 1;
}
