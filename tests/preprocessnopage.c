/* A preprocess hook that answers 1 but stores no page, which must leave the
 * engine parsing the page it fetched. With the "nul" argument it writes a NUL
 * over each '~' of the page instead. */

#include <stdio.h>
#include <string.h>

#include "httrack-library.h"

static int nopage(t_hts_callbackarg *carg, httrackp *opt, char **html, int *len,
                  const char *url_address, const char *url_file) {
  (void) carg;
  (void) opt;
  fprintf(stderr, "preprocessnopage: no page for %s%s\n", url_address,
          url_file);
  *html = NULL;
  *len = 0;
  return 1;
}

static int addnul(t_hts_callbackarg *carg, httrackp *opt, char **html, int *len,
                  const char *url_address, const char *url_file) {
  int i;

  (void) carg;
  (void) opt;
  (void) url_address;
  (void) url_file;
  for (i = 0; i < *len; i++) {
    if ((*html)[i] == '~')
      (*html)[i] = '\0';
  }
  return 1;
}

/* Prototypes first: the tree builds with -Wmissing-prototypes as an error, and
   no installed header declares a plugin's own entry points. */
EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv);
EXTERNAL_FUNCTION int hts_unplug(httrackp *opt);

EXTERNAL_FUNCTION int hts_plug(httrackp *opt, const char *argv) {
  const char *const comma = argv != NULL ? strchr(argv, ',') : NULL;

  if (comma != NULL && strcmp(comma + 1, "nul") == 0)
    CHAIN_FUNCTION(opt, preprocess, addnul, NULL);
  else
    CHAIN_FUNCTION(opt, preprocess, nopage, NULL);
  return 1;
}

EXTERNAL_FUNCTION int hts_unplug(httrackp *opt) {
  (void) opt;
  return 1;
}
