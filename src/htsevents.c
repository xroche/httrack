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

#include "htsarrays.h"
#include "htschanges.h"
#include "htscharset.h"
#include "htscontrol.h"
#include "htscore.h"
#include "htsio.h"
#include "htslib.h"
#include "htspatterns.h"
#include "htssafe.h"
#include "coucal/coucal.h"

#include <stdio.h>
#include <string.h>

/* The refusals of one listed URL. */
typedef struct url_tally {
  LLint total;
  LLint reasons[HTS_REFUSAL_COUNT];
} url_tally;

struct hts_events {
  coucal slots; /* listed URL -> its slot in tallies */
  TypedArray(url_tally) tallies;
  size_t max_urls; /* the most URLs listed */
  LLint seq;       /* number of the last line written */
  LLint refusals;  /* every refusal, listed or not */
  LLint over_cap;  /* refusals of URLs past the cap */
  LLint reasons[HTS_REFUSAL_COUNT];
  coucal js_seen;   /* kind and text of each js_unresolved line written */
  LLint js_lines;   /* js_unresolved lines written */
  LLint js_dropped; /* js_unresolved lines past a cap */
  FILE *fp;
  hts_boolean failed; /* the file could not be written, so stop trying */
};

static const char *const refusal_names[HTS_REFUSAL_COUNT] = {
    "none",       "not_html",     "depth",           "lower",      "upper",
    "other_host", "other_domain", "other_tld",       "too_long",   "filter",
    "no_rule",    "robots",       "wizard",          "callback",   "mime",
    "size",       "envelope",     "private_address", "host_banned"};

const char *hts_refusal_name(hts_refusal why) {
  return (unsigned) why < HTS_REFUSAL_COUNT ? refusal_names[why] : "unknown";
}

hts_events *hts_events_new(size_t max_urls) {
  hts_events *const ev = calloct(1, sizeof(*ev));

  ev->slots = coucal_new(0);
  coucal_set_name(ev->slots, "events");
  ev->js_seen = coucal_new(0);
  coucal_set_name(ev->js_seen, "events-js");
  ev->max_urls = max_urls;
  return ev;
}

void hts_events_free(hts_events **ev) {
  if (*ev == NULL)
    return;
  if ((*ev)->fp != NULL)
    fclose((*ev)->fp);
  coucal_delete(&(*ev)->slots);
  coucal_delete(&(*ev)->js_seen);
  TypedArrayFree((*ev)->tallies);
  freet(*ev);
}

/* Start a line of `event` with the next sequence number. */
static void line_start(hts_events *ev, String *out, const char *event) {
  StringSprintf(*out, "{\"v\":%d", HTS_EVENTS_SCHEMA);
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
  const unsigned why =
      (unsigned) e->why < HTS_REFUSAL_COUNT ? e->why : HTS_REFUSAL_NONE;
  url_tally tally;
  intptr_t slot;

  ev->refusals++;
  ev->reasons[why]++;
  if (coucal_read(ev->slots, e->url, &slot)) {
    url_tally *const t = &TypedArrayAt(ev->tallies, (size_t) slot);

    t->total++;
    t->reasons[why]++;
    return HTS_FALSE;
  }
  memset(&tally, 0, sizeof(tally));
  tally.total = 1;
  tally.reasons[why] = 1;
  if (coucal_nitems(ev->slots) >= ev->max_urls ||
      !TypedArrayPush(ev->tallies, tally)) {
    ev->over_cap++;
    return HTS_FALSE;
  }
  coucal_write(ev->slots, e->url, (intptr_t) TypedArraySize(ev->tallies) - 1);
  line_start(ev, line, "refused");
  hts_json_field_string(line, "url", e->url);
  hts_json_field_string(line, "reason", hts_refusal_name((hts_refusal) why));
  hts_json_field_string(line, "rule",
                        e->rule != NULL ? rule_nologin(HTS_BUF(rule), e->rule)
                                        : NULL);
  hts_json_field_string(line, "referrer", e->referrer);
  StringCat(*line, "}\n");
  return HTS_TRUE;
}

/* A listed URL with its tally, for the top. */
typedef struct ranked_url {
  const char *url;
  const url_tally *tally;
} ranked_url;

/* Does `a` rank before `b`: more refusals first, then by URL? */
static hts_boolean ranks_before(const ranked_url *a, const ranked_url *b) {
  if (a->tally->total != b->tally->total)
    return a->tally->total > b->tally->total;
  return strcmp(a->url, b->url) < 0;
}

void hts_events_reasons_field(String *line, const LLint *counts) {
  hts_boolean first = HTS_TRUE;
  size_t i;

  StringCat(*line, ",\"reasons\":{");
  /* Count "none" too, so the reasons always add up to the total. */
  for (i = HTS_REFUSAL_NONE; i < HTS_REFUSAL_COUNT; i++) {
    if (counts[i] == 0)
      continue;
    if (!first)
      StringAddchar(*line, ',');
    first = HTS_FALSE;
    hts_json_string(line, refusal_names[i]);
    StringCatPrintf(*line, ":" LLintP, counts[i]);
  }
  StringAddchar(*line, '}');
}

void hts_events_summary(hts_events *ev, String *line) {
  /* valid because the table is not modified below */
  ranked_url top[HTS_EVENTS_TOP];
  size_t ntop = 0;
  size_t i;
  struct_coucal_enum it = coucal_enum_new(ev->slots);
  const coucal_item *item;

  /* sorted insertion: a full list drops its last entry */
  while ((item = coucal_enum_next(&it)) != NULL) {
    ranked_url cand;
    size_t at;

    cand.url = (const char *) item->name;
    cand.tally = &TypedArrayAt(ev->tallies, (size_t) item->value.intg);
    if (cand.tally->total < 2 ||
        (ntop == HTS_EVENTS_TOP && !ranks_before(&cand, &top[ntop - 1])))
      continue;
    at = ntop < HTS_EVENTS_TOP ? ntop++ : HTS_EVENTS_TOP - 1;
    for (; at > 0 && ranks_before(&cand, &top[at - 1]); at--)
      top[at] = top[at - 1];
    top[at] = cand;
  }

  line_start(ev, line, "summary");
  hts_json_field_number(line, "refusals", ev->refusals);
  hts_json_field_number(line, "urls", (LLint) coucal_nitems(ev->slots));
  hts_json_field_number(line, "over_cap", ev->over_cap);
  hts_events_reasons_field(line, ev->reasons);
  /* left out at zero, so a crawl without scripts keeps its old line */
  if (ev->js_lines != 0 || ev->js_dropped != 0) {
    hts_json_field_number(line, "js_unresolved", ev->js_lines);
    hts_json_field_number(line, "js_unresolved_dropped", ev->js_dropped);
  }
  StringCat(*line, ",\"top\":[");
  for (i = 0; i < ntop; i++) {
    if (i != 0)
      StringAddchar(*line, ',');
    StringCat(*line, "{\"url\":");
    hts_json_string(line, top[i].url);
    hts_json_field_number(line, "count", top[i].tally->total);
    hts_events_reasons_field(line, top[i].tally->reasons);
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

/* Report `url`, found on the page of link `found_on`, as refused. */
static void events_refused_url(httrackp *opt, int found_on, const char *url,
                               hts_refusal why, const char *rule) {
  hts_events *ev;
  hts_refused_link e;
  char BIGSTK referrer[HTS_URLMAXSIZE * 2];
  String line = STRING_EMPTY;

  ev = events_open(opt);
  if (ev == NULL)
    return;
  memset(&e, 0, sizeof(e));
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

void hts_events_refused(httrackp *opt, int found_on, const char *adr,
                        const char *fil, hts_refusal why, const char *rule) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];

  if (adr == NULL || fil == NULL || adr[0] == '\0' || fil[0] == '\0')
    return;
  hts_patterns_refused(opt, adr, fil, why);
  if (!opt->events)
    return;
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  events_refused_url(opt, found_on, url, why, rule);
  hts_control_refused(opt, adr, fil, NULL, why);
}

void hts_link_refused(httrackp *opt, int found_on, const char *adr,
                      const char *fil, hts_refusal why, const char *rule) {
  hts_changes_refused(opt, adr, fil, hts_refusal_name(why));
  hts_events_refused(opt, found_on, adr, fil, why, rule);
}

void hts_events_refused_text(httrackp *opt, int found_on, hts_span link,
                             hts_refusal why) {
  char BIGSTK text[HTS_URLMAXSIZE + 1];
  char BIGSTK url[HTS_URLMAXSIZE * 2];

  /* unresolved, so --stats-patterns has no host to group it by */
  if (!opt->events || link.len == 0)
    return;
  /* a link past the buffer is the case reported, so clipping is expected */
  (void) !hts_buf_put_span_clip(HTS_BUF(text), link);
  events_refused_url(opt, found_on, url_nologin_r(HTS_BUF(url), text), why,
                     NULL);
  hts_control_refused(opt, NULL, NULL, text, why);
}

void hts_events_line(httrackp *opt, const char *event, const String *fields) {
  hts_events *ev;
  String line = STRING_EMPTY;

  if (!opt->events || (ev = events_open(opt)) == NULL)
    return;
  line_start(ev, &line, event);
  StringMemcat(line, StringBuff(*fields), StringLength(*fields));
  StringCat(line, "}\n");
  events_write(opt, ev, &line);
  StringFree(line);
}

/* The dedup key of a js_unresolved line: kind, a tab, the clipped text. */
static void js_key(hts_buf out, const char *kind, hts_span text) {
  const hts_span clipped =
      hts_span_at(text.p, hts_min_size(text.len, HTS_EVENTS_JS_TEXT));

  hts_buf_printf_clip(out, "%s\t%.*s", kind, (int) clipped.len, clipped.p);
}

hts_boolean hts_events_js_wanted(httrackp *opt, const char *kind, hts_span text,
                                 unsigned file_lines) {
  const hts_events *const ev = (const hts_events *) opt->events_state;
  char key[HTS_EVENTS_JS_TEXT + 32];

  if (!opt->events)
    return HTS_FALSE;
  if (ev == NULL)
    return HTS_TRUE;
  js_key(HTS_BUF(key), kind, text);
  return !coucal_exists(ev->js_seen, key) &&
         file_lines < HTS_EVENTS_JS_PER_FILE &&
         ev->js_lines < HTS_EVENTS_JS_MAX;
}

void hts_events_js_unresolved(httrackp *opt, const hts_js_unresolved *e,
                              unsigned *file_lines) {
  hts_events *ev;
  char key[HTS_EVENTS_JS_TEXT + 32];
  char text[HTS_EVENTS_JS_TEXT + 1];
  String fields = STRING_EMPTY;

  if (!opt->events || (ev = events_open(opt)) == NULL)
    return;
  js_key(HTS_BUF(key), e->kind, e->text);
  if (coucal_exists(ev->js_seen, key))
    return;
  if (*file_lines >= HTS_EVENTS_JS_PER_FILE ||
      ev->js_lines >= HTS_EVENTS_JS_MAX) {
    ev->js_dropped++;
    return;
  }
  coucal_write(ev->js_seen, key, 0);
  ev->js_lines++;
  (*file_lines)++;
  (void) !hts_buf_put_span_clip(
      HTS_BUF(text),
      hts_span_at(e->text.p, hts_min_size(e->text.len, HTS_EVENTS_JS_TEXT)));
  hts_json_field_string(&fields, "kind", e->kind);
  hts_json_field_string(&fields, "file", e->file);
  if (e->line != 0) {
    hts_json_field_number(&fields, "line", e->line);
    hts_json_field_number(&fields, "col", e->col);
  }
  hts_json_field_string(&fields, "text", text);
  hts_json_field_string(&fields, "prefix", e->prefix);
  hts_json_field_string(&fields, "suffix", e->suffix);
  hts_json_field_string(&fields, "prefix_url", e->prefix_url);
  if (e->status != 0)
    hts_json_field_number(&fields, "status", e->status);
  hts_json_field_string(&fields, "type", e->type);
  hts_events_line(opt, "js_unresolved", &fields);
  StringFree(fields);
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
