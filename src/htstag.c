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

Please visit our Website: http://www.httrack.com
*/

/* ------------------------------------------------------------ */
/* File: htstag.c subroutines:                                  */
/*       read one tag as a browser does (WHATWG 13.2.5)         */
/* ------------------------------------------------------------ */

#include "htstag.h"

#include "htsctype.h"
#include "htsencoding.h"

#include <string.h>

/* The spec folds CR into LF first, so CR is whitespace too. Never \v. NUL is
   a space here, so `</title\0>` and `</script\0>` close their element. */
static int tag_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r' ||
         c == '\0';
}

static int tag_alpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static const char *skip_space(const char *s, const char *end) {
  while (s < end && tag_space(*s))
    s++;
  return s;
}

/* Does the run of letters at s, up to end, spell word without case, and is it
   followed by whitespace, '/' or '>'? Return the byte after it, or NULL. */
static const char *letters_then_stop(const char *s, const char *end,
                                     hts_span word) {
  const char *p = s;

  while (p < end && tag_alpha(*p))
    p++;
  if (p == end || !(tag_space(*p) || *p == '/' || *p == '>'))
    return NULL;
  if (!hts_span_eq_ci(hts_span_between(s, p), word))
    return NULL;
  return p;
}

/* How one step of the attribute walk ended. */
typedef enum attr_step {
  STEP_ATTR,     /* an attribute */
  STEP_ATTR_CUT, /* an attribute that reaches end */
  STEP_GT,       /* the '>' that ends the tag */
  STEP_SLASH_GT, /* the "/>" that ends the tag */
  STEP_EOF       /* end, between two attributes */
} attr_step;

/* Read one attribute from the before attribute name state, and move *ps past
   it, or to the '>' or "/>" that ends the tag. end has two meanings. From
   tag_element it is the input end, so STEP_ATTR_CUT is an attribute that the
   cut damaged. From hts_tag_attr_next it is the end of tag->attrs, just
   before the '>', so STEP_ATTR_CUT is a whole attribute. */
static attr_step attr_read(const char **ps, const char *end, hts_tag_attr *at) {
  const char *s = *ps;
  const char *from;

  at->name = at->value = hts_span_at(s, 0);
  at->quote = HTS_TAG_NO_VALUE;
  /* 13.2.5.32 Before attribute name, 13.2.5.40 Self-closing start tag */
  for (;;) {
    s = skip_space(s, end);
    *ps = s;
    if (s == end)
      return STEP_EOF;
    if (*s == '>')
      return STEP_GT;
    if (*s != '/')
      break;
    if (end - s > 1 && s[1] == '>')
      return STEP_SLASH_GT;
    s++;
  }
  /* 13.2.5.33 Attribute name: its first byte is part of it, even '=' */
  from = s++;
  while (s < end && !tag_space(*s) && *s != '/' && *s != '>' && *s != '=')
    s++;
  at->name = hts_span_between(from, s);
  /* 13.2.5.34 After attribute name */
  s = skip_space(s, end);
  if (s == end) {
    *ps = end;
    return STEP_ATTR_CUT;
  }
  if (*s != '=') {
    *ps = s;
    return STEP_ATTR;
  }
  /* 13.2.5.35 Before attribute value: "x=>" has an empty value */
  s = skip_space(s + 1, end);
  at->quote = HTS_TAG_BARE;
  at->value = hts_span_at(s, 0);
  if (s == end) {
    *ps = end;
    return STEP_ATTR_CUT;
  }
  if (*s == '"' || *s == '\'') {
    /* 13.2.5.36-37 Attribute value (double- and single-quoted) */
    const char quote = *s++;
    const char *const close =
        (const char *) memchr(s, quote, (size_t) (end - s));

    at->quote = quote == '"' ? HTS_TAG_DOUBLE : HTS_TAG_SINGLE;
    at->value = hts_span_between(s, close != NULL ? close : end);
    *ps = close != NULL ? close + 1 : end;
    return close != NULL ? STEP_ATTR : STEP_ATTR_CUT;
  }
  /* 13.2.5.38 Attribute value (unquoted) */
  from = s;
  while (s < end && !tag_space(*s) && *s != '>')
    s++;
  at->value = hts_span_between(from, s);
  *ps = s;
  return s < end ? STEP_ATTR : STEP_ATTR_CUT;
}

/* Fill tag as a comment or declaration over [lt, stop). */
static hts_boolean tag_markup(hts_tag *tag, hts_tag_kind kind, const char *lt,
                              const char *stop, hts_boolean cut) {
  tag->kind = kind;
  tag->name = tag->attrs = hts_span_at(stop, 0);
  tag->all = hts_span_between(lt, stop);
  tag->cut = cut;
  return HTS_TRUE;
}

/* 13.2.5.41 Bogus comment: up to the first '>'. lt[1] is never one. */
static hts_boolean tag_decl(hts_tag *tag, const char *lt, const char *end) {
  const char *const gt =
      (const char *) memchr(lt + 1, '>', (size_t) (end - lt - 1));

  return gt != NULL ? tag_markup(tag, HTS_TAG_DECL, lt, gt + 1, HTS_FALSE)
                    : tag_markup(tag, HTS_TAG_DECL, lt, end, HTS_TRUE);
}

/* An empty span may hold NULL, and NULL + 0 is undefined. */
static const char *span_end(const hts_span s) {
  return s.len != 0 ? s.p + s.len : s.p;
}

/* 13.2.5.43-52 Comment start to comment end bang, from after "<!--". */
static hts_boolean tag_comment(hts_tag *tag, hts_tag_page *page, const char *lt,
                               const char *s) {
  const char *const end = span_end(page->in);
  const char *const last = page->no_comment_end;
  const char *p;

  /* 13.2.5.43-44 Comment start (dash): "<!-->" and "<!--->" end at once */
  if (s < end && *s == '>')
    return tag_markup(tag, HTS_TAG_COMMENT, lt, s + 1, HTS_FALSE);
  if (end - s >= 2 && s[0] == '-' && s[1] == '>')
    return tag_markup(tag, HTS_TAG_COMMENT, lt, s + 2, HTS_FALSE);
  /* 13.2.5.51 Comment end on "-->", 13.2.5.52 Comment end bang on "--!>".
     An end starting at last or after is known not to exist. */
  for (p = s; p < last; p++) {
    p = (const char *) memchr(p, '-', (size_t) (last - p));
    if (p == NULL)
      break;
    if (end - p >= 3 && p[1] == '-' && p[2] == '>')
      return tag_markup(tag, HTS_TAG_COMMENT, lt, p + 3, HTS_FALSE);
    if (end - p >= 4 && p[1] == '-' && p[2] == '!' && p[3] == '>')
      return tag_markup(tag, HTS_TAG_COMMENT, lt, p + 4, HTS_FALSE);
  }
  if (s < last)
    page->no_comment_end = s;
  /* 13.2.5.45 eof-in-comment */
  return tag_markup(tag, HTS_TAG_COMMENT, lt, end, HTS_TRUE);
}

/* 13.2.5.8 Tag name, then the attribute states up to the tag's end. */
static hts_boolean tag_element(hts_tag *tag, hts_tag_kind kind, const char *lt,
                               const char *s, const char *end) {
  const char *const from = s;
  const char *stop;
  const char *attrs_end;
  hts_tag_attr at;
  attr_step step;

  while (s < end && !tag_space(*s) && *s != '/' && *s != '>')
    s++;
  tag->kind = kind;
  tag->name = hts_span_between(from, s);
  stop = s;
  do {
    step = attr_read(&stop, end, &at);
  } while (step == STEP_ATTR);
  tag->cut = step == STEP_ATTR_CUT || step == STEP_EOF;
  tag->self_closing = step == STEP_SLASH_GT;
  /* a cut tag keeps the attributes that ended before the cut */
  attrs_end = step == STEP_ATTR_CUT ? at.name.p : stop;
  tag->attrs =
      kind == HTS_TAG_END ? hts_span_at(s, 0) : hts_span_between(s, attrs_end);
  if (step == STEP_GT)
    stop += 1;
  else if (step == STEP_SLASH_GT)
    stop += 2;
  tag->all = hts_span_between(lt, stop);
  return HTS_TRUE;
}

hts_tag_page hts_tag_page_of(hts_span in) {
  hts_tag_page page;

  page.in = in;
  page.no_comment_end = span_end(in);
  return page;
}

hts_boolean hts_tag_read(hts_tag_page *page, const char *lt, hts_tag *tag) {
  const char *const end = span_end(page->in);
  const char *s;

  memset(tag, 0, sizeof(*tag));
  if (end - lt < 2 || lt[0] != '<')
    return HTS_FALSE;
  s = lt + 1;
  /* 13.2.5.6 Tag open */
  if (tag_alpha(*s))
    return tag_element(tag, HTS_TAG_START, lt, s, end);
  if (*s == '?')
    return tag_decl(tag, lt, end);
  if (*s == '!') {
    /* 13.2.5.42 Markup declaration open: DOCTYPE and CDATA end at '>' too */
    if (end - s >= 3 && s[1] == '-' && s[2] == '-')
      return tag_comment(tag, page, lt, s + 3);
    return tag_decl(tag, lt, end);
  }
  if (*s == '/') {
    /* 13.2.5.7 End tag open: "</" at the input end is text */
    if (end - s < 2)
      return HTS_FALSE;
    if (tag_alpha(s[1]))
      return tag_element(tag, HTS_TAG_END, lt, s + 1, end);
    return tag_decl(tag, lt, end);
  }
  return HTS_FALSE;
}

hts_boolean hts_tag_attr_next(hts_span *rest, hts_tag_attr *attr) {
  const char *s = rest->p;
  const char *const end = rest->p + rest->len;
  const attr_step step = attr_read(&s, end, attr);

  *rest = hts_span_between(s, end);
  return step == STEP_ATTR || step == STEP_ATTR_CUT;
}

hts_boolean hts_tag_is(const hts_tag *tag, const char *name) {
  /* the kind matters for "", the name of every comment */
  return (tag->kind == HTS_TAG_START || tag->kind == HTS_TAG_END) &&
         hts_span_eq_ci(tag->name, hts_span_of(name));
}

hts_boolean hts_tag_find(const hts_tag *tag, const char *name,
                         hts_tag_attr *attr) {
  hts_span rest = tag->attrs;

  while (hts_tag_attr_next(&rest, attr)) {
    if (hts_span_eq_ci(attr->name, hts_span_of(name)))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* The HTML whitespace that hts_span_trim takes: NUL cannot be in the set. */
#define TAG_SPACES " \t\n\f\r"

hts_boolean hts_tag_value_decode(const hts_tag_attr *attr, hts_buf out) {
  const hts_span raw = hts_span_trim(attr->value, TAG_SPACES, TAG_SPACES);
  hts_span v;

  if (!hts_buf_put_span(out, raw))
    return HTS_FALSE;
  // cannot fail: a decoded entity is never longer than its source
  (void) !hts_unescapeEntities(out.p, out);
  /* "&#32;x" trims to "x" only once decoded */
  v = hts_span_trim(hts_span_of(out.p), TAG_SPACES, TAG_SPACES);
  memmove(out.p, v.p, v.len);
  out.p[v.len] = '\0';
  return HTS_TRUE;
}

hts_boolean hts_tag_value_is(const hts_tag_attr *attr, const char *word) {
  char value[64];

  return hts_tag_value_decode(attr, HTS_BUF(value)) &&
         hts_streq_ci(value, word);
}

/* Script data states, 13.2.5.4 and 13.2.5.20-31, as a mode and the dashes
   seen last: "escaped dash dash" is SCRIPT_ESCAPED with two dashes. */
typedef enum script_mode {
  SCRIPT_DATA,
  SCRIPT_ESCAPED,
  SCRIPT_DOUBLE /* double escaped */
} script_mode;

/* Offset of the "</script" that ends a script body, or body.len. */
static size_t script_body_end(hts_span body) {
  const char *const end = span_end(body);
  const hts_span script = hts_span_of("script");
  const char *p = body.p;
  script_mode mode = SCRIPT_DATA;
  int dashes = 0;

  while (p < end) {
    const char c = *p;
    /* the byte after "</script", or NULL */
    const char *const close = c == '<' && end - p > 1 && p[1] == '/'
                                  ? letters_then_stop(p + 2, end, script)
                                  : NULL;
    const char *open;

    if (close != NULL && mode != SCRIPT_DOUBLE)
      return (size_t) (p - body.p);
    if (mode == SCRIPT_DATA) {
      /* 13.2.5.18 Script data escape start, after "<!--" */
      if (c == '<' && end - p >= 4 && memcmp(p, "<!--", 4) == 0) {
        mode = SCRIPT_ESCAPED;
        dashes = 2;
        p += 4;
      } else {
        p++;
      }
    } else if (c == '-') {
      dashes = dashes < 2 ? dashes + 1 : 2;
      p++;
    } else if (c == '>' && dashes == 2) {
      mode = SCRIPT_DATA;
      p++;
    } else if (c == '<' && mode == SCRIPT_ESCAPED &&
               (open = letters_then_stop(p + 1, end, script)) != NULL) {
      /* 13.2.5.26 Script data double escape start: "<script" */
      mode = SCRIPT_DOUBLE;
      dashes = 0;
      p = open;
    } else if (close != NULL) {
      /* 13.2.5.31 Script data double escape end: "</script" when double */
      mode = SCRIPT_ESCAPED;
      dashes = 0;
      p = close;
    } else {
      dashes = 0;
      p++;
    }
  }
  return body.len;
}

size_t hts_tag_body_end(hts_span body, const char *name) {
  const hts_span word = hts_span_of(name);
  const char *const end = span_end(body);
  const char *p = body.p;

  /* an empty name closes nothing, and an empty body has no pointer */
  if (word.len == 0 || body.len == 0)
    return body.len;
  if (hts_streq_ci(name, "script"))
    return script_body_end(body);
  /* 13.2.5.9-14 RCDATA and RAWTEXT end tag: only the appropriate one */
  while ((p = (const char *) memchr(p, '<', (size_t) (end - p))) != NULL) {
    if (end - p > 1 && p[1] == '/' &&
        letters_then_stop(p + 2, end, word) != NULL)
      return (size_t) (p - body.p);
    p++;
  }
  return body.len;
}
