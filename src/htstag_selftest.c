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
/* File: htstag_selftest.c subroutines:                         */
/*       self-tests for the tag reader (htstag.c)               */
/* ------------------------------------------------------------ */

/* A case file holds one case per line: the escaped input, a TAB, then its
   tokens as tools/tag-read-diff.py prints them from the oracle. Lines
   starting with '#' are comments. */

#include "htsselftest_int.h"

#include "htstag.h"

/* Element bodies the mirror reads as text: RCDATA, RAWTEXT and script. Not
   noscript, noframes and noembed, whose fallback links a mirror wants. */
static const char *const tag_text_bodies[] = {
    "title", "textarea", "style", "xmp", "iframe", "script", NULL};

static void dump_num(String *out, const char *prefix, size_t n) {
  char num[32];

  (void) !snprintf(num, sizeof(num), "%s%lu", prefix, (unsigned long) n);
  StringMemcat(*out, num, strlen(num));
}

static void dump_span(String *out, const char *prefix, const char *base,
                      hts_span s) {
  dump_num(out, prefix, (size_t) (s.p - base));
  dump_num(out, "-", (size_t) (s.p - base) + s.len);
}

static void dump_tag(String *out, const char *base, const hts_tag *tag) {
  static const char *const kinds[] = {"S", "E", "C", "D"};

  if (StringNotEmpty(*out))
    StringMemcat(*out, "; ", 2);
  dump_span(out, kinds[tag->kind], base, tag->all);
  if (tag->kind == HTS_TAG_START || tag->kind == HTS_TAG_END)
    dump_span(out, " n", base, tag->name);
  if (tag->self_closing)
    StringMemcat(*out, " /", 2);
  if (tag->cut)
    StringMemcat(*out, " cut", 4);
  if (tag->kind == HTS_TAG_START) {
    hts_span rest = tag->attrs;
    hts_tag_attr at;

    while (hts_tag_attr_next(&rest, tag->syntax, &at)) {
      static const char *const quotes[] = {NULL, "=", "=\"", "='"};

      dump_span(out, " @", base, at.name);
      if (at.quote != HTS_TAG_NO_VALUE)
        dump_span(out, quotes[at.quote], base, at.value);
    }
  }
}

/* Print the tokens of in as a mirror reads a page: a comment with no end
   closes at its first '>', and a cut start tag is kept. */
static void tag_dump(hts_span in, String *out) {
  const char *const end = in.p + in.len;
  const char *p = in.p;

  StringClear(*out);
  while (p < end) {
    const char *const lt = (const char *) memchr(p, '<', (size_t) (end - p));
    hts_tag tag;

    if (lt == NULL)
      break;
    if (!hts_tag_read(hts_span_between(lt, end), HTS_TAG_HTML, &tag)) {
      p = lt + 1;
      continue;
    }
    if (tag.kind == HTS_TAG_COMMENT && tag.cut) {
      const char *const gt =
          (const char *) memchr(lt + 4, '>', (size_t) (end - lt - 4));

      if (gt != NULL) {
        tag.all = hts_span_between(lt, gt + 1);
        tag.cut = HTS_FALSE;
      }
    }
    dump_tag(out, in.p, &tag);
    p = tag.all.p + tag.all.len;
    if (tag.kind == HTS_TAG_START && !tag.cut) {
      const hts_span body = hts_span_between(p, end);
      size_t i;

      if (hts_tag_is(&tag, "plaintext"))
        break;
      for (i = 0; tag_text_bodies[i] != NULL; i++) {
        if (hts_tag_is(&tag, tag_text_bodies[i])) {
          const size_t off = hts_tag_body_end(body, tag.name);

          if (off == body.len)
            return;
          p += off;
          break;
        }
      }
    }
  }
}

static int hex_digit(char c) {
  static const char digits[] = "0123456789abcdef";
  const char *const at = c != '\0' ? strchr(digits, hts_tolower(c)) : NULL;

  return at != NULL ? (int) (at - digits) : -1;
}

/* Decode the escaped line into an exact-size block, so ASan sees a read past
   its end. NULL on a bad escape. */
static char *tag_unescape(hts_span line, size_t *len) {
  char *buf = malloct(line.len + 1);
  size_t i, n = 0;
  char *copy;

  for (i = 0; i < line.len; i++) {
    char c = line.p[i];

    if (c == '\\') {
      static const char from[] = "tnrfv0\\";
      static const char to[] = "\t\n\r\f\v\0\\";
      const char *const at = ++i < line.len ? strchr(from, line.p[i]) : NULL;

      if (at != NULL && *at != '\0') {
        c = to[at - from];
      } else if (i < line.len && line.p[i] == 'x' && line.len - i > 2 &&
                 hex_digit(line.p[i + 1]) >= 0 &&
                 hex_digit(line.p[i + 2]) >= 0) {
        c = (char) (hex_digit(line.p[i + 1]) * 16 + hex_digit(line.p[i + 2]));
        i += 2;
      } else {
        freet(buf);
        return NULL;
      }
    }
    buf[n++] = c;
  }
  copy = malloct(n != 0 ? n : 1);
  memcpy(copy, buf, n);
  freet(buf);
  *len = n;
  return copy;
}

/* Read the whole file into a NUL-terminated block. */
static char *tag_slurp(const char *path, size_t *size) {
  FILE *const fp = fopen(path, "rb");
  String data = STRING_EMPTY;
  char chunk[8192];
  size_t got;

  if (fp == NULL) {
    printf("FAIL cannot open %s\n", path);
    return NULL;
  }
  while ((got = fread(chunk, 1, sizeof(chunk), fp)) != 0)
    StringMemcat(data, chunk, got);
  fclose(fp);
  if (StringLength(data) == 0) {
    printf("FAIL %s is empty\n", path);
    return NULL;
  }
  *size = StringLength(data);
  return StringAcquire(&data);
}

/* The API checks a dump cannot show. */
static int tag_api_checks(void) {
  static const char page[] = "<A Href=1 HREF='2' x>";
  hts_tag tag;
  hts_tag_attr at;
  int errors = 0;

  if (!hts_tag_read(hts_span_of(page), HTS_TAG_HTML, &tag) ||
      !hts_tag_is(&tag, "a") || hts_tag_is(&tag, "ab") ||
      !hts_tag_find(&tag, "href", &at) || at.value.p != page + 8 ||
      !hts_tag_find(&tag, "X", &at) || at.quote != HTS_TAG_NO_VALUE ||
      hts_tag_find(&tag, "hre", &at)) {
    printf("FAIL find: case, first wins, whole name\n");
    errors++;
  }
  if (!hts_tag_read(hts_span_of("</a href=x>"), HTS_TAG_HTML, &tag) ||
      tag.kind != HTS_TAG_END || !hts_tag_is(&tag, "a") ||
      hts_tag_find(&tag, "href", &at)) {
    printf("FAIL end tag\n");
    errors++;
  }
  if (!hts_tag_read(hts_span_of("<ab>"), HTS_TAG_HTML, &tag) ||
      hts_tag_is(&tag, "a") || hts_tag_is(&tag, "abc")) {
    printf("FAIL is: whole name\n");
    errors++;
  }
  if (hts_tag_read(hts_span_at(page, 1), HTS_TAG_HTML, &tag) ||
      hts_tag_read(hts_span_at(page + 1, 3), HTS_TAG_HTML, &tag) ||
      hts_tag_read(hts_span_at(NULL, 0), HTS_TAG_HTML, &tag)) {
    printf("FAIL a lone '<', or no '<', is a tag\n");
    errors++;
  }
  if (hts_tag_body_end(hts_span_of("x</TITLE >"), hts_span_of("title")) != 1 ||
      hts_tag_body_end(hts_span_of("x</title"), hts_span_of("title")) != 8 ||
      hts_tag_body_end(hts_span_of("<!--<script></script>--></script>"),
                       hts_span_of("script")) != 24) {
    printf("FAIL body end\n");
    errors++;
  }
  return errors;
}

/* -#test=tag-read <cases>: compare the reader with every case of the file. */
static int st_tag_read(httrackp *opt, int argc, char **argv) {
  size_t size, cases = 0, lineno = 0;
  char *data = tag_slurp(argv[0], &size);
  hts_span rest = hts_span_at(data, size), line;
  String got = STRING_EMPTY;
  int errors;

  if (data == NULL)
    return 1;
  errors = tag_api_checks();
  while (hts_span_next_in(&rest, '\n', &line)) {
    hts_span input, want;
    char *copy;
    size_t len;

    lineno++;
    if (line.len == 0 || line.p[0] == '#')
      continue;
    if (!hts_span_split(line, '\t', &input, &want) ||
        (copy = tag_unescape(input, &len)) == NULL) {
      printf("FAIL line %lu: not INPUT<TAB>TOKENS\n", (unsigned long) lineno);
      errors++;
      continue;
    }
    tag_dump(hts_span_at(copy, len), &got);
    if (!hts_span_eq(hts_span_at(StringBuff(got), StringLength(got)), want)) {
      printf("FAIL line %lu: %.*s\n  want %.*s\n  got  %s\n",
             (unsigned long) lineno, (int) input.len, input.p, (int) want.len,
             want.p, StringBuff(got));
      errors++;
    }
    freet(copy);
    cases++;
  }
  StringFree(got);
  freet(data);
  printf("tag-read: %lu cases, %d failed\n", (unsigned long) cases, errors);
  return errors == 0 ? 0 : 1;
}

/* -#test=tag-dump <inputs>: print the tokens of each escaped input line. */
static int st_tag_dump(httrackp *opt, int argc, char **argv) {
  size_t size;
  char *data = tag_slurp(argv[0], &size);
  hts_span rest = hts_span_at(data, size), line;
  String got = STRING_EMPTY;
  int errors = 0;

  if (data == NULL)
    return 1;
  while (hts_span_next_in(&rest, '\n', &line)) {
    size_t len;
    char *copy = tag_unescape(line, &len);

    if (copy == NULL) {
      printf("FAIL bad escape\n");
      errors++;
      continue;
    }
    tag_dump(hts_span_at(copy, len), &got);
    printf("%s\n", StringLength(got) != 0 ? StringBuff(got) : "");
    freet(copy);
  }
  StringFree(got);
  freet(data);
  return errors == 0 ? 0 : 1;
}

const struct selftest_entry selftests_tag[] = {
    {"tag-read", "<cases>", "the tag reader against a case file", st_tag_read},
    {"tag-dump", "<inputs>", "print the tag reader's tokens for each input",
     st_tag_dump},
    {NULL, NULL, NULL, NULL},
};
