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
/* HTTrack URL patterns (--stats-patterns): the crawl's URLs     */
/* grouped by host and path pattern, such as day=*               */
/* ------------------------------------------------------------ */

#ifndef HTS_PATTERNS_DEFH
#define HTS_PATTERNS_DEFH

#include "htsopt.h"
#include "htsevents.h"
#include "htsstrings.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Past this many distinct patterns, new ones are only counted. */
#define HTS_PATTERNS_MAX 1000

/* The report lists this many patterns, the most URLs first. */
#define HTS_PATTERNS_TOP 25

/* What happened to a counted URL. */
typedef enum hts_pattern_kind {
  HTS_PATTERN_FETCHED = 0, /* an answer came back, error or not */
  HTS_PATTERN_QUEUED,      /* taken, but not fetched when the crawl ended */
  HTS_PATTERN_REFUSED      /* refused, for a hts_refusal reason */
} hts_pattern_kind;

/* The patterns of the URLs counted so far. */
typedef struct hts_patterns hts_patterns;

/* A new, empty set that holds at most `max_patterns` patterns. */
HTS_CHECK_RESULT hts_patterns *hts_patterns_new(size_t max_patterns);

/* Free `*p` and set it to NULL. Safe on NULL. */
void hts_patterns_free(hts_patterns **p);

/* Count the URL `adr` `fil` (a stored address and path) as `kind`, with `why`
   for a refusal. The caller counts each URL once per kind. */
void hts_patterns_add(hts_patterns *p, const char *adr, const char *fil,
                      hts_pattern_kind kind, hts_refusal why);

/* Replace `text` with the report of the `top` largest patterns, one line per
   '\n', for the log. */
void hts_patterns_table(hts_patterns *p, size_t top, String *text);

/* Append the JSON fields of that report to `fields`, each after a ','. */
void hts_patterns_json(hts_patterns *p, size_t top, String *fields);

/* Count the link `index` as fetched once, unless `cut` says its transfer
   was stopped or cancelled. Does nothing without --stats-patterns. Crawl
   thread only. */
void hts_patterns_fetched(httrackp *opt, int index, hts_boolean cut);

/* Count the refusal of `adr` `fil` once per URL. Does nothing without
   --stats-patterns. Crawl thread only. */
void hts_patterns_refused(httrackp *opt, const char *adr, const char *fil,
                          hts_refusal why);

/* Count the links still queued, write the report to the log and to --events,
   and free the state. Does nothing without --stats-patterns. Crawl thread
   only, while the link heap is alive. */
void hts_patterns_finish(httrackp *opt);

/* Free the state without a report. Safe to call twice. */
void hts_patterns_free_opt(httrackp *opt);

#ifdef __cplusplus
}
#endif

#endif
