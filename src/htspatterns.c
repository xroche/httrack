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
/* File: htspatterns.c subroutines:                             */
/*       the crawl's URLs grouped by pattern (--stats-patterns) */
/* ------------------------------------------------------------ */

#include "htspatterns.h"

#include "htsarrays.h"
#include "htscharset.h"
#include "htscore.h"
#include "htsctype.h"
#include "htshash.h"
#include "htslib.h"
#include "htssafe.h"
#include "coucal/coucal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A position holding this many distinct values under one prefix is a listing
   (tags, names, slugs) rather than a few fixed sections, so it folds to "*". */
#define PATTERNS_FOLD 32

/* Positions tracked for folding. A new one past this never folds. */
#define PATTERNS_MAX_POSITIONS 4096

/* Refused URLs remembered so each counts once. Past this, a repeat counts. */
#define PATTERNS_MAX_REFUSED 50000

/* The URLs counted under one pattern. */
typedef struct pattern_tally {
  LLint fetched;
  LLint queued;
  LLint refused[HTS_REFUSAL_COUNT];
  char *sample; /* the first URL counted, no login, or NULL */
} pattern_tally;

/* The distinct values seen at one position, by hash. */
typedef struct pattern_position {
  uint32_t seen[PATTERNS_FOLD];
  size_t nseen; /* PATTERNS_FOLD once folded */
} pattern_position;

struct hts_patterns {
  coucal slots; /* pattern -> its slot in tallies */
  TypedArray(pattern_tally) tallies;
  coucal positions; /* position key -> its slot in folds */
  TypedArray(pattern_position) folds;
  size_t max_patterns;
  LLint over_cap; /* URLs whose pattern came past the cap */
};

hts_patterns *hts_patterns_new(size_t max_patterns) {
  hts_patterns *const p = calloct(1, sizeof(*p));

  if (p == NULL)
    return NULL;
  p->slots = coucal_new(0);
  coucal_set_name(p->slots, "patterns");
  p->positions = coucal_new(0);
  coucal_set_name(p->positions, "pattern_positions");
  p->max_patterns = max_patterns;
  return p;
}

void hts_patterns_free(hts_patterns **p) {
  size_t i;

  if (*p == NULL)
    return;
  for (i = 0; i < TypedArraySize((*p)->tallies); i++)
    freet(TypedArrayAt((*p)->tallies, i).sample);
  coucal_delete(&(*p)->slots);
  coucal_delete(&(*p)->positions);
  TypedArrayFree((*p)->tallies);
  TypedArrayFree((*p)->folds);
  freet(*p);
}

static LLint tally_total(const pattern_tally *t) {
  LLint total = t->fetched + t->queued;
  size_t i;

  for (i = 0; i < HTS_REFUSAL_COUNT; i++)
    total += t->refused[i];
  return total;
}

/* Does `s` look like a value that changes from URL to URL: a number, a date,
   a time, or a hex id of 8 digits or more such as a hash or a UUID? */
static hts_boolean looks_variable(hts_span s) {
  size_t digits = 0, letters = 0, dashes = 0, others = 0, i;

  if (s.len == 0)
    return HTS_FALSE;
  for (i = 0; i < s.len; i++) {
    const int c = (unsigned char) s.p[i];

    if (hts_isdigit(c))
      digits++;
    else if (hts_isxdigit(c))
      letters++;
    else if (c == '-')
      dashes++;
    else if (c == '_' || c == '.' || c == ':')
      others++;
    else
      return HTS_FALSE;
  }
  /* 42, 2024-01-15, 12:30 */
  if (letters == 0 && hts_isdigit(hts_span_first(s)) &&
      hts_isdigit(hts_span_last(s)))
    return HTS_TRUE;
  return digits != 0 && others == 0 && digits + letters >= 8;
}

/* The extension of a last segment, as ".html": 1 to 5 letters or digits, one
   a letter. Empty when there is none. */
static hts_span segment_ext(hts_span seg) {
  size_t dot = seg.len, i;
  hts_boolean letter = HTS_FALSE;

  while (dot > 0 && seg.p[dot - 1] != '.')
    dot--;
  if (dot < 2 || seg.len - dot < 1 || seg.len - dot > 5)
    return hts_span_at(seg.p + seg.len, 0);
  for (i = dot; i < seg.len; i++) {
    const int c = (unsigned char) seg.p[i];

    if (!hts_isalnum(c))
      return hts_span_at(seg.p + seg.len, 0);
    letter = letter || hts_isalpha(c);
  }
  return letter ? hts_span_at(seg.p + dot - 1, seg.len - dot + 1)
                : hts_span_at(seg.p + seg.len, 0);
}

static void string_cat_span(String *out, hts_span s) {
  /* api-lint: pair StringMemcat(s.p, s.len) ok: String has no span appender */
  StringMemcat(*out, s.p, s.len);
}

static uint32_t span_hash(hts_span s) {
  uint32_t h = 2166136261u; /* FNV-1a */
  size_t i;

  for (i = 0; i < s.len; i++) {
    h ^= (unsigned char) s.p[i];
    h *= 16777619u;
  }
  return h;
}

/* Has the position `key` folded? With `record`, `value` first counts as seen
   there, which may fold it. */
static hts_boolean position_folded(hts_patterns *p, const char *key,
                                   hts_span value, hts_boolean record) {
  pattern_position *pos;
  intptr_t slot;
  uint32_t h;
  size_t i;

  if (!coucal_read(p->positions, key, &slot)) {
    pattern_position fresh;

    if (!record || coucal_nitems(p->positions) >= PATTERNS_MAX_POSITIONS)
      return HTS_FALSE;
    memset(&fresh, 0, sizeof(fresh));
    if (!TypedArrayPush(p->folds, fresh))
      return HTS_FALSE;
    slot = (intptr_t) TypedArraySize(p->folds) - 1;
    coucal_write(p->positions, key, slot);
  }
  pos = &TypedArrayAt(p->folds, (size_t) slot);
  if (pos->nseen >= PATTERNS_FOLD)
    return HTS_TRUE;
  if (!record)
    return HTS_FALSE;
  h = span_hash(value);
  for (i = 0; i < pos->nseen; i++)
    if (pos->seen[i] == h)
      return HTS_FALSE;
  pos->seen[pos->nseen++] = h;
  return pos->nseen >= PATTERNS_FOLD;
}

/* Append `value`, or "*" when it looks variable or its position folded. The
   position is `prefix` bytes of `out`, then `kind`. */
static void put_value(hts_patterns *p, String *out, size_t prefix,
                      const char *kind, hts_span value, hts_boolean record,
                      String *key) {
  if (value.len == 0)
    return;
  if (!looks_variable(value)) {
    StringClear(*key);
    StringMemcat(*key, StringBuff(*out), prefix);
    StringAddchar(*key, '\n');
    StringCat(*key, kind);
    if (!position_folded(p, StringBuff(*key), value, record)) {
      string_cat_span(out, value);
      return;
    }
  }
  StringAddchar(*out, '*');
}

/* Write into `out` the pattern of the URL `host` `path`, its query included.
   With `record`, its values count toward folding their positions. */
static void generalize(hts_patterns *p, hts_span host, hts_span path,
                       hts_boolean record, String *out) {
  String key = STRING_EMPTY;
  String kind = STRING_EMPTY;
  const size_t q = hts_span_find(path, '?');
  hts_span rest = hts_span_at(path.p, q);
  size_t i;

  StringClear(*out);
  for (i = 0; i < host.len; i++)
    StringAddchar(*out, (char) hts_tolower((unsigned char) host.p[i]));
  for (;;) {
    const hts_span seg = hts_span_take_until(&rest, "/");

    if (rest.len == 0) { /* the last segment keeps its extension */
      const hts_span ext = segment_ext(seg);

      StringCopy(kind, "f");
      string_cat_span(&kind, ext);
      put_value(p, out, StringLength(*out), StringBuff(kind),
                hts_span_at(seg.p, seg.len - ext.len), record, &key);
      string_cat_span(out, ext);
      break;
    }
    put_value(p, out, StringLength(*out), "d", seg, record, &key);
    StringAddchar(*out, '/');
    rest = hts_span_skip(rest, 1);
  }
  if (q < path.len) {
    const size_t prefix = StringLength(*out);
    hts_span query = hts_span_skip(path, q + 1);
    hts_boolean first = HTS_TRUE;

    StringAddchar(*out, '?');
    while (query.len != 0 || first) {
      hts_span value = hts_span_take_until(&query, "&");
      const hts_span name = hts_span_take_until(&value, "=");

      if (!first)
        StringAddchar(*out, '&');
      first = HTS_FALSE;
      string_cat_span(out, name);
      if (value.len != 0) { /* the '=' */
        StringAddchar(*out, '=');
        StringCopy(kind, "?");
        string_cat_span(&kind, name);
        put_value(p, out, prefix, StringBuff(kind), hts_span_skip(value, 1),
                  record, &key);
      }
      query = hts_span_skip(query, 1);
    }
  }
  StringFree(key);
  StringFree(kind);
}

void hts_patterns_add(hts_patterns *p, const char *adr, const char *fil,
                      hts_pattern_kind kind, hts_refusal why) {
  String pattern = STRING_EMPTY;
  pattern_tally *t;
  intptr_t slot;

  if (p == NULL)
    return;
  generalize(p, hts_span_of(jump_identification_const(adr)), hts_span_of(fil),
             HTS_TRUE, &pattern);
  if (coucal_read(p->slots, StringBuff(pattern), &slot)) {
    t = &TypedArrayAt(p->tallies, (size_t) slot);
  } else {
    char BIGSTK url[HTS_URLMAXSIZE * 2];
    pattern_tally fresh;

    memset(&fresh, 0, sizeof(fresh));
    if (coucal_nitems(p->slots) >= p->max_patterns ||
        !TypedArrayPush(p->tallies, fresh)) {
      p->over_cap++;
      StringFree(pattern);
      return;
    }
    slot = (intptr_t) TypedArraySize(p->tallies) - 1;
    coucal_write(p->slots, StringBuff(pattern), slot);
    t = &TypedArrayAt(p->tallies, (size_t) slot);
    hts_link_url_nologin(adr, fil, HTS_BUF(url));
    t->sample = strdupt(url);
  }
  switch (kind) {
  case HTS_PATTERN_FETCHED:
    t->fetched++;
    break;
  case HTS_PATTERN_QUEUED:
    t->queued++;
    break;
  case HTS_PATTERN_REFUSED:
    t->refused[(unsigned) why < HTS_REFUSAL_COUNT ? why : HTS_REFUSAL_NONE]++;
    break;
  }
  StringFree(pattern);
}

/* A pattern of the report, its stored patterns merged under their folds. */
typedef struct ranked_pattern {
  char *pattern;
  pattern_tally t;           /* its sample is borrowed */
  const char *sample_source; /* the stored pattern the sample came from */
  LLint sample_total;        /* that pattern's own total */
} ranked_pattern;

typedef TypedArray(ranked_pattern) ranked_patterns;

/* More URLs first, then by pattern. */
static int ranked_cmp(const void *a_, const void *b_) {
  const ranked_pattern *const a = (const ranked_pattern *) a_;
  const ranked_pattern *const b = (const ranked_pattern *) b_;
  const LLint ta = tally_total(&a->t), tb = tally_total(&b->t);

  if (ta != tb)
    return ta > tb ? -1 : 1;
  return strcmp(a->pattern, b->pattern);
}

/* Fill `out` with every pattern, re-folded with what the whole crawl showed,
   the largest first. Returns the URLs counted, those past the cap included. */
static LLint patterns_rank(hts_patterns *p, ranked_patterns *out) {
  coucal merged = coucal_new(0);
  struct_coucal_enum it = coucal_enum_new(p->slots);
  const coucal_item *item;
  String pattern = STRING_EMPTY;
  LLint all = p->over_cap;

  coucal_set_name(merged, "patterns_merged");
  while ((item = coucal_enum_next(&it)) != NULL) {
    const char *const stored = (const char *) item->name;
    const pattern_tally *const t =
        &TypedArrayAt(p->tallies, (size_t) item->value.intg);
    const size_t host = hts_span_find(hts_span_of(stored), '/');
    const LLint total = tally_total(t);
    ranked_pattern *r;
    intptr_t slot;
    size_t i;

    all += total;
    generalize(p, hts_span_at(stored, host),
               hts_span_skip(hts_span_of(stored), host), HTS_FALSE, &pattern);
    if (coucal_read(merged, StringBuff(pattern), &slot)) {
      r = &TypedArrayAt(*out, (size_t) slot);
    } else {
      ranked_pattern fresh;

      memset(&fresh, 0, sizeof(fresh));
      fresh.pattern = strdupt(StringBuff(pattern));
      if (fresh.pattern == NULL || !TypedArrayPush(*out, fresh)) {
        freet(fresh.pattern);
        continue;
      }
      slot = (intptr_t) TypedArraySize(*out) - 1;
      coucal_write(merged, StringBuff(pattern), slot);
      r = &TypedArrayAt(*out, (size_t) slot);
    }
    r->t.fetched += t->fetched;
    r->t.queued += t->queued;
    for (i = 0; i < HTS_REFUSAL_COUNT; i++)
      r->t.refused[i] += t->refused[i];
    /* the sample of the largest part, whatever the order of the table */
    if (r->sample_source == NULL || total > r->sample_total ||
        (total == r->sample_total && strcmp(stored, r->sample_source) < 0)) {
      r->t.sample = t->sample;
      r->sample_source = stored;
      r->sample_total = total;
    }
  }
  StringFree(pattern);
  coucal_delete(&merged);
  if (TypedArraySize(*out) > 1)
    qsort(TypedArrayElts(*out), TypedArraySize(*out), sizeof(ranked_pattern),
          ranked_cmp);
  return all;
}

static void ranked_free(ranked_patterns *r) {
  size_t i;

  for (i = 0; i < TypedArraySize(*r); i++)
    freet(TypedArrayAt(*r, i).pattern);
  TypedArrayFree(*r);
}

static const char *urls_word(LLint n) { return n == 1 ? "URL" : "URLs"; }

static LLint refused_total(const pattern_tally *t) {
  return tally_total(t) - t->fetched - t->queued;
}

void hts_patterns_table(hts_patterns *p, size_t top, String *text) {
  ranked_patterns ranked = EMPTY_TYPED_ARRAY;
  const LLint all = patterns_rank(p, &ranked);
  const size_t n = TypedArraySize(ranked);
  LLint rest = all;
  char num[256];
  size_t i, k;

  StringClear(*text);
  snprintf(num, sizeof(num),
           "URL patterns: %d for " LLintP " %s, the largest first\n", (int) n,
           all, urls_word(all));
  StringCat(*text, num);
  for (i = 0; i < n && i < top; i++) {
    const ranked_pattern *const r = &TypedArrayAt(ranked, i);
    const LLint total = tally_total(&r->t);
    const char *sep = " (";

    rest -= total;
    StringCat(*text, "  ");
    StringCat(*text, r->pattern);
    snprintf(num, sizeof(num),
             ": " LLintP " %s (%d%%), " LLintP " fetched, " LLintP
             " queued, " LLintP " refused",
             total, urls_word(total), (int) (all > 0 ? total * 100 / all : 0),
             r->t.fetched, r->t.queued, refused_total(&r->t));
    StringCat(*text, num);
    for (k = 0; k < HTS_REFUSAL_COUNT; k++) {
      if (r->t.refused[k] == 0)
        continue;
      snprintf(num, sizeof(num), "%s%s " LLintP, sep,
               hts_refusal_name((hts_refusal) k), r->t.refused[k]);
      StringCat(*text, num);
      sep = ", ";
    }
    if (sep[0] == ',')
      StringAddchar(*text, ')');
    if (r->t.sample != NULL) {
      StringCat(*text, ", e.g. ");
      StringCat(*text, r->t.sample);
    }
    StringAddchar(*text, '\n');
  }
  if (n > top) {
    snprintf(num, sizeof(num), "  %d more patterns, " LLintP " %s\n",
             (int) (n - top), rest - p->over_cap,
             urls_word(rest - p->over_cap));
    StringCat(*text, num);
  }
  if (p->over_cap != 0) {
    snprintf(num, sizeof(num), "  " LLintP " %s past the cap of %d patterns\n",
             p->over_cap, urls_word(p->over_cap), (int) p->max_patterns);
    StringCat(*text, num);
  }
  ranked_free(&ranked);
}

void hts_patterns_json(hts_patterns *p, size_t top, String *fields) {
  ranked_patterns ranked = EMPTY_TYPED_ARRAY;
  const LLint all = patterns_rank(p, &ranked);
  const size_t n = TypedArraySize(ranked);
  size_t i, k;

  hts_json_field_number(fields, "patterns", (LLint) n);
  hts_json_field_number(fields, "urls", all);
  hts_json_field_number(fields, "over_cap", p->over_cap);
  StringCat(*fields, ",\"top\":[");
  for (i = 0; i < n && i < top; i++) {
    const ranked_pattern *const r = &TypedArrayAt(ranked, i);
    const LLint refused = refused_total(&r->t);

    if (i != 0)
      StringAddchar(*fields, ',');
    StringCat(*fields, "{\"pattern\":");
    hts_json_string(fields, r->pattern);
    hts_json_field_number(fields, "urls", tally_total(&r->t));
    hts_json_field_number(fields, "fetched", r->t.fetched);
    hts_json_field_number(fields, "queued", r->t.queued);
    hts_json_field_number(fields, "refused", refused);
    if (refused != 0) {
      hts_boolean first = HTS_TRUE;

      StringCat(*fields, ",\"reasons\":{");
      for (k = 0; k < HTS_REFUSAL_COUNT; k++) {
        char num[32];

        if (r->t.refused[k] == 0)
          continue;
        if (!first)
          StringAddchar(*fields, ',');
        first = HTS_FALSE;
        hts_json_string(fields, hts_refusal_name((hts_refusal) k));
        snprintf(num, sizeof(num), ":" LLintP, r->t.refused[k]);
        StringCat(*fields, num);
      }
      StringAddchar(*fields, '}');
    }
    hts_json_field_string(fields, "sample", r->t.sample);
    StringAddchar(*fields, '}');
  }
  StringAddchar(*fields, ']');
  ranked_free(&ranked);
}

/* The --stats-patterns state of a crawl. */
typedef struct patterns_state {
  hts_patterns *p;
  TypedArray(unsigned char) done; /* by link index: its fetch is counted */
  coucal refused;                 /* the refused URLs counted */
} patterns_state;

static patterns_state *patterns_open(httrackp *opt) {
  patterns_state *st = (patterns_state *) opt->patterns_state;

  if (!opt->stats_patterns)
    return NULL;
  if (st == NULL) {
    st = calloct(1, sizeof(*st));
    if (st == NULL)
      return NULL;
    st->p = hts_patterns_new(HTS_PATTERNS_MAX);
    st->refused = coucal_new(0);
    coucal_set_name(st->refused, "patterns_refused");
    opt->patterns_state = st;
  }
  return st->p != NULL ? st : NULL;
}

void hts_patterns_fetched(httrackp *opt, int index, hts_boolean cut) {
  patterns_state *const st = patterns_open(opt);
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  const lien_url *link;

  if (st == NULL || index <= 0 || index >= opt->lien_tot || cut)
    return;
  link = heap_at(opt, index);
  if (link == NULL || link->testmode || link->adr == NULL || link->fil == NULL)
    return;
  if ((size_t) index < TypedArraySize(st->done) &&
      TypedArrayAt(st->done, (size_t) index))
    return;
  while (TypedArraySize(st->done) <= (size_t) index)
    if (!TypedArrayPush(st->done, 0))
      return;
  TypedArrayAt(st->done, (size_t) index) = 1;
  hts_link_url_nologin(link->adr, link->fil, HTS_BUF(url));
  /* the engine's own robots.txt, or a file refused for its size */
  if (strcmp(link->fil, "/robots.txt") == 0 || coucal_exists(st->refused, url))
    return;
  hts_patterns_add(st->p, link->adr, link->fil, HTS_PATTERN_FETCHED,
                   HTS_REFUSAL_NONE);
}

void hts_patterns_refused(httrackp *opt, const char *adr, const char *fil,
                          hts_refusal why) {
  patterns_state *const st = patterns_open(opt);
  char BIGSTK url[HTS_URLMAXSIZE * 2];

  if (st == NULL)
    return;
  hts_link_url_nologin(adr, fil, HTS_BUF(url));
  if (coucal_exists(st->refused, url))
    return;
  if (coucal_nitems(st->refused) < PATTERNS_MAX_REFUSED)
    coucal_write(st->refused, url, 0);
  hts_patterns_add(st->p, adr, fil, HTS_PATTERN_REFUSED, why);
}

/* Count the links taken but never fetched. */
static void patterns_count_queued(httrackp *opt, patterns_state *st) {
  char BIGSTK url[HTS_URLMAXSIZE * 2];
  int i;

  for (i = 1; i < opt->lien_tot; i++) {
    const lien_url *const link = heap_at(opt, i);
    int owner;

    /* skip the done, the cancelled and the HEAD-only links */
    if (link == NULL || link->testmode || link->pass2 == -1 ||
        link->adr == NULL || link->fil == NULL || link->adr[0] == '\0' ||
        link->adr[0] == '!' || link->fil[0] == '\0' ||
        strcmp(link->fil, "/robots.txt") == 0 ||
        ((size_t) i < TypedArraySize(st->done) &&
         TypedArrayAt(st->done, (size_t) i)))
      continue;
    /* a retry queues a URL again: count its latest link only */
    owner = hash_read(opt->hash, link->adr, link->fil, HASH_STRUCT_ADR_PATH);
    if (owner >= 0 && owner != i)
      continue;
    hts_link_url_nologin(link->adr, link->fil, HTS_BUF(url));
    if (coucal_exists(st->refused, url))
      continue;
    hts_patterns_add(st->p, link->adr, link->fil, HTS_PATTERN_QUEUED,
                     HTS_REFUSAL_NONE);
  }
}

void hts_patterns_finish(httrackp *opt) {
  patterns_state *const st = patterns_open(opt);
  String text = STRING_EMPTY;
  const char *row;

  if (st == NULL) {
    hts_patterns_free_opt(opt);
    return;
  }
  patterns_count_queued(opt, st);
  hts_patterns_table(st->p, HTS_PATTERNS_TOP, &text);
  for (row = StringBuff(text); *row != '\0';) {
    const char *const end = strchr(row, '\n');
    const int len = end != NULL ? (int) (end - row) : (int) strlen(row);

    hts_log_print(opt, LOG_NOTICE, "%.*s", len, row);
    row += len + (end != NULL ? 1 : 0);
  }
  StringClear(text);
  hts_patterns_json(st->p, HTS_PATTERNS_TOP, &text);
  hts_events_line(opt, "patterns", &text);
  StringFree(text);
  hts_patterns_free_opt(opt);
}

void hts_patterns_free_opt(httrackp *opt) {
  patterns_state *st;

  if (opt == NULL || opt->patterns_state == NULL)
    return;
  st = (patterns_state *) opt->patterns_state;
  hts_patterns_free(&st->p);
  TypedArrayFree(st->done);
  coucal_delete(&st->refused);
  freet(st);
  opt->patterns_state = NULL;
}
