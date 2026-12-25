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
/* File: htspatterns_selftest.c subroutines:                    */
/*       self-tests for the --stats-patterns report             */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htspatterns.h"

/* Count each <kind>:[<scheme>://]<host>/<path> of argv in a new set of `cap`
   patterns, which tells URLs apart by `hash`: f fetched, e failed, q queued,
   r<N> refused for reason N, d<N> refused at its fetch for reason N. Return
   NULL on a bad argument. */
static hts_patterns *st_patterns_fill(hash_struct *hash, int argc,
                                      char **argv) {
  hts_patterns *p;
  int i;

  if (argc < 2) {
    fprintf(stderr, "patterns: takes <cap> <top> [<kind>:<url>]...\n");
    return NULL;
  }
  p = hts_patterns_new((size_t) atoi(argv[0]), hash);
  for (i = 2; p != NULL && i < argc; i++) {
    const char *const colon = strchr(argv[i], ':');
    const char *const scheme = colon != NULL ? strstr(colon, "://") : NULL;
    const char *const slash =
        colon != NULL ? strchr(scheme != NULL ? scheme + 3 : colon, '/') : NULL;
    const int why = atoi(argv[i] + 1);
    char adr[HTS_URLMAXSIZE];
    hts_pattern_kind kind;

    if (slash == NULL || strchr("feqrd", argv[i][0]) == NULL || why < 0 ||
        why >= HTS_REFUSAL_COUNT) {
      fprintf(stderr, "patterns: bad item %s\n", argv[i]);
      hts_patterns_free(&p);
      return NULL;
    }
    kind = argv[i][0] == 'f'   ? HTS_PATTERN_FETCHED
           : argv[i][0] == 'e' ? HTS_PATTERN_FAILED
           : argv[i][0] == 'q' ? HTS_PATTERN_QUEUED
           : argv[i][0] == 'r' ? HTS_PATTERN_REFUSED
                               : HTS_PATTERN_FETCH_REFUSED;
    if (!hts_buf_put_span(HTS_BUF(adr), hts_span_between(colon + 1, slash))) {
      hts_patterns_free(&p);
      return NULL;
    }
    hts_patterns_add(p, adr, slash, kind, (hts_refusal) why);
  }
  return p;
}

/* Print the report of the URLs in argv, as a table or as JSON fields. */
static int st_patterns_run(httrackp *opt, int argc, char **argv,
                           hts_boolean json) {
  hash_struct hash;
  hts_patterns *p;
  String text = STRING_EMPTY;
  int ret = 1;

  hash_init(opt, &hash, opt->urlhack);
  p = st_patterns_fill(&hash, argc, argv);
  if (p != NULL) {
    ret = 0;
    if (json) {
      hts_patterns_json(p, (size_t) atoi(argv[1]), &text);
      puts(StringBuff(text));
    } else {
      hts_patterns_table(p, (size_t) atoi(argv[1]), &text);
      fputs(StringBuff(text), stdout);
    }
  }
  StringFree(text);
  hts_patterns_free(&p);
  hash_free(&hash);
  return ret;
}

/* -#test=patterns <cap> <top> [<kind>:<url>]...: print the report table. */
static int st_patterns(httrackp *opt, int argc, char **argv) {
  return st_patterns_run(opt, argc, argv, HTS_FALSE);
}

/* -#test=patterns-json <cap> <top> [<kind>:<url>]...: print the JSON fields
   of the report. */
static int st_patterns_json(httrackp *opt, int argc, char **argv) {
  return st_patterns_run(opt, argc, argv, HTS_TRUE);
}

const struct selftest_entry selftests_patterns[] = {
    {"patterns", "<cap> <top> [<kind>:<url>]...",
     "--stats-patterns table for URLs (kind f, e, q, r<reason> or d<reason>)",
     st_patterns},
    {"patterns-json", "<cap> <top> [<kind>:<url>]...",
     "--stats-patterns JSON fields for URLs", st_patterns_json},
    {NULL, NULL, NULL, NULL},
};
