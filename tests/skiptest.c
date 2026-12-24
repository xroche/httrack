/* Presses Skip the way a front end would, at a moment the wrapper argument
 * picks:
 *   (none)      at the first loop call, as the cache opens and no page parses
 *   phase       never: prints the phase each detected link sees
 *   parse       during the link test of the page's link "d"
 *   add2=BASE   after adding BASE/u1 and BASE/u2, in the first link test
 *   add3=BASE   after adding BASE/u1 to u3, in the first wait for a socket */

#include <stdio.h>
#include <string.h>

#include "httrack-library.h"

static enum { MODE_FIRST, MODE_PHASE, MODE_PARSE, MODE_ADD2, MODE_ADD3 } mode;

static char base[256];
static int seen_d = 0;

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

static int on_loop(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
                   int back_max, int back_index, int lien_tot, int lien_ntot,
                   int stat_time, hts_stat_struct *stats) {
  static int added = 0, done = 0;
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
  else
    mode = MODE_FIRST;
  if (mode == MODE_ADD2 || mode == MODE_ADD3)
    snprintf(base, sizeof(base), "%s", arg + 5);
  CHAIN_FUNCTION(opt, loop, on_loop, NULL);
  CHAIN_FUNCTION(opt, linkdetected, link_detected, NULL);
  return 1;
}
