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

/* Fuzz the tag reader (htstag.c) at every '<' of the input: each span lies
   inside the input and in order, two walks of one tag agree, and a read
   through the walk's page equals a read through a fresh one. */
#include "fuzz.h"

#include "htstag.h"

/* Is s inside [from, to)? */
static int span_in(hts_span s, const char *from, const char *to) {
  return s.p >= from && s.p <= to && s.len <= (size_t) (to - s.p);
}

static const char *span_end(hts_span s) { return s.p + s.len; }

static int same_span(hts_span a, hts_span b) {
  return a.p == b.p && a.len == b.len;
}

static int same_tag(const hts_tag *a, const hts_tag *b) {
  return a->kind == b->kind && same_span(a->all, b->all) &&
         same_span(a->name, b->name) && same_span(a->attrs, b->attrs) &&
         a->self_closing == b->self_closing && a->cut == b->cut;
}

/* Read the tag at in.p with a page that knows nothing yet. */
static hts_boolean read_fresh(hts_span in, hts_tag *tag) {
  hts_tag_page page = hts_tag_page_of(in);

  return hts_tag_read(&page, in.p, tag);
}

static void check_attrs(const hts_tag *tag) {
  hts_span rest = tag->attrs;
  const char *prev = tag->attrs.p;
  hts_tag_attr at;

  while (hts_tag_attr_next(&rest, &at)) {
    if (at.name.len == 0 || at.name.p < prev ||
        !span_in(at.name, tag->attrs.p, span_end(tag->attrs)))
      abort();
    prev = span_end(at.name);
    if (at.quote != HTS_TAG_NO_VALUE) {
      if (at.value.p < prev ||
          !span_in(at.value, tag->attrs.p, span_end(tag->attrs)))
        abort();
      if (at.quote != HTS_TAG_BARE &&
          (at.value.p[-1] != (at.quote == HTS_TAG_DOUBLE ? '"' : '\'') ||
           span_end(at.value)[0] != at.value.p[-1]))
        abort();
      prev = span_end(at.value) + (at.quote != HTS_TAG_BARE);
    }
  }
  /* the walk ends where the attributes do, past blanks, NUL and '/' only */
  if (span_end(rest) != span_end(tag->attrs) || rest.p < prev)
    abort();
  for (; rest.len != 0; rest = hts_span_skip(rest, 1))
    if (rest.p[0] != '\0' && strchr(" \t\n\f\r/", rest.p[0]) == NULL)
      abort();
}

static void check_tag(hts_span in, const hts_tag *tag) {
  const char *const end = span_end(in);
  hts_tag again;

  if (tag->all.p != in.p || tag->all.len < 2 || !span_in(tag->all, in.p, end))
    abort();
  /* a cut tag runs to the input end, any other ends at its '>' */
  if (tag->cut ? span_end(tag->all) != end : span_end(tag->all)[-1] != '>')
    abort();
  if (tag->self_closing &&
      (tag->kind != HTS_TAG_START && tag->kind != HTS_TAG_END))
    abort();
  if (tag->kind == HTS_TAG_START || tag->kind == HTS_TAG_END) {
    if (tag->name.len == 0 || !span_in(tag->name, tag->all.p, end) ||
        !span_in(tag->attrs, span_end(tag->name), span_end(tag->all)))
      abort();
    if (tag->kind == HTS_TAG_END && tag->attrs.len != 0)
      abort();
    check_attrs(tag);
  } else if (tag->name.len != 0 || tag->attrs.len != 0) {
    abort();
  }
  /* the tag read again, without the bytes after it, is the same tag */
  if (!read_fresh(tag->all, &again) || !same_tag(&again, tag))
    abort();
}

/* The first attribute of each name is the one hts_tag_find returns. */
static void check_find(const hts_tag *tag) {
  hts_span rest = tag->attrs;
  hts_tag_attr at;

  while (hts_tag_attr_next(&rest, &at)) {
    char name[64];
    hts_span walk = tag->attrs;
    hts_tag_attr first, found;

    if (at.name.len >= sizeof(name) || memchr(at.name.p, '\0', at.name.len))
      continue;
    memcpy(name, at.name.p, at.name.len);
    name[at.name.len] = '\0';
    while (hts_tag_attr_next(&walk, &first) &&
           !hts_span_eq_ci(first.name, at.name)) {
    }
    if (!hts_tag_find(tag, name, &found) || !same_span(found.name, first.name))
      abort();
  }
}

static void check_body(hts_span body, const char *name) {
  const size_t off = hts_tag_body_end(body, name);
  hts_tag close;

  if (off > body.len)
    abort();
  if (off == body.len)
    return;
  if (!read_fresh(hts_span_skip(body, off), &close) ||
      close.kind != HTS_TAG_END || !hts_tag_is(&close, name))
    abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const hts_span in = fuzz_span(data, size);
  hts_tag_page page = hts_tag_page_of(in);
  size_t i;

  for (i = 0; i < size; i++) {
    const hts_span at = hts_span_skip(in, i);
    hts_tag tag, fresh;
    const hts_boolean found = hts_tag_read(&page, at.p, &tag);

    /* what the page learnt from earlier reads changes nothing */
    if (found != read_fresh(at, &fresh) || (found && !same_tag(&tag, &fresh)))
      abort();
    if (!found)
      continue;
    check_tag(at, &tag);
    check_find(&tag);
    if (tag.kind == HTS_TAG_START && !tag.cut) {
      const hts_span body = hts_span_skip(at, tag.all.len);

      check_body(body, "script");
      check_body(body, "title");
    }
  }
  return 0;
}
