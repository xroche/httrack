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
/* File: htsevents.c subroutines:                               */
/*       crawl events, one JSON line each (--events)            */
/* ------------------------------------------------------------ */

#include "htsevents.h"

#include "htscharset.h"
#include "htscore.h"
#include "htsio.h"
#include "htslib.h"
#include "htssafe.h"
#include "coucal/coucal.h"

#include <stdio.h>
#include <string.h>

struct hts_events {
  coucal counts;   /* refusals of each listed URL */
  size_t max_urls; /* the most URLs listed */
  LLint seq;       /* number of the last line written */
  LLint refusals;  /* every refusal, listed or not */
  LLint over_cap;  /* refusals of URLs past the cap */
  LLint reasons[HTS_REFUSAL_COUNT];
  FILE *fp;
  hts_boolean failed; /* the file could not be written, so stop trying */
};

static const char *const refusal_names[HTS_REFUSAL_COUNT] = {
    "none",       "not_html",     "depth",     "lower",    "upper",
    "other_host", "other_domain", "other_tld", "too_long", "filter",
    "no_rule",    "robots",       "wizard",    "callback", "mime"};

const char *hts_refusal_name(hts_refusal why) {
  return (unsigned) why < HTS_REFUSAL_COUNT ? refusal_names[why] : "unknown";
}

hts_events *hts_events_new(size_t max_urls) {
  hts_events *const ev = calloct(1, sizeof(*ev));

  ev->counts = coucal_new(0);
  coucal_set_name(ev->counts, "events");
  ev->max_urls = max_urls;
  return ev;
}

void hts_events_free(hts_events **ev) {
  if (*ev == NULL)
    return;
  if ((*ev)->fp != NULL)
    fclose((*ev)->fp);
  coucal_delete(&(*ev)->counts);
  freet(*ev);
}

/* Start a line of `event` with the next sequence number. */
static void line_start(hts_events *ev, String *out, const char *event) {
  char num[16];

  StringClear(*out);
  snprintf(num, sizeof(num), "%d", HTS_EVENTS_SCHEMA);
  StringCat(*out, "{\"v\":");
  StringCat(*out, num);
  hts_json_field_number(out, "seq", ++ev->seq);
  hts_json_field_string(out, "event", event);
}

/* Writes rule into out with any login in its URL masked. */
static const char *rule_nologin(hts_buf out, const char *rule) {
  const size_t sign = rule[0] == '+' || rule[0] == '-' ? 1 : 0;
  char BIGSTK masked[HTS_URLMAXSIZE * 2];

  hts_buf_printf_clip(out, "%.*s%s", (int) sign, rule,
                      adr_nologin_r(HTS_BUF(masked), rule + sign));
  return out.p;
}

hts_boolean hts_events_add(hts_events *ev, const hts_refused_link *e,
                           String *line) {
  char BIGSTK rule[HTS_URLMAXSIZE * 2];

  ev->refusals++;
  ev->reasons[(unsigned) e->why < HTS_REFUSAL_COUNT ? e->why
                                                    : HTS_REFUSAL_NONE]++;
  if (coucal_exists(ev->counts, e->url)) {
    (void) coucal_inc(ev->counts, e->url);
    return HTS_FALSE;
  }
  if (coucal_nitems(ev->counts) >= ev->max_urls) {
    ev->over_cap++;
    return HTS_FALSE;
  }
  coucal_write(ev->counts, e->url, 1);
  line_start(ev, line, "refused");
  hts_json_field_string(line, "url", e->url);
  hts_json_field_string(line, "reason", hts_refusal_name(e->why));
  hts_json_field_string(line, "rule",
                        e->rule != NULL ? rule_nologin(HTS_BUF(rule), e->rule)
                                        : NULL);
  hts_json_field_string(line, "referrer", e->referrer);
  StringCat(*line, "}\n");
  return HTS_TRUE;
}

/* Does `a` rank before `b`: more refusals first, then by URL? */
static hts_boolean ranks_before(const coucal_item *a, const coucal_item *b) {
  if (a->value.intg != b->value.intg)
    return a->value.intg > b->value.intg;
  return strcmp((const char *) a->name, (const char *) b->name) < 0;
}

void hts_events_summary(hts_events *ev, String *line) {
  /* valid because the table is not modified below */
  const coucal_item *top[HTS_EVENTS_TOP];
  size_t ntop = 0;
  size_t i;
  hts_boolean first;
  struct_coucal_enum it = coucal_enum_new(ev->counts);
  const coucal_item *item;

  /* sorted insertion: a full list drops its last entry */
  while ((item = coucal_enum_next(&it)) != NULL) {
    size_t at;

    if (item->value.intg < 2 ||
        (ntop == HTS_EVENTS_TOP && !ranks_before(item, top[ntop - 1])))
      continue;
    at = ntop < HTS_EVENTS_TOP ? ntop++ : HTS_EVENTS_TOP - 1;
    for (; at > 0 && ranks_before(item, top[at - 1]); at--)
      top[at] = top[at - 1];
    top[at] = item;
  }

  line_start(ev, line, "summary");
  hts_json_field_number(line, "refusals", ev->refusals);
  hts_json_field_number(line, "urls", (LLint) coucal_nitems(ev->counts));
  hts_json_field_number(line, "over_cap", ev->over_cap);
  StringCat(*line, ",\"reasons\":{");
  for (first = HTS_TRUE, i = HTS_REFUSAL_NONE + 1; i < HTS_REFUSAL_COUNT; i++) {
    char num[32];

    if (ev->reasons[i] == 0)
      continue;
    if (!first)
      StringAddchar(*line, ',');
    first = HTS_FALSE;
    hts_json_string(line, refusal_names[i]);
    snprintf(num, sizeof(num), ":" LLintP, ev->reasons[i]);
    StringCat(*line, num);
  }
  StringCat(*line, "}");
  StringCat(*line, ",\"top\":[");
  for (i = 0; i < ntop; i++) {
    if (i != 0)
      StringAddchar(*line, ',');
    StringCat(*line, "{\"url\":");
    hts_json_string(line, (const char *) top[i]->name);
    hts_json_field_number(line, "count", (LLint) top[i]->value.intg);
    StringAddchar(*line, '}');
  }
  StringCat(*line, "]}\n");
}

/* Return the open state of opt, or NULL when its file cannot be written. */
static hts_events *events_open(httrackp *opt) {
  hts_events *ev = (hts_events *) opt->events_state;
  char BIGSTK path[HTS_URLMAXSIZE * 2];

  if (ev == NULL) {
    ev = hts_events_new(HTS_EVENTS_MAX_URLS);
    opt->events_state = ev;
  }
  if (ev->fp != NULL || ev->failed)
    return ev->fp != NULL ? ev : NULL;
  /* a path too long to join fails the open below, which reports it */
  if (!hts_fpath_join(HTS_BUF(path), StringBuff(opt->path_log),
                      HTS_EVENTS_FILE))
    path[0] = '\0';
  ev->fp = FOPEN(path, "wb");
  if (ev->fp == NULL) {
    ev->failed = HTS_TRUE;
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                  HTS_EVENTS_FILE);
    return NULL;
  }
  return ev;
}

static void events_write(httrackp *opt, hts_events *ev, const String *line) {
  if (!hts_fwrite_exact(StringBuff(*line), StringLength(*line), ev->fp) ||
      fflush(ev->fp) != 0) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                  HTS_EVENTS_FILE);
    fclose(ev->fp);
    ev->fp = NULL;
    ev->failed = HTS_TRUE;
  }
}

void hts_events_refused(httrackp *opt, int found_on, const char *adr,
                        const char *fil, hts_refusal why, const char *rule) {
  hts_events *ev;
  hts_refused_link e;
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  char BIGSTK referrer[HTS_URLMAXSIZE * 2];
  String line = STRING_EMPTY;

  if (!opt->events || adr == NULL || fil == NULL || adr[0] == '\0' ||
      fil[0] == '\0')
    return;
  ev = events_open(opt);
  if (ev == NULL)
    return;
  memset(&e, 0, sizeof(e));
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  e.url = url;
  e.why = why;
  e.rule = rule;
  /* link 0 is the synthetic parent of the start URLs */
  if (found_on > 0) {
    hts_link_url_nologin(heap_adr(opt, found_on), heap_fil(opt, found_on),
                         HTS_BUF(referrer));
    e.referrer = referrer;
  }
  if (hts_events_add(ev, &e, &line))
    events_write(opt, ev, &line);
  StringFree(line);
}

LLint hts_events_refusals(const httrackp *opt) {
  const hts_events *const ev = (const hts_events *) opt->events_state;

  if (!opt->events)
    return -1;
  return ev != NULL ? ev->refusals : 0;
}

hts_boolean hts_events_finish(httrackp *opt) {
  hts_events *ev;
  String line = STRING_EMPTY;
  hts_boolean written = HTS_FALSE;

  if (opt == NULL || !opt->events)
    return HTS_TRUE;
  ev = events_open(opt);
  if (ev != NULL) {
    hts_events_summary(ev, &line);
    events_write(opt, ev, &line);
    StringFree(line);
    written = !ev->failed;
    if (ev->fp != NULL && fclose(ev->fp) != 0) {
      hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                    HTS_EVENTS_FILE);
      written = HTS_FALSE;
    }
    ev->fp = NULL;
  }
  hts_events_free_opt(opt);
  return written;
}

void hts_events_free_opt(httrackp *opt) {
  hts_events *ev;

  if (opt == NULL || opt->events_state == NULL)
    return;
  ev = (hts_events *) opt->events_state;
  hts_events_free(&ev);
  opt->events_state = NULL;
}
