/* A loop callback pressing Skip at its first call, as the cache opens and no
 * page is parsed, the way a front end would. With the argument "phase", it
 * prints the phase each detected link sees instead. */

#include <stdio.h>
#include <string.h>

#include "httrack-library.h"

static int skip(t_hts_callbackarg *carg, httrackp *opt, lien_back *back,
                int back_max, int back_index, int lien_tot, int lien_ntot,
                int stat_time, hts_stat_struct *stats) {
  static int done = 0;

  (void) carg;
  (void) back;
  (void) back_max;
  (void) back_index;
  (void) lien_tot;
  (void) lien_ntot;
  (void) stat_time;
  (void) stats;
  if (!done) {
    done = 1;
    printf("skiptest: Skip in phase %d\n", hts_is_testing(opt));
    hts_cancel_parsing(opt);
    fflush(stdout);
  }
  return 1;
}

static int phase(t_hts_callbackarg *carg, httrackp *opt, char *link) {
  (void) carg;
  printf("skiptest: link %s in phase %d\n", link, hts_is_testing(opt));
  fflush(stdout);
  return 1;
}

/* Prototypes first: the tree builds with -Wmissing-prototypes as an error. */
EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv);

EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv) {
  const char *const arg = argv != NULL ? strchr(argv, ',') : NULL;

  if (arg != NULL && strcmp(arg + 1, "phase") == 0)
    CHAIN_FUNCTION(opt, linkdetected, phase, NULL);
  else
    CHAIN_FUNCTION(opt, loop, skip, NULL);
  return 1;
}
