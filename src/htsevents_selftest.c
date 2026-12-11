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
/* File: htsevents_selftest.c subroutines:                      */
/*       self-tests for the --events lines                      */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htsevents.h"

/* -#test=events-lines <cap> <url> <reason> [<url> <reason>]...: feed the
   refusals to a set listing at most <cap> URLs, then print its lines and the
   summary. A reason is a number, or <number>=<rule>; a "filter" refusal
   without a rule carries -*.zip. */
static int st_events_lines(httrackp *opt, int argc, char **argv) {
  String line = STRING_EMPTY;
  hts_events *ev;
  int i;

  if (argc < 1 || argc % 2 != 1) {
    fprintf(stderr, "events-lines: takes <cap> [<url> <reason>]...\n");
    return 1;
  }
  ev = hts_events_new((size_t) atoi(argv[0]));
  for (i = 1; i + 1 < argc; i += 2) {
    const char *const rule = strchr(argv[i + 1], '=');
    hts_refused_link e;

    memset(&e, 0, sizeof(e));
    e.url = argv[i];
    e.why = (hts_refusal) atoi(argv[i + 1]);
    e.rule = rule != NULL                  ? rule + 1
             : e.why == HTS_REFUSAL_FILTER ? "-*.zip"
                                           : NULL;
    e.referrer = "http://example.com/";
    if (hts_events_add(ev, &e, &line))
      fputs(StringBuff(line), stdout);
  }
  hts_events_summary(ev, &line);
  fputs(StringBuff(line), stdout);
  hts_events_free(&ev);
  StringFree(line);
  return 0;
}

/* -#test=events-reasons: print every reason's number and name. */
static int st_events_reasons(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i <= HTS_REFUSAL_COUNT; i++)
    printf("%d %s\n", i, hts_refusal_name((hts_refusal) i));
  return 0;
}

const struct selftest_entry selftests_events[] = {
    {"events-lines", "<cap> [<url> <reason>]...",
     "--events lines and summary for a list of refusals", st_events_lines},
    {"events-reasons", "", "--events reason names", st_events_reasons},
    {NULL, NULL, NULL, NULL},
};
