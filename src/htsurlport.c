/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 1998 Xavier Roche and other contributors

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
/* File: bounded decimal, TCP port and separated-field parsers, */
/*       shared by the engine, htsserver and proxytrack          */
/* Author: Xavier Roche                                          */
/* ------------------------------------------------------------ */

#include "htsurlport.h"
#include "htsctype.h"
#include "htsbuf.h"
#include "htssafe.h"

#include <string.h>

static hts_boolean is_decimal_digit(char c) { return c >= '0' && c <= '9'; }

hts_boolean hts_span_is_digits(hts_span s) {
  size_t i;

  if (hts_span_empty(s))
    return HTS_FALSE;
  for (i = 0; i < s.len; i++) {
    if (!is_decimal_digit(s.p[i]))
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

hts_boolean hts_span_has_control(hts_span s, const char *allowed) {
  size_t i;

  for (i = 0; i < s.len; i++) {
    const unsigned char c = (unsigned char) s.p[i];

    if ((c < 0x20 || c == 0x7f) && (c == '\0' || strchr(allowed, c) == NULL))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

hts_boolean hts_span_parse_llint(hts_span s, LLint min, LLint max, LLint *out) {
  LLint value = 0;
  size_t i;

  if (hts_span_empty(s))
    return HTS_FALSE;
  for (i = 0; i < s.len; i++) {
    const int digit = s.p[i] - '0';

    // Checked before the multiply, so value * 10 + digit never passes max.
    if (!is_decimal_digit(s.p[i]) || digit > max || value > (max - digit) / 10)
      return HTS_FALSE;
    value = value * 10 + digit;
  }
  if (value < min)
    return HTS_FALSE;
  *out = value;
  return HTS_TRUE;
}

hts_boolean hts_parse_llint(const char *s, const char **end, LLint min,
                            LLint max, LLint *out) {
  const char *p = s;

  while (is_decimal_digit(*p))
    p++;
  if (end != NULL)
    *end = p;
  return hts_span_parse_llint(hts_span_between(s, p), min, max, out);
}

hts_scan_result hts_scan_llint(const char **s, LLint min, LLint max,
                               LLint *out) {
  const char *p = *s;
  const char *end;
  LLint ignored;

  while (hts_isspace((unsigned char) *p))
    p++;
  if (hts_parse_llint(p, &end, min, max, out)) {
    *s = end;
    return HTS_SCAN_OK;
  }
  if ((*p == '-' || *p == '+') && is_decimal_digit(p[1]))
    (void) !hts_parse_llint(p + 1, &end, min, max,
                            &ignored); // only to skip the refused digits
  if (end == p)
    return HTS_SCAN_NONE;
  *s = end;
  return HTS_SCAN_REFUSED;
}

hts_boolean hts_parse_url_port(const char *a, int *port) {
  const char *end;
  LLint p;

  if (!hts_parse_llint(a, &end, 1, 65535, &p) || *end != '\0')
    return HTS_FALSE;
  *port = (int) p;
  return HTS_TRUE;
}

hts_boolean hts_span_next_in(hts_span *rest, char sep, hts_span *field) {
  if (hts_span_empty(*rest))
    return HTS_FALSE;
  *field = hts_span_at(rest->p, hts_span_find(*rest, sep));
  /* past the SEP, or to the end when there is none */
  *rest = hts_span_skip(*rest, field->len + 1);
  return HTS_TRUE;
}

static hts_boolean span_in_set(const char *set, char c) {
  return hts_span_find_any(hts_span_at(&c, 1), set) == 0;
}

hts_boolean hts_span_empty(hts_span s) {
  return s.len == 0 ? HTS_TRUE : HTS_FALSE;
}

hts_span hts_span_trim(hts_span s, const char *left, const char *right) {
  while (!hts_span_empty(s) && span_in_set(left, s.p[0]))
    s = hts_span_skip(s, 1);
  while (!hts_span_empty(s) && span_in_set(right, s.p[s.len - 1]))
    s.len--;
  return s;
}

hts_boolean hts_span_split(hts_span s, char c, hts_span *head, hts_span *tail) {
  const size_t at = hts_span_find(s, c);

  if (at == s.len)
    return HTS_FALSE;
  *head = hts_span_at(s.p, at);
  *tail = hts_span_skip(s, at + 1);
  return HTS_TRUE;
}

/* the blanks treathead_opt() skips, which HTS_REALSPACES also lists */
#define LIST_BLANKS " \t\n\v\f\r"

hts_boolean hts_span_list_has(hts_span list, char sep, hts_span token) {
  hts_span item;

  while (hts_span_next_in(&list, sep, &item)) {
    item = hts_span_trim(item, LIST_BLANKS, LIST_BLANKS);
    if (!hts_span_empty(item) && hts_span_eq_ci(item, token))
      return HTS_TRUE;
  }
  return HTS_FALSE;
}

hts_boolean hts_param_next(hts_span *rest, char sep, hts_span *name,
                           hts_span *value) {
  hts_span field;

  if (!hts_span_next_in(rest, sep, &field))
    return HTS_FALSE;
  *value = hts_span_at(NULL, 0);
  if (!hts_span_split(field, '=', name, value))
    *name = field;
  return HTS_TRUE;
}

static hts_boolean header_blank(int c) { return c == ' ' || c == '\t'; }

void hts_header_split(hts_span line, hts_span *name, hts_span *value) {
  const size_t colon =
      header_blank(hts_span_first(line)) ? line.len : hts_span_find(line, ':');

  if (colon == line.len) {
    *name = *value = hts_span_at(line.p, 0);
    return;
  }
  /* hand-trimmed, because hts_span_trim costs a strchr per byte here */
  *name = hts_span_at(line.p, colon);
  *value = hts_span_skip(line, colon + 1);
  while (header_blank(hts_span_last(*name)))
    name->len--;
  while (header_blank(hts_span_first(*value)))
    *value = hts_span_skip(*value, 1);
  while (header_blank(hts_span_last(*value)))
    value->len--;
}

hts_boolean hts_header_next(hts_span *rest, hts_header_field *f) {
  if (!hts_span_next_in(rest, '\n', &f->line))
    return HTS_FALSE;
  if (hts_span_last(f->line) == '\r')
    f->line.len--;
  hts_header_split(f->line, &f->name, &f->value);
  return !hts_span_empty(f->line);
}

hts_boolean hts_span_copy(hts_span s, char *dst, size_t size) {
  return hts_buf_put_span_clip(hts_buf_at(dst, size), s);
}

char *hts_span_dup(hts_span s) {
  char *const copy = malloct(s.len + 1);

  if (copy != NULL) {
    memcpy(copy, s.p, s.len);
    copy[s.len] = '\0';
  }
  return copy;
}

hts_span hts_span_between(const char *from, const char *to) {
  return hts_span_at(from, (size_t) (to - from));
}

hts_boolean hts_span_present(hts_span s) {
  return s.p != NULL ? HTS_TRUE : HTS_FALSE;
}

// Compare the bytes of A and B, where a NUL is a byte like any other.
static hts_boolean span_bytes_eq(hts_span a, hts_span b, hts_boolean fold) {
  size_t i;

  if (a.len != b.len)
    return HTS_FALSE;
  if (a.len == 0)
    return HTS_TRUE; // either may be the NULL of an absent view field
  if (!fold)
    return memcmp(a.p, b.p, a.len) == 0;
  for (i = 0; i < a.len; i++)
    if (hts_tolower((unsigned char) a.p[i]) !=
        hts_tolower((unsigned char) b.p[i]))
      return HTS_FALSE;
  return HTS_TRUE;
}

hts_boolean hts_span_eq(hts_span a, hts_span b) {
  return span_bytes_eq(a, b, HTS_FALSE);
}

hts_boolean hts_span_eq_ci(hts_span a, hts_span b) {
  return span_bytes_eq(a, b, HTS_TRUE);
}

hts_boolean hts_span_starts_with(hts_span s, hts_span prefix) {
  return s.len >= prefix.len &&
         span_bytes_eq(hts_span_at(s.p, prefix.len), prefix, HTS_FALSE);
}

hts_boolean hts_span_starts_with_ci(hts_span s, hts_span prefix) {
  return s.len >= prefix.len &&
         span_bytes_eq(hts_span_at(s.p, prefix.len), prefix, HTS_TRUE);
}

hts_boolean hts_span_ends_with(hts_span s, hts_span suffix) {
  // Check the length so the subtraction cannot wrap.
  return s.len >= suffix.len &&
         hts_span_starts_with(hts_span_skip(s, s.len - suffix.len), suffix);
}

hts_boolean hts_span_ends_with_ci(hts_span s, hts_span suffix) {
  // Check the length so the subtraction cannot wrap.
  return s.len >= suffix.len &&
         hts_span_starts_with_ci(hts_span_skip(s, s.len - suffix.len), suffix);
}

static int span_index(hts_span s, const char *const *words, hts_boolean fold) {
  int i;

  for (i = 0; words[i] != NULL; i++) {
    const hts_span w = hts_span_of(words[i]);

    if (span_bytes_eq(s, w, fold))
      return i;
  }
  return -1;
}

int hts_span_index(hts_span s, const char *const *words) {
  return span_index(s, words, HTS_FALSE);
}

int hts_span_index_ci(hts_span s, const char *const *words) {
  return span_index(s, words, HTS_TRUE);
}

// Only these two are escapes, so a raw Windows path keeps its backslashes.
static hts_boolean param_escape(const char *p) {
  return p[0] == '\\' && (p[1] == '"' || p[1] == '\\');
}

// Skip to the next separator outside a quoted string.
static const char *param_skip(const char *p, const char *seps) {
  hts_boolean quoted = HTS_FALSE;

  for (; *p != '\0' && (quoted || !span_in_set(seps, *p)); p++) {
    if (*p == '"')
      quoted = !quoted;
    else if (quoted && param_escape(p))
      p++;
  }
  return p;
}

hts_boolean hts_header_param(const char *value, const char *seps,
                             const char *name, char *out, size_t size) {
  const char *p = value;

  if (size == 0)
    return HTS_FALSE;
  out[0] = '\0';
  while (*p != '\0') {
    const char *key, *v;
    size_t key_len, n = 0;
    hts_boolean match;

    while (span_in_set(" \t", *p) || span_in_set(seps, *p))
      p++;
    for (key = p; *p != '\0' && *p != '=' && !span_in_set(seps, *p); p++)
      ;
    for (key_len = (size_t) (p - key);
         key_len != 0 && span_in_set(" \t", key[key_len - 1]); key_len--)
      ;
    if (*p != '=')
      continue; // a field with no value, such as the media type
    match = hts_span_eq_ci(hts_span_at(key, key_len), hts_span_of(name));
    for (p++; span_in_set(" \t", *p); p++)
      ;
    if (*p == '"') {
      for (p++; *p != '\0' && *p != '"'; p++) {
        if (param_escape(p))
          p++;
        if (match) {
          if (n >= size - 1) {
            out[0] = '\0';
            return HTS_FALSE;
          }
          out[n++] = *p;
        }
      }
      if (match) {
        out[n] = '\0';
        return HTS_TRUE;
      }
      if (*p == '"')
        p = param_skip(p + 1, seps); // junk after the closing quote
    } else {
      for (v = p; *p != '\0' && !span_in_set(seps, *p); p++)
        ;
      for (n = (size_t) (p - v); n != 0 && span_in_set(" \t", v[n - 1]); n--)
        ;
      if (match)
        return hts_buf_put_span(hts_buf_at(out, size), hts_span_at(v, n));
    }
  }
  return HTS_FALSE;
}

static const struct {
  int code;
  const char *text;
} status_reasons[] = {
    {100, "Continue"},
    {101, "Switching Protocols"},
    {200, "OK"},
    {201, "Created"},
    {202, "Accepted"},
    {203, "Non-Authoritative Information"},
    {204, "No Content"},
    {205, "Reset Content"},
    {206, "Partial Content"},
    {207, "Multi-Status"},
    {300, "Multiple Choices"},
    {301, "Moved Permanently"},
    {302, "Moved Temporarily"},
    {303, "See Other"},
    {304, "Not Modified"},
    {305, "Use Proxy"},
    {306, "Undefined 306 error"},
    {307, "Temporary Redirect"},
    {308, "Permanent Redirect"},
    {400, "Bad Request"},
    {401, "Unauthorized"},
    {402, "Payment Required"},
    {403, "Forbidden"},
    {404, "Not Found"},
    {405, "Method Not Allowed"},
    {406, "Not Acceptable"},
    {407, "Proxy Authentication Required"},
    {408, "Request Time-out"},
    {409, "Conflict"},
    {410, "Gone"},
    {411, "Length Required"},
    {412, "Precondition Failed"},
    {413, "Request Entity Too Large"},
    {414, "Request-URI Too Large"},
    {415, "Unsupported Media Type"},
    {416, "Requested Range Not Satisfiable"},
    {417, "Expectation Failed"},
    {429, "Too Many Requests"},
    {451, "Unavailable For Legal Reasons"},
    {500, "Internal Server Error"},
    {501, "Not Implemented"},
    {502, "Bad Gateway"},
    {503, "Service Unavailable"},
    {504, "Gateway Time-out"},
    {505, "HTTP Version Not Supported"},
};

const char *hts_path_ext_dot(const char *path, const char *seps) {
  size_t i;

  for (i = strlen(path); i > 0; i--) {
    if (path[i - 1] == '.')
      return &path[i - 1];
    if (span_in_set(seps, path[i - 1]))
      return NULL;
  }
  return NULL;
}

hts_span hts_fil_ext(const char *fil) {
  const char *const end = fil + strcspn(fil, "?");
  const char *dot = end;

  while (dot != fil && dot[-1] != '.')
    dot--;
  return dot != fil ? hts_span_between(dot, end) : hts_span_at(end, 0);
}

const char *hts_authority_end(const char *s) { return s + strcspn(s, "/?#\\"); }

const char *hts_userinfo_end(const char *s, const char *stops) {
  const char *end = s + strcspn(s, stops);

  while (end > s && end[-1] != '@')
    end--;
  return end > s ? end : NULL;
}

const char *hts_status_reason(int code) {
  size_t i;

  for (i = 0; i < sizeof(status_reasons) / sizeof(status_reasons[0]); i++) {
    if (status_reasons[i].code == code)
      return status_reasons[i].text;
  }
  return NULL;
}
