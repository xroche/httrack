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

/* -#test=tag-read reads a case file of one case per line: the escaped
   input, a TAB, then its tokens as tools/tag-read-diff.py prints them from
   the oracle. -#test=tag-html5lib reads html5lib-tests' own expectations,
   written by tools/html5lib-tag-cases.py. Lines starting with '#' are
   comments. */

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

    while (hts_tag_attr_next(&rest, &at)) {
      static const char *const quotes[] = {NULL, "=", "=\"", "='"};

      dump_span(out, " @", base, at.name);
      if (at.quote != HTS_TAG_NO_VALUE)
        dump_span(out, quotes[at.quote], base, at.value);
    }
  }
}

/* Print the tokens of in as a mirror reads a page: a comment with no end
   closes at its first '>', and a cut start tag is kept. */
static void dump_page(hts_span in, String *out) {
  const char *const end = in.p + in.len;
  hts_tag_page page = hts_tag_page_of(in);
  const char *p = in.p;

  StringClear(*out);
  while (p < end) {
    const char *const lt = (const char *) memchr(p, '<', (size_t) (end - p));
    hts_tag tag;

    if (lt == NULL)
      break;
    if (!hts_tag_read(&page, lt, &tag)) {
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
          const size_t off = hts_tag_body_end(body, tag_text_bodies[i]);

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

/* The reader's own output for the tag at the start of each input, without
   the rewrite that dump_page applies. */
static int tag_raw_checks(void) {
  static const char *const cases[][2] = {
      {"<!--abc>def", "C0-11 cut"},
      {"<!---!>", "C0-7 cut"},
      {"<!--->", "C0-6"},
      {"<!--x--!>", "C0-9"},
      {"<!-", "D0-3 cut"},
      {"<?x", "D0-3 cut"},
      {"<a x=1 y=\"2>", "S0-12 n1-2 cut @3-4=5-6"},
      {"<a x", "S0-4 n1-2 cut"},
      {"<a x=", "S0-5 n1-2 cut"},
      {"<a x=1", "S0-6 n1-2 cut"},
      {"<a x=1 ", "S0-7 n1-2 cut @3-4=5-6"},
      {"</a x", "E0-5 n2-3 cut"},
      {"<a x = >", "S0-8 n1-2 @3-4=7-7"},
      {"<a x=>", "S0-6 n1-2 @3-4=5-5"},
  };
  String got = STRING_EMPTY;
  int errors = 0;
  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const size_t len = strlen(cases[i][0]);
    char *copy = malloct(len);
    hts_tag_page page;
    hts_tag tag;

    memcpy(copy, cases[i][0], len);
    page = hts_tag_page_of(hts_span_at(copy, len));
    StringClear(got);
    if (hts_tag_read(&page, copy, &tag))
      dump_tag(&got, copy, &tag);
    /* a comment or declaration names nothing, but not with NULL */
    if (strcmp(StringBuff(got), cases[i][1]) != 0 ||
        ((tag.kind == HTS_TAG_COMMENT || tag.kind == HTS_TAG_DECL) &&
         (tag.name.p != tag.all.p + tag.all.len || tag.name.len != 0))) {
      printf("FAIL raw %s\n  want %s\n  got  %s\n", cases[i][0], cases[i][1],
             StringBuff(got));
      errors++;
    }
    freet(copy);
  }
  StringFree(got);
  return errors;
}

/* Read the tag at the start of a literal. */
static hts_boolean read_first(const char *s, hts_tag *tag) {
  hts_tag_page page = hts_tag_page_of(hts_span_of(s));

  return hts_tag_read(&page, s, tag);
}

/* The API checks a dump cannot show. */
static int tag_api_checks(void) {
  static const char page[] = "<A Href=1 HREF='2' x>";
  static const char nul[] = "<a\0b=c>";
  static const char back[] = "<!--<!---!>";
  hts_tag_page in;
  hts_tag tag;
  hts_tag_attr at;
  int errors = 0;

  if (!read_first(page, &tag) || !hts_tag_is(&tag, "a") ||
      hts_tag_is(&tag, "ab") || !hts_tag_find(&tag, "href", &at) ||
      at.value.p != page + 8 || !hts_tag_find(&tag, "X", &at) ||
      at.quote != HTS_TAG_NO_VALUE || hts_tag_find(&tag, "hre", &at)) {
    printf("FAIL find: case, first wins, whole name\n");
    errors++;
  }
  if (!read_first("</a href=x>", &tag) || tag.kind != HTS_TAG_END ||
      !hts_tag_is(&tag, "a") || hts_tag_find(&tag, "href", &at)) {
    printf("FAIL end tag\n");
    errors++;
  }
  if (!read_first("<ab>", &tag) || hts_tag_is(&tag, "a") ||
      hts_tag_is(&tag, "abc")) {
    printf("FAIL is: whole name\n");
    errors++;
  }
  if (!read_first("<!---->", &tag) || hts_tag_is(&tag, "") ||
      !read_first("<!x>", &tag) || hts_tag_is(&tag, "")) {
    printf("FAIL is: a comment or declaration is no element\n");
    errors++;
  }
  /* NUL is a blank */
  in = hts_tag_page_of(hts_span_at(nul, sizeof(nul) - 1));
  if (!hts_tag_read(&in, nul, &tag) || tag.name.len != 1 ||
      !hts_tag_find(&tag, "b", &at) || at.value.p != nul + 5) {
    printf("FAIL a NUL byte is a space\n");
    errors++;
  }
  in = hts_tag_page_of(hts_span_at(page, 1));
  if (hts_tag_read(&in, page, &tag)) {
    printf("FAIL a lone '<' is a tag\n");
    errors++;
  }
  in = hts_tag_page_of(hts_span_at(page + 1, 3));
  if (hts_tag_read(&in, page + 1, &tag)) {
    printf("FAIL text is a tag\n");
    errors++;
  }
  /* a page read out of order: the cut found at 4 says nothing about 0 */
  in = hts_tag_page_of(hts_span_of(back));
  if (!hts_tag_read(&in, back + 4, &tag) || !tag.cut ||
      !hts_tag_read(&in, back, &tag) || tag.cut || tag.all.len != 11) {
    printf("FAIL a comment read after a later cut one\n");
    errors++;
  }
  in = hts_tag_page_of(hts_span_of("xa>"));
  if (hts_tag_read(&in, in.in.p, &tag)) {
    printf("FAIL a tag with no '<'\n");
    errors++;
  }
  in = hts_tag_page_of(hts_span_at(NULL, 0));
  if (hts_tag_read(&in, NULL, &tag)) {
    printf("FAIL an empty input holds a tag\n");
    errors++;
  }
  if (hts_tag_body_end(hts_span_of("x</TITLE >"), "title") != 1 ||
      hts_tag_body_end(hts_span_of("x</title"), "title") != 8 ||
      hts_tag_body_end(hts_span_of("x</title>"), "") != 9 ||
      hts_tag_body_end(hts_span_at(NULL, 0), "title") != 0 ||
      hts_tag_body_end(hts_span_at(NULL, 0), "script") != 0 ||
      hts_tag_body_end(hts_span_of("<!--<script></script>--></script>"),
                       "script") != 24 ||
      hts_tag_body_end(hts_span_of("<!--<script></script>--></script>"),
                       "SCRIPT") != 24 ||
      hts_tag_body_end(
          hts_span_of("<!--<script></script><script></script>--></script>x"),
          "script") != 41) {
    printf("FAIL body end\n");
    errors++;
  }
  return errors;
}

/* Decode the value of v in <a v=...> into a buffer of size bytes, followed by
   poisoned bytes. FALSE when the result is not want, or a poisoned byte moved:
   want NULL means the value must not fit. */
static hts_boolean value_decodes(const char *value, size_t size,
                                 const char *want) {
  struct {
    char buf[64];
    char canary[8];
  } s;

  String tag = STRING_EMPTY;
  hts_tag t;
  hts_tag_attr at;
  hts_boolean ok;
  size_t i;

  memset(&s, 'Z', sizeof(s));
  StringCat(tag, "<a v=\"");
  StringCat(tag, value);
  StringCat(tag, "\">");
  ok = read_first(StringBuff(tag), &t) && hts_tag_find(&t, "v", &at) &&
       size <= sizeof(s.buf) &&
       hts_tag_value_decode(&at, hts_buf_at(s.buf, size)) == (want != NULL) &&
       strcmp(s.buf, want != NULL ? want : "") == 0;
  for (i = size; i < sizeof(s); i++)
    ok = ok && ((const char *) &s)[i] == 'Z';
  StringFree(tag);
  return ok;
}

/* The value decoding: its trim, its entities, and its size limit. */
static int tag_value_checks(void) {
  static const size_t sizes[] = {8, 64};
  char run[80];
  int errors = 0;
  size_t i;

  for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    const size_t n = sizes[i];
    char fits[80];

    memset(run, 'a', sizeof(run));
    run[n - 1] = '\0';
    // trimmed before the size is checked
    hts_buf_printf_clip(HTS_BUF(fits), " %s\t", run);
    if (!value_decodes(run, n, run) || !value_decodes(fits, n, run)) {
      printf("FAIL decode: %u-byte value in %u bytes\n", (unsigned) (n - 1),
             (unsigned) n);
      errors++;
    }
    run[n - 1] = 'a';
    run[n] = '\0';
    if (!value_decodes(run, n, NULL)) {
      printf("FAIL decode: %u-byte value in %u bytes\n", (unsigned) n,
             (unsigned) n);
      errors++;
    }
    run[n] = 'a';
    run[n + 1] = '\0';
    if (!value_decodes(run, n, NULL)) {
      printf("FAIL decode: %u-byte value in %u bytes\n", (unsigned) (n + 1),
             (unsigned) n);
      errors++;
    }
  }
  if (!value_decodes("&#32;x&amp;&#9;", 64, "x&") ||
      !value_decodes("", 8, "") || !value_decodes(" ", 8, "")) {
    printf("FAIL decode: entities, then a second trim\n");
    errors++;
  }
  return errors;
}

/* Is the value of v in tag text this word? */
static hts_boolean value_is(const char *text, const char *word) {
  hts_tag tag;
  hts_tag_attr at;

  return read_first(text, &tag) && hts_tag_find(&tag, "v", &at) &&
         hts_tag_value_is(&at, word);
}

/* The keyword compare of <meta http-equiv> and <meta name>. */
static int tag_keyword_checks(void) {
  int errors = 0;

  if (!value_is("<a v=Refresh>", "refresh") ||
      !value_is("<a v=' REFRESH\n'>", "refresh") ||
      !value_is("<a v=\"&#82;efresh\">", "refresh") ||
      !value_is("<a v=\"&#x20;refresh&#32;\">", "refresh")) {
    printf("FAIL keyword: a match is missed\n");
    errors++;
  }
  if (value_is("<a v=refresh;>", "refresh") ||
      value_is("<a v=refreshx>", "refresh") ||
      value_is("<a v=refres>", "refresh") || value_is("<a v>", "refresh") ||
      value_is("<a v=\"\" refresh>", "refresh") ||
      value_is("<a v=\"x\v\">", "x")) {
    printf("FAIL keyword: a near miss matches\n");
    errors++;
  }
  return errors;
}

/* Run fn over every case line of the file at argv[0]. */
static int tag_each_case(const char *path, const char *what,
                         int (*fn)(hts_span line, String *got)) {
  size_t size, cases = 0, lineno = 0, excluded = 0;
  char *data = tag_slurp(path, &size);
  hts_span rest = hts_span_at(data, size), line;
  String got = STRING_EMPTY;
  int errors = 0;

  if (data == NULL)
    return 1;
  while (hts_span_next_in(&rest, '\n', &line)) {
    lineno++;
    if (hts_span_starts_with_ci(line, hts_span_of("# excluded ")))
      excluded++;
    if (line.len == 0 || line.p[0] == '#')
      continue;
    if (fn(line, &got) != 0) {
      printf("FAIL line %lu: %.*s\n  got  %s\n", (unsigned long) lineno,
             (int) line.len, line.p, StringBuff(got));
      errors++;
    }
    cases++;
  }
  StringFree(got);
  freet(data);
  printf("%s: %lu cases, %d failed", what, (unsigned long) cases, errors);
  if (excluded != 0)
    printf(", %lu excluded", (unsigned long) excluded);
  printf("\n");
  return errors;
}

/* A line of a tag-read case file: INPUT<TAB>TOKENS. */
static int tag_read_case(hts_span line, String *got) {
  hts_span input, want;
  char *copy;
  size_t len;
  int bad;

  StringClear(*got);
  if (!hts_span_split(line, '\t', &input, &want) ||
      (copy = tag_unescape(input, &len)) == NULL) {
    StringCat(*got, "(not INPUT<TAB>TOKENS)");
    return 1;
  }
  dump_page(hts_span_at(copy, len), got);
  bad = !hts_span_eq(hts_span_at(StringBuff(*got), StringLength(*got)), want);
  freet(copy);
  return bad;
}

/* -#test=tag-read <cases>: compare the reader with every case of the file. */
static int st_tag_read(httrackp *opt, int argc, char **argv) {
  const int errors = tag_raw_checks() + tag_api_checks() + tag_value_checks() +
                     tag_keyword_checks() +
                     tag_each_case(argv[0], "tag-read", tag_read_case);

  return errors == 0 ? 0 : 1;
}

/* Append s escaped as tools/html5lib-tag-cases.py writes it. */
static void h5_bytes(String *out, hts_span s, hts_boolean lower) {
  size_t i;

  for (i = 0; i < s.len; i++) {
    static const char from[] = "\\\t\n\r\f\v";
    static const char to[] = "\\tnrfv";
    const unsigned char c = (unsigned char) s.p[i];
    const char *const at = c != '\0' ? strchr(from, c) : NULL;
    char hex[8];

    if (at != NULL) {
      StringAddchar(*out, '\\');
      StringAddchar(*out, to[at - from]);
    } else if (c == '\0') {
      StringCat(*out, "\\0");
    } else if (c < 0x20 || c >= 0x7f || c == '|') {
      (void) !snprintf(hex, sizeof(hex), "\\x%02x", c);
      StringCat(*out, hex);
    } else {
      StringAddchar(*out, lower ? (char) hts_tolower(c) : (char) c);
    }
  }
}

/* The comment text html5lib reports for a comment or bogus comment. */
static hts_span h5_comment_data(const hts_tag *tag) {
  const char *const lt = tag->all.p;
  const char *const stop = lt + tag->all.len;
  hts_span data;

  if (tag->kind == HTS_TAG_DECL) {
    /* "<?x>" keeps its '?', "<!x>" and "</3>" drop their '!' or '/' */
    data = hts_span_between(lt + (lt[1] == '?' ? 1 : 2), stop);
    return tag->cut ? data : hts_span_at(data.p, data.len - 1);
  }
  data = hts_span_between(lt + 4, stop);
  if (!tag->cut) {
    /* "<!-->" and "<!--->" are empty, else drop "-->" or "--!>" */
    if (data.len <= 2)
      return hts_span_at(data.p, 0);
    return hts_span_at(data.p,
                       data.len - (data.p[data.len - 2] == '!' ? 4 : 3));
  }
  /* 13.2.5.45-52: the input end drops a trailing "-", "--" or "--!" */
  if (data.len >= 3 && memcmp(data.p + data.len - 3, "--!", 3) == 0)
    return hts_span_at(data.p, data.len - 3);
  if (data.len >= 2 && memcmp(data.p + data.len - 2, "--", 2) == 0)
    return hts_span_at(data.p, data.len - 2);
  if (data.len >= 1 && data.p[data.len - 1] == '-')
    return hts_span_at(data.p, data.len - 1);
  return data;
}

/* Append the html5lib token for tag, if it makes one. */
static void h5_token(String *out, const hts_tag *tag) {
  const hts_span all = tag->all;

  switch (tag->kind) {
  case HTS_TAG_START:
  case HTS_TAG_END:
    /* 13.2.5.32 and others: eof-in-tag emits nothing */
    if (tag->cut)
      return;
    StringCat(*out, tag->kind == HTS_TAG_END ? "\tE|"
                    : tag->self_closing      ? "\tS/|"
                                             : "\tS|");
    h5_bytes(out, tag->name, HTS_TRUE);
    if (tag->kind == HTS_TAG_START) {
      hts_span rest = tag->attrs;
      hts_tag_attr at;

      while (hts_tag_attr_next(&rest, &at)) {
        hts_span seen = tag->attrs;
        hts_tag_attr first;

        /* the first of two attributes with one name wins */
        while (hts_tag_attr_next(&seen, &first) &&
               !hts_span_eq_ci(first.name, at.name)) {
        }
        if (first.name.p != at.name.p)
          continue;
        StringAddchar(*out, '|');
        h5_bytes(out, at.name, HTS_TRUE);
        StringAddchar(*out, '|');
        h5_bytes(out, at.value, HTS_FALSE);
      }
    }
    return;
  case HTS_TAG_DECL:
    /* "</>" is dropped. "<?" then a letter or the input end is a processing
       instruction, of which only the extent is compared, and which the input
       end drops. */
    if (!tag->cut && all.len == 3 && all.p[1] == '/' && all.p[2] == '>')
      return;
    if (all.p[1] == '?' &&
        (all.len == 2 || hts_isalpha((unsigned char) all.p[2]))) {
      if (!tag->cut)
        StringCat(*out, "\tP");
      return;
    }
    if (all.len >= 9 && all.p[1] == '!' &&
        hts_span_eq_ci(hts_span_at(all.p + 2, 7), hts_span_of("doctype"))) {
      StringCat(*out, "\tD");
      return;
    }
    break;
  case HTS_TAG_COMMENT:
    break;
  }
  StringCat(*out, "\tC|");
  h5_bytes(out, h5_comment_data(tag), HTS_FALSE);
}

/* A line of the html5lib case file: STATE<TAB>INPUT[<TAB>TOKEN]... */
static int tag_html5lib_case(hts_span line, String *got) {
  hts_span state, rest, input, want;
  char name[32];
  char *copy;
  size_t len, off = 0;
  hts_tag_page page;
  int bad;

  StringClear(*got);
  if (!hts_span_split(line, '\t', &state, &rest)) {
    StringCat(*got, "(not STATE<TAB>INPUT)");
    return 1;
  }
  if (!hts_span_split(rest, '\t', &input, &want))
    input = rest;
  /* want starts at its first token's TAB, as got does */
  want = hts_span_between(input.p + input.len, line.p + line.len);
  if ((copy = tag_unescape(input, &len)) == NULL) {
    StringCat(*got, "(bad escape)");
    return 1;
  }
  /* rcdata:NAME, rawtext:NAME and script:NAME start inside a body */
  if (!hts_span_eq(state, hts_span_of("data"))) {
    const size_t colon = hts_span_find(state, ':');
    const hts_span tail = hts_span_skip(state, colon + 1);

    if (colon == state.len || tail.len >= sizeof(name)) {
      freet(copy);
      StringCat(*got, "(bad state)");
      return 1;
    }
    memcpy(name, tail.p, tail.len);
    name[tail.len] = '\0';
    off = hts_tag_body_end(hts_span_at(copy, len), name);
  }
  page = hts_tag_page_of(hts_span_at(copy, len));
  while (off < len) {
    const char *const lt = (const char *) memchr(copy + off, '<', len - off);
    hts_tag tag;

    if (lt == NULL)
      break;
    if (!hts_tag_read(&page, lt, &tag)) {
      off = (size_t) (lt - copy) + 1;
      continue;
    }
    h5_token(got, &tag);
    off = (size_t) (tag.all.p + tag.all.len - copy);
  }
  bad = !hts_span_eq(hts_span_at(StringBuff(*got), StringLength(*got)), want);
  freet(copy);
  return bad;
}

/* -#test=tag-html5lib <cases>: the reader against html5lib-tests. */
static int st_tag_html5lib(httrackp *opt, int argc, char **argv) {
  return tag_each_case(argv[0], "tag-html5lib", tag_html5lib_case) == 0 ? 0 : 1;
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
    dump_page(hts_span_at(copy, len), &got);
    printf("%s\n", StringLength(got) != 0 ? StringBuff(got) : "");
    freet(copy);
  }
  StringFree(got);
  freet(data);
  return errors == 0 ? 0 : 1;
}

const struct selftest_entry selftests_tag[] = {
    {"tag-read", "<cases>", "the tag reader against a case file", st_tag_read},
    {"tag-html5lib", "<cases>", "the tag reader against html5lib-tests",
     st_tag_html5lib},
    {"tag-dump", "<inputs>", "print the tag reader's tokens for each input",
     st_tag_dump},
    {NULL, NULL, NULL, NULL},
};
