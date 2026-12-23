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
/* File: htsparse_selftest.c subroutines:                       */
/*       in-process self-tests for the html/javascript parser   */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* These tests sweep the parser's quoted-string decisions over a corpus. */

#include "htsselftest_int.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

/* May a directory-like string be a relative path? Past a "//host", every
   printable ASCII byte must be a path character of RFC 3986 (pchar or '/'),
   and a first segment holding ':' would be a scheme (RFC 3986 4.2). */
static hts_boolean dirtylink_path_ok(const char *s) {
  static const char pchar[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV"
                              "WXYZ0123456789-._~!$&'()*+,;=:@%/";
  const char *p = s;
  const char *const slash = strchr(s, '/');

  if (slash != NULL && slash > s && memchr(s, ':', (size_t) (slash - s)))
    return HTS_FALSE;
  if (slash == NULL && strchr(s, ':') != NULL)
    return HTS_FALSE;
  if (p[0] == '/' && p[1] == '/') {
    p += 2;
    while (*p != '\0' && *p != '/')
      p++;
  }
  for (; *p != '\0'; p++) {
    const unsigned char c = (unsigned char) *p;

    if (c >= 0x20 && c < 0x7f && strchr(pchar, c) == NULL)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* This models hts_dirty_link_is_url from the parser's intent. */
static hts_boolean dirtylink_model(httrackp *opt, const char *str, char lastc,
                                   hts_boolean inscript) {
  char BIGSTK cut[HTS_URLMAXSIZE * 2];
  char type[256];
  hts_boolean opens_path, by_ext;
  size_t i, slashes = 0, named = 0, len;

  if (strlen(str) >= HTS_URLMAXSIZE)
    return HTS_FALSE;
  /* a space reads as prose, except in script code */
  if (strchr(str, ' ') != NULL && !inscript)
    return HTS_FALSE;
  /* asked on the source bytes, before an entity can forge a marker */
  opens_path = link_dir_has_fragment_or_query(str);

  strlcpybuff(cut, str, sizeof(cut));
  unescape_amp(cut);
  cut[strcspn(cut, "#?")] = '\0';
  len = strlen(cut);

  if (len == 0)
    return HTS_FALSE;
  if (strpbrk(cut, "*<>,\"'") != NULL)
    return HTS_FALSE;
  if (cut[0] == '.' && hts_isalnum((unsigned char) cut[1])) /* ".gif" */
    return HTS_FALSE;

  by_ext = (get_httptype_sized(opt, type, sizeof(type), cut, 0) ||
            is_dyntype(hts_fil_ext(cut)))
               ? HTS_TRUE
               : HTS_FALSE;

  /* a string the source continues with '+' is an expression, so only an
     extension speaks for it */
  if (lastc != '+') {
    /* a scheme counts only with a host after its "//" */
    size_t skip = 0;

    if (hts_starts_with_ci(cut, "http:") || hts_starts_with_ci(cut, "ftp:"))
      skip = cut[3] == ':' ? 4 : 5;
#if HTS_USEOPENSSL
    else if (hts_starts_with_ci(cut, "https:"))
      skip = 6;
#endif
    /* a host starts with no blank and no path separator */
    if (skip != 0 && strncmp(cut + skip, "//", 2) == 0 &&
        cut[skip + 2] != '\0' && cut[skip + 2] != '/' &&
        cut[skip + 2] != '\\' && !hts_isspace((unsigned char) cut[skip + 2]))
      return HTS_TRUE;
    for (i = 0; i < len; i++) {
      if (cut[i] == '/')
        slashes++;
      else
        named++;
    }
    if (cut[len - 1] == '/' && inscript && dirtylink_path_ok(cut) &&
        (opens_path || (slashes >= 2 && named != 0)))
      return HTS_TRUE;
  }
  /* An address is not a link when only its extension suggests one. */
  return (by_ext && strchr(cut, '@') == NULL) ? HTS_TRUE : HTS_FALSE;
}

typedef struct selftest_sweep {
  size_t cases;
  size_t bad;
  size_t accepted;
  hts_boolean dump;
} selftest_sweep;

/* Check one string against both in every parser context. */
static void dirtylink_case(httrackp *opt, selftest_sweep *sw, const char *str) {
  static const char lastcs[] = {')', '+'};
  size_t i, j;

  for (i = 0; i < sizeof(lastcs); i++) {
    for (j = 0; j < 2; j++) {
      const hts_boolean inscript = j != 0 ? HTS_TRUE : HTS_FALSE;
      const hts_boolean got =
          hts_dirty_link_is_url(opt, hts_span_of(str), lastcs[i], inscript);

      sw->cases++;
      if (got)
        sw->accepted++;
      if (sw->dump) {
        printf("%d\t%c\t%d\t%s\n", (int) got, lastcs[i], (int) inscript, str);
        continue;
      }
      if (got != dirtylink_model(opt, str, lastcs[i], inscript)) {
        if (sw->bad < 20) {
          fprintf(stderr,
                  "dirtylink \"%s\" (next byte '%c', %s): engine says %d, "
                  "model says %d\n",
                  str, lastcs[i], inscript ? "in script" : "in tag", (int) got,
                  (int) !got);
        }
        sw->bad++;
      }
    }
  }
}

/* This tries every string of up to four bytes over the predicate's alphabet. */
static void dirtylink_enumerate_bytes(httrackp *opt, selftest_sweep *sw) {
  static const char alphabet[] = "/?#&.:+*<>,\"'a@ [\\]^|{}`";
  const size_t n = sizeof(alphabet) - 1;
  char buf[8];
  size_t len;

  for (len = 0; len <= 4; len++) {
    size_t i, k, total = 1;

    for (k = 0; k < len; k++)
      total *= n;
    for (i = 0; i < total; i++) {
      size_t v = i;

      for (k = 0; k < len; k++) {
        buf[k] = alphabet[v % n];
        v /= n;
      }
      buf[len] = '\0';
      dirtylink_case(opt, sw, buf);
    }
  }
}

/* These tokens reach what four bytes cannot: a scheme, a name, an extension. */
static void dirtylink_enumerate_tokens(httrackp *opt, selftest_sweep *sw) {
  static const char *const tok[] = {
      "",      "http:", "HTTPS:", "ftp:", "mailto:", "a",     ".gif",  ".php",
      "a.gif", "/",     "//",     "#x",   "?q",      "&amp;", "&#35;", "@",
      ".",     ":",     "+",      " ",    "//",      "x",     "^"};
  const size_t n = sizeof(tok) / sizeof(tok[0]);
  char buf[64];
  size_t i, j, k;

  for (i = 0; i < n; i++) {
    for (j = 0; j < n; j++) {
      for (k = 0; k < n; k++) {
        buf[0] = '\0';
        strcatbuff(buf, tok[i]);
        strcatbuff(buf, tok[j]);
        strcatbuff(buf, tok[k]);
        dirtylink_case(opt, sw, buf);
      }
    }
  }
}

/* Sweep hts_dirty_link_is_url over every string of up to four bytes across the
   alphabet it branches on, plus token combinations reaching the scheme and
   extension branches, against a model of its rules. "dump" prints the whole
   verdict table instead of judging it. Returns 0 when all agree. */
static int parse_selftest_dirtylink(httrackp *opt, hts_boolean dump) {
  /* Verdicts to hold whatever the sweep says, each naming why. */
  static const struct {
    const char *str;
    char lastc;
    hts_boolean inscript;
    hts_boolean want;
  } cases[] = {
      /* a directory string alone is no link, in script or in a tag (#1612) */
      {"/", ')', HTS_TRUE, HTS_FALSE},
      {"image/", ')', HTS_TRUE, HTS_FALSE},
      {"Alt+/", ')', HTS_TRUE, HTS_FALSE},
      {"$&/", ')', HTS_TRUE, HTS_FALSE},
      /* a fragment or query opening a path is (#1618) */
      {"/#top", ')', HTS_TRUE, HTS_TRUE},
      {"/?q=1", ')', HTS_TRUE, HTS_TRUE},
      {"img/#x", ')', HTS_TRUE, HTS_TRUE},
      /* so is a second segment */
      {"a/b/", ')', HTS_TRUE, HTS_TRUE},
      {"/a/b/", ')', HTS_TRUE, HTS_TRUE},
      /* outside script code a trailing slash never is, since a base href and a
         bare directory string look alike */
      {"a/b/", ')', HTS_FALSE, HTS_FALSE},
      /* a scheme speaks for itself, whatever follows */
      {"http://ex.co/", ')', HTS_FALSE, HTS_TRUE},
      {"HTTP://ex.co/", ')', HTS_FALSE, HTS_TRUE},
      {"ftp://ex.co/", ')', HTS_FALSE, HTS_TRUE},
      {"mailto:a@b.c", ')', HTS_TRUE, HTS_FALSE},
      /* but a scheme alone names no host: url.replace(/^http:/, "https:") */
      {"https:", ')', HTS_TRUE, HTS_FALSE},
      {"HTTP:", ';', HTS_TRUE, HTS_FALSE},
      {"http://", ';', HTS_TRUE, HTS_FALSE},
      {"ftp:///", ')', HTS_FALSE, HTS_FALSE},
      {"http://#top", ')', HTS_TRUE, HTS_FALSE},
      {"http://x", ')', HTS_TRUE, HTS_TRUE},
      {"http:// x/", ')', HTS_TRUE, HTS_FALSE},
      {"http://\\x", ')', HTS_TRUE, HTS_FALSE},
      {"http://?q", ')', HTS_TRUE, HTS_FALSE},
      {"http:a/b/", ')', HTS_TRUE, HTS_FALSE},
      {"a/b:c/", ')', HTS_TRUE, HTS_TRUE},
      /* a path holds no blank and no regex byte, so these are not links */
      {"/[0-9]+/", ')', HTS_TRUE, HTS_FALSE},
      {"/a\\d/b/", ')', HTS_TRUE, HTS_FALSE},
      {"/^a|b/", ')', HTS_TRUE, HTS_FALSE},
      {"/{id}/x/", ')', HTS_TRUE, HTS_FALSE},
      {"/a]b/x/", ')', HTS_TRUE, HTS_FALSE},
      {"a|b/c/", ')', HTS_TRUE, HTS_FALSE},
      {"/{x/y/", ')', HTS_TRUE, HTS_FALSE},
      {"/x}/y/", ')', HTS_TRUE, HTS_FALSE},
      {"a`b/c/", ')', HTS_TRUE, HTS_FALSE},
      /* a bracket in a host is no regex */
      {"//[::1]/a/", ')', HTS_TRUE, HTS_TRUE},
      {"//[::1]/a[/", ')', HTS_TRUE, HTS_FALSE},
      {"See http://ex.co/guides/", ')', HTS_TRUE, HTS_FALSE},
      /* while an extension still speaks for such a string */
      {"a b/c.gif", ')', HTS_TRUE, HTS_TRUE},
      {"javascript:void(0)", ')', HTS_TRUE, HTS_FALSE},
      /* an extension names a file, even where the string is concatenated */
      {"a.gif", '+', HTS_TRUE, HTS_TRUE},
      {"a.php", '+', HTS_TRUE, HTS_TRUE},
      {"page.html", ')', HTS_FALSE, HTS_TRUE},
      {"page.html#f", ')', HTS_FALSE, HTS_TRUE},
      /* but a '+' rules out everything an extension does not carry */
      {"http://ex.co/", '+', HTS_TRUE, HTS_FALSE},
      {"a/b/", '+', HTS_TRUE, HTS_FALSE},
      /* an address is not a link */
      {"foobar@aol.com", ')', HTS_TRUE, HTS_FALSE},
      /* a bare extension is a type name, not a file */
      {".gif", ')', HTS_TRUE, HTS_FALSE},
      /* code punctuation rules a string out */
      {"a*.gif", ')', HTS_TRUE, HTS_FALSE},
      {"a,b.gif", ')', HTS_TRUE, HTS_FALSE},
      {"<b>.gif", ')', HTS_TRUE, HTS_FALSE},
      /* the cut leaves nothing to name */
      {"#f", ')', HTS_TRUE, HTS_FALSE},
      {"?q=1", ')', HTS_TRUE, HTS_FALSE},
      {"", ')', HTS_TRUE, HTS_FALSE},
      /* a space is prose outside script code, and ordinary inside it */
      {"a b.gif", ')', HTS_FALSE, HTS_FALSE},
      {"a b.gif", ')', HTS_TRUE, HTS_TRUE},
  };

  selftest_sweep sw;
  size_t i;
  int err = 0;

  memset(&sw, 0, sizeof(sw));
  sw.dump = dump;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const hts_boolean got = hts_dirty_link_is_url(
        opt, hts_span_of(cases[i].str), cases[i].lastc, cases[i].inscript);

    sw.cases++;
    if (got != cases[i].want) {
      fprintf(stderr,
              "dirtylink \"%s\" (next byte '%c', %s): got %d, "
              "wanted %d\n",
              cases[i].str, cases[i].lastc,
              cases[i].inscript ? "in script" : "in tag", (int) got,
              (int) cases[i].want);
      err = 1;
    }
  }

  /* The parser passes a slice, so a read past its end must fail here. */
  if (!hts_dirty_link_is_url(opt, hts_span_at("a.gif*rest", 5), ')',
                             HTS_TRUE) ||
      hts_dirty_link_is_url(opt, hts_span_at("a.gif*rest", 10), ')',
                            HTS_TRUE)) {
    fprintf(stderr, "dirtylink: the verdict must read the first len bytes\n");
    err = 1;
  }
  /* A NUL in the slice ends the string, so the '*' after it is never seen. */
  if (!hts_dirty_link_is_url(opt, hts_span_at("a.gif\0*", 7), ')', HTS_TRUE)) {
    fprintf(stderr, "dirtylink: a NUL must end the string\n");
    err = 1;
  }
  /* A string at the parser's cap gets no verdict, one byte under it does. */
  {
    char BIGSTK big[HTS_URLMAXSIZE + 1];

    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    memcpy(big + sizeof(big) - 5, ".gif", 4);
    if (hts_dirty_link_is_url(opt, hts_span_at(big, HTS_URLMAXSIZE), ')',
                              HTS_TRUE) ||
        !hts_dirty_link_is_url(opt, hts_span_at(big + 1, HTS_URLMAXSIZE - 1),
                               ')', HTS_TRUE)) {
      fprintf(stderr, "dirtylink: the length cap is off by one or absent\n");
      err = 1;
    }
  }

  dirtylink_enumerate_bytes(opt, &sw);
  dirtylink_enumerate_tokens(opt, &sw);
  if (sw.dump)
    return 0;
  if (sw.bad != 0) {
    fprintf(stderr, "dirtylink: %d of %d swept cases disagree with the model\n",
            (int) sw.bad, (int) sw.cases);
    err = 1;
  }
  printf("dirtylink self-test %s (%d cases swept, %d links)\n",
         err ? "FAILED" : "OK", (int) sw.cases, (int) sw.accepted);
  return err;
}

/* A script may carry a URL through these keywords. The first match wins. */
/* What must sit around a keyword for it to introduce a URL. */
typedef enum {
  JSGUARD_NONE = 0,
  JSGUARD_TAG_QUOTE, /* the quote the enclosing attribute is written with */
  JSGUARD_SPACE_BEFORE,
  JSGUARD_NO_IDENT_BYTE,  /* nothing JavaScript allows inside a name */
  JSGUARD_NO_IDENT_QUOTE, /* nor a quote, which ends a string */
  JSGUARD_SPACE_AFTER
} jsscan_guard;

static const struct jsscan_word {
  const char *word;
  char sep;              /* byte that must follow the keyword, 0 for none */
  const char *ends;      /* what may close it, NULL for the default */
  hts_boolean no_mime;   /* window.open("text/html") is a type, not a URL */
  hts_boolean no_method; /* xhr.open("GET", url): the method is not a URL */
  hts_boolean url_only;  /* from "jquery" names a module, not a file */
  jsscan_guard guard;
} jsscan_words[] = {
    {".src", '=', NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {"src", '=', NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_TAG_QUOTE},
    {".location", '=', NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {":location", '=', NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {"location", '=', NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE,
     JSGUARD_SPACE_BEFORE},
    {".href", '=', NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {".open", '(', "),", HTS_TRUE, HTS_TRUE, HTS_FALSE, JSGUARD_NONE},
    {".replace", '(', ")", HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {".link", '(', ")", HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {".url", '(', ")", HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NONE},
    {"url", '(', ")", HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_NO_IDENT_BYTE},
    {"import", 0, NULL, HTS_FALSE, HTS_FALSE, HTS_FALSE, JSGUARD_SPACE_AFTER},
    {"from", 0, NULL, HTS_FALSE, HTS_FALSE, HTS_TRUE, JSGUARD_NO_IDENT_QUOTE},
};

/* Returns the code point ending at cursor[-1], or that byte if not UTF-8. */
static unsigned int model_prev_codepoint(const char *cursor,
                                         const char *buffer) {
  const unsigned char *const p = (const unsigned char *) cursor;
  const size_t before = (size_t) (cursor - buffer);

  if (before >= 3 && (p[-3] & 0xF0) == 0xE0)
    return ((unsigned int) (p[-3] & 0x0F) << 12) |
           ((unsigned int) (p[-2] & 0x3F) << 6) | (p[-1] & 0x3Fu);
  if (before >= 2 && (p[-2] & 0xE0) == 0xC0)
    return ((unsigned int) (p[-2] & 0x1F) << 6) | (p[-1] & 0x3Fu);
  return p[-1];
}

/* Every ECMAScript WhiteSpace and LineTerminator above 127. */
static hts_boolean js_space_codepoint(unsigned int cp) {
  return cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
                 cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
                 cp == 0x3000 || cp == 0xFEFF
             ? HTS_TRUE
             : HTS_FALSE;
}

/* The CSS ident code points that ECMAScript reads as spaces, so that a name
   ends in one language and continues in the other. */
static hts_boolean css_ident_codepoint(unsigned int cp) {
  return cp == 0x1680 || cp == 0xFEFF ? HTS_TRUE : HTS_FALSE;
}

/* This models what hts_js_scan_link is meant to find: one of the keywords
   above, its separator, a quoted operand, and a byte closing the statement. */
static hts_boolean jsscan_model(httrackp *opt, const char *cursor,
                                const char *buffer, hts_boolean in_tag,
                                char tag_lastc, hts_boolean in_css, int *offset,
                                int *length) {
  const char *const dflt_ends = in_tag ? ";\"'" : ";";
  const struct jsscan_word *w = NULL;
  const char *ends;
  const char *a, *b;
  char prev;
  hts_boolean unquoted = HTS_FALSE, quoted;
  size_t i, n;
  int len;

  if ((opt->parsejava & HTSPARSE_NO_JAVASCRIPT) != 0)
    return HTS_FALSE;
  prev = html_prevc(cursor, buffer);

  for (i = 0; i < sizeof(jsscan_words) / sizeof(jsscan_words[0]); i++) {
    const char *after = cursor;

    if (!hts_skip_prefix_ci(&after, jsscan_words[i].word))
      continue;
    switch (jsscan_words[i].guard) {
    case JSGUARD_TAG_QUOTE:
      if (!in_tag || tag_lastc != prev)
        continue;
      break;
    case JSGUARD_SPACE_BEFORE:
      if (!hts_isspace((unsigned char) prev))
        continue;
      break;
    case JSGUARD_NO_IDENT_BYTE:
      /* The engine matches byte triples, and cases[] pins that they agree. */
      if (hts_isalnum((unsigned char) prev) || prev == '_' || prev == '$' ||
          prev == '.' ||
          ((unsigned char) prev >= 0x80 &&
           !js_space_codepoint(model_prev_codepoint(cursor, buffer))))
        continue;
      /* CSS reads a wider name, so url() glues to more there (#1754) */
      if (in_css &&
          (prev == '-' ||
           ((unsigned char) prev >= 0x80 &&
            css_ident_codepoint(model_prev_codepoint(cursor, buffer)))))
        continue;
      break;
    case JSGUARD_NO_IDENT_QUOTE:
      if (prev == '"' || prev == '\'' || prev == '`')
        continue;
      /* Quotes aside, the identifier test below applies here too. */
      if (hts_isalnum((unsigned char) prev) || prev == '_' || prev == '$' ||
          prev == '.' ||
          ((unsigned char) prev >= 0x80 &&
           !js_space_codepoint(model_prev_codepoint(cursor, buffer))))
        continue;
      break;
    case JSGUARD_SPACE_AFTER:
      if (!is_space(*after))
        continue;
      break;
    default:
      break;
    }
    w = &jsscan_words[i];
    a = after;
    goto matched;
  }
  return HTS_FALSE;

matched:
  ends = w->ends != NULL ? w->ends : dflt_ends;
  while (is_realspace(*a))
    a++;
  if (w->sep != 0) {
    if (*a != w->sep)
      return HTS_FALSE;
    a++;
    while (is_realspace(*a))
      a++;
  }
  quoted = (*a == '"' || *a == '\'') ? HTS_TRUE : HTS_FALSE;
  /* CSS lets url() take a bare operand, which then ends at the ')' */
  unquoted = (!quoted && in_css && w->sep == '(' && strcmp(w->word, "url") == 0)
                 ? HTS_TRUE
                 : HTS_FALSE;
  if (!quoted && !unquoted)
    return HTS_FALSE;
  if (quoted)
    a++;
  for (b = a; *b != '\0'; b++) {
    if (quoted ? (*b == '"' || *b == '\'') : (*b == ')'))
      break;
  }
  if (*b == '\0') /* truncated input: no closing delimiter */
    return HTS_FALSE;

  { /* the statement must close after the operand */
    const char *c = b + (quoted ? 1 : 0);

    while (*c == ' ')
      c++;
    if (strchr(ends, *c) == NULL && *c != '\n' && *c != '\r' &&
        !(w->guard == JSGUARD_SPACE_AFTER && b[quoted ? 1 : 0] == ' '))
      return HTS_FALSE;
  }
  len = (int) (b - a);
  if (len == 0) /* nothing between the delimiters */
    return HTS_FALSE;

  if (w->no_mime) {
    for (i = 0; hts_main_mime[i] != NULL && hts_main_mime[i][0] != '\0'; i++) {
      const char *slash = a;

      if (hts_skip_prefix_ci(&slash, hts_main_mime[i]) && *slash == '/')
        return HTS_FALSE;
    }
  }
  if (w->no_method) {
    /* This list is a copy, because a model cannot judge code it calls. */
    static const char *const methods[] = {"GET",    "POST",  "PUT",
                                          "DELETE", "HEAD",  "OPTIONS",
                                          "PATCH",  "TRACE", NULL};

    for (i = 0; methods[i] != NULL; i++) {
      if (strlen(methods[i]) == (size_t) len &&
          hts_starts_with_ci(a, methods[i]))
        return HTS_FALSE;
    }
  }

  /* A specifier is a URL when it is a path or carries a scheme. */
  if (w->url_only && strncmp(a, "/", 1) != 0 && strncmp(a, "./", 2) != 0 &&
      strncmp(a, "../", 3) != 0 && !hts_starts_with_ci(a, "http:") &&
      !hts_starts_with_ci(a, "https:") && !hts_starts_with_ci(a, "ftp:"))
    return HTS_FALSE;

  /* a leading ',' or ';' says this is code, a quote or a control byte says the
     operand never was one string, and "${" says it is interpolated.
     This copies the engine's loop, and cases[] and test 490 guard both. */
  for (n = 0, i = 0; i < (size_t) len; i++) {
    if (a[i] == '$' && i + 1 < (size_t) len && a[i + 1] == '{') {
      return HTS_FALSE;
    } else if (a[i] == ',' || a[i] == ';') {
      if (n == 0)
        return HTS_FALSE;
    } else if (a[i] == '"' || a[i] == '\'' || a[i] == '\t' || a[i] == '\r' ||
               a[i] == '\n') {
      return HTS_FALSE;
    } else if (n == 0 && a[i] == '\\' && i + 1 == (size_t) len) {
      return HTS_FALSE;
    } else if (!is_space(a[i])) {
      n++;
    }
  }
  if (n == 0) /* blanks only */
    return HTS_FALSE;
  *offset = (int) (a - cursor);
  *length = len;
  return HTS_TRUE;
}

/* One snippet in one context, engine against model. */
static void jsscan_case(httrackp *opt, selftest_sweep *sw, const char *text,
                        size_t at, hts_boolean in_tag, char tag_lastc,
                        hts_boolean in_css) {
  hts_js_link got;
  int woff = 0, wlen = 0;
  const hts_boolean wanted = jsscan_model(opt, text + at, text, in_tag,
                                          tag_lastc, in_css, &woff, &wlen);
  const hts_boolean found =
      hts_js_scan_link(opt, text + at, text, in_tag, tag_lastc, in_css, &got);

  sw->cases++;
  if (found)
    sw->accepted++;
  if (sw->dump) {
    printf("%d\t%d\t%d\t%d\t%d\t%s\n", (int) found, got.offset, got.length,
           (int) in_tag, (int) in_css, text);
    return;
  }
  if (found != wanted ||
      (found && (got.offset != woff || got.length != wlen))) {
    if (sw->bad < 20) {
      fprintf(stderr,
              "jsscan \"%s\" (at %d, %s, %s): engine %d [%d,%d], "
              "model %d [%d,%d]\n",
              text, (int) at, in_tag ? "in tag" : "free", in_css ? "css" : "js",
              (int) found, got.offset, got.length, (int) wanted, woff, wlen);
    }
    sw->bad++;
  }
}

/* The sweep builds each snippet as prefix + keyword + separator + quote +
   operand + tail, taking one representative per class the scanner branches on
   rather than every byte. */
static void jsscan_sweep(httrackp *opt, selftest_sweep *sw) {
  /* U+20A0 ends in 0xA0, so only it catches an engine reading 0xA0 as space. */
  static const char *const prefix[] = {"",
                                       " ",
                                       "a",
                                       "_",
                                       "\"",
                                       "$",
                                       ".",
                                       "`",
                                       ":",
                                       "}",
                                       "\n",
                                       "\302\240",
                                       "\303\251",
                                       "\342\202\240",
                                       "-",
                                       "\341\232\200",
                                       "\357\273\277"};
  static const char *const word[] = {
      ".src",     "src",   ".SRC",   ".location", ":location",
      "location", ".href", ".open",  ".replace",  ".link",
      ".url",     "url",   "import", "from",      "foo"};
  static const char *const sep[] = {"=", "(", ",", "", " ="};
  static const char *const quote[] = {"\"", "'", ""};
  static const char *const operand[] = {
      "a.gif",  "text/html", "GET",   ",x",     "x;y",           "",  "a b",
      "./a.js", "../a.js",   "/a.js", "..x.js", "http://h/a.js", " ", "\f"};
  static const char *const tail[] = {";", ")", ",", "\n", " ;", "", "x"};
  char text[128];
  size_t p, w, s, q, o, t;

  for (p = 0; p < sizeof(prefix) / sizeof(prefix[0]); p++) {
    for (w = 0; w < sizeof(word) / sizeof(word[0]); w++) {
      for (s = 0; s < sizeof(sep) / sizeof(sep[0]); s++) {
        for (q = 0; q < sizeof(quote) / sizeof(quote[0]); q++) {
          for (o = 0; o < sizeof(operand) / sizeof(operand[0]); o++) {
            for (t = 0; t < sizeof(tail) / sizeof(tail[0]); t++) {
              const size_t at = strlen(prefix[p]);
              size_t q2, tag, css;

              text[0] = '\0';
              strcatbuff(text, prefix[p]);
              strcatbuff(text, word[w]);
              strcatbuff(text, sep[s]);
              strcatbuff(text, quote[q]);
              strcatbuff(text, operand[o]);
              strcatbuff(text, quote[q]);
              strcatbuff(text, tail[t]);
              for (q2 = 0; q2 < 2; q2++) {      /* the tag's own quote */
                for (tag = 0; tag < 2; tag++) { /* a script inside a tag */
                  for (css = 0; css < 2; css++) {
                    jsscan_case(opt, sw, text, at, tag ? HTS_TRUE : HTS_FALSE,
                                q2 ? '\'' : '"', css ? HTS_TRUE : HTS_FALSE);
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

/* Sweep hts_js_scan_link over the shapes a script statement takes, one
   representative per class it branches on, against a model of its rules, and
   pin a table of named statements. "dump" prints the verdicts instead.
   Returns 0 when all agree. */
static int parse_selftest_jsscan(httrackp *opt, hts_boolean dump) {
  /* What the sweep only pins by agreeing with the model. The cursor sits at
     "at", the offset and length are counted from it. */
  static const struct {
    const char *text;
    size_t at;
    hts_boolean in_tag;
    hts_boolean in_css;
    hts_boolean want;
    int offset;
    int length;
  } cases[] = {
      /* the assignment form, and the call form */
      {"x.src=\"pic.gif\";", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 6, 7},
      {"w.open(\"pic.gif\",z)", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 7, 7},
      {"x.SRC=\"pic.gif\";", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 6, 7},
      /* .open's first argument can be a method or a type, and is neither */
      {"x.open(\"GET\",u)", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.open(\"get\",u)", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.open(\"text/html\")", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* CSS lets url() drop the quotes, JavaScript's URL(x) does not */
      {"url(pic.png)", 0, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 7},
      {"url(pic.png)", 0, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* @import ends on the space its media condition needs */
      {"@import \"a.css\" screen;", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 8, 5},
      /* a bare location needs a space before it */
      {" location=\"a\";", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 10, 1},
      {"alocation=\"a\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* a name ending in "url" is one identifier token, so neither its
         assignment nor its call carries a link (#1739) */
      {"aurl=\"pic.gif\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"myurl(\"pic.gif\")", 2, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"var myurl = \"hello world\";", 6, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0,
       0},
      {"var baseurl = \"jquery7\";", 8, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"var a_url = \"a.gif\";", 6, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"$url(\"a.gif\")", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"\303\251url(\"a.gif\")", 2, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* the spellings CSS writes url() in, which must all still be taken */
      {":url(a.png)", 1, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {",url(a.png)", 1, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"(url(a.png)", 1, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {" url(a.png)", 1, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\302\240url(a.png)", 2, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      /* CSS has no template literal and juxtaposes its tokens, so a quote
         before url() is a boundary there and a name byte in code */
      {"content:\"x\"url(a.png)", 11, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"`url('${t}')`", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"`url('/r/r1')`", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"`url('/a/${t}.png')`", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* .url() is a method call, and has its own row the way .href has */
      {"o.url(\"/t/x.gif\")", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 6, 8},
      {"o.myurl(\"/t/x\")", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"content:'x'url(a.png)", 11, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      /* a quote ends a string, so the url() right after one is real */
      {"'url('a.gif')", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"\"url(\"a.gif\")", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"a_url(\"a.gif\")", 2, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* a name ends on any Unicode space */
      {"\343\200\200url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\342\200\257url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\341\273\277url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      {"\240url(a.png)", 1, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      /* U+1680 and U+FEFF: a JavaScript space, a CSS ident code point */
      {"\341\232\200url(\"a.png\")", 3, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"\341\232\200url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      {"x\341\232\200url(a.png)", 4, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      {"\357\273\277url(\"a.png\")", 3, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"\357\273\277url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      {"x\357\273\277url(a.png)", 4, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      /* "-" continues a CSS name, so image-url() is a function of its own.
         JavaScript subtracts there instead, so url() really is called. */
      {"image-url(a.png)", 6, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      {"image-url(\"a.png\")", 6, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"-url(a.png)", 1, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      {"\342\201\237url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\342\200\250url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\342\200\251url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      /* U+2000..200A are spaces and U+200B is not, so both ends are pinned */
      {"\342\200\200url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\342\200\212url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_TRUE, 4, 5},
      {"\342\200\213url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      /* a zero-width joiner is part of a name, so it glues */
      {"\342\200\214url(a.png)", 3, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      /* JavaScript's new URL(x) takes the same token, quoted */
      {"new URL(\"a.gif\")", 4, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      /* an operand holding code is not a URL */
      {"x.src=\",a.gif\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.src=\"\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* nor one of blanks only */
      {"x.src=\" \";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.src=\" \f\v\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"w.open(' ')", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"url(\" \")", 0, HTS_FALSE, HTS_TRUE, HTS_FALSE, 0, 0},
      /* nor a lone backslash, which escapes the closing quote */
      {"x.src=\"\\\";y=\"q\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.src=\" \\\";y=\"q\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"w.open('\\');y='q';", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.src=\" a.gif\";", 1, HTS_FALSE, HTS_FALSE, HTS_TRUE, 6, 6},
      /* a script inside a tag ends on the attribute's own quote */
      {"x.src='a.gif'\"", 1, HTS_TRUE, HTS_FALSE, HTS_TRUE, 6, 5},
      /* a module specifier is followed when it is a path, and export takes
         the same keyword as import */
      {"import x from\"./x.js\";", 9, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 6},
      {"import x from \"../x.js\";", 9, HTS_FALSE, HTS_FALSE, HTS_TRUE, 6, 7},
      {"from\"/x.js\";", 0, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 5},
      {"export{a}from\"./x.js\";", 9, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 6},
      /* an absolute specifier is a URL too, and both spellings must agree */
      {"from\"https://h/x.js\";", 0, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 14},
      {"import \"https://h/x.js\";", 0, HTS_FALSE, HTS_FALSE, HTS_TRUE, 8, 14},
      /* a query rides along: the rule reads the leading bytes only */
      {"from\"./x.js?v=1\";", 0, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 10},
      /* a module id the loader resolves. The ESM grammar wants a slash after
         the dots, so "..x.js" and ".config/a.js" are ids and not paths. */
      {"from\"@scope/pkg\";", 0, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"from\"..x.js\";", 0, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"from\".config/a.js\";", 0, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* the keyword stands alone, and is not a call */
      {"xfrom\"./x.js\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"x.from(\"./x.js\")", 2, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      /* a name ending in "from" is not the keyword, so this is not a link */
      {"var copyFrom = \"hello world\";", 8, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0,
       0},
      /* '$' opens a name, and a byte above 127 opens a Unicode one. UTF-8
         whitespace does not, so the keyword still stands alone after it. */
      {"$from\"./x.js\";", 1, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"\303\251from\"./x.js\";", 2, HTS_FALSE, HTS_FALSE, HTS_FALSE, 0, 0},
      {"\302\240from\"./x.js\";", 2, HTS_FALSE, HTS_FALSE, HTS_TRUE, 5, 6},
  };

  selftest_sweep sw;
  size_t i;
  int err = 0;

  memset(&sw, 0, sizeof(sw));
  sw.dump = dump;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    hts_js_link got;
    const hts_boolean found =
        hts_js_scan_link(opt, cases[i].text + cases[i].at, cases[i].text,
                         cases[i].in_tag, '"', cases[i].in_css, &got);

    sw.cases++;
    if (found != cases[i].want || (found && (got.offset != cases[i].offset ||
                                             got.length != cases[i].length))) {
      fprintf(stderr,
              "jsscan \"%s\" (at %d): found %d [%d,%d], wanted %d [%d,%d]\n",
              cases[i].text, (int) cases[i].at, (int) found, got.offset,
              got.length, (int) cases[i].want, cases[i].offset,
              cases[i].length);
      err = 1;
    }
  }

  /* A quoted url() may hold ')', so only an unquoted one ends there. A style
     attribute may write the quotes as entities. */
  {
    static const struct {
      const char *text;
      int at, length;
      char end;
      hts_boolean in_tag, in_css, escape;
      char entity;
    } ends[] = {
        {"url(a.png)", 0, 5, ')', HTS_FALSE, HTS_TRUE, HTS_TRUE, '\0'},
        {"url('a (2).png')", 0, 9, '\0', HTS_FALSE, HTS_TRUE, HTS_TRUE, '\0'},
        {"url(\"a (2).png\")", 0, 9, '\0', HTS_FALSE, HTS_TRUE, HTS_TRUE, '\0'},
        {"x.src=\"a (2).png\";", 1, 9, '\0', HTS_FALSE, HTS_FALSE, HTS_FALSE,
         '\0'},
        {"url(&quot;a (2).png&quot;)", 0, 9, '\0', HTS_TRUE, HTS_TRUE, HTS_TRUE,
         '"'},
        {"url(&#39;a.png?b&amp;c&#x27;)", 0, 13, '\0', HTS_TRUE, HTS_TRUE,
         HTS_TRUE, '\''},
        {"url(&quot;it&#39;s.png&#34;)", 0, 12, '\0', HTS_TRUE, HTS_TRUE,
         HTS_TRUE, '"'},
        /* a <style> block does not decode entities */
        {"url(&quot;a.png&quot;)", 0, 17, ')', HTS_FALSE, HTS_TRUE, HTS_TRUE,
         '\0'},
        /* HTML has no &APOS; */
        {"url(&APOS;a.png&APOS;)", 0, 17, ')', HTS_TRUE, HTS_TRUE, HTS_TRUE,
         '\0'}};

    /* the closing entity must stand for the same quote, before a raw one or '>'
     */
    static const char *const unclosed[] = {"url(&quot;a.png&#39;)",
                                           "url(&quot;a.png\")",
                                           "url(&quot;a.png)>b&quot;)"};

    for (i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
      hts_js_link got;

      if (!hts_js_scan_link(opt, ends[i].text + ends[i].at, ends[i].text,
                            ends[i].in_tag, '"', ends[i].in_css, &got) ||
          got.length != ends[i].length || got.unquoted_end != ends[i].end ||
          got.escape_parens != ends[i].escape ||
          got.entity_quote != ends[i].entity) {
        fprintf(stderr, "jsscan \"%s\": wrong end of link\n", ends[i].text);
        err = 1;
      }
    }
    for (i = 0; i < sizeof(unclosed) / sizeof(unclosed[0]); i++) {
      hts_js_link got;

      if (hts_js_scan_link(opt, unclosed[i], unclosed[i], HTS_TRUE, '"',
                           HTS_TRUE, &got)) {
        fprintf(stderr, "jsscan \"%s\": took an unclosed link\n", unclosed[i]);
        err = 1;
      }
    }
  }

  jsscan_sweep(opt, &sw);
  if (sw.dump)
    return 0;
  if (sw.bad != 0) {
    fprintf(stderr, "jsscan: %d of %d swept cases disagree with the model\n",
            (int) sw.bad, (int) sw.cases);
    err = 1;
  }
  printf("jsscan self-test %s (%d cases swept, %d links)\n",
         err ? "FAILED" : "OK", (int) sw.cases, (int) sw.accepted);
  return err;
}

/* "before" is the source up to the operand's opening quote, which the case
   appends, so the quote the detector is given needs no index. */
static int jsimport_case(const char *before, hts_boolean want) {
  char text[128];
  hts_boolean got;

  text[0] = '\0';
  strcatbuff(text, before);
  strcatbuff(text, "\"x\")");
  got = hts_js_quote_is_import_arg(text + strlen(before), text);
  if (got != want) {
    fprintf(stderr, "jsimport \"%s\": got %d, wanted %d\n", text, (int) got,
            (int) want);
    return 1;
  }
  return 0;
}

/* Check hts_js_quote_is_import_arg against a table of statements where the
   keyword is, and is not, a dynamic import call. Returns 0 when all agree. */
static int parse_selftest_jsimport(httrackp *opt) {
  static const struct {
    const char *before;
    hts_boolean want;
  } cases[] = {
      {"import(", HTS_TRUE},
      {"import (", HTS_TRUE},
      {"import\t(\n", HTS_TRUE},
      {"await import(", HTS_TRUE},
      {"e=>import(", HTS_TRUE},
      {";import(", HTS_TRUE},
      /* the keyword must stand alone, and a quote before it opens a string */
      {"preimport(", HTS_FALSE},
      {"foo.import(", HTS_FALSE},
      {"_import(", HTS_FALSE},
      {"$import(", HTS_FALSE},
      {"2import(", HTS_FALSE},
      {"a=\"import(\"", HTS_FALSE},
      /* neither a keyword nor a call */
      {"(", HTS_FALSE},
      {"import", HTS_FALSE},
      {"importx(", HTS_FALSE},
      {"import()(", HTS_FALSE},
      {"", HTS_FALSE},
      /* a keyword cut short by the document's first byte */
      {"mport(", HTS_FALSE},
      /* UTF-8 whitespace is a boundary, a Unicode name is not */
      {"\302\240import(", HTS_TRUE},
      {"\342\200\250import(", HTS_TRUE},
      {"caf\303\251import(", HTS_FALSE},
      /* The walk sees bytes, not syntax, so a commented-out call reads as one.
         The parser's comment automaton is what never asks here. */
      {"// import(", HTS_TRUE},
      {"/* import(", HTS_TRUE},
  };

  size_t i;
  int err = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    err |= jsimport_case(cases[i].before, cases[i].want);
  printf("jsimport self-test %s (%d cases)\n", err ? "FAILED" : "OK",
         (int) (sizeof(cases) / sizeof(cases[0])));
  return err;
}

/* Is this attribute name one that never carries a link? */
static hts_boolean tagattr_is_nodetect(hts_span name) {
  size_t i;

  for (i = 0; strnotempty(hts_nodetect[i]); i++) {
    if (hts_span_eq_ci(name, hts_span_of(hts_nodetect[i])))
      return HTS_TRUE;
  }
  if (hts_span_starts_with_ci(name, hts_span_of("xmlns")) &&
      (name.len == 5 || name.p[5] == ':'))
    return HTS_TRUE;
  return HTS_FALSE;
}

/* Builds a tag around a known attribute for the walk to resolve. */
static int tagattr_case(selftest_sweep *sw, const char *before,
                        const char *name, const char *gap, char quote,
                        hts_boolean want) {
  char text[256];
  const char *nend = NULL;
  const char *quotep, *got;
  size_t at;
  int err = 0;

  sw->cases++;
  text[0] = '\0';
  strcatbuff(text, "<a ");
  strcatbuff(text, before);
  at = strlen(text);
  strcatbuff(text, name);
  strcatbuff(text, gap);
  strcatbuff(text, "=");
  strcatbuff(text, gap);
  quotep = text + strlen(text);
  {
    const char q[2] = {quote, '\0'};

    strcatbuff(text, q);
  }
  strcatbuff(text, "x.gif\">");

  got = hts_dirty_attr_name(quotep, text, &nend);
  if (got == NULL || got != text + at || nend != text + at + strlen(name)) {
    fprintf(stderr, "tagattr \"%s\": name resolved as %s, wanted \"%s\"\n",
            text, got == NULL ? "(none)" : got, name);
    err = 1;
  }
  if (hts_dirty_attr_detectable(quotep, text) != want) {
    fprintf(stderr, "tagattr \"%s\": detectable %d, wanted %d\n", text,
            (int) !want, (int) want);
    err = 1;
  }
  return err;
}

/* Checks what the walk may claim about a tag nobody would write, such as one
   with up to four junk bytes before the quote. The span rules restate the
   walk, so they cannot catch an off-by-one. */
static int tagattr_probe(selftest_sweep *sw, hts_buf buf, size_t at) {
  char *const text = buf.p;
  const char *nend = NULL;
  const char *name;
  const char *quotep;
  const char *a;
  int err = 0;
  size_t q;

  /* room for the quote at text[at] and its NUL */
  assertf(buf.size >= 2 && at < buf.size - 1);
  for (q = 0; q < 2; q++) {
    {
      text[at] = q ? '\'' : '"';
      text[at + 1] = '\0';
      quotep = text + at;
      name = hts_dirty_attr_name(quotep, text, &nend);
      sw->cases++;

      /* the value must close an "name=", whatever else the tag holds */
      a = quotep - 1;
      while (a > text && is_taborspace(*a))
        a--;
      if (*a != '=' || a == text) {
        if (name != NULL) {
          if (sw->bad++ < 20)
            fprintf(stderr, "tagattr \"%s\": named an attribute with no '='\n",
                    text);
          err = 1;
        }
        continue;
      }
      if (name == NULL)
        continue;
      /* a name is one token inside the tag, past the tag's own name */
      if (name <= text + 1 || nend <= name || nend > quotep) {
        if (sw->bad++ < 20)
          fprintf(stderr, "tagattr \"%s\": name span out of the tag\n", text);
        err = 1;
      } else {
        const char *p;

        for (p = name; p < nend; p++) {
          if (*p == '=' || *p == '"' || *p == '\'' || is_realspace(*p)) {
            if (sw->bad++ < 20)
              fprintf(stderr, "tagattr \"%s\": name holds a separator\n", text);
            err = 1;
            break;
          }
        }
      }
      if (hts_dirty_attr_detectable(quotep, text) !=
          (tagattr_is_nodetect(hts_span_between(name, nend)) ? HTS_FALSE
                                                             : HTS_TRUE)) {
        if (sw->bad++ < 20)
          fprintf(stderr, "tagattr \"%s\": verdict does not follow the name\n",
                  text);
        err = 1;
      }
      if (hts_dirty_attr_detectable(quotep, text))
        sw->accepted++;
    }
  }
  return err;
}

/* The sweep tries every tag of up to four bytes over the walk's alphabet. */
static int tagattr_junk_bytes(selftest_sweep *sw) {
  static const char alphabet[] = "= \"'a<\t";
  const size_t n = sizeof(alphabet) - 1;
  char text[16];
  size_t len;
  int err = 0;

  for (len = 0; len <= 4; len++) {
    size_t i, k, total = 1;

    for (k = 0; k < len; k++)
      total *= n;
    for (i = 0; i < total; i++) {
      size_t v = i;

      text[0] = '<';
      for (k = 0; k < len; k++) {
        text[1 + k] = alphabet[v % n];
        v /= n;
      }
      err |= tagattr_probe(sw, HTS_BUF(text), 1 + len);
    }
  }
  return err;
}

/* This sweeps whole attribute names, with and without a link. */
static int tagattr_junk_names(selftest_sweep *sw) {
  static const char *const tok[] = {"",   "=",     " ",       "\"",
                                    "'",  "a",     "<",       "\t",
                                    "id", "xmlns", "xmlns:x", "href"};
  const size_t n = sizeof(tok) / sizeof(tok[0]);
  char text[64];
  size_t i, j, k;
  int err = 0;

  for (i = 0; i < n; i++) {
    for (j = 0; j < n; j++) {
      for (k = 0; k < n; k++) {
        text[0] = '<';
        text[1] = '\0';
        strcatbuff(text, tok[i]);
        strcatbuff(text, tok[j]);
        strcatbuff(text, tok[k]);
        err |= tagattr_probe(sw, HTS_BUF(text), strlen(text));
      }
    }
  }
  return err;
}

/* Check hts_dirty_attr_name and hts_dirty_attr_detectable twice: against tags
   built from a known attribute, and against malformed ones where only what the
   walk may claim can be checked. Returns 0 when both hold. */
static int parse_selftest_tagattr(httrackp *opt) {
  /* names that may carry a link, and names that never do */
  static const char *const linky[] = {"href",   "src",        "data-src",
                                      "srcset", "background", "longdesc",
                                      "xmlnsx", "onclick"};
  static const char *const nolink[] = {"id",    "name",  "alt",
                                       "class", "title", "type",
                                       "style", "xmlns", "xmlns:xlink"};
  static const char *const before[] = {"", "id=\"x\" ", "alt = 'y'\t"};
  static const char *const gap[] = {"", " ", "\t", "  "};
  selftest_sweep sw;
  size_t b, g, i;
  int err = 0;

  memset(&sw, 0, sizeof(sw));
  for (b = 0; b < sizeof(before) / sizeof(before[0]); b++) {
    for (g = 0; g < sizeof(gap) / sizeof(gap[0]); g++) {
      size_t q;

      /* each quote character meets each class of name */
      for (q = 0; q < 2; q++) {
        const char quote = q ? '\'' : '"';

        for (i = 0; i < sizeof(linky) / sizeof(linky[0]); i++)
          err |=
              tagattr_case(&sw, before[b], linky[i], gap[g], quote, HTS_TRUE);
        for (i = 0; i < sizeof(nolink) / sizeof(nolink[0]); i++)
          err |=
              tagattr_case(&sw, before[b], nolink[i], gap[g], quote, HTS_FALSE);
      }
    }
  }
  err |= tagattr_junk_bytes(&sw);
  err |= tagattr_junk_names(&sw);
  if (err) {
    printf("tagattr self-test FAILED (%d cases swept)\n", (int) sw.cases);
    return 1;
  }
  printf("tagattr self-test OK (%d cases swept, %d readable)\n", (int) sw.cases,
         (int) sw.accepted);
  return 0;
}

/* Names the string on failure, since a bare line number cannot say which row
   went red. */
static void st_linkdir_case(const char *lien, hts_boolean frag_or_query,
                            hts_boolean multisegment) {
  const hts_boolean got_frag = link_dir_has_fragment_or_query(lien);
  const hts_boolean got_multi = link_dir_is_multisegment(lien);

  if (got_frag != frag_or_query || got_multi != multisegment) {
    fprintf(
        stderr,
        "linkdir \"%s\": fragment %d wanted %d, multisegment %d wanted %d\n",
        lien, got_frag, frag_or_query, got_multi, multisegment);
    assertf(!"linkdir case failed");
  }
}

static int st_linkdir(httrackp *opt, int argc, char **argv) {
  size_t i;

  /* Each row is one string with the answer from
     link_dir_has_fragment_or_query, then from link_dir_is_multisegment. Both
     are asked on the raw string here. The engine asks the first on the raw
     string too, but the second on what the marker cut left. */
  static const struct {
    const char *lien;
    hts_boolean frag_or_query;
    hts_boolean multisegment;
  } cases[] = {
      /* these must be refused (#1612) */
      {"/", HTS_FALSE, HTS_FALSE},
      {"image/", HTS_FALSE, HTS_FALSE},
      {"Alt+/", HTS_FALSE, HTS_FALSE},
      {"$&/", HTS_FALSE, HTS_FALSE},
      {"////", HTS_FALSE, HTS_FALSE},
      /* a second segment is evidence on its own */
      {"a/b/", HTS_FALSE, HTS_TRUE},
      {"/api/v1/", HTS_FALSE, HTS_TRUE},
      /* a marker opens a path, from the site root to a deeper one */
      {"/#top", HTS_TRUE, HTS_FALSE},
      {"/?q=1", HTS_TRUE, HTS_FALSE},
      {"img/#x", HTS_TRUE, HTS_FALSE},
      {"img/?q=1", HTS_TRUE, HTS_FALSE},
      {"a/b/#x", HTS_TRUE, HTS_TRUE},
      /* the marker must open a path, not follow a name or nothing */
      {"page.html#x", HTS_FALSE, HTS_FALSE},
      {"page.html?q=1", HTS_FALSE, HTS_FALSE},
      {"#top", HTS_FALSE, HTS_FALSE},
      {"?q=1", HTS_FALSE, HTS_FALSE},
      {"", HTS_FALSE, HTS_FALSE},
      /* a run of slashes carries no name, so the marker buys nothing */
      {"////#x", HTS_FALSE, HTS_TRUE},
      {"//#x", HTS_FALSE, HTS_TRUE},
      /* an entity before the marker decodes into an earlier one */
      {"//&num;/#x", HTS_FALSE, HTS_TRUE},
      {"/&#35;", HTS_FALSE, HTS_FALSE},
      {"a&b/#x", HTS_FALSE, HTS_FALSE},
      /* an '&' after the marker is part of the query, so it is left alone */
      {"/?a=1&b=2", HTS_TRUE, HTS_FALSE},
  };

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    st_linkdir_case(cases[i].lien, cases[i].frag_or_query,
                    cases[i].multisegment);
  }
  printf("linkdir self-test OK\n");
  return 0;
}

static int st_srcset(httrackp *opt, int argc, char **argv) {
  size_t i;

  /* Each row is the text after a candidate URL, the value's quote, whether
     whitespace or any quote ends the value, then where the descriptor must
     stop and where the next candidate must start (-1: none). */
  static const struct {
    const char *rest;
    char quote;
    hts_boolean unquoted;
    int desc_end;
    int next;
  } cases[] = {
      {" 2x, b.gif 1x\">", '"', HTS_FALSE, 3, 5},
      {",  ,b.gif\">", '"', HTS_FALSE, 0, 4},
      {" 2x\" alt=\"a, b\">", '"', HTS_FALSE, 3, -1},
      /* a quoted value runs past a quote of the other kind */
      {" 2x'y, b.gif\">", '"', HTS_FALSE, 5, 7},
      {",b.gif 2x>", '\0', HTS_TRUE, 0, 1},
      {",,b.gif>", '\0', HTS_TRUE, 0, 2},
      /* whitespace closes an unquoted value, after a comma or a descriptor */
      {", alt=\"x\">", '\0', HTS_TRUE, 0, -1},
      {" 2x, alt=\"x\">", '\0', HTS_TRUE, 0, -1},
      {",\talt=\"x\">", '\0', HTS_TRUE, 0, -1},
      {", alt='a b'>", '\0', HTS_TRUE, 0, -1},
      /* a stray quote stops the walk rather than the tag's end */
      {"'srcset=a'srcset=a'srcset=a'>", '\0', HTS_TRUE, 0, -1},
  };

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *const rest = cases[i].rest;
    const char *next = NULL;
    const char *const end = hts_srcset_skip(hts_span_of(rest), cases[i].quote,
                                            cases[i].unquoted, &next);
    const int got_end = (int) (end - rest);
    const int got_next = next != NULL ? (int) (next - rest) : -1;

    if (got_end != cases[i].desc_end || got_next != cases[i].next) {
      fprintf(stderr,
              "srcset \"%s\": descriptor end %d wanted %d, next %d "
              "wanted %d\n",
              rest, got_end, cases[i].desc_end, got_next, cases[i].next);
      assertf(!"srcset case failed");
    }
  }
  printf("srcset self-test OK\n");
  return 0;
}

static int st_dirtylink(httrackp *opt, int argc, char **argv) {
  return parse_selftest_dirtylink(
      opt, (argc > 0 && strcmp(argv[0], "dump") == 0) ? HTS_TRUE : HTS_FALSE);
}

static int st_jsscan(httrackp *opt, int argc, char **argv) {
  return parse_selftest_jsscan(
      opt, (argc > 0 && strcmp(argv[0], "dump") == 0) ? HTS_TRUE : HTS_FALSE);
}

/* The script automaton, byte by byte: a quote inside a regex or a template
   literal opens no string, and a '/' a division may stand on stays one. Each
   case ends with x="y" so a lost string parity shows. Classes are those of
   hts_script_states_selftest(), '.' for any. */
static int st_jsstates(httrackp *opt, int argc, char **argv) {
  enum {
    SCRIPT_JS,
    SCRIPT_STYLE,
    SCRIPT_CSS_FILE,
    SCRIPT_TEMPLATE,
    SCRIPT_HANDLER
  };

  static const struct {
    int mode;
    const char *in;
    const char *want;
  } cases[] = {
      {SCRIPT_JS, "f(/\"/);x=\"y\"", "ccrrcccccqqc"},
      {SCRIPT_JS, "/a\"/;x=\"y\"", "rrrccccqqc"},
      {SCRIPT_JS, "s.replace(/[&<>\"]/g,f);x=\"y\"",
       "ccccccccccrrrrrrrccccccccqqc"},
      {SCRIPT_JS, "a = b / c;x=\"y\"", "cccccc/cccccqqc"},
      {SCRIPT_JS, "a[i] / 2;x=\"y\"", "ccccc/cccccqqc"},
      {SCRIPT_JS, "f(x) / 2;x=\"y\"", "ccccc/cccccqqc"},
      {SCRIPT_JS, "i++ / 2;x=\"y\"", "cccc/cccccqqc"},
      {SCRIPT_JS, "x.return / 2;x=\"y\"", "ccccccccc/cccccqqc"},
      {SCRIPT_JS, "myreturn / 2;x=\"y\"", "ccccccccc/cccccqqc"},
      {SCRIPT_JS, "w/h/2;x=\"y\"", "c/c/ccccqqc"},
      {SCRIPT_JS, "if(a)/\\s/.test(b);x=\"y\"", "cccccrrrccccccccccccqqc"},
      {SCRIPT_JS, "while (a) /a\"/;x=\"y\"", "ccccccccccrrrccccqqc"},
      {SCRIPT_JS, "if(f(a))/a\"/;x=\"y\"", "ccccccccrrrccccqqc"},
      {SCRIPT_JS, "if(a){}/a\"/;x=\"y\"", "cccccccrrrccccqqc"},
      {SCRIPT_JS, "if(a){} /a\"/;x=\"y\"", "ccccccccrrrccccqqc"},
      {SCRIPT_JS, "x={}/a\";x=\"y\"", "cccc/cqqqqccq"},
      {SCRIPT_JS, "f({})/a\";x=\"y\"", "ccccc/cqqqqccq"},
      {SCRIPT_JS, "else{}/a\"/;x=\"y\"", "ccccccrrrccccqqc"},
      {SCRIPT_JS, "{a:{}}/a\"/;x=\"y\"", "ccccccrrrccccqqc"},
      {SCRIPT_JS, "f(x)}/a\"", "ccccc/cq"},
      {SCRIPT_JS, "{}/a\"/;x=\"y\"", "ccrrrccccqqc"},
      {SCRIPT_JS, "a;{}/a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "f=a=>{}\n/a\"/;x=\"y\"", "ccccccccrrrccccqqc"},
      {SCRIPT_JS, "class A{}/a\"/;x=\"y\"", "cccccccccrrrccccqqc"},
      {SCRIPT_JS, "if(a){`${b}`}/a\"/;x=\"y\"", "ccccccttcctccrrrccccqqc"},
      {SCRIPT_JS, "lbl:{}/a\"/;x=\"y\"", "ccccccrrrccccqqc"},
      {SCRIPT_JS, "x=a?b:{}/a\";x=\"y\"", "cccccccc/cqqqqccq"},
      {SCRIPT_JS, "x={a:{}}/a\";x=\"y\"", "cccccccc/cqqqqccq"},
      {SCRIPT_JS, "a?.b;lbl:{}/a\"/;x=\"y\"", "cccccccccccrrrccccqqc"},
      {SCRIPT_JS, "a??b;lbl:{}/a\"/;x=\"y\"", "cccccccccccrrrccccqqc"},
      {SCRIPT_JS, "`${{}/2/1}`;x=\"y\"", "ttccc/c/ctccccqqc"},
      {SCRIPT_JS, "if(a?b:c)/a\"/;x=\"y\"", "cccccccccrrrccccqqc"},
      {SCRIPT_JS, "x={a:{}/a\",b:\"y\"}", "ccccccc/cqqqqccqq"},
      {SCRIPT_JS, "f(a?.5:{}/a\")", "ccccccccc/cqq"},
      {SCRIPT_JS, "if(a?.5:{}/a\")", "cccccccccc/cqq"},
      {SCRIPT_JS, "a > /x\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "a>/x\"/;x=\"y\"", "ccrrrccccqqc"},
      /* <!-- and a line-start --> comment out their line */
      {SCRIPT_JS, "<!-- x\n/\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_JS, "<!-- x\r/\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_JS, "f(a)\n<!-- a /\n/x/", "cccccccccccc/c/c/"},
      {SCRIPT_JS, "<!-- x\xe2\x80\xa9/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "<!-- \xe2\x82\xa8{/\"/;x=\"y\"", "ccccccccc/c/cccqqc"},
      {SCRIPT_JS, "<!-- \xe3\x80\xa8{/\"/;x=\"y\"", "ccccccccc/c/cccqqc"},
      /* a line end leaves a block comment or a template open */
      {SCRIPT_JS, "/* a\n\" */x=\"y\"", "rmmmmmmmcccqqc"},
      {SCRIPT_JS, "`a\n\"`;x=\"y\"", "ttttccccqqc"},
      /* a Unicode space is a blank before a slash */
      {SCRIPT_JS, "while (a)\xe2\x80\xa8/\"/;x=\"y\"", "ccccccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xc2\xa0/\"/;x=\"y\"", "ccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe3\x80\x80/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xef\xbb\xbf/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe1\x9a\x80/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe2\x80\x80/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe2\x80\x8a/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe2\x80\xa9/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe2\x80\xaf/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "if (a)\xe2\x81\x9f/\"/;x=\"y\"", "cccccccccrrccccqqc"},
      {SCRIPT_JS, "\xc2\xa0/\"/;x=\"y\"", "ccrrccccqqc"},
      /* other non-ASCII bytes are not blanks */
      {SCRIPT_JS, "of\xc3\xa9 / 2;x=\"y\"", "ccccc/cccccqqc"},
      /* a quote or a brace on such a line ends with it */
      {SCRIPT_JS, "<!-- don't\nx=/\"/;y=\"z\"", "ccccccccqqcccrrccccqqc"},
      {SCRIPT_JS, "x = <!-- c\xe2\x80\xa8/\"/;y=\"z\"",
       "cccccccccccccrrccccqqc"},
      {SCRIPT_JS, "t = `${ a <!-- {\n}`;x=\"y\"", "ccccttccccccccccctccccqqc"},
      {SCRIPT_JS, "x = a /<!-- `\nb;y=\"z\"", "cccccc/cccccccccccqqc"},
      {SCRIPT_JS, "x=1;\n--> x\n/\"/;x=\"y\"", "cccccccccccrrccccqqc"},
      {SCRIPT_JS, "for /*c*/ await (v of y) /\"/;x=\"y\"",
       "cccc/mmmcccccccccccccccccrrccccqqc"},
      /* a --> after code on its line is a decrement and a comparison */
      {SCRIPT_JS, "a-->b;x=/\"/;y=\"z\"", "ccccccccrrccccqqc"},
      /* a <!-- line is read as before: no template, no bracket */
      {SCRIPT_JS, "<!-- a`b\nx=\"y\"", "cccccccccccqqc"},
      {SCRIPT_JS, "if (a)\n<!-- )\n/\"/;x=\"y\"", "ccccccccccccccrrccccqqc"},
      {SCRIPT_JS, "f(a)\n<!-- a / b\n/x/", "cccccccccccc/ccc/c/"},
      /* &lt; &gt; and &amp; are operators, but &lt;/ is an end tag */
      {SCRIPT_JS, "i &lt; /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_JS, "a &LT; /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_JS, "a &AMP; /\"/;x=\"y\"", "ccccccccrrccccqqc"},
      {SCRIPT_JS, "a &amp;&amp; /\"/;x=\"y\"", "cccccccccccccrrccccqqc"},
      {SCRIPT_JS, "a&#X3C; /\"/;x=\"y\"", "ccccccccrrccccqqc"},
      {SCRIPT_JS, "a&lt;/b&gt; \"x\"", "ccccc/ccccccqqc"},
      {SCRIPT_JS, "a&gt; /\"/;x=\"y\"", "ccccccrrccccqqc"},
      {SCRIPT_JS, "a&GT; /\"/;x=\"y\"", "ccccccrrccccqqc"},
      {SCRIPT_JS, "a&Gt; /\"/;x=\"y\"", "cccccc/c/cccqqc"},
      {SCRIPT_JS, "a&#62; /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_JS, "a&#60; /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_JS, "a&#38;&#38; /\"/;x=\"y\"", "ccccccccccccrrccccqqc"},
      {SCRIPT_JS, "a&#x3E; /\"/;x=\"y\"", "ccccccccrrccccqqc"},
      {SCRIPT_JS, "a&#x26;&#x26; /\"/;x=\"y\"", "ccccccccccccccrrccccqqc"},
      {SCRIPT_JS, "a&#x3c;/b \"x\"", "ccccccc/ccqqc"},
      {SCRIPT_JS, "a&#60;/b \"x\"", "cccccc/ccqqc"},
      {SCRIPT_JS, "x=&#8217;/a/;x=\"y\"", "ccccccccc/c/cccqqc"},
      /* a handler decodes &lt &gt &amp with no ';', but a script does not */
      {SCRIPT_HANDLER, "i &lt /\"/;x=\"y\"", "ccccccrrccccqqc"},
      {SCRIPT_HANDLER, "i &LT /\"/;x=\"y\"", "ccccccrrccccqqc"},
      {SCRIPT_HANDLER, "i &gt /\"/;x=\"y\"", "ccccccrrccccqqc"},
      {SCRIPT_HANDLER, "i &GT /\"/;x=\"y\"", "ccccccrrccccqqc"},
      {SCRIPT_HANDLER, "a &amp /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_HANDLER, "a &AMP /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_HANDLER, "a &#60 /\"/;x=\"y\"", "cccccccrrccccqqc"},
      {SCRIPT_HANDLER, "a &#x3C /\"/;x=\"y\"", "ccccccccrrccccqqc"},
      {SCRIPT_HANDLER, "a&gt/\"/;x=\"y\"", "ccccrrccccqqc"},
      {SCRIPT_HANDLER, "a&amp/\"/;x=\"y\"", "cccccrrccccqqc"},
      {SCRIPT_HANDLER, "i &Lt /\"/;x=\"y\"", "cccccc/c/cccqqc"},
      {SCRIPT_HANDLER, "i &lta /\"/;x=\"y\"", "ccccccc/c/cccqqc"},
      {SCRIPT_HANDLER, "i amp /\"/;x=\"y\"", "cccccc/c/cccqqc"},
      {SCRIPT_HANDLER, "a&lt/\"/;x=\"y\"", "cccc/c/cccqqc"},
      {SCRIPT_HANDLER, "a&LT/\"/;x=\"y\"", "cccc/c/cccqqc"},
      {SCRIPT_HANDLER, "a&#60/\"/;x=\"y\"", "ccccc/c/cccqqc"},
      {SCRIPT_HANDLER, "a&#x3c/\"/;x=\"y\"", "cccccc/c/cccqqc"},
      {SCRIPT_HANDLER, "a&#X3C/\"/;x=\"y\"", "cccccc/c/cccqqc"},
      {SCRIPT_JS, "i &lt /\"/;x=\"y\"", "cccccc/c/cccqqc"},
      /* after a division an operand starts: an object or a regex */
      {SCRIPT_JS, "v = n / {valueOf: f} / 2; z = \"k\"",
       "cccccc/cccccccccccccc/ccccccccqqc"},
      {SCRIPT_JS, "a / /\"/;x=\"y\"", "cc/crrccccqqc"},
      /* a comment before a bracket, and await alone */
      {SCRIPT_JS, "if/*c*/(a)/\"/;x=\"y\"", "cc/mmmccccrrccccqqc"},
      {SCRIPT_JS, "x;/*c*/{}/\"/;x=\"y\"", "ccrmmmcccrrccccqqc"},
      {SCRIPT_JS, "v = await (p) / 2; w = \"x\"", "cccccccccccccc/ccccccccqqc"},
      /* the tag scan stops at a newline */
      {SCRIPT_JS, "x = a<b\ny = c>/\"/;z=\"w\"", "ccccccccccccccrrccccqqc"},
      /* each '>' is judged on its own: a tag end, then an operator */
      {SCRIPT_JS, "<b> / \"x\";a > /x\"/;x=\"y\"", "...c/cqqccccccrrrccccqqc"},
      {SCRIPT_JS, "a < /x\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "<my-el> / \"x\"", ".......c/cqqc"},
      {SCRIPT_JS, "<br/> / \"x\"", ".....c/cqqc"},
      {SCRIPT_JS, "<b x=\"y\"> / \"x\"", ".........c/cqqc"},
      {SCRIPT_JS, "--> /a\"", "...c/cq"},
      {SCRIPT_JS, "<input disabled> / \"x\"", "................c/cqqc"},
      {SCRIPT_JS, "<a href=x.html> / \"x\"", "...............c/cqqc"},
      {SCRIPT_JS, "<b x='y'> / \"x\"", ".........c/cqqc"},
      {SCRIPT_JS, "a?.5:{}/a\";x=\"y\"", "ccccccc/cqqqqccq"},
      {SCRIPT_JS, "for(;;)/a\"/;x=\"y\"", "cccccccrrrccccqqc"},
      {SCRIPT_JS, "with(o)/a\"/;x=\"y\"", "cccccccrrrccccqqc"},
      {SCRIPT_JS, "do{a:{}/\"/}while(0);x=\"y\"", "cccccccrrcccccccccccccqqc"},
      {SCRIPT_JS, "if(a/(b))/a\"/;x=\"y\"", "cccc/ccccrrrccccqqc"},
      {SCRIPT_JS, "x.if(a)/a\";x=\"y\"", "ccccccc/cqqqqccq"},
      {SCRIPT_JS, "{{}/a\"/;x=\"y\"", "cccrrrccccqqc"},
      {SCRIPT_JS, "if(a<b)f=x=>/a\"/;x=\"y\"", "ccccccccccccrrrccccqqc"},
      {SCRIPT_JS, "x=/*c*/{a:1}/a\";x=\"y\"", "ccrmmmcccccc/cqqqqccq"},
      {SCRIPT_JS, "if(a)/*c*//a\"/;x=\"y\"", "cccccrmmmcrrrccccqqc"},
      {SCRIPT_JS, "if(a){}//c\n/a\"/;x=\"y\"", "cccccccrmmcrrrccccqqc"},
      {SCRIPT_JS, "for await(x of y)/a\"/;x=\"y\"",
       "cccccccccccccccccrrrccccqqc"},
      {SCRIPT_JS, "}/a\"", "c/cq"},
      {SCRIPT_JS, "x = y\n/a\"", "cccccc/cq"},
      {SCRIPT_JS, "</a> / <a href=\"x\">", "...../cccccccccqqcc"},
      {SCRIPT_JS, "{{/if}}\"x\"", "cc/ccccqqc"},
      {SCRIPT_JS, "return /a\"/;x=\"y\"", "cccccccrrrccccqqc"},
      {SCRIPT_JS, "typeof /a\"/;x=\"y\"", "cccccccrrrccccqqc"},
      {SCRIPT_JS, "case /a\"/:x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "else /a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "v=s=>/a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "v=\"^\"+/a\"/;x=\"y\"", "ccqqccrrrccccqqc"},
      {SCRIPT_JS, "{ /a\"/ }x=\"y\"", "ccrrrcccccqqc"},
      {SCRIPT_JS, "v=[/a\"/];x=\"y\"", "cccrrrcccccqqc"},
      {SCRIPT_JS, "v=!/a\"/;x=\"y\"", "cccrrrccccqqc"},
      {SCRIPT_JS, "v=a&&/a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "v=a||/a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "v=a?/a\"/:0;x=\"y\"", "ccccrrrccccccqqc"},
      {SCRIPT_JS, "{a:/a\"/};x=\"y\"", "cccrrrcccccqqc"},
      {SCRIPT_JS, "f(a,/a\"/);x=\"y\"", "ccccrrrcccccqqc"},
      {SCRIPT_JS, "go();/a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "v=/[/]\"/;x=\"y\"", "ccrrrrrccccqqc"},
      {SCRIPT_JS, "v=/\\/\"/;x=\"y\"", "ccrrrrccccqqc"},
      {SCRIPT_JS, "v=/[\\]/\"]/;x=\"y\"", "ccrrrrrrrccccqqc"},
      {SCRIPT_JS, "v=/[^`\"]/;x=\"y\"", "ccrrrrrrccccqqc"},
      {SCRIPT_JS, "v=/a\"\nx=\"y\"", "ccrrrcccqqc"},
      {SCRIPT_JS, "v=/[a\"\nx=\"y\"", "ccrrrrcccqqc"},
      {SCRIPT_JS, "v=/``\"/;x=\"y\"", "ccrrrrccccqqc"},
      {SCRIPT_JS, "v=(/*it's*/1);x=\"y\"", "ccc.mmmmmmccccccqqc"},
      {SCRIPT_JS, "v=//it's\nx=\"y\"", "cc.mmmmmcccqqc"},
      /* CR, U+2028 and U+2029 end a // comment or a regex too */
      {SCRIPT_JS, "v=//it's\rx=\"y\"", "cc.mmmmmcccqqc"},
      {SCRIPT_JS, "v=//it's\xe2\x80\xa8x=\"y\"", "cc.mmmmmmmcccqqc"},
      {SCRIPT_JS, "v=//it's\xe2\x80\xa9x=\"y\"", "cc.mmmmmmmcccqqc"},
      {SCRIPT_JS, "f(a) // c\r{ }\n/`\"/;x=\"y\"", "ccccc.mmmcccccrrrccccqqc"},
      {SCRIPT_JS, "x=/\rx=\"y\"", "ccrcccqqc"},
      {SCRIPT_JS, "x=/a\"\rx=\"y\"", "ccrrrcccqqc"},
      {SCRIPT_JS, "x=/[a\"\rx=\"y\"", "ccrrrrcccqqc"},
      {SCRIPT_JS, "x=/a\\\rx=\"y\"", "ccrrrcccqqc"},
      {SCRIPT_JS, "x=/[\\\rx=\"y\"", "ccrrrcccqqc"},
      {SCRIPT_STYLE, "a{}//'\rb{}\"", "ccc.mmmmmmm"},
      {SCRIPT_JS, "`24\" wide`;x=\"y\"", "tttttttttccccqqc"},
      {SCRIPT_JS, "`a${\"}\"}\"`;x=\"y\"", "tttcqqcttccccqqc"},
      {SCRIPT_JS, "`a${ {a:1}.a }\"`;x=\"y\"", "tttccccccccccttccccqqc"},
      {SCRIPT_JS, "`a${`in ${x}\"`}\"`;x=\"y\"", "tttctttttccttcttccccqqc"},
      {SCRIPT_JS, "`\\${\"`;x=\"y\"", "tttttccccqqc"},
      {SCRIPT_JS, "`$${\"}\"}`;x=\"y\"", "tttcqqctccccqqc"},
      {SCRIPT_JS, "`${ /}/.test(s) }\"`;x=\"y\"", "ttccrrccccccccccttccccqqc"},
      {SCRIPT_JS, "`${a/b}\"`;x=\"y\"", "ttcc/cttccccqqc"},
      {SCRIPT_JS, "function f(){return `${a}`;}x=\"y\"",
       "ccccccccccccccccccccttcctcccccqqc"},
      {SCRIPT_JS, "v=\"x\" in /a\"/;x=\"y\"", "ccqqcccccrrrccccqqc"},
      {SCRIPT_JS, "of /a\"/;x=\"y\"", "cccrrrccccqqc"},
      {SCRIPT_JS, "instanceof /a\"/;x=\"y\"", "cccccccccccrrrccccqqc"},
      {SCRIPT_JS, "void /a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, "delete /a\"/;x=\"y\"", "cccccccrrrccccqqc"},
      {SCRIPT_JS, "throw /a\"/;x=\"y\"", "ccccccrrrccccqqc"},
      {SCRIPT_JS, "new /a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "do /a\"/;x=\"y\"", "cccrrrccccqqc"},
      {SCRIPT_JS, "yield /a\"/;x=\"y\"", "ccccccrrrccccqqc"},
      {SCRIPT_JS, "await /a\"/;x=\"y\"", "ccccccrrrccccqqc"},
      {SCRIPT_JS, "v=a-/a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "v=a*/a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "v=a%/a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "v=a^/a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_JS, "v=~/a\"/;x=\"y\"", "cccrrrccccqqc"},
      {SCRIPT_JS, "v=x-- / 2;x=\"y\"", "cccccc/cccccqqc"},
      {SCRIPT_JS, "x.in / 2;x=\"y\"", "ccccc/cccccqqc"},
      {SCRIPT_JS, "margin / 2;x=\"y\"", "ccccccc/cccccqqc"},
      {SCRIPT_JS, "x.of / 2;x=\"y\"", "ccccc/cccccqqc"},
      {SCRIPT_JS, "v=a+-/a\"/;x=\"y\"", "cccccrrrccccqqc"},
      {SCRIPT_JS, " /a\"/;x=\"y\"", "crrrccccqqc"},
      {SCRIPT_JS, "f(&quot;/a&quot;);x=\"y\"", "cccccccc/cccccccccccqqc"},
      {SCRIPT_JS, "f(&#39;/a&#39;);x=\"y\"", "ccccccc/ccccccccccqqc"},
      {SCRIPT_JS, "a=b;/a\"/;x=\"y\"", "ccccrrrccccqqc"},
      {SCRIPT_TEMPLATE, "Sign in / <a href=\"x\">", "......../cccccccccqqcc"},
      {SCRIPT_TEMPLATE, "Do, / `<a href=\"x\">", "..../ccccccccccqqcc"},
      {SCRIPT_STYLE, "a { b: `x\"; }", "cccccccccqqqq"},
      {SCRIPT_STYLE, "a { b: url(/a\"b) }", "ccccccccccc/cqqqqq"},
      {SCRIPT_CSS_FILE, "a { b: url(/a\"b) }", "ccccccccccc/cqqqqq"},
      {SCRIPT_CSS_FILE, "a { b: `x\"; }", "cccccccccqqqq"},
  };

  static const size_t depths[] = {1, 8, 9, 150};
  size_t i, k;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char buf[256];
    const int m = cases[i].mode;
    const hts_script_states_mode mode = {.incss = m == SCRIPT_STYLE ||
                                                  m == SCRIPT_CSS_FILE,
                                         .css_file = m == SCRIPT_CSS_FILE,
                                         .js_literals = m != SCRIPT_TEMPLATE,
                                         .entities = m == SCRIPT_HANDLER};
    const char *got =
        hts_script_states_selftest(cases[i].in, mode, HTS_BUF(buf));

    assertf(strlen(cases[i].want) == strlen(cases[i].in));
    for (k = 0; cases[i].want[k] != '\0'; k++) {
      if (cases[i].want[k] != '.' && cases[i].want[k] != got[k]) {
        fprintf(stderr, "jsstates case %d at %d: got %s, wanted %s\n", (int) i,
                (int) k, got, cases[i].want);
        err = 1;
        break;
      }
    }
  }
  /* `${`${...`x"`}"`...}"` nests n deep, and no depth may lose its '}' */
  for (k = 0; k < sizeof(depths) / sizeof(depths[0]); k++, i++) {
    static char in[2048], want[2048], got[2048];
    const size_t n = depths[k];
    size_t j, at = 0;

    assertf(12 * n + 16 < sizeof(in));
    for (j = 0; j < n; j++, at += 3) {
      memcpy(in + at, "`${", 3);
      memcpy(want + at, "ttc", 3);
    }
    memcpy(in + at, "`x\"`", 4);
    memcpy(want + at, "tttc", 4);
    at += 4;
    for (j = 0; j < n; j++, at += 3) {
      memcpy(in + at, "}\"`", 3);
      memcpy(want + at, "ttc", 3);
    }
    memcpy(in + at, ";x=\"y\"", 7);
    memcpy(want + at, "cccqqc", 7);
    hts_script_states_selftest(
        in, (hts_script_states_mode) {.js_literals = HTS_TRUE}, HTS_BUF(got));
    if (strcmp(got, want) != 0) {
      fprintf(stderr, "jsstates depth %d: got %s, wanted %s\n", (int) n, got,
              want);
      err = 1;
    }
  }
  if (err) {
    printf("jsstates self-test FAILED\n");
    return 1;
  }
  printf("jsstates self-test OK (%d cases)\n", (int) i);
  return 0;
}

static int st_jsimport(httrackp *opt, int argc, char **argv) {
  return parse_selftest_jsimport(opt);
}

static int st_tagattr(httrackp *opt, int argc, char **argv) {
  return parse_selftest_tagattr(opt);
}

static const char *attr_kind_name(const hts_attr *at) {
  static const char *const names[] = {"link",  "hotspot", "refresh",
                                      "leave", "event",   "style"};

  return at == NULL ? "none" : names[at->kind];
}

/* Does the lookup at text + 1 give want, and the offset past '=' wantp? */
static int attr_case(const char *text, hts_boolean scripts,
                     const hts_attr *want, int wantp) {
  int p = -1;
  const hts_attr *const got = hts_attr_match(text + 1, scripts, &p);

  if (got != want || p != wantp) {
    fprintf(stderr, "attrkind \"%s\" scripts=%d: %s at %d, wanted %s at %d\n",
            text, (int) scripts, got != NULL ? got->name : "(none)", p,
            want != NULL ? want->name : "(none)", wantp);
    return 1;
  }
  return 0;
}

/* Each row matches its own name in any case and nothing longer, and the
   script rows only when asked. Then prints "name kind" for each argument. */
static int st_attrkind(httrackp *opt, int argc, char **argv) {
  int err = 0;
  int rows;
  int i;

  for (rows = 0; hts_attrs[rows].name != NULL; rows++) {
    const hts_attr *const at = &hts_attrs[rows];
    const int len = (int) strlen(at->name);
    const hts_boolean script =
        at->kind == HTS_ATTR_EVENT || at->kind == HTS_ATTR_STYLE;
    char text[64];
    char upper[32];
    size_t k;

    snprintf(text, sizeof(text), "<%s=x", at->name);
    err |= attr_case(text, HTS_TRUE, at, len + 1);
    err |= attr_case(text, HTS_FALSE, script ? NULL : at, script ? 0 : len + 1);
    for (k = 0; at->name[k] != '\0' && k + 1 < sizeof(upper); k++)
      upper[k] = (char) hts_toupper((unsigned char) at->name[k]);
    upper[k] = '\0';
    snprintf(text, sizeof(text), " %s = x", upper);
    err |= attr_case(text, HTS_TRUE, at, len + 2);
    snprintf(text, sizeof(text), " %s12=x", at->name);
    err |= attr_case(text, HTS_TRUE, at->kind == HTS_ATTR_HOTSPOT ? at : NULL,
                     at->kind == HTS_ATTR_HOTSPOT ? len + 3 : 0);
    snprintf(text, sizeof(text), " %sx=x", at->name);
    err |= attr_case(text, HTS_TRUE, NULL, 0);
    snprintf(text, sizeof(text), "a%s=x", at->name);
    err |= attr_case(text, HTS_TRUE, NULL, 0);
  }
  printf("attrkind self-test %s (%d rows)\n", err ? "FAILED" : "OK", rows);
  for (i = 0; i < argc; i++) {
    char text[64];
    int p;

    snprintf(text, sizeof(text), "<%s=x", argv[i]);
    printf("%s %s\n", argv[i],
           attr_kind_name(hts_attr_match(text + 1, HTS_TRUE, &p)));
  }
  return err;
}

/* Writers: raw, html-escaped, fully escaped, URL-escaped, joined by '|'. */
static int st_sink(httrackp *opt, int argc, char **argv) {
  static const char in[] = "a&\"<>\\\xe9";

  static const struct {
    hts_boolean enabled;
    int inscript, inscript_tag, inscriptgen;
    const char *want;
  } cases[] = {
      {HTS_TRUE, 0, 0, 0,
       "a&\"<>\\\xe9|a&amp;\"<>\\\xe9|"
       "a&amp;\"<>\\&#xe9;|a&amp;%22%3c%3e\\\xe9"},
      /* Script text is raw, but a URL there gets its backslash encoded. */
      {HTS_TRUE, 1, 0, 0,
       "a&\"<>\\\xe9|a&\"<>\\\xe9|"
       "a&amp;\"<>\\&#xe9;|a&%22%3c%3e%5c\xe9"},
      /* An event handler is markup inside a script string. */
      {HTS_TRUE, 1, 1, 0,
       "a&\"<>\\\xe9|a&amp;\"<>\\\xe9|"
       "a&amp;\"<>\\&#xe9;|a&amp;%22%3c%3e%5c\xe9"},
      /* So is a document.write string. */
      {HTS_TRUE, 1, 0, 1,
       "a&\"<>\\\xe9|a&amp;\"<>\\\xe9|"
       "a&amp;\"<>\\&#xe9;|a&amp;%22%3c%3e%5c\xe9"},
      /* A page not saved as HTML (-p2) buffers nothing. */
      {HTS_FALSE, 0, 0, 0, ""},
      {HTS_FALSE, 1, 0, 0, ""},
      {HTS_FALSE, 1, 1, 0, ""},
  };

  size_t i;
  int err = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char *got = hts_parse_sink_selftest(cases[i].enabled, cases[i].inscript,
                                        cases[i].inscript_tag,
                                        cases[i].inscriptgen, in);

    if (strcmp(got, cases[i].want) != 0) {
      fprintf(stderr, "sink case %d: got \"%s\", wanted \"%s\"\n", (int) i, got,
              cases[i].want);
      err = 1;
    }
    freet(got);
  }
  /* The URL escapers stop at the last escape that fits a buffer of "size". */
  {
    static const struct {
      hts_boolean parens;
      size_t size;
      const char *want;
    } esc[] = {{HTS_TRUE, 7, "a%28"},
               {HTS_TRUE, 8, "a%28b"},
               {HTS_FALSE, 8, "a%3C"},
               {HTS_FALSE, 9, "a%3Cb"}};

    /* A footer URL cannot close any attribute; a header value keeps blanks. */
    static const struct {
      hts_boolean url;
      const char *want;
    } footer[] = {{HTS_TRUE, "a%22b%27c%3Cd%3Ee&f%20g%09h%0Ai%0Cj%0Dk"},
                  {HTS_FALSE, "a%22b%27c%3Cd%3Ee&f g\th\ni\fj\rk"}};

    size_t k;

    for (k = 0; k < sizeof(footer) / sizeof(footer[0]); k++) {
      char buf[64];
      const char *got = hts_parse_escape_selftest(
          HTS_FALSE, footer[k].url, "a\"b'c<d>e&f g\th\ni\fj\rk", HTS_BUF(buf));

      if (strcmp(got, footer[k].want) != 0) {
        fprintf(stderr, "footer escape case %d: got \"%s\", wanted \"%s\"\n",
                (int) k, got, footer[k].want);
        err = 1;
      }
    }
    for (k = 0; k < sizeof(esc) / sizeof(esc[0]); k++) {
      char buf[16];
      const char *got = hts_parse_escape_selftest(esc[k].parens, HTS_TRUE,
                                                  esc[k].parens ? "a(b" : "a<b",
                                                  hts_buf_at(buf, esc[k].size));

      if (strcmp(got, esc[k].want) != 0) {
        fprintf(stderr, "sink escape case %d: got \"%s\", wanted \"%s\"\n",
                (int) k, got, esc[k].want);
        err = 1;
      }
    }
  }
  /* A write past the limit is turned down whole, and so is every later one.
     An escaped write of "abcd" reserves 6 * 4 + 1024 = 1048 bytes. */
  {
    static const struct {
      size_t limit;
      hts_boolean escaped;
      int count;
      const char *tail;
      size_t want;
      hts_boolean want_capped;
    } lim[] = {
        {8, HTS_FALSE, 2, NULL, 8, HTS_FALSE}, /* exactly full fits */
        {8, HTS_FALSE, 3, NULL, 8, HTS_TRUE},
        {7, HTS_FALSE, 2, NULL, 4, HTS_TRUE},
        {9, HTS_FALSE, 2, "a", 9, HTS_FALSE},
        {9, HTS_FALSE, 3, "a", 8, HTS_TRUE}, /* "a" fits, but after a refusal */
        {0, HTS_FALSE, 1, NULL, 0, HTS_TRUE},
        {1048, HTS_TRUE, 1, NULL, 4, HTS_FALSE},
        {1047, HTS_TRUE, 1, NULL, 0, HTS_TRUE},
        {8192, HTS_TRUE, 1787, NULL, 7148, HTS_FALSE},
        {8192, HTS_TRUE, 1788, NULL, 7148, HTS_TRUE},
        {8192, HTS_TRUE, 100000, NULL, 7148, HTS_TRUE},
    };

    size_t k;

    for (k = 0; k < sizeof(lim) / sizeof(lim[0]); k++) {
      hts_boolean capped = HTS_FALSE;
      const size_t got =
          hts_parse_sink_limit_selftest(lim[k].limit, lim[k].escaped, "abcd",
                                        lim[k].count, lim[k].tail, &capped);

      if (got != lim[k].want || capped != lim[k].want_capped) {
        fprintf(stderr, "sink limit case %d: kept %d bytes, capped %d\n",
                (int) k, (int) got, (int) capped);
        err = 1;
      }
    }
  }
  /* 256 MiB up to a 64 MiB page, then four times the page, at most INT_MAX. */
  {
    static const struct {
      LLint page_size;
      LLint want;
    } pol[] = {
        {-1, (LLint) 256 * 1024 * 1024},
        {0, (LLint) 256 * 1024 * 1024},
        {(LLint) 64 * 1024 * 1024, (LLint) 256 * 1024 * 1024},
        {(LLint) 64 * 1024 * 1024 + 1, (LLint) 256 * 1024 * 1024 + 4},
        {INT_MAX / 4, (LLint) (INT_MAX / 4) * 4},
        {INT_MAX / 4 + 1, INT_MAX},
        {(LLint) INT_MAX * 4096, INT_MAX},
    };

    size_t k;

    for (k = 0; k < sizeof(pol) / sizeof(pol[0]); k++) {
      const size_t got = hts_parse_sink_limit(pol[k].page_size);

      if (got != (size_t) pol[k].want) {
        fprintf(stderr, "sink limit for page case %d: got " LLintP "\n",
                (int) k, (LLint) got);
        err = 1;
      }
    }
  }
  if (err) {
    printf("sink self-test FAILED\n");
    return 1;
  }
  printf("sink self-test OK (%d cases)\n", (int) i);
  return 0;
}

/* The walk that gates xml:base=, code= and codebase= splits a tag as a
   browser does: a name inside a quoted value starts no attribute. */
static int st_attrwalk(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *tag, *want;
  } cases[] = {
      {"applet code=a codebase=b>x", "|applet |code=a |codebase=b|>x"},
      {"img alt=\"see xml:base=u onload=f x\" src=a>",
       "|img |alt=\"see xml:base=u onload=f x\" |src=a|>"},
      {"applet alt='a code=x > y' code = \"c\">",
       "|applet |alt='a code=x > y' |code = \"c\"|>"},
      /* an unquoted value holds quotes and '<' up to a blank */
      {"applet alt=it's x=< codebase=c>",
       "|applet |alt=it's |x=< |codebase=c|>"},
      /* two values glued by their quotes, a bare name, a self-closing slash */
      {"p a=\"1\"b='2' c d=e/>", "|p |a=\"1\"|b='2' |c |d=e/|>"},
      {"p=x a>", "|p=x |a|>"},
      /* a browser reads href as an attribute after the '/' */
      {"base/href=x>", "|base/|href=x|>"},
      /* a quote that never closes holds the rest of the page */
      {"p a=\"x>y code=z", "|p |a=\"x>y code=z"},
      {"p a", "|p |a"},
  };

  size_t i;
  int err = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char *got = hts_parse_attr_walk_selftest(cases[i].tag);

    if (got == NULL || strcmp(got, cases[i].want) != 0) {
      fprintf(stderr, "attrwalk case %d: got \"%s\", wanted \"%s\"\n", (int) i,
              got != NULL ? got : "(null)", cases[i].want);
      err = 1;
    }
    freet(got);
  }
  if (err) {
    printf("attrwalk self-test FAILED\n");
    return 1;
  }
  printf("attrwalk self-test OK (%d cases)\n", (int) i);
  return 0;
}

/* A postprocess hook that hands back its own buffer, carg's hts_buf. */
static int __cdecl sink_crawl_postprocess(t_hts_callbackarg *carg,
                                          httrackp *opt, char **html, int *len,
                                          const char *adr, const char *fil) {
  const hts_buf *const reply = (const hts_buf *) CALLBACKARG_USERDEF(carg);

  (void) opt;
  (void) adr;
  (void) fil;
  *html = reply->p;
  *len = (int) reply->size;
  return 1;
}

/* -#test=sink-crawl <min-limit> <reply-bytes> <url> <dir> [word]...: mirrors
   url with hts_parse_sink_limit()'s floor lowered to min-limit, and with a
   postprocess hook replying reply-bytes of 'z' unless that is 0. */
static int st_sinkcrawl(httrackp *opt, int argc, char **argv) {
  /* -q without Q: the shell reads hts-log.txt */
  char name[] = "httrack", o[] = "-O", quiet[] = "-q", nosandbox[] = "-@s0";
  char *args[16];
  int nargs = 0, i;
  long min_limit, reply_size;
  hts_buf reply = {NULL, 0};
  httrackp *run;

  (void) opt;
  if (argc < 4 || argc > 4 + 8) {
    printf("usage: -#test=sink-crawl <min-limit> <reply-bytes> <url> <dir> "
           "[word]...\n");
    return 1;
  }
  min_limit = strtol(argv[0], NULL, 10);
  reply_size = strtol(argv[1], NULL, 10);
  if (min_limit <= 0 || reply_size < 0) {
    printf("sink-crawl: bad size\n");
    return 1;
  }
  args[nargs++] = name;
  args[nargs++] = argv[2];
  args[nargs++] = o;
  args[nargs++] = argv[3];
  args[nargs++] = quiet;
  args[nargs++] = nosandbox;
  for (i = 4; i < argc; i++)
    args[nargs++] = argv[i];
  run = hts_create_opt();
  if (reply_size != 0) {
    reply.size = (size_t) reply_size;
    reply.p = (char *) malloct(reply.size);
    assertf(reply.p != NULL);
    memset(reply.p, 'z', reply.size);
    CHAIN_FUNCTION(run, postprocess, sink_crawl_postprocess, &reply);
  }
  hts_parse_sink_set_min_limit((LLint) min_limit);
  (void) hts_main2(nargs, args, run); /* the shell reads the mirror */
  hts_parse_sink_set_min_limit(0);
  hts_free_opt(run);
  freet(reply.p);
  printf("sink-crawl: done\n");
  return 0;
}

/* engine_stats_tick() refreshes in full every HTS_STATS_TICK calls only. */
static int st_statstick(httrackp *opt, int argc, char **argv) {
  const hts_stat_struct saved = HTS_STAT;
  const LLint saved_recv = hts_stat_recv_get();
  unsigned int tick = 0, i;
  int refreshes = 0, err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  /* Below 2048 bytes received, only the published total shows a refresh. */
  for (i = 0; i < 3 * HTS_STATS_TICK; i++) {
    const hts_boolean full = i % HTS_STATS_TICK == 0;

    hts_stat_recv_set(1000 + i);
    HTS_STAT.HTS_TOTAL_RECV = -1;
    HTS_STAT.stat_nsocket = HTS_STAT.stat_errors = HTS_STAT.nbk = 7;
    HTS_STAT.nb = 7;
    if (engine_stats_tick(&tick)) {
      fprintf(stderr, "statstick call %u: rate refresh below 2048 bytes\n", i);
      err = 1;
    }
    if ((HTS_STAT.HTS_TOTAL_RECV == (LLint) (1000 + i)) != full) {
      fprintf(stderr, "statstick call %u: published " LLintP ", full=%d\n", i,
              HTS_STAT.HTS_TOTAL_RECV, (int) full);
      err = 1;
    }
    refreshes += HTS_STAT.HTS_TOTAL_RECV != -1;
    if (HTS_STAT.stat_nsocket != 0 || HTS_STAT.stat_errors != 0 ||
        HTS_STAT.nbk != 0 || HTS_STAT.nb != 0) {
      fprintf(stderr, "statstick call %u: counters not reset\n", i);
      err = 1;
    }
  }
  if (refreshes != 3) {
    fprintf(stderr, "statstick: %d full refreshes, wanted 3\n", refreshes);
    err = 1;
  }

  /* A 5s old rate window makes a full refresh return 1 and an off-tick 0. */
  hts_stat_recv_set(100000);
  HTS_STAT.istat_timestart[0] = HTS_STAT.istat_timestart[1] =
      mtime_monotonic() - 5000;
  tick = 1;
  if (engine_stats_tick(&tick)) {
    fprintf(stderr, "statstick: off-tick refreshed the rate\n");
    err = 1;
  }
  tick = HTS_STATS_TICK;
  if (!engine_stats_tick(&tick) || HTS_STAT.rate <= 0) {
    fprintf(stderr, "statstick: full tick did not refresh the rate\n");
    err = 1;
  }

  HTS_STAT = saved;
  hts_stat_recv_set(saved_recv);
  if (err) {
    printf("statstick self-test FAILED\n");
    return 1;
  }
  printf("statstick self-test OK (%d calls)\n", 3 * HTS_STATS_TICK + 2);
  return 0;
}

/* Each call parses `txt` under a fresh host, then checkrobots() for `path`. */
static int rb_decide(robots_wizard *r, const char *txt, const char *path) {
  static int n = 0;
  char host[64];

  snprintf(host, sizeof(host), "h%d.example", n++);
  robots_parse(NULL, r, host, hts_span_of(txt), hts_buf_none(), HTS_TRUE,
               hts_buf_none());
  return checkrobots(r, host, path);
}

/* The rule store must reach the RFC 9309 §2.5 floor, whatever the macro says.
 */
enum { rb_rfc9309_floor = 1 / (HTS_ROBOTS_MAX_TOKEN_SIZE >= 500 * 1024) };

/* robots.txt filling about `blobsize` stored bytes with "/padNNNNN/" rules
   (12 each: pattern plus marker and LF), then the two rules a caller asserts
   on: an Allow re-opening /pad00000/open/, and a final Disallow. */
static char *rb_bulk(size_t blobsize) {
  const size_t capa = blobsize * 2 + 4096;
  char *const txt = (char *) malloct(capa);
  size_t n, blob;
  int i;

  assertf(txt != NULL);
  n = (size_t) snprintf(txt, capa, "User-agent: *\n");
  for (i = 0, blob = 0; blob + 12 <= blobsize; i++, blob += 12) {
    assertf(i < 100000); // past that "/padNNNNNN/" costs 13, not 12
    n += (size_t) snprintf(txt + n, capa - n, "Disallow: /pad%05d/\n", i);
    assertf(n < capa);
  }
  n += (size_t) snprintf(txt + n, capa - n, "Allow: /pad00000/open/\n");
  assertf(n < capa);
  (void) snprintf(txt + n, capa - n, "Disallow: /secret/\n");
  return txt;
}

static int st_robots(httrackp *opt, int argc, char **argv) {
  robots_wizard robots;
  memset(&robots, 0, sizeof(robots));

  /* Longer Allow re-opens subtree under Disallow: / (old matcher couldn't). */
  {
    const char *txt = "User-agent: *\nDisallow: /\nAllow: /public/\n";

    assertf(rb_decide(&robots, txt, "/public/x") == 0); /* allowed */
    assertf(rb_decide(&robots, txt, "/private") == -1); /* denied */
    assertf(rb_decide(&robots, txt, "/") == -1);        /* denied */
  }

  /* Equal-length match: Allow wins the tie over Disallow. */
  {
    const char *txt = "User-agent: *\nDisallow: /foo\nAllow: /foo\n";

    assertf(rb_decide(&robots, txt, "/foo/bar") == 0);
  }

  /* Longest match wins even when it is not the last rule. */
  {
    assertf(rb_decide(&robots, "User-agent: *\nDisallow: /a/b\nAllow: /a\n",
                      "/a/b/c") == -1);
    assertf(rb_decide(&robots, "User-agent: *\nAllow: /a/b\nDisallow: /a\n",
                      "/a/b/c") == 0);
  }

  /* '*' matches any run of characters. */
  {
    const char *txt = "User-agent: *\nDisallow: /*.php\n";

    assertf(rb_decide(&robots, txt, "/a/b/index.php") == -1);
    assertf(rb_decide(&robots, txt, "/a/b/index.html") == 0);
  }

  /* Trailing '$' anchors the end of the path. */
  {
    const char *txt = "User-agent: *\nDisallow: /a$\n";

    assertf(rb_decide(&robots, txt, "/a") == -1);
    assertf(rb_decide(&robots, txt, "/ab") == 0);
    assertf(rb_decide(&robots, txt, "/a/b") == 0);
  }

  /* Several '*' pieces match left to right, and '$' pins the last piece. */
  {
    const char *txt = "User-agent: *\nDisallow: /a*b*c$\nDisallow: /x*y*\n";

    assertf(rb_decide(&robots, txt, "/a1b2c") == -1);
    assertf(rb_decide(&robots, txt, "/abc") == -1);
    assertf(rb_decide(&robots, txt, "/a1b2c3") == 0);
    assertf(rb_decide(&robots, txt, "/acb") == 0);
    assertf(rb_decide(&robots, txt, "/xyy") == -1);
    assertf(rb_decide(&robots, txt, "/yx") == 0);
  }

  /* Pieces must not overlap, '$' pins the end, '**' is one '*', and a '$' that
     is not last is a plain character. */
  {
    const char *t1 = "User-agent: *\nDisallow: /a*ab$\n";
    const char *t2 = "User-agent: *\nDisallow: /a*b$\n";
    const char *t3 = "User-agent: *\nDisallow: /a*b*c$\n";
    const char *t4 = "User-agent: *\nDisallow: /a**b\n";
    const char *t5 = "User-agent: *\nDisallow: /a$b\n";

    assertf(rb_decide(&robots, t1, "/ab") == 0);
    assertf(rb_decide(&robots, t1, "/aab") == -1);
    assertf(rb_decide(&robots, t2, "/abb") == -1);
    assertf(rb_decide(&robots, t3, "/abcbc") == -1);
    assertf(rb_decide(&robots, t4, "/axb") == -1);
    assertf(rb_decide(&robots, t4, "/ab") == -1);
    assertf(rb_decide(&robots, t4, "/a") == 0);
    assertf(rb_decide(&robots, t5, "/a$b") == -1);
    assertf(rb_decide(&robots, t5, "/a") == 0);
  }

  /* Hostile backtracking rules still decide. The longest
     matching rule wins, so a hostile rule is what answers each path. */
  {
    const size_t capa = 450000;
    char *txt = (char *) malloct(capa);
    char path[1024], path2[1024];
    size_t n;
    int i;

    assertf(txt != NULL);
    n = (size_t) snprintf(txt, capa, "User-agent: *\nDisallow: /\n");
    for (i = 0; i < 800; i++) {
      n += (size_t) snprintf(txt + n, capa - n, "Disallow: /*");
      memset(txt + n, 'a', 500);
      n += 500;
      n += (size_t) snprintf(txt + n, capa - n, "%03db\n", i);
    }
    /* Longer than every rule above, so it wins only if it matches. */
    n += (size_t) snprintf(txt + n, capa - n, "Allow: /*");
    memset(txt + n, 'a', 600);
    n += 600;
    (void) snprintf(txt + n, capa - n, "c\n");
    path[0] = '/';
    memset(path + 1, 'a', 900);
    path[901] = '\0';
    memcpy(path2, path, 902);
    path2[901] = 'c';
    path2[902] = '\0';
    for (i = 0; i < 20; i++) {
      assertf(rb_decide(&robots, txt, path) == -1); /* only Disallow: / */
      assertf(rb_decide(&robots, txt, path2) == 0); /* Allow wins */
    }
    freet(txt);
  }

  /* The httrack-specific group replaces the generic '*' group entirely. */
  {
    const char *txt = "User-agent: *\nDisallow: /everyone\n"
                      "User-agent: httrack\nDisallow: /\n";

    assertf(rb_decide(&robots, txt, "/anything") == -1);
  }

  /* The httrack group replaces the generic one instead of adding to it. */
  {
    const char *txt = "User-agent: *\nDisallow: /x\n"
                      "User-agent: httrack\nDisallow: /y\n";

    assertf(rb_decide(&robots, txt, "/x") == 0);
    assertf(rb_decide(&robots, txt, "/y") == -1);
  }

  /* RFC 9309 2.2.1: a user-agent line following a rule opens a new group, so
     the generic group written after ours is a fallback we no longer take. */
  {
    const char *txt = "User-agent: httrack\nDisallow: /secret\n\n"
                      "User-agent: *\nDisallow: /public\n";

    assertf(rb_decide(&robots, txt, "/secret") == -1);
    assertf(rb_decide(&robots, txt, "/public") == 0);

    /* the blank line is not what ends the group */
    txt = "User-agent: httrack\nDisallow: /secret\n"
          "User-agent: *\nDisallow: /public\n";
    assertf(rb_decide(&robots, txt, "/secret") == -1);
    assertf(rb_decide(&robots, txt, "/public") == 0);
  }

  /* Consecutive user-agent lines name one group, whichever comes first. */
  {
    assertf(rb_decide(&robots,
                      "User-agent: httrack\nUser-agent: *\n"
                      "Disallow: /x\n",
                      "/x") == -1);
    assertf(rb_decide(&robots,
                      "User-agent: httrack\nUser-agent: Googlebot\n"
                      "Disallow: /x\n",
                      "/x") == -1);
    assertf(rb_decide(&robots,
                      "User-agent: Googlebot\nUser-agent: httrack\n"
                      "Disallow: /x\n",
                      "/x") == -1);
    /* a blank line does not end the list either */
    assertf(rb_decide(&robots,
                      "User-agent: httrack\n\nUser-agent: *\n"
                      "Disallow: /x\n",
                      "/x") == -1);
  }

  /* A group naming somebody else stays somebody else's. */
  {
    const char *txt = "User-agent: Googlebot\nDisallow: /y\n\n"
                      "User-agent: httrack\nDisallow: /x\n";

    assertf(rb_decide(&robots, txt, "/y") == 0);
    assertf(rb_decide(&robots, txt, "/x") == -1);
  }

  /* Two groups naming us are combined, and the generic one between them is
     still skipped. */
  {
    const char *txt = "User-agent: httrack\nDisallow: /a\n\n"
                      "User-agent: winhttrack\nDisallow: /b\n";

    assertf(rb_decide(&robots, txt, "/a") == -1);
    assertf(rb_decide(&robots, txt, "/b") == -1);

    txt = "User-agent: httrack\nDisallow: /a\n"
          "User-agent: *\nDisallow: /generic\n"
          "User-agent: httrack\nDisallow: /b\n";
    assertf(rb_decide(&robots, txt, "/a") == -1);
    assertf(rb_decide(&robots, txt, "/b") == -1);
    assertf(rb_decide(&robots, txt, "/generic") == 0);
  }

  /* With no group naming us, every generic group still counts. */
  {
    const char *txt = "User-agent: *\nDisallow: /a\n\n"
                      "User-agent: *\nDisallow: /b\n";

    assertf(rb_decide(&robots, txt, "/a") == -1);
    assertf(rb_decide(&robots, txt, "/b") == -1);

    txt = "User-agent: *\nDisallow: /a\n"
          "User-agent: Googlebot\nDisallow: /b\n"
          "User-agent: *\nDisallow: /c\n";
    assertf(rb_decide(&robots, txt, "/a") == -1);
    assertf(rb_decide(&robots, txt, "/b") == 0);
    assertf(rb_decide(&robots, txt, "/c") == -1);
  }

  /* No rules: everything is allowed. */
  assertf(rb_decide(&robots, "User-agent: *\nDisallow:\n", "/x") == 0);

  /* #1286: rules up to the RFC 9309 floor survive, and only the tail drops. */
  {
    char *txt = rb_bulk(8192); /* past the old cap, well under the new one */

    assertf(rb_decide(&robots, txt, "/pad00000/x") == -1);
    assertf(rb_decide(&robots, txt, "/pad00000/open/x") == 0); /* Allow wins */
    assertf(rb_decide(&robots, txt, "/secret/x") == -1);
    freet(txt);

    txt = rb_bulk(HTS_ROBOTS_MAX_TOKEN_SIZE - 1024); /* just under the cap */
    assertf(rb_decide(&robots, txt, "/pad00000/x") == -1);
    assertf(rb_decide(&robots, txt, "/pad00000/open/x") == 0);
    assertf(rb_decide(&robots, txt, "/secret/x") == -1);
    freet(txt);

    /* Past it the tail is lost, which robots_parse reports through the log. */
    txt = rb_bulk(HTS_ROBOTS_MAX_TOKEN_SIZE + 4096);
    assertf(rb_decide(&robots, txt, "/pad00000/x") == -1);
    assertf(rb_decide(&robots, txt, "/pad00000/open/x") == -1);
    assertf(rb_decide(&robots, txt, "/secret/x") == 0);
    freet(txt);
  }

  /* A rule costs marker + pattern + LF, the accounting tests/309 computes. */
  {
    const char *const txt = "User-agent: *\nDisallow: /pad00000/\n";
    robots_wizard rb;

    memset(&rb, 0, sizeof(rb));
    robots_parse(NULL, &rb, "h.test", hts_span_of(txt), hts_buf_none(),
                 HTS_TRUE, hts_buf_none());
    assertf(rb.next != NULL && rb.next->token != NULL);
    assertf(strlen(rb.next->token) == strlen("/pad00000/") + 2);
    checkrobots_free(&rb);
  }

  /* A rule cut by the line buffer is a prefix. A Disallow keeps it, because
     it only forbids more, and an Allow drops it. */
  {
    char BIGSTK txt[HTS_ROBOTS_LINE_SIZE * 3];
    char BIGSTK path[HTS_ROBOTS_LINE_SIZE * 2];

    memset(path, 'a', sizeof(path));
    path[0] = '/';
    path[HTS_ROBOTS_LINE_SIZE + 200] = '\0';

    snprintf(txt, sizeof(txt), "User-agent: *\nDisallow: %s\n", path);
    assertf(rb_decide(&robots, txt, path) == -1);

    snprintf(txt, sizeof(txt), "User-agent: *\nDisallow: /a\nAllow: %s\n",
             path);
    assertf(rb_decide(&robots, txt, path) == -1);

    /* The longest whole line keeps this Allow, and one byte more drops it. */
    path[HTS_ROBOTS_LINE_SIZE - 2 - strlen("Allow: ")] = '\0';
    snprintf(txt, sizeof(txt), "User-agent: *\nDisallow: /a\nAllow: %s\n",
             path);
    assertf(rb_decide(&robots, txt, path) == 0);

    path[HTS_ROBOTS_LINE_SIZE - 2 - strlen("Allow: ")] = 'a';
    path[HTS_ROBOTS_LINE_SIZE - 1 - strlen("Allow: ")] = '\0';
    snprintf(txt, sizeof(txt), "User-agent: *\nDisallow: /a\nAllow: %s\n",
             path);
    assertf(rb_decide(&robots, txt, path) == -1);
  }

  /* #1294: an over-long Disallow must not hand its own tail back as a rule. */
  {
    /* one past the HTS_ROBOTS_LINE_SIZE - 2 bytes the old read kept */
    const size_t resume = HTS_ROBOTS_LINE_SIZE - 1;
    char BIGSTK txt[HTS_ROBOTS_LINE_SIZE * 3];
    size_t head = (size_t) snprintf(
        txt, sizeof(txt), "User-agent: *\nDisallow: /open/\nDisallow: ");
    const size_t line = head - strlen("Disallow: ");

    memset(txt + head, 'a', line + resume - head);
    head = line + resume;
    head += (size_t) snprintf(txt + head, sizeof(txt) - head,
                              "Allow: /open/\nDisallow: /next/\n");
    assertf(head < sizeof(txt));
    assertf(rb_decide(&robots, txt, "/open/x") == -1);
    /* the line after the cut one is still a rule: consuming it whole must not
       become discarding the rest of the file */
    assertf(rb_decide(&robots, txt, "/next/x") == -1);

    /* control: the same rule on its own line is honoured */
    assertf(rb_decide(&robots,
                      "User-agent: *\nDisallow: /open/\nAllow: /open/\n",
                      "/open/x") == 0);
  }

  {
    /* the body stops at its span length and info at its buffer size */
    const char *const txt = "User-agent: *\nDisallow: /ab\nDisallow: /cd\n"
                            "Disallow: /p*q\nDisallow: /xy";
    char info[13];
    robots_wizard rb;

    memset(&rb, 0, sizeof(rb));
    robots_parse(NULL, &rb, "h.test", hts_span_at(txt, strlen(txt) - 1),
                 HTS_BUF(info), HTS_TRUE, hts_buf_none());
    assertf(strcmp(info, "/ab, /cd, /x") == 0);
    assertf(checkrobots(&rb, "h.test", "/xz") == -1);
    assertf(checkrobots(&rb, "h.test", "/pzq") == -1);
    checkrobots_free(&rb);
  }

  {
    /* a stored rule longer than checkrobots() reads: the cut Disallow still
       blocks, and the cut Allow does not reopen it */
    char *tok = malloct(2 * HTS_ROBOTS_LINE_SIZE + 16);
    char *path = malloct(HTS_ROBOTS_LINE_SIZE + 16);
    robots_wizard rb;

    assertf(tok != NULL && path != NULL);
    path[0] = '/';
    memset(path + 1, 'a', HTS_ROBOTS_LINE_SIZE + 8);
    path[HTS_ROBOTS_LINE_SIZE + 9] = '\0';
    memset(&rb, 0, sizeof(rb));
    snprintf(tok, 2 * HTS_ROBOTS_LINE_SIZE + 16, "D%s\n", path);
    assertf(checkrobots_set(&rb, "h.test", tok));
    assertf(checkrobots(&rb, "h.test", path) == -1);
    snprintf(tok, 2 * HTS_ROBOTS_LINE_SIZE + 16, "D/\nA%s\n", path);
    assertf(checkrobots_set(&rb, "h.test", tok));
    assertf(checkrobots(&rb, "h.test", path) == -1);
    checkrobots_free(&rb);
    freet(tok);
    freet(path);
  }

  checkrobots_free(&robots);
  printf("robots self-test OK\n");
  return 0;
}

/* Collect the URLs a sitemap scan hands out. */
typedef struct sm_collect {
  int n;
  char url[8][HTS_URLMAXSIZE];
} sm_collect;

static hts_boolean sm_take(void *arg, const char *url) {
  sm_collect *const c = (sm_collect *) arg;

  if (c->n < (int) (sizeof(c->url) / sizeof(c->url[0])))
    strcpybuff(c->url[c->n], url);
  c->n++;
  return HTS_TRUE;
}

/* Scan `doc` off a heap buffer with no NUL terminator, so a read past the
   declared size is an ASan error rather than a silent pass. */
static int sm_scan(const char *doc, int maxurls, hts_boolean *is_index,
                   sm_collect *out) {
  const size_t len = strlen(doc);
  char *raw = malloct(len);
  int n;

  memset(out, 0, sizeof(*out));
  assertf(raw != NULL);
  memcpy(raw, doc, len);
  n = hts_sitemap_scan(hts_span_at(raw, len), maxurls, is_index, sm_take, out);
  freet(raw);
  return n;
}

static int st_sitemap(httrackp *opt, int argc, char **argv) {
  sm_collect c;
  hts_boolean idx;

  /* A urlset yields its <loc> URLs, in order, unescaped. */
  assertf(sm_scan("<?xml version=\"1.0\"?><urlset>"
                  "<url><loc>http://h.test/a.html</loc></url>"
                  "<url><loc>  https://h.test/b?x=1&amp;y=2\n  </loc></url>"
                  "</urlset>",
                  100, &idx, &c) == 2);
  assertf(!idx);
  assertf(strcmp(c.url[0], "http://h.test/a.html") == 0);
  assertf(strcmp(c.url[1], "https://h.test/b?x=1&y=2") == 0);

  /* A sitemapindex is flagged: its URLs are child sitemaps, not pages. */
  assertf(sm_scan("<sitemapindex><sitemap><loc>http://h.test/s2.xml.gz</loc>"
                  "</sitemap></sitemapindex>",
                  100, &idx, &c) == 1);
  assertf(idx);
  /* A root name that ends the document still counts, but a truncated one does
     not. */
  assertf(sm_scan("<sitemapindex", 100, &idx, &c) == 0 && idx);
  assertf(sm_scan("<sitemapinde", 100, &idx, &c) == 0 && !idx);

  /* Root element decides even when the other name appears later as text. */
  assertf(sm_scan("<urlset><url><loc>http://h.test/a</loc></url>"
                  "<!-- sitemapindex --></urlset>",
                  100, &idx, &c) == 1);
  assertf(!idx);

  /* Numeric character references, decimal and hex, decode to ASCII. */
  assertf(sm_scan("<urlset><loc>http://h.test/a&#63;b&#x3D;c</loc></urlset>",
                  100, &idx, &c) == 1);
  assertf(strcmp(c.url[0], "http://h.test/a?b=c") == 0);

  /* A reference to a control byte drops the URL, but &#0; stays verbatim. */
  assertf(sm_scan("<urlset><loc>http://h.test/a&#10;b</loc></urlset>", 100,
                  &idx, &c) == 0);
  assertf(sm_scan("<urlset><loc>http://h.test/a&#9;b</loc></urlset>", 100, &idx,
                  &c) == 0);
  assertf(sm_scan("<urlset><loc>http://h.test/a&#0;b</loc></urlset>", 100, &idx,
                  &c) == 1);
  assertf(strcmp(c.url[0], "http://h.test/a&#0;b") == 0);

  /* A comment naming the other root element must not flip the verdict. */
  assertf(sm_scan("<!-- <sitemapindex> --><urlset><url>"
                  "<loc>http://h.test/p</loc></url></urlset>",
                  100, &idx, &c) == 1);
  assertf(!idx);
  assertf(sm_scan("<?xml version=\"1.0\"?><!-- <urlset> -->"
                  "<sitemapindex><loc>http://h.test/s</loc></sitemapindex>",
                  100, &idx, &c) == 1);
  assertf(idx);

  /* <location> is not <loc>. */
  assertf(sm_scan("<urlset><location>http://h.test/a</location></urlset>", 100,
                  &idx, &c) == 0);

  /* Rejected: relative, non-http scheme, embedded space, empty. */
  assertf(sm_scan("<urlset><loc>/a.html</loc><loc>ftp://h.test/a</loc>"
                  "<loc>javascript:alert(1)</loc>"
                  "<loc>http://h.test/a b</loc><loc></loc></urlset>",
                  100, &idx, &c) == 0);

  /* The URL length bound: one under fits, exactly at it is dropped rather than
     truncated into a different URL. */
  {
    char BIGSTK doc[HTS_URLMAXSIZE * 2];
    char BIGSTK url[HTS_URLMAXSIZE + 1];
    size_t i;

    strcpybuff(url, "http://h.test/");
    for (i = strlen(url); i < HTS_URLMAXSIZE - 1; i++)
      url[i] = 'a';
    url[i] = '\0';
    snprintf(doc, sizeof(doc), "<urlset><loc>%s</loc></urlset>", url);
    assertf(sm_scan(doc, 100, &idx, &c) == 1);

    url[i] = 'a';
    url[i + 1] = '\0';
    snprintf(doc, sizeof(doc), "<urlset><loc>%s</loc></urlset>", url);
    assertf(sm_scan(doc, 100, &idx, &c) == 0);
  }

  /* The URL cap stops the scan. */
  assertf(sm_scan("<urlset><loc>http://h.test/1</loc><loc>http://h.test/2</loc>"
                  "<loc>http://h.test/3</loc></urlset>",
                  2, &idx, &c) == 2);

  /* The per-document cap at the value the engine actually uses. */
  {
    const int many = HTS_SITEMAP_MAX_URLS_DOC + 10;
    const size_t cap = (size_t) many * 40 + 32;
    char *big = malloct(cap);
    size_t off;
    int i;

    assertf(big != NULL);
    off = (size_t) snprintf(big, cap, "<urlset>");
    assertf(off < cap);
    for (i = 0; i < many; i++) {
      const int len =
          snprintf(big + off, cap - off, "<loc>http://h.test/%d</loc>", i);

      assertf(len > 0 && (size_t) len < cap - off);
      off += (size_t) len;
    }
    memset(&c, 0, sizeof(c));
    assertf(hts_sitemap_scan(hts_span_at(big, off), HTS_SITEMAP_MAX_URLS_DOC,
                             &idx, sm_take, &c) == HTS_SITEMAP_MAX_URLS_DOC);
    /* The handler count, not just the return: a call site hardcoding a smaller
       cap would still return its own argument. */
    assertf(c.n == HTS_SITEMAP_MAX_URLS_DOC);
    freet(big);
  }

  /* Deflate tops out near 1032:1, so neither the 4096:1 budget nor the 64 MiB
     cap binds and this tests only the decompression path. */
  {
    const char *const one = "<url><loc>http://h.test/bomb</loc></url>";
    const size_t reps = 40000;
    size_t xlen = 8 + reps * strlen(one) + 10, i;
    char *x = malloct(xlen + 1);
    uLongf zlen;
    char *z;
    z_stream zs;

    assertf(x != NULL);
    {
      size_t w = (size_t) snprintf(x, xlen, "<urlset>");
      int len;

      assertf(w < xlen);
      for (i = 0; i < reps; i++) {
        len = snprintf(x + w, xlen - w, "%s", one);
        assertf(len > 0 && (size_t) len < xlen - w);
        w += (size_t) len;
      }
      len = snprintf(x + w, xlen - w, "</urlset>");
      assertf(len > 0 && (size_t) len < xlen - w);
      w += (size_t) len;
      xlen = w;
    }
    zlen = compressBound((uLong) xlen) + 32;
    z = malloct((size_t) zlen);
    assertf(z != NULL);
    memset(&zs, 0, sizeof(zs));
    assertf(deflateInit2(&zs, 9, Z_DEFLATED, 16 + MAX_WBITS, 8,
                         Z_DEFAULT_STRATEGY) == Z_OK);
    zs.next_in = (const Bytef *) x;
    zs.avail_in = (uInt) xlen;
    zs.next_out = (Bytef *) z;
    zs.avail_out = (uInt) zlen;
    assertf(deflate(&zs, Z_FINISH) == Z_STREAM_END);
    zlen = (uLongf) zs.total_out;
    deflateEnd(&zs);
    /* it passes the 4096:1 budget's 1 MiB floor and stays under 64 MiB */
    assertf(xlen > 1024 * 1024 && (size_t) zlen < xlen / 100);
    memset(&c, 0, sizeof(c));
    assertf(hts_sitemap_scan(hts_span_at(z, (size_t) zlen), 10, &idx, sm_take,
                             &c) == 10);
    assertf(strcmp(c.url[0], "http://h.test/bomb") == 0);
    freet(z);
    freet(x);
  }

  /* An unterminated <loc> at end of buffer must not read past it. */
  assertf(sm_scan("<urlset><loc>http://h.test/a", 100, &idx, &c) == 0);
  assertf(sm_scan("<urlset><lo", 100, &idx, &c) == 0);

  /* A gzip-framed document is decompressed before scanning. */
  {
    const char *const xml =
        "<urlset><url><loc>http://h.test/gz.html</loc></url></urlset>";
    uLongf zlen = compressBound((uLong) strlen(xml)) + 32;
    char *z = malloct((size_t) zlen);
    z_stream zs;

    assertf(z != NULL);
    memset(&zs, 0, sizeof(zs));
    assertf(deflateInit2(&zs, 9, Z_DEFLATED, 16 + MAX_WBITS, 8,
                         Z_DEFAULT_STRATEGY) == Z_OK);
    zs.next_in = (const Bytef *) xml;
    zs.avail_in = (uInt) strlen(xml);
    zs.next_out = (Bytef *) z;
    zs.avail_out = (uInt) zlen;
    assertf(deflate(&zs, Z_FINISH) == Z_STREAM_END);
    zlen = (uLongf) zs.total_out;
    deflateEnd(&zs);

    memset(&c, 0, sizeof(c));
    assertf(hts_sitemap_scan(hts_span_at(z, (size_t) zlen), 100, &idx, sm_take,
                             &c) == 1);
    assertf(strcmp(c.url[0], "http://h.test/gz.html") == 0);

    /* Truncated gzip: refused, not scanned as plain text. */
    memset(&c, 0, sizeof(c));
    assertf(hts_sitemap_scan(hts_span_at(z, 4), 100, &idx, sm_take, &c) == -1);

    /* A gzip cut right after the "<" that ends the URL still yields the URL. */
    {
      char out[128];
      size_t cut = 0;

      memset(&zs, 0, sizeof(zs));
      assertf(inflateInit2(&zs, 16 + MAX_WBITS) == Z_OK);
      zs.next_out = (Bytef *) out;
      zs.avail_out = sizeof(out) - 1;
      while (cut < (size_t) zlen &&
             hts_memstr(hts_span_at(out, sizeof(out) - 1 - zs.avail_out),
                        hts_span_of("html<")) == NULL) {
        zs.next_in = (const Bytef *) z + cut++;
        zs.avail_in = 1;
        (void) inflate(&zs, Z_SYNC_FLUSH);
      }
      inflateEnd(&zs);
      assertf(cut < (size_t) zlen);
      memset(&c, 0, sizeof(c));
      assertf(hts_sitemap_scan(hts_span_at(z, cut), 100, &idx, sm_take, &c) ==
              1);
      assertf(strcmp(c.url[0], "http://h.test/gz.html") == 0);
    }
    freet(z);
  }

  /* robots_parse collects Sitemap: records in any case and any group. */
  {
    const char *const txt = "User-agent: *\nDisallow: /x\n"
                            "SITEMAP:  http://h.test/s1.xml  # first\n"
                            "Sitemapper: http://h.test/no.xml\n"
                            "Sitemap:\thttps://h.test/s2.xml\n";
    char maps[45]; /* the smallest size that keeps both URLs */
    robots_wizard rb;

    memset(&rb, 0, sizeof(rb));
    robots_parse(NULL, &rb, "h.test", hts_span_of(txt), hts_buf_none(),
                 HTS_TRUE, HTS_BUF(maps));
    assertf(strcmp(maps, "http://h.test/s1.xml\nhttps://h.test/s2.xml\n") == 0);
    assertf(checkrobots(&rb, "h.test", "/x") == -1);
    checkrobots_free(&rb);
  }

  printf("sitemap self-test OK\n");
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_parse[] = {
    {"linkdir", "",
     "a quoted directory string is a link only with a second segment, or a "
     "fragment or query opening right after the path",
     st_linkdir},
    {"dirtylink", "[dump]",
     "is a quoted string a link? sweeps the parser's alphabet against a model, "
     "or dumps its verdicts",
     st_dirtylink},
    {"jsscan", "[dump]",
     "does a script statement hand a URL to .src, .location, .open, url() and "
     "friends? sweeps the shapes against a model",
     st_jsscan},
    {"jsstates", "",
     "the script automaton per byte: a quote in a regex or a template literal "
     "opens no string, and a division stays one",
     st_jsstates},
    {"srcset", "",
     "where does a srcset descriptor end, and the next candidate start? "
     "whitespace or a stray quote ends an unquoted value",
     st_srcset},
    {"jsimport", "",
     "is a quoted string the operand of a dynamic import(), whose base is the "
     "script and not the page?",
     st_jsimport},
    {"tagattr", "",
     "may the dirty parser read this in-tag quoted value? resolves the owning "
     "attribute and refuses the names that carry no link",
     st_tagattr},
    {"attrkind", "[name...]",
     "which link attribute is written here? each row matches its own name "
     "only; prints the kind of each name given",
     st_attrkind},
    {"sink", "",
     "the parser's output writers: escaping per script state, and nothing "
     "buffered for a page not saved as HTML",
     st_sink},
    {"attrwalk", "",
     "where does each attribute of a tag start, as a browser splits it? a name "
     "inside a quoted value starts none",
     st_attrwalk},
    {"sink-crawl", "<min-limit> <reply-bytes> <url> <dir> [word]...",
     "mirror url with a lowered rewritten-page cap, and an optional "
     "postprocess reply",
     st_sinkcrawl},
    {"statstick", "",
     "engine_stats_tick throttle: a full engine_stats() every "
     "HTS_STATS_TICK calls, the counter resets on each",
     st_statstick},
    {"robots", "", "robots.txt RFC 9309 Allow/Disallow precedence self-test",
     st_robots},
    {"sitemap", "",
     "sitemap <loc> extraction, caps and robots.txt Sitemap:", st_sitemap},
    {NULL, NULL, NULL, NULL},
};
