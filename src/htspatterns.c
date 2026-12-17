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
#include "htsbuf.h"
#include "htscharset.h"
#include "htscore.h"
#include "htsctype.h"
#include "htslib.h"
#include "htssafe.h"
#include "coucal/coucal.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The patterns a crawl keeps, and how many the report lists. */
#define PATTERNS_MAX 1000
#define PATTERNS_TOP 25

/* A position holding this many distinct values under one prefix is a listing
   (tags, names, slugs) rather than a few fixed sections, so it folds to "*". */
#define PATTERNS_FOLD 32

/* Positions tracked for folding. A new one past this never folds. */
#define PATTERNS_MAX_POSITIONS 4096

/* URLs remembered per pattern of the cap. Past them, a new URL is not
   counted. */
#define PATTERNS_URLS_PER_PATTERN 1000

/* The URLs counted under one stored pattern. */
typedef struct pattern_tally {
  LLint fetched;
  LLint failed;
  LLint queued;
  LLint refused[HTS_REFUSAL_COUNT];
  char *sample; /* the first URL counted here, password masked, or NULL */
} pattern_tally;

/* The distinct values seen at one position, by hash. */
typedef struct pattern_position {
  coucal_hashkey seen[PATTERNS_FOLD];
  size_t nseen; /* PATTERNS_FOLD once folded */
} pattern_position;

struct hts_patterns {
  coucal slots; /* pattern -> its slot in tallies */
  TypedArray(pattern_tally) tallies;
  coucal positions; /* position key -> its slot in folds */
  TypedArray(pattern_position) folds;
  coucal urls; /* URL hash -> its record, as url_record() packs it */
  size_t max_patterns;
  LLint over_cap;        /* URLs whose pattern came past the cap */
  hts_boolean urls_full; /* URLs were left out, past the records kept */
};

hts_patterns *hts_patterns_new(size_t max_patterns) {
  hts_patterns *const p = calloct(1, sizeof(*p));

  if (p == NULL)
    return NULL;
  p->slots = coucal_new(0);
  coucal_set_name(p->slots, "patterns");
  p->positions = coucal_new(0);
  coucal_set_name(p->positions, "pattern_positions");
  p->urls = coucal_new(0);
  coucal_set_name(p->urls, "pattern_urls");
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
  coucal_delete(&(*p)->urls);
  TypedArrayFree((*p)->tallies);
  TypedArrayFree((*p)->folds);
  freet(*p);
}

static LLint tally_total(const pattern_tally *t) {
  LLint total = t->fetched + t->failed + t->queued;
  size_t i;

  for (i = 0; i < HTS_REFUSAL_COUNT; i++)
    total += t->refused[i];
  return total;
}

/* Add `delta` to the count of `kind` in `t`. */
static void tally_count(pattern_tally *t, hts_pattern_kind kind,
                        hts_refusal why, LLint delta) {
  switch (kind) {
  case HTS_PATTERN_FETCHED:
    t->fetched += delta;
    break;
  case HTS_PATTERN_FAILED:
    t->failed += delta;
    break;
  case HTS_PATTERN_QUEUED:
    t->queued += delta;
    break;
  case HTS_PATTERN_REFUSED:
  case HTS_PATTERN_FETCH_REFUSED:
    t->refused[why] += delta;
    break;
  }
}

/* Return `s` hashed into `seed`. */
static uint64_t hash_mix(uint64_t seed, hts_span s) {
  const coucal_hashkeys k = coucal_hash_data(s.p, s.len);

  return (seed * UINT64_C(0x100000001b3)) ^ ((uint64_t) k.hash1 << 32) ^
         (uint64_t) k.hash2;
}

/* Append `s` to `out` in lower case. */
static void cat_lower(String *out, hts_span s) {
  size_t i;

  for (i = 0; i < s.len; i++)
    StringAddchar(*out, (char) hts_tolower((unsigned char) s.p[i]));
}

/* Replace `key` with `h` in hex, then `tag`. */
static void hash_key(String *key, uint64_t h, const char *tag) {
  char hex[32];

  snprintf(hex, sizeof(hex), "%016" PRIx64, h);
  StringCopy(*key, hex);
  StringCat(*key, tag);
}

/* Does `s` look like a value that changes from URL to URL: a number, a date,
   a time, or a hex id of 8 digits or more such as a hash or a UUID? */
static hts_boolean looks_variable(hts_span s) {
  size_t digits = 0, letters = 0, others = 0, i;

  if (s.len == 0)
    return HTS_FALSE;
  for (i = 0; i < s.len; i++) {
    const int c = (unsigned char) s.p[i];

    if (hts_isdigit(c))
      digits++;
    else if (hts_isxdigit(c))
      letters++;
    else if (c == '_' || c == '.' || c == ':')
      others++;
    else if (c != '-')
      return HTS_FALSE;
  }
  /* 42, 2024-01-15, 12:30 */
  if (letters == 0 && hts_isdigit(hts_span_first(s)) &&
      hts_isdigit(hts_span_last(s)))
    return HTS_TRUE;
  return digits != 0 && others == 0 && digits + letters >= 8;
}

/* Return the extension of a last segment, as ".html": 1 to 5 letters or
   digits, one a letter. It is empty when there is none. */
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

/* Has the position `key` folded? With `learn`, `value` first counts as seen
   there, which may fold it. */
static hts_boolean position_folded(hts_patterns *p, const char *key,
                                   hts_span value, hts_boolean learn) {
  pattern_position *pos;
  intptr_t slot;
  coucal_hashkey h;
  size_t i;

  if (!coucal_read(p->positions, key, &slot)) {
    pattern_position fresh;

    if (!learn || coucal_nitems(p->positions) >= PATTERNS_MAX_POSITIONS)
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
  if (!learn)
    return HTS_FALSE;
  h = coucal_hash_data(value.p, value.len).hash1;
  for (i = 0; i < pos->nseen; i++)
    if (pos->seen[i] == h)
      return HTS_FALSE;
  pos->seen[pos->nseen++] = h;
  return pos->nseen >= PATTERNS_FOLD;
}

/* Append `value`, or "*" when it looks variable or its position folded. The
   position is the pattern hashed as `prefix`, then `tag`. */
static void put_value(hts_patterns *p, String *out, uint64_t prefix,
                      const char *tag, hts_span value, hts_boolean learn,
                      String *key) {
  if (value.len == 0)
    return;
  if (!looks_variable(value)) {
    hash_key(key, prefix, tag);
    if (!position_folded(p, StringBuff(*key), value, learn)) {
      StringCatSpan(out, value);
      return;
    }
  }
  StringAddchar(*out, '*');
}

/* Hash into `*h` what `out` gained since `*hashed` bytes. */
static void hash_more(const String *out, size_t *hashed, uint64_t *h) {
  *h = hash_mix(*h, hts_span_at(StringBuff(*out) + *hashed,
                                StringLength(*out) - *hashed));
  *hashed = StringLength(*out);
}

/* Write into `out` the pattern of the URL `host` `path`, its query included.
   With `learn`, its values count toward folding their positions. */
static void generalize(hts_patterns *p, hts_span host, hts_span path,
                       hts_boolean learn, String *out) {
  String key = STRING_EMPTY;
  String tag = STRING_EMPTY;
  const size_t q = hts_span_find(path, '?');
  hts_span rest = hts_span_at(path.p, q);
  uint64_t prefix = 0;
  size_t hashed = 0;

  StringClear(*out);
  cat_lower(out, host);
  for (;;) {
    const hts_span seg = hts_span_take_until(&rest, "/");

    hash_more(out, &hashed, &prefix);
    if (rest.len == 0) { /* the last segment keeps its extension */
      const hts_span ext = segment_ext(seg);

      StringCopy(tag, "f");
      StringCatSpan(&tag, ext);
      put_value(p, out, prefix, StringBuff(tag),
                hts_span_at(seg.p, seg.len - ext.len), learn, &key);
      StringCatSpan(out, ext);
      break;
    }
    put_value(p, out, prefix, "d", seg, learn, &key);
    StringAddchar(*out, '/');
    rest = hts_span_skip(rest, 1);
  }
  if (q < path.len) {
    hts_span query = hts_span_skip(path, q + 1);
    hts_boolean first = HTS_TRUE;

    hash_more(out, &hashed, &prefix);
    StringAddchar(*out, '?');
    while (query.len != 0 || first) {
      hts_span value = hts_span_take_until(&query, "&");
      const hts_span name = hts_span_take_until(&value, "=");

      if (!first)
        StringAddchar(*out, '&');
      first = HTS_FALSE;
      StringCatSpan(out, name);
      if (value.len != 0) { /* the '=' */
        StringAddchar(*out, '=');
        StringCopy(tag, "?");
        StringCatSpan(&tag, name);
        put_value(p, out, prefix, StringBuff(tag), hts_span_skip(value, 1),
                  learn, &key);
      }
      query = hts_span_skip(query, 1);
    }
  }
  StringFree(key);
  StringFree(tag);
}

/* A URL's record packs its tally slot + 1 (0 past the cap), then its kind in
   3 bits, then its reason in 5 bits. */
static intptr_t url_record(intptr_t slot, hts_pattern_kind kind,
                           hts_refusal why) {
  return ((slot + 1) << 8) | ((intptr_t) kind << 5) | (intptr_t) why;
}

static intptr_t url_record_slot(intptr_t record) { return (record >> 8) - 1; }

static hts_pattern_kind url_record_kind(intptr_t record) {
  return (hts_pattern_kind) ((record >> 5) & 7);
}

static hts_refusal url_record_why(intptr_t record) {
  return (hts_refusal) (record & 31);
}

/* Replace `key` with the identity of the URL `adr` `fil` as the link table
   compares it: no scheme or login, and the host in any case. */
static void url_key(const char *adr, const char *fil, String *key) {
  String host = STRING_EMPTY;

  cat_lower(&host, hts_span_of(jump_identification_const(adr)));
  hash_key(
      key,
      hash_mix(hash_mix(0, hts_span_at(StringBuff(host), StringLength(host))),
               hts_span_of(fil)),
      "");
  StringFree(host);
}

/* Return the tally slot of the new URL `adr` `fil`, created if need be, or -1
   past the cap. */
static intptr_t pattern_slot(hts_patterns *p, const char *adr,
                             const char *fil) {
  String pattern = STRING_EMPTY;
  intptr_t slot;

  generalize(p, hts_span_of(jump_identification_const(adr)), hts_span_of(fil),
             /* learn */ HTS_TRUE, &pattern);
  if (!coucal_read(p->slots, StringBuff(pattern), &slot)) {
    char BIGSTK url[HTS_URLMAXSIZE * 2];
    pattern_tally fresh;

    memset(&fresh, 0, sizeof(fresh));
    if (coucal_nitems(p->slots) >= p->max_patterns ||
        !TypedArrayPush(p->tallies, fresh)) {
      p->over_cap++;
      StringFree(pattern);
      return -1;
    }
    slot = (intptr_t) TypedArraySize(p->tallies) - 1;
    coucal_write(p->slots, StringBuff(pattern), slot);
    hts_link_url_nologin(adr, fil, HTS_BUF(url));
    TypedArrayAt(p->tallies, (size_t) slot).sample = strdupt(url);
  }
  StringFree(pattern);
  return slot;
}

/* Does `adr` `fil` hold a record? Set `*record` to it. */
static hts_boolean url_held(hts_patterns *p, const char *adr, const char *fil,
                            intptr_t *record) {
  String key = STRING_EMPTY;
  hts_boolean held;

  url_key(adr, fil, &key);
  held = coucal_read(p->urls, StringBuff(key), record) ? HTS_TRUE : HTS_FALSE;
  StringFree(key);
  return held;
}

void hts_patterns_add(hts_patterns *p, const char *adr, const char *fil,
                      hts_pattern_kind kind, hts_refusal why) {
  String key = STRING_EMPTY;
  intptr_t record;

  if (p == NULL)
    return;
  if ((unsigned) why >= HTS_REFUSAL_COUNT)
    why = HTS_REFUSAL_NONE;
  url_key(adr, fil, &key);
  if (coucal_read(p->urls, StringBuff(key), &record)) {
    const intptr_t slot = url_record_slot(record);
    const hts_pattern_kind was = url_record_kind(record);

    if (kind > was) {
      if (slot >= 0) {
        pattern_tally *const t = &TypedArrayAt(p->tallies, (size_t) slot);

        tally_count(t, was, url_record_why(record), -1);
        tally_count(t, kind, why, 1);
      }
      coucal_write(p->urls, StringBuff(key), url_record(slot, kind, why));
    }
  } else if (coucal_nitems(p->urls) >=
             p->max_patterns * PATTERNS_URLS_PER_PATTERN) {
    /* a URL not remembered would count again at each sighting */
    p->urls_full = HTS_TRUE;
  } else {
    const intptr_t slot = pattern_slot(p, adr, fil);

    if (slot >= 0)
      tally_count(&TypedArrayAt(p->tallies, (size_t) slot), kind, why, 1);
    coucal_write(p->urls, StringBuff(key), url_record(slot, kind, why));
  }
  StringFree(key);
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
               hts_span_skip(hts_span_of(stored), host), /* learn */ HTS_FALSE,
               &pattern);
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
    r->t.failed += t->failed;
    r->t.queued += t->queued;
    for (i = 0; i < HTS_REFUSAL_COUNT; i++)
      r->t.refused[i] += t->refused[i];
    /* the sample of the largest stored pattern, the first by name on a tie,
       whatever the order of the table */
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
  return tally_total(t) - t->fetched - t->failed - t->queued;
}

void hts_patterns_table(hts_patterns *p, size_t top, String *text) {
  ranked_patterns ranked = EMPTY_TYPED_ARRAY;
  const LLint all = patterns_rank(p, &ranked);
  const size_t n = TypedArraySize(ranked);
  LLint rest = all - p->over_cap;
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
             " failed, " LLintP " queued, " LLintP " refused",
             total, urls_word(total), (int) (all > 0 ? total * 100 / all : 0),
             r->t.fetched, r->t.failed, r->t.queued, refused_total(&r->t));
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
             (int) (n - top), rest, urls_word(rest));
    StringCat(*text, num);
  }
  if (p->over_cap != 0) {
    snprintf(num, sizeof(num), "  " LLintP " %s past the cap of %d patterns\n",
             p->over_cap, urls_word(p->over_cap), (int) p->max_patterns);
    StringCat(*text, num);
  }
  if (p->urls_full) {
    snprintf(num, sizeof(num), "  URLs past the first %d were not counted\n",
             (int) (p->max_patterns * PATTERNS_URLS_PER_PATTERN));
    StringCat(*text, num);
  }
  ranked_free(&ranked);
}

void hts_patterns_json(hts_patterns *p, size_t top, String *fields) {
  ranked_patterns ranked = EMPTY_TYPED_ARRAY;
  const LLint all = patterns_rank(p, &ranked);
  const size_t n = TypedArraySize(ranked);
  size_t i;

  hts_json_field_number(fields, "patterns", (LLint) n);
  hts_json_field_number(fields, "urls", all);
  hts_json_field_number(fields, "over_cap", p->over_cap);
  StringCat(*fields,
            p->urls_full ? ",\"urls_full\":true" : ",\"urls_full\":false");
  StringCat(*fields, ",\"top\":[");
  for (i = 0; i < n && i < top; i++) {
    const ranked_pattern *const r = &TypedArrayAt(ranked, i);
    const LLint refused = refused_total(&r->t);

    if (i != 0)
      StringAddchar(*fields, ',');
    StringCat(*fields, "{\"pattern\":");
    hts_json_string(fields, r->pattern);
    hts_json_field_number(fields, "count", tally_total(&r->t));
    hts_json_field_number(fields, "fetched", r->t.fetched);
    hts_json_field_number(fields, "failed", r->t.failed);
    hts_json_field_number(fields, "queued", r->t.queued);
    hts_json_field_number(fields, "refused", refused);
    if (refused != 0)
      hts_events_reasons_field(fields, r->t.refused);
    hts_json_field_string(fields, "sample", r->t.sample);
    StringAddchar(*fields, '}');
  }
  StringAddchar(*fields, ']');
  ranked_free(&ranked);
}

/* Return the --stats-patterns state of a crawl, opened if need be, or NULL
   without the option. */
static hts_patterns *patterns_open(httrackp *opt) {
  if (!opt->stats_patterns)
    return NULL;
  if (opt->patterns_state == NULL)
    opt->patterns_state = hts_patterns_new(PATTERNS_MAX);
  return (hts_patterns *) opt->patterns_state;
}

/* Return the refusal that `status` means, or HTS_REFUSAL_NONE. */
static hts_refusal fetch_refusal(int status) {
  switch (status) {
  case STATUSCODE_TOO_BIG:
    return HTS_REFUSAL_SIZE;
  case STATUSCODE_EXCLUDED:
    return HTS_REFUSAL_MIME;
  case STATUSCODE_ADDR_REFUSED:
    return HTS_REFUSAL_PRIVATE_ADDRESS;
  default:
    return HTS_REFUSAL_NONE;
  }
}

/* Is the link `index` one the report counts? The engine's own robots.txt is
   not. */
static hts_boolean link_counted(httrackp *opt, int index) {
  return strcmp(heap_at(opt, index)->fil, "/robots.txt") != 0;
}

void hts_patterns_fetched(httrackp *opt, int index, int status,
                          hts_boolean cut) {
  hts_patterns *const p = patterns_open(opt);
  hts_refusal why = fetch_refusal(status);
  const lien_url *link;
  intptr_t record;

  if (p == NULL || index <= 0 || cut || !link_counted(opt, index))
    return;
  link = heap_at(opt, index);
  /* the check_mime callback refused it just before, but the status says MIME */
  if (status == STATUSCODE_EXCLUDED &&
      url_held(p, link->adr, link->fil, &record) &&
      url_record_kind(record) == HTS_PATTERN_REFUSED &&
      url_record_why(record) == HTS_REFUSAL_CALLBACK)
    why = HTS_REFUSAL_CALLBACK;
  hts_patterns_add(p, link->adr, link->fil,
                   why != HTS_REFUSAL_NONE      ? HTS_PATTERN_FETCH_REFUSED
                   : statuscode_is_http(status) ? HTS_PATTERN_FETCHED
                                                : HTS_PATTERN_FAILED,
                   why);
}

void hts_patterns_refused(httrackp *opt, const char *adr, const char *fil,
                          hts_refusal why) {
  hts_patterns_add(patterns_open(opt), adr, fil, HTS_PATTERN_REFUSED, why);
}

void hts_patterns_cancelled(httrackp *opt, int index) {
  if (opt->stats_patterns && link_counted(opt, index))
    hts_patterns_refused(opt, heap_at(opt, index)->adr,
                         heap_at(opt, index)->fil, HTS_REFUSAL_FILTER);
}

/* Count the links taken but never fetched. */
static void patterns_count_queued(httrackp *opt, hts_patterns *p) {
  int i;

  for (i = 1; i < opt->lien_tot; i++) {
    const lien_url *const link = heap_at(opt, i);

    if (link->pass2 != -1 && link_counted(opt, i))
      hts_patterns_add(p, link->adr, link->fil, HTS_PATTERN_QUEUED,
                       HTS_REFUSAL_NONE);
  }
}

void hts_patterns_finish(httrackp *opt) {
  hts_patterns *const p = patterns_open(opt);
  String text = STRING_EMPTY;
  const char *row;

  if (p == NULL) {
    hts_patterns_free_opt(opt);
    return;
  }
  patterns_count_queued(opt, p);
  hts_patterns_table(p, PATTERNS_TOP, &text);
  for (row = StringBuff(text); *row != '\0';) {
    const char *const end = strchr(row, '\n');
    const int len = end != NULL ? (int) (end - row) : (int) strlen(row);

    hts_log_print(opt, LOG_NOTICE, "%.*s", len, row);
    row += len + (end != NULL ? 1 : 0);
  }
  StringClear(text);
  hts_patterns_json(p, PATTERNS_TOP, &text);
  hts_events_line(opt, "patterns", &text);
  StringFree(text);
  hts_patterns_free_opt(opt);
}

void hts_patterns_free_opt(httrackp *opt) {
  hts_patterns *p;

  if (opt == NULL)
    return;
  p = (hts_patterns *) opt->patterns_state;
  hts_patterns_free(&p);
  opt->patterns_state = NULL;
}
