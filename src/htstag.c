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

#include <string.h>

/* The spec folds CR into LF first, so CR is whitespace too. Never \v. */
static int tag_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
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
  STEP_CUT,      /* an attribute that the input end cut */
  STEP_GT,       /* the '>' that ends the tag */
  STEP_SLASH_GT, /* the "/>" that ends the tag */
  STEP_END       /* the input end, between two attributes */
} attr_step;

/* Read one attribute from the before attribute name state. Move the cursor
   past it, or to the '>' or "/>" that ends the tag. */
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
      return STEP_END;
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
    return STEP_CUT;
  }
  if (*s != '=') {
    *ps = s;
    return STEP_ATTR;
  }
  /* 13.2.5.35 Before attribute value: within tag->attrs, "=>" has none */
  s = skip_space(s + 1, end);
  if (s == end) {
    *ps = end;
    return STEP_CUT;
  }
  if (*s == '"' || *s == '\'') {
    /* 13.2.5.36-37 Attribute value (double- and single-quoted) */
    const char quote = *s++;
    const char *const close =
        (const char *) memchr(s, quote, (size_t) (end - s));

    at->quote = quote == '"' ? HTS_TAG_DOUBLE : HTS_TAG_SINGLE;
    at->value = hts_span_between(s, close != NULL ? close : end);
    *ps = close != NULL ? close + 1 : end;
    return close != NULL ? STEP_ATTR : STEP_CUT;
  }
  /* 13.2.5.38 Attribute value (unquoted) */
  from = s;
  while (s < end && !tag_space(*s) && *s != '>')
    s++;
  at->quote = HTS_TAG_BARE;
  at->value = hts_span_between(from, s);
  *ps = s;
  return s < end ? STEP_ATTR : STEP_CUT;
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

/* 13.2.5.41 Bogus comment: up to the first '>' at or after from. */
static hts_boolean tag_bogus(hts_tag *tag, const char *lt, const char *from,
                             const char *end) {
  const char *const gt =
      (const char *) memchr(from, '>', (size_t) (end - from));

  return gt != NULL ? tag_markup(tag, HTS_TAG_DECL, lt, gt + 1, HTS_FALSE)
                    : tag_markup(tag, HTS_TAG_DECL, lt, end, HTS_TRUE);
}

/* 13.2.5.43-52 Comment start to comment end bang, from after "<!--". */
static hts_boolean tag_comment(hts_tag *tag, const char *lt, const char *s,
                               const char *end) {
  const char *p;

  /* 13.2.5.43-44 Comment start (dash): "<!-->" and "<!--->" end at once */
  if (s < end && *s == '>')
    return tag_markup(tag, HTS_TAG_COMMENT, lt, s + 1, HTS_FALSE);
  if (end - s >= 2 && s[0] == '-' && s[1] == '>')
    return tag_markup(tag, HTS_TAG_COMMENT, lt, s + 2, HTS_FALSE);
  /* 13.2.5.51 Comment end on "-->", 13.2.5.52 Comment end bang on "--!>" */
  for (p = s; p < end; p++) {
    p = (const char *) memchr(p, '-', (size_t) (end - p));
    if (p == NULL)
      break;
    if (end - p >= 3 && p[1] == '-' && p[2] == '>')
      return tag_markup(tag, HTS_TAG_COMMENT, lt, p + 3, HTS_FALSE);
    if (end - p >= 4 && p[1] == '-' && p[2] == '!' && p[3] == '>')
      return tag_markup(tag, HTS_TAG_COMMENT, lt, p + 4, HTS_FALSE);
  }
  /* 13.2.5.45 eof-in-comment */
  return tag_markup(tag, HTS_TAG_COMMENT, lt, end, HTS_TRUE);
}

/* 13.2.5.8 Tag name, then the attribute states up to the tag's end. */
static hts_boolean tag_element(hts_tag *tag, hts_tag_kind kind, const char *lt,
                               const char *s, const char *end) {
  const char *const from = s;
  const char *stop;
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
  tag->cut = step == STEP_CUT || step == STEP_END;
  tag->self_closing = step == STEP_SLASH_GT;
  /* a cut tag keeps the attributes that ended before the cut */
  tag->attrs = kind == HTS_TAG_END
                   ? hts_span_at(s, 0)
                   : hts_span_between(s, step == STEP_CUT ? at.name.p : stop);
  if (step == STEP_GT || step == STEP_SLASH_GT)
    stop += step == STEP_GT ? 1 : 2;
  tag->all = hts_span_between(lt, stop);
  return HTS_TRUE;
}

hts_boolean hts_tag_read(hts_span in, hts_tag_syntax syntax, hts_tag *tag) {
  const char *const lt = in.p;
  const char *const end = in.p + in.len;
  const char *s;

  memset(tag, 0, sizeof(*tag));
  tag->syntax = syntax;
  if (in.len < 2 || lt[0] != '<')
    return HTS_FALSE;
  s = lt + 1;
  /* 13.2.5.6 Tag open */
  if (tag_alpha(*s))
    return tag_element(tag, HTS_TAG_START, lt, s, end);
  if (*s == '?')
    return tag_bogus(tag, lt, s, end);
  if (*s == '!') {
    /* 13.2.5.42 Markup declaration open: DOCTYPE and CDATA end at '>' too */
    if (end - s >= 3 && s[1] == '-' && s[2] == '-')
      return tag_comment(tag, lt, s + 3, end);
    return tag_bogus(tag, lt, s + 1, end);
  }
  if (*s == '/') {
    /* 13.2.5.7 End tag open: "</" at the input end is text */
    if (end - s < 2)
      return HTS_FALSE;
    if (tag_alpha(s[1]))
      return tag_element(tag, HTS_TAG_END, lt, s + 1, end);
    return tag_bogus(tag, lt, s + 1, end);
  }
  return HTS_FALSE;
}

hts_boolean hts_tag_attr_next(hts_span *rest, hts_tag_syntax syntax,
                              hts_tag_attr *attr) {
  const char *s = rest->p;
  const char *const end = rest->p + rest->len;
  /* within tag->attrs, an attribute that touches the end is whole */
  const attr_step step = attr_read(&s, end, attr);

  (void) syntax;
  *rest = hts_span_between(s, end);
  return step == STEP_ATTR || step == STEP_CUT;
}

hts_boolean hts_tag_is(const hts_tag *tag, const char *name) {
  return (tag->kind == HTS_TAG_START || tag->kind == HTS_TAG_END) &&
         hts_span_eq_ci(tag->name, hts_span_of(name));
}

hts_boolean hts_tag_find(const hts_tag *tag, const char *name,
                         hts_tag_attr *attr) {
  hts_span rest = tag->attrs;

  while (hts_tag_attr_next(&rest, tag->syntax, attr)) {
    if (hts_span_eq_ci(attr->name, hts_span_of(name)))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

/* Script data states, 13.2.5.4 and 13.2.5.20-29. */
typedef enum script_state {
  SCRIPT_DATA,
  SCRIPT_ESCAPED,
  SCRIPT_ESCAPED_DASH,
  SCRIPT_ESCAPED_DASH_DASH,
  SCRIPT_DOUBLE,
  SCRIPT_DOUBLE_DASH,
  SCRIPT_DOUBLE_DASH_DASH
} script_state;

/* Offset of the "</script" that ends a script body, or body.len. */
static size_t script_body_end(hts_span body) {
  const char *const end = body.p + body.len;
  const hts_span script = hts_span_of("script");
  const char *p = body.p;
  script_state st = SCRIPT_DATA;

  while (p < end) {
    const char c = *p;
    const hts_boolean end_tag = c == '<' && end - p > 1 && p[1] == '/' &&
                                letters_then_stop(p + 2, end, script) != NULL;
    const char *dbl;

    if (end_tag && st < SCRIPT_DOUBLE)
      return (size_t) (p - body.p);
    if (st == SCRIPT_DATA) {
      /* 13.2.5.18 Script data escape start, after "<!--" */
      if (c == '<' && end - p >= 4 && memcmp(p, "<!--", 4) == 0) {
        st = SCRIPT_ESCAPED_DASH_DASH;
        p += 4;
      } else {
        p++;
      }
    } else if (c == '-') {
      st = st == SCRIPT_ESCAPED  ? SCRIPT_ESCAPED_DASH
           : st == SCRIPT_DOUBLE ? SCRIPT_DOUBLE_DASH
           : st < SCRIPT_DOUBLE  ? SCRIPT_ESCAPED_DASH_DASH
                                 : SCRIPT_DOUBLE_DASH_DASH;
      p++;
    } else if (c == '>' && (st == SCRIPT_ESCAPED_DASH_DASH ||
                            st == SCRIPT_DOUBLE_DASH_DASH)) {
      st = SCRIPT_DATA;
      p++;
    } else if (c == '<' && st < SCRIPT_DOUBLE &&
               (dbl = letters_then_stop(p + 1, end, script)) != NULL) {
      /* 13.2.5.26 Script data double escape start: "<script" */
      st = SCRIPT_DOUBLE;
      p = dbl;
    } else if (c == '<' && st >= SCRIPT_DOUBLE && end - p > 1 && p[1] == '/' &&
               (dbl = letters_then_stop(p + 2, end, script)) != NULL) {
      /* 13.2.5.31 Script data double escape end: "</script" */
      st = SCRIPT_ESCAPED;
      p = dbl;
    } else {
      st = st < SCRIPT_DOUBLE ? SCRIPT_ESCAPED : SCRIPT_DOUBLE;
      p++;
    }
  }
  return body.len;
}

size_t hts_tag_body_end(hts_span body, hts_span name) {
  const char *const end = body.p + body.len;
  const char *p = body.p;

  if (hts_span_eq_ci(name, hts_span_of("script")))
    return script_body_end(body);
  /* 13.2.5.9-14 RCDATA and RAWTEXT end tag: only the appropriate one */
  while ((p = (const char *) memchr(p, '<', (size_t) (end - p))) != NULL) {
    if (end - p > 1 && p[1] == '/' &&
        letters_then_stop(p + 2, end, name) != NULL)
      return (size_t) (p - body.p);
    p++;
  }
  return body.len;
}
