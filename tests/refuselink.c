/* A check_link callback for 2838_testlinks.test. It refuses /cb/home.html
 * once that page is known, and /cb/gone.html only the first time. */

#include <string.h>

#include "httrack-library.h"

static int refuse(t_hts_callbackarg *carg, httrackp *opt, const char *adr,
                  const char *fil, int status) {
  static int home_seen, gone_seen;

  (void) carg;
  (void) opt;
  (void) adr;
  (void) status;
  if (strcmp(fil, "/cb/home.html") == 0 && home_seen++ > 0)
    return 1;
  if (strcmp(fil, "/cb/gone.html") == 0 && gone_seen++ == 0)
    return 1;
  return -1;
}

/* Prototypes first: the tree builds with -Wmissing-prototypes as an error. */
EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv);

EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv) {
  (void) argv;
  CHAIN_FUNCTION(opt, check_link, refuse, NULL);
  return 1;
}
