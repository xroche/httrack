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
#include "htshash.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What happened to a counted URL. A URL counts once, as the last kind in this
   list it reached. */
typedef enum hts_pattern_kind {
  HTS_PATTERN_REFUSED = 0,  /* a link to it was refused, for a hts_refusal */
  HTS_PATTERN_QUEUED,       /* it was taken but not fetched by the end */
  HTS_PATTERN_FAILED,       /* its transfer got no HTTP answer */
  HTS_PATTERN_FETCHED,      /* an HTTP answer came back, error or not */
  HTS_PATTERN_FETCH_REFUSED /* its own fetch refused it, for a hts_refusal */
} hts_pattern_kind;

/* hts_patterns holds the patterns of the URLs counted so far. */
typedef struct hts_patterns hts_patterns;

/* Return a new, empty set that holds at most `max_patterns` patterns, or NULL
   when memory runs out. `hash` is the link table, which decides when two URLs
   are the same, and must outlive the set. */
HTS_CHECK_RESULT hts_patterns *hts_patterns_new(size_t max_patterns,
                                                hash_struct *hash);

/* Free `*p` and set it to NULL. Safe on NULL. */
void hts_patterns_free(hts_patterns **p);

/* Count the URL `adr` `fil` (a stored address and path) as `kind`, with `why`
   for a refusal. A URL seen again moves only to a later kind, and keeps its
   first reason within a kind. Running out of memory loses some counts. */
void hts_patterns_add(hts_patterns *p, const char *adr, const char *fil,
                      hts_pattern_kind kind, hts_refusal why);

/* Replace `text` with the report of the `top` largest patterns, for the log.
   Percentages round down. */
void hts_patterns_table(hts_patterns *p, size_t top, String *text);

/* Append the JSON fields of that report to `fields`, each after a ','. */
void hts_patterns_json(hts_patterns *p, size_t top, String *fields);

/* Count link `index` as ended with `status`. A transfer `cut` short is left to
   the queued count. Does nothing without --stats-patterns. Crawl thread
   only. */
void hts_patterns_link_done(httrackp *opt, int index, int status,
                            hts_boolean cut);

/* Count `adr` `fil` as answered with `status`, or as queued when the transfer
   was `cut` short. A redirect hop calls this, because its link then moves to
   the target. Does nothing without --stats-patterns. Crawl thread only. */
void hts_patterns_url_done(httrackp *opt, const char *adr, const char *fil,
                           int status, hts_boolean cut);

/* Count link `index`, dropped from the queue, as refused for `why`.
   /robots.txt is not counted. Does nothing without --stats-patterns. Crawl
   thread only. */
void hts_patterns_link_refused(httrackp *opt, int index, hts_refusal why);

/* Count the refusal of `adr` `fil`. Does nothing without --stats-patterns.
   Crawl thread only. */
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
