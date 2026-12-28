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
/* HTTrack crawl events (--events), written as hts-events.jsonl. */
/* ------------------------------------------------------------ */

#ifndef HTS_EVENTS_DEFH
#define HTS_EVENTS_DEFH

#include "htsopt.h"
#include "htsstrings.h"
#include "htsurlport.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The events are written to this file in the project's log directory. */
#define HTS_EVENTS_FILE "hts-events.jsonl"

/* Every line carries this version. Raise it on an incompatible change. */
#define HTS_EVENTS_SCHEMA 1

/* Past this many distinct refused URLs, refusals are only counted. */
#define HTS_EVENTS_MAX_URLS 10000

/* The summary names this many of the most refused URLs. */
#define HTS_EVENTS_TOP 10

/* Why a link was refused. Each value has a name in the JSON line. */
typedef enum hts_refusal {
  HTS_REFUSAL_NONE = 0,
  HTS_REFUSAL_NOT_HTML,     /* -p0 or -p1: only pages are taken */
  HTS_REFUSAL_DEPTH,        /* past the -r depth */
  HTS_REFUSAL_LOWER,        /* below the start folder, without -D */
  HTS_REFUSAL_UPPER,        /* above the start folder, without -U or -B */
  HTS_REFUSAL_OTHER_HOST,   /* another host, and no rule takes it */
  HTS_REFUSAL_OTHER_DOMAIN, /* another domain, under -d */
  HTS_REFUSAL_OTHER_TLD,    /* another top-level domain, under -l */
  HTS_REFUSAL_TOO_LONG,     /* the URL is too long to save */
  HTS_REFUSAL_FILTER,       /* a -filter rule; the line names it */
  HTS_REFUSAL_NO_RULE,      /* no rule decides, and -%W asks nobody */
  HTS_REFUSAL_ROBOTS,       /* robots.txt */
  HTS_REFUSAL_WIZARD,       /* the front end's answer */
  HTS_REFUSAL_CALLBACK,     /* the check_link callback */
  HTS_REFUSAL_MIME,         /* a -mime: rule; the line names it */
  HTS_REFUSAL_SIZE,         /* the file is over -m, or a size rule refused it */
  HTS_REFUSAL_ENVELOPE,     /* outside what --control commands may reach */
  HTS_REFUSAL_PRIVATE_ADDRESS, /* a private address, under --control */
  HTS_REFUSAL_HOST_BANNED,     /* -H banned the host */
  HTS_REFUSAL_COUNT
} hts_refusal;

/* The JSON name of `why`, such as "filter". */
const char *hts_refusal_name(hts_refusal why);

/* A refused link. Its empty strings are left out of its line. */
typedef struct hts_refused_link {
  const char *url; /* no login */
  hts_refusal why;
  const char *rule;     /* the filter rule that refused it */
  const char *referrer; /* URL of the page that linked to it, no login */
} hts_refused_link;

/* Holds the refused URLs seen so far, each listed once, with its count. */
typedef struct hts_events hts_events;

/* A new, empty set that lists at most `max_urls` distinct URLs. */
hts_events *hts_events_new(size_t max_urls);

/* Free `*ev` and set it to NULL. Safe on NULL. */
void hts_events_free(hts_events **ev);

/* Count a refusal of `e`. Returns HTS_TRUE and writes its line into `line`
   when this adds the URL to the list, else HTS_FALSE with `line` untouched. */
HTS_CHECK_RESULT hts_boolean hts_events_add(hts_events *ev,
                                            const hts_refused_link *e,
                                            String *line);

/* Write the summary line of `ev` into `line`, replacing what it held. */
void hts_events_summary(hts_events *ev, String *line);

/* Append ,"reasons":{...} to `line`, with the non-zero ones of the
   HTS_REFUSAL_COUNT `counts`, named by reason. */
void hts_events_reasons_field(String *line, const LLint *counts);

/* Report that the URL `adr` `fil`, found on the page of link `found_on`, was
   refused, to --events and --stats-patterns. Crawl thread only. */
void hts_events_refused(httrackp *opt, int found_on, const char *adr,
                        const char *fil, hts_refusal why, const char *rule);

/* Report the refusal of `adr` `fil` to --events and to --changes. Call it from
   the crawl thread only. */
void hts_link_refused(httrackp *opt, int found_on, const char *adr,
                      const char *fil, hts_refusal why, const char *rule);

/* Report the link `link`, found on the page of link `found_on`, as refused,
   as the page wrote it and cut to HTS_URLMAXSIZE bytes. Does nothing without
   --events. Crawl thread only. */
void hts_events_refused_text(httrackp *opt, int found_on, hts_span link,
                             hts_refusal why);

/* A file writes at most this many js_unresolved lines, the crawl at most
   HTS_EVENTS_JS_MAX, and the rest are only counted. */
#define HTS_EVENTS_JS_PER_FILE 50
#define HTS_EVENTS_JS_MAX 2000

/* A js_unresolved line clips its text to this many bytes. */
#define HTS_EVENTS_JS_TEXT 256

/* A script string httrack took no link from, or whose guessed link failed.
   NULL or empty strings are left out of its line. */
typedef struct hts_js_unresolved {
  /* "template", "concat", "context", "import" or "guess_failed" */
  const char *kind;
  const char *file; /* URL of the page or script, no login */
  LLint line;       /* from 1, as served; 0 leaves out line and col */
  LLint col;        /* from 1 */
  hts_span text;    /* the string as written, or a failed guess's URL */
  const char *prefix;
  const char *suffix;
  const char *prefix_url; /* the prefix resolved, when it is not relative */
  int status;             /* a failed guess's reply status, or 0 */
  const char *type;       /* a failed guess's reply type */
} hts_js_unresolved;

/* Write a js_unresolved line for `e`, once per kind and text in the crawl.
   `*file_lines` counts the lines of the current file, against the cap.
   Does nothing without --events. Crawl thread only. */
void hts_events_js_unresolved(httrackp *opt, const hts_js_unresolved *e,
                              unsigned *file_lines);

/* Would hts_events_js_unresolved() write a line for `kind` and `text`, from a
   file that wrote `file_lines`? HTS_FALSE without --events. */
HTS_CHECK_RESULT hts_boolean hts_events_js_wanted(httrackp *opt,
                                                  const char *kind,
                                                  hts_span text,
                                                  unsigned file_lines);

/* Write a line of event whose other fields are fields, a JSON fragment that
   starts with ',', or empty. Does nothing without --events. Crawl thread
   only. */
void hts_events_line(httrackp *opt, const char *event, const String *fields);

/* Every refusal this run counted, or -1 without --events. */
HTS_CHECK_RESULT LLint hts_events_refusals(const httrackp *opt);

/* Write the summary and close the file. Does nothing without --events.
   HTS_FALSE when a line or the close failed. */
HTS_CHECK_RESULT hts_boolean hts_events_finish(httrackp *opt);

/* Close the file without a summary and free the state. Safe to call twice. */
void hts_events_free_opt(httrackp *opt);

#ifdef __cplusplus
}
#endif

#endif
