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
/* File: htscharset_selftest.c subroutines:                     */
/*       self-tests for charset conversion and escaping         */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

static int st_charset(httrackp *opt, int argc, char **argv) {
  char buf[512];
  size_t len;
  char *s;

  len = st_decode_body(argv[1], HTS_BUF(buf));
  s = hts_convertStringToUTF8(buf, len, argv[0]);
  if (s != NULL) {
    printf("%s\n", s);
    freet(s);
  } else {
    fprintf(stderr, "invalid string for charset %s\n", argv[0]);
  }
  return 0;
}

/* Oracle is the raw Win32 two-step this replaces, so a mis-wired direction or
   a plain copy fails whatever the machine's ACP. */
static int st_syscharset(httrackp *opt, int argc, char **argv) {
#ifdef _WIN32
  static const char *const utf8 = "caf\xC3\xA9 \xE2\x82\xAC"; /* "café €" */
  const UINT cp = GetACP();
  const int len = (int) strlen(utf8);
  /* the engine blocks best-fit; UTF-8 is the only ACP that check exempts */
  const DWORD flags = cp == CP_UTF8 ? 0 : WC_NO_BEST_FIT_CHARS;
  WCHAR wide[64], round[64];
  char want[64];
  char *sys, *back, *part;
  int wn, n, lossless;

  wn = MultiByteToWideChar(CP_UTF8, 0, utf8, len, wide,
                           (int) (sizeof(wide) / sizeof(wide[0])));
  assertf(wn > 0);
  n = WideCharToMultiByte(cp, flags, wide, wn, want, (int) sizeof(want) - 1,
                          NULL, NULL);
  assertf(n > 0);
  want[n] = '\0';
  /* the ACP holds it only if those bytes decode back to the same UTF-16 */
  lossless =
      MultiByteToWideChar(cp, 0, want, n, round,
                          (int) (sizeof(round) / sizeof(round[0]))) == wn &&
      memcmp(round, wide, (size_t) wn * sizeof(WCHAR)) == 0;

  sys = hts_convertStringUTF8ToSystem(utf8, (size_t) len);
  assertf(sys != NULL);
  assertf(strcmp(sys, want) == 0);
  assertf(strlen(sys) == (size_t) n); /* NUL-terminated, nothing past it */
  /* the copy the ASCII fast path returns is a pass on a UTF-8 ACP only */
  assertf(cp == CP_UTF8 || strcmp(sys, utf8) != 0);
  /* size bounds the read: a caller-given length, not strlen() */
  part = hts_convertStringUTF8ToSystem(utf8, 3);
  assertf(part != NULL && strcmp(part, "caf") == 0);
  freet(part);
  part = hts_convertStringUTF8ToSystem(utf8, 0);
  assertf(part != NULL && *part == '\0');
  freet(part);
  if (lossless) {
    back = hts_convertStringSystemToUTF8(sys, strlen(sys));
    assertf(back != NULL);
    assertf(strcmp(back, utf8) == 0);
    freet(back);
  }
  freet(sys);
  printf("syscharset: acp=%u %s: OK\n", (unsigned) cp,
         lossless ? "round-trip" : "one-way");
  return 0;
#else
  return 77; /* WIN32-only entry point */
#endif
}

/* Best-fit defeated the strict converter: CP932 lacks U+00A5 and quietly gave
   back a path separator for it. */
static int st_nobestfit(httrackp *opt, int argc, char **argv) {
#ifdef _WIN32
  /* this maps cs to cp by name and is not in htscharset.h */
  extern UINT hts_getCodepage(const char *name);
  static const char *const yen = "\xC2\xA5";      /* U+00A5 */
  static const char *const micro = "\xC2\xB5";    /* U+00B5, best-fit 83 CA */
  static const char *const hira = "\xE3\x81\x82"; /* U+3042, CP932 82 A0 */
  /* yen + micro + hira + ASCII: a best-fit-shorter, a best-fit-longer, a
     native and an untouched code point in one string */
  static const char *const mixed = "\xC2\xA5\xC2\xB5\xE3\x81\x82"
                                   "A";
  const char *const cs = "shift_jis";
  const UINT cp = hts_getCodepage(cs);
  BOOL usedDefault = TRUE;
  BOOL gotCpInfo;
  CPINFO cpi;
  WCHAR wide[4];
  char raw[8];
  char *s;
  int wn, n;

  assertf(cp == 932);
  if (!IsValidCodePage(cp)) {
    printf("nobestfit: CP932 is not installed\n");
    return 77;
  }
  /* by default the codepage returns a path separator and reports nothing */
  wn = MultiByteToWideChar(CP_UTF8, 0, yen, (int) strlen(yen), wide,
                           (int) (sizeof(wide) / sizeof(wide[0])));
  assertf(wn == 1);
  n = WideCharToMultiByte(cp, 0, wide, wn, raw, (int) sizeof(raw), NULL,
                          &usedDefault);
  assertf(n == 1 && raw[0] == '\\' && !usedDefault);
  /* U+00B5 best-fits to two bytes where the substitute is one, so a flag
     carried by only one of the two calls shows up as a length disagreement */
  wn = MultiByteToWideChar(CP_UTF8, 0, micro, (int) strlen(micro), wide,
                           (int) (sizeof(wide) / sizeof(wide[0])));
  assertf(wn == 1);
  n = WideCharToMultiByte(cp, 0, wide, wn, raw, (int) sizeof(raw), NULL, NULL);
  assertf(n == 2);
  /* The ban sizes for the substitute, so a buffer sized under the ban overflows
     when converted without it. */
  n = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, wide, wn, NULL, 0, NULL,
                          NULL);
  assertf(n == 1);
  /* The same check over 4 code points catches a flag gated on wsize==1. */
  wn = MultiByteToWideChar(CP_UTF8, 0, mixed, (int) strlen(mixed), wide,
                           (int) (sizeof(wide) / sizeof(wide[0])));
  assertf(wn == 4);
  n = WideCharToMultiByte(cp, 0, wide, wn, NULL, 0, NULL, NULL);
  assertf(n == 6); /* yen 1 + micro best-fit 2 + hira 2 + 'A' 1 */
  n = WideCharToMultiByte(cp, WC_NO_BEST_FIT_CHARS, wide, wn, NULL, 0, NULL,
                          NULL);
  assertf(n == 5); /* yen 1 + micro default 1 + hira 2 + 'A' 1 */
  /* control: banning best-fit must not break what the codepage does hold */
  s = hts_convertStringFromUTF8Strict(hts_span_of(hira), cs);
  assertf(s != NULL);
  assertf(strcmp(s, "\x82\xA0") == 0);
  freet(s);
  s = hts_convertStringFromUTF8Strict(hts_span_of(yen), cs);
  assertf(s == NULL);
  /* the non-strict caller substitutes the codepage's default character */
  gotCpInfo = GetCPInfo(cp, &cpi);
  assertf(gotCpInfo);
  s = hts_convertStringFromUTF8(hts_span_of(yen), cs);
  assertf(s != NULL);
  assertf(s[0] == (char) cpi.DefaultChar[0] && s[1] == '\0');
  freet(s);
  s = hts_convertStringFromUTF8Strict(hts_span_of(micro), cs);
  assertf(s == NULL);
  s = hts_convertStringFromUTF8(hts_span_of(micro), cs);
  assertf(s != NULL);
  assertf(s[0] == (char) cpi.DefaultChar[0] && s[1] == '\0');
  freet(s);
  /* A wrong size or flag gate changes the mixed string's bytes. */
  s = hts_convertStringFromUTF8Strict(hts_span_of(mixed), cs);
  assertf(s == NULL); /* yen and micro are both lossy */
  s = hts_convertStringFromUTF8(hts_span_of(mixed), cs);
  assertf(s != NULL);
  assertf(s[0] == (char) cpi.DefaultChar[0]);
  assertf(s[1] == (char) cpi.DefaultChar[0]);
  assertf((unsigned char) s[2] == 0x82 && (unsigned char) s[3] == 0xA0);
  assertf(s[4] == 'A' && s[5] == '\0');
  freet(s);
  /* UTF-7 refuses a non-zero dwFlags but must still encode the yen */
  s = hts_convertStringFromUTF8(hts_span_of(yen), "utf-7");
  assertf(s != NULL && s[0] == '+');
  freet(s);
  printf("nobestfit: OK\n");
  return 0;
#else
  return 77; /* WIN32-only entry point */
#endif
}

static int st_metacharset(httrackp *opt, int argc, char **argv) {
  char *s;

  s = hts_getCharsetFromMeta(hts_span_of(argv[0]));
  printf("%s\n", s != NULL ? s : "(none)");
  freet(s);
  return 0;
}

static int st_isidna(httrackp *opt, int argc, char **argv) {
  printf("%d\n", hts_isStringIDNA(hts_span_of(argv[0])) ? 1 : 0);
  return 0;
}

static int st_isutf8(httrackp *opt, int argc, char **argv) {
  char buf[512];
  size_t len;

  len = st_decode_body(argv[0], HTS_BUF(buf));
  printf("%d\n", hts_isStringUTF8(hts_span_at(buf, len)) ? 1 : 0);
  return 0;
}

static int st_idna_encode(httrackp *opt, int argc, char **argv) {
  char buf[512];
  size_t len;
  char *s;

  len = st_decode_body(argv[0], HTS_BUF(buf));
  s = hts_convertStringUTF8ToIDNA(hts_span_at(buf, len));
  if (s != NULL) {
    printf("%s\n", s);
    freet(s);
  } else {
    fprintf(stderr, "invalid string '%s'\n", argv[0]);
  }
  return 0;
}

/* One row: host, dst size, in place, expected result or NULL. */
static int host_ascii_case(hts_span host, size_t size, hts_boolean inplace,
                           const char *want) {
  char buf[64], before[64];
  const hts_buf dst = hts_buf_at(buf, size);
  hts_span src = host;
  const size_t keep = want != NULL ? strlen(want) + 1 : 0;

  memset(buf, 'Z', sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = '\0';
  if (inplace) {
    assertf(hts_buf_put_span(HTS_BUF(buf), host));
    src.p = buf;
  }
  memcpy(before, buf, sizeof(buf));
  // nothing past the NUL may change, and nothing at all on a refusal
  if (hts_host_to_ascii(dst, src) != (want != NULL) ||
      (want != NULL && strcmp(buf, want) != 0) ||
      memcmp(buf + keep, before + keep, sizeof(buf) - keep) != 0) {
    printf("host-ascii: '%.*s' (%u bytes into %u) gave '%s'\n", (int) host.len,
           host.p, (unsigned) host.len, (unsigned) size, buf);
    return 1;
  }
  return 0;
}

static int st_host_ascii(httrackp *opt, int argc, char **argv) {
  static const char mu[] = "m\xc3\xbcnchen.de";
  static const char mu_idna[] = "xn--mnchen-3ya.de";
  int fail = 0;

  fail |=
      host_ascii_case(hts_span_at("abc.com:80", 7), 64, HTS_FALSE, "abc.com");
  fail |= host_ascii_case(hts_span_of(mu), 64, HTS_FALSE, mu_idna);
  fail |= host_ascii_case(hts_span_of(mu), 64, HTS_TRUE, mu_idna);
  fail |= host_ascii_case(hts_span_of(mu), sizeof(mu_idna), HTS_FALSE, mu_idna);
  // one byte short: refused, and dst keeps its old bytes
  fail |=
      host_ascii_case(hts_span_of(mu), sizeof(mu_idna) - 1, HTS_FALSE, NULL);
  fail |= host_ascii_case(hts_span_of(mu), sizeof(mu_idna) - 1, HTS_TRUE, NULL);
  fail |= host_ascii_case(hts_span_of("abc"), 4, HTS_FALSE, "abc");
  fail |= host_ascii_case(hts_span_of("abc"), 3, HTS_FALSE, NULL);
  fail |= host_ascii_case(hts_span_of("b\xc3"), 64, HTS_FALSE, NULL);
  fail |= host_ascii_case(hts_span_of(""), 1, HTS_FALSE, "");
  fail |= host_ascii_case(hts_span_of(""), 0, HTS_FALSE, NULL);
  if (fail)
    return 1;
  printf("host-ascii self-test OK\n");
  return 0;
}

/* One row: src, byte budget, expected copy. src sits in an exact-size block. */
static int copy_utf8_case(const char *src, size_t size, const char *want) {
  const size_t len = strlen(src);
  char *heap = malloct(len + 1);
  char dest[32];
  size_t n;
  int fail;

  assertf(heap != NULL && size < sizeof(dest) - 1);
  memcpy(heap, src, len + 1);
  memset(dest, 'Z', sizeof(dest));
  n = hts_copyStringUTF8(hts_buf_at(dest, size + 1), heap);
  fail = n != strlen(want) || strcmp(dest, want) != 0 || dest[n + 1] != 'Z';
  if (fail) {
    printf("copy-utf8: '%s' into %u gave '%s'\n", src, (unsigned) size, dest);
  }
  freet(heap);
  return fail;
}

static int st_copy_utf8(httrackp *opt, int argc, char **argv) {
  int fail = 0;

  fail |= copy_utf8_case("", 8, "");
  fail |= copy_utf8_case("a", 8, "a");
  fail |= copy_utf8_case("abcdefgh", 8, "abcdefgh");
  fail |= copy_utf8_case("abcdefghi", 8, "abcdefgh");
  fail |= copy_utf8_case("abc", 0, "");
  // a two-byte sequence straddling the budget is dropped whole
  fail |= copy_utf8_case("abcdefg\xc3\xbc", 8, "abcdefg");
  fail |= copy_utf8_case("abcdefg\xc3\xbc", 9, "abcdefg\xc3\xbc");
  fail |= copy_utf8_case("m\xc3\xbcnchen", 2, "m");
  fail |= copy_utf8_case("ab\xe2\x82\xac", 4, "ab");
  fail |= copy_utf8_case("\xc3\xbc", 1, "");
  fail |= copy_utf8_case("\xc3\xbc\xc3\xbc", 3, "\xc3\xbc");
  if (fail)
    return 1;
  printf("copy-utf8 self-test OK\n");
  return 0;
}

static int st_idna_decode(httrackp *opt, int argc, char **argv) {
  char *s;

  s = hts_convertStringIDNAToUTF8(hts_span_of(argv[0]));
  if (s != NULL) {
    printf("%s\n", s);
    freet(s);
  } else {
    fprintf(stderr, "invalid string '%s'\n", argv[0]);
  }
  return 0;
}

/* Converts the host with the Nth realloct refused, printing the result or
   NULL; a growth that cannot fail gracefully aborts instead. */
static int st_idna_oom(httrackp *opt, int argc, char **argv) {
  char buf[512];
  hts_span host;
  char *s;

  (void) opt;
  if (argc < 3 ||
      (strcmp(argv[0], "encode") != 0 && strcmp(argv[0], "decode") != 0)) {
    fprintf(stderr, "usage: idna-oom <encode|decode> <N> <host>\n");
    return 1;
  }
  host = hts_span_at(buf, st_decode_body(argv[2], HTS_BUF(buf)));
  hts_realloct_fault_selftest = atoi(argv[1]);
  s = argv[0][0] == 'e' ? hts_convertStringUTF8ToIDNA(host)
                        : hts_convertStringIDNAToUTF8(host);
  hts_realloct_fault_selftest = 0;
  printf("idna-oom: %s\n", s != NULL ? s : "NULL");
  freet(s);
  return 0;
}

static int st_entities(httrackp *opt, int argc, char **argv) {
  char *s;
  const char *enc;

  s = strdupt(argv[0]);
  enc = argc >= 2 ? argv[1] : "UTF-8";
  if (s != NULL && hts_unescapeEntitiesWithCharset(
                       s, hts_buf_at(s, strlen(s) + 1), enc) == 0) {
    printf("%s\n", s);
  } else {
    fprintf(stderr, "invalid string '%s'\n", argv[0]);
  }
  freet(s);
  return 0;
}

#define ENTITY_SWEEP_MAX 4096

/* One oracle row: a name and its code point, or -1 when it stays verbatim. */
typedef struct entity_ref {
  char name[40];
  int cp;
} entity_ref;

static int entity_ref_cmp(const void *a, const void *b) {
  return strcmp(((const entity_ref *) a)->name, ((const entity_ref *) b)->name);
}

/* Checks that "&name;" decodes to what the oracle holds for name, or stays
   verbatim, and counts the input and any failure. */
static void entity_sweep_one(const entity_ref *refs, const size_t n,
                             const char *name, size_t *inputs,
                             size_t *failures) {
  char src[48], dest[48], want[48];
  entity_ref key;
  const entity_ref *hit;

  snprintf(src, sizeof(src), "&%s;", name);
  snprintf(key.name, sizeof(key.name), "%s", name);
  hit = bsearch(&key, refs, n, sizeof(*refs), entity_ref_cmp);
  if (hit == NULL || hit->cp <= 0) {
    snprintf(want, sizeof(want), "%s", src);
  } else {
    const size_t len =
        hts_writeUTF8(hit->cp, HTS_BUF_N(want, sizeof(want) - 1));

    want[len] = '\0';
  }
  if (hts_unescapeEntitiesWithCharset(src, HTS_BUF(dest), "UTF-8") != 0 ||
      strcmp(dest, want) != 0) {
    fprintf(stderr, "entities-sweep: '%s' gave '%s', want '%s'\n", src, dest,
            want);
    (*failures)++;
  }
  (*inputs)++;
}

/* Decodes every name of a "name cp" file, then each one-byte alphanumeric
   change, truncation and 'x' suffix of it. */
static int st_entities_sweep(httrackp *opt, int argc, char **argv) {
  static const char alnum[] =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  FILE *fp;
  entity_ref *refs;
  char line[128];
  size_t n = 0, i, inputs = 0, failures = 0;

  (void) opt;
  fp = argc >= 1 ? FOPEN(argv[0], "rb") : NULL;
  if (fp == NULL) {
    fprintf(stderr, "entities-sweep: needs a readable <file>\n");
    return 1;
  }
  refs = calloct(ENTITY_SWEEP_MAX, sizeof(*refs));
  assertf(refs != NULL);
  while (fgets(line, sizeof(line), fp) != NULL) {
    assertf(n < ENTITY_SWEEP_MAX);
    if (sscanf(line, "%31s %d", refs[n].name, &refs[n].cp) == 2) {
      n++;
    }
  }
  fclose(fp);
  qsort(refs, n, sizeof(*refs), entity_ref_cmp);

  for (i = 0; i < n; i++) {
    char var[40];
    const size_t len = strlen(refs[i].name);
    size_t p, k;

    entity_sweep_one(refs, n, refs[i].name, &inputs, &failures);
    for (p = 0; p < len; p++) {
      for (k = 0; alnum[k] != '\0'; k++) {
        if (alnum[k] != refs[i].name[p]) {
          snprintf(var, sizeof(var), "%s", refs[i].name);
          var[p] = alnum[k];
          entity_sweep_one(refs, n, var, &inputs, &failures);
        }
      }
    }
    hts_buf_printf_clip(HTS_BUF(var), "%sx", refs[i].name);
    entity_sweep_one(refs, n, var, &inputs, &failures);
    if (len > 1) {
      snprintf(var, sizeof(var), "%.*s", (int) (len - 1), refs[i].name);
      entity_sweep_one(refs, n, var, &inputs, &failures);
    }
  }
  freet(refs);
  printf("entities-sweep: %d names, %d inputs, %d failures\n", (int) n,
         (int) inputs, (int) failures);
  return failures == 0 ? 0 : 1;
}

/* Returns the first valid sequence length of in (Unicode table 3-7), or 0. */
static size_t utf8_oracle(hts_span in) {
  const unsigned char *const s = (const unsigned char *) in.p;
  const size_t n = in.len;
  unsigned lo = 0x80, hi = 0xbf;
  size_t len, k;

  if (n == 0)
    return 0;
  if (s[0] < 0x80)
    return 1;
  if (s[0] >= 0xc2 && s[0] <= 0xdf)
    len = 2;
  else if (s[0] >= 0xe0 && s[0] <= 0xef)
    len = 3;
  else if (s[0] >= 0xf0 && s[0] <= 0xf4)
    len = 4;
  else
    return 0;
  if (s[0] == 0xe0)
    lo = 0xa0;
  else if (s[0] == 0xed)
    hi = 0x9f;
  else if (s[0] == 0xf0)
    lo = 0x90;
  else if (s[0] == 0xf4)
    hi = 0x8f;
  if (n < len || s[1] < lo || s[1] > hi)
    return 0;
  for (k = 2; k < len; k++)
    if ((s[k] & 0xc0) != 0x80)
      return 0;
  return len;
}

static int utf8_strict_bytes(hts_span s) {
  size_t i, m;
  hts_UCS4 uc;
  int whole = 1;
  const size_t want = utf8_oracle(s);
  const size_t got = hts_readUTF8(s, &uc);

  for (i = 0; i < s.len && whole; i += m)
    whole = (m = utf8_oracle(hts_span_skip(s, i))) != 0;
  if (got != want || (hts_isStringUTF8(s) != 0) != whole) {
    printf("utf8-strict: %02x.. (%u bytes) read %u, want %u\n",
           (unsigned char) s.p[0], (unsigned) s.len, (unsigned) got,
           (unsigned) want);
    return 1;
  }
  return 0;
}

/* An escaped, entity or IDNA input must come out as want. */
static int utf8_strict_pin(const char *what, const char *in, const char *got,
                           const char *want) {
  if (strcmp(got != NULL ? got : "(null)", want) != 0) {
    printf("utf8-strict: %s '%s' gave '%s', want '%s'\n", what, in,
           got != NULL ? got : "(null)", want);
    return 1;
  }
  return 0;
}

/* Does writing the n-byte cp need n + 1 bytes, leaving a short buffer
   untouched? */
static hts_boolean utf8_write_edge(hts_UCS4 cp, size_t n) {
  char buf[8];
  size_t i;

  memset(buf, 'X', sizeof(buf));
  if (hts_writeUTF8(cp, hts_buf_at(buf, n)) != 0)
    return HTS_FALSE;
  for (i = 0; i < sizeof(buf); i++) {
    if (buf[i] != 'X')
      return HTS_FALSE;
  }
  return hts_writeUTF8(cp, hts_buf_at(buf, n + 1)) == n;
}

static int st_utf8_strict(httrackp *opt, int argc, char **argv) {
  static const unsigned char tails[] = {0x00, 0x41, 0x7f, 0x80, 0x8f, 0x90,
                                        0x9f, 0xa0, 0xbf, 0xc0, 0xff};
  static const char *const urls[][2] = {
      {"/a%C0%AFb", "/a%C0%AFb"},
      {"/a%ED%A0%80b", "/a%ED%A0%80b"},
      {"/a%F4%90%80%80b", "/a%F4%90%80%80b"},
      {"/a%F8%88%80%80%80b", "/a%F8%88%80%80%80b"},
      {"/a%E2%82%ACb", "/a\xe2\x82\xac"
                       "b"},
      // a decoded hex digit never completes a bare "%" or "%X" before it
      {"/%2%65%2%65/", "/%2%65%2%65/"},
      {"/%%32e/", "/%%32e/"},
      {"/%25%32%65/", "/%%32e/"},
      {"/%2%2e/", "/%2./"},
      {"/%a%62/", "/%a%62/"}};
  static const char *const ents[][2] = {{"a&#xD800;b", "a&#xD800;b"},
                                        {"a&#xDFFF;b", "a&#xDFFF;b"},
                                        {"a&#xE9;b", "a\xc3\xa9"
                                                     "b"},
                                        {"a&#x10FFFF;b", "a\xf4\x8f\xbf\xbf"
                                                         "b"}};
  static const char *const hosts[][2] = {{"h\xc0\xaf.com", "(null)"},
                                         {"h\xed\xa0\x80.com", "(null)"},
                                         {"h\xc3\xa9\xa9.com", "(null)"},
                                         {"h\xc3\xa9.com", "xn--h-bga.com"}};
  char x[4];
  unsigned a, b, c, d, i;
  hts_UCS4 cp, *u;
  size_t n;
  int fail = 0;
  char buf[64];

  for (a = 0; a < 256; a++) {
    x[0] = (char) a;
    fail |= utf8_strict_bytes(hts_span_at(x, 1));
    for (b = 0; b < 256; b++) {
      x[1] = (char) b;
      fail |= utf8_strict_bytes(hts_span_at(x, 2));
      for (c = 0; c < 256; c++) {
        x[2] = (char) c;
        fail |= utf8_strict_bytes(hts_span_at(x, 3));
        for (d = 0; a >= 0xf0 && d < sizeof(tails); d++) {
          x[3] = (char) tails[d];
          fail |= utf8_strict_bytes(hts_span_at(x, 4));
        }
      }
    }
    if (fail)
      return 1;
  }
  for (cp = 0; cp < 0x110010; cp++) {
    const hts_boolean ok = cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff);
    hts_UCS4 back = 0;

    n = hts_writeUTF8(cp, HTS_BUF(buf));
    if ((n != 0) != ok ||
        (ok && (hts_readUTF8(hts_span_at(buf, n), &back) != n || back != cp ||
                !utf8_write_edge(cp, n)))) {
      printf("utf8-strict: U+%X wrote %u bytes\n", (unsigned) cp, (unsigned) n);
      return 1;
    }
  }
  for (i = 0; i < sizeof(urls) / sizeof(urls[0]); i++) {
    buf[0] = '\0';
    // the pins judge what lands in buf
    (void) !hts_unescapeUrl(urls[i][0], HTS_BUF(buf));
    fail |= utf8_strict_pin("unescape", urls[i][0], buf, urls[i][1]);
  }
  for (i = 0; i < sizeof(ents) / sizeof(ents[0]); i++) {
    buf[0] = '\0';
    (void) !hts_unescapeEntitiesWithCharset(ents[i][0], HTS_BUF(buf), "UTF-8");
    fail |= utf8_strict_pin("entity", ents[i][0], buf, ents[i][1]);
  }
  for (i = 0; i < sizeof(hosts) / sizeof(hosts[0]); i++) {
    char *idna = hts_convertStringUTF8ToIDNA(hts_span_of(hosts[i][0]));

    fail |= utf8_strict_pin("idna", hosts[i][0], idna, hosts[i][1]);
    freet(idna);
  }
  /* one U+FFFD per refused byte, and the next character survives */
  u = hts_convertUTF8StringToUCS4(hts_span_at("\xc3"
                                              "A\xe0\x80"
                                              "B",
                                              5),
                                  &n);
  if (u == NULL || n != 5 || u[0] != 0xfffd || u[1] != 'A' || u[2] != 0xfffd ||
      u[3] != 0xfffd || u[4] != 'B') {
    printf("utf8-strict: UCS4 of C3 41 E0 80 42 gave %u characters\n",
           (unsigned) n);
    fail = 1;
  }
  freet(u);
  {
    static const hts_UCS4 bad[] = {'a', 0xd800, 'b', 0x110000, 'c'};
    char *s = hts_convertUCS4StringToUTF8(bad, 5);

    fail |= utf8_strict_pin("UCS4", "a D800 b 110000 c", s,
                            "a\xef\xbf\xbd"
                            "b\xef\xbf\xbd"
                            "c");
    freet(s);
  }
  if (fail)
    return 1;
  printf("utf8-strict self-test OK\n");
  return 0;
}

/* The unescapers must keep one byte of a 'max'-byte dest for the NUL. */
static int st_unescape_bounds(httrackp *opt, int argc, char **argv) {
  char dest[4];

  assertf(hts_unescapeEntities("abcd", HTS_BUF(dest)) == -1);
  assertf(hts_unescapeUrl("abcd", HTS_BUF(dest)) == -1);
  assertf(hts_unescapeEntities("abc", HTS_BUF(dest)) == 0);
  assertf(strcmp(dest, "abc") == 0);
  /* raw multi-byte UTF-8 flush path (bypasses the per-byte guard) */
  assertf(hts_unescapeUrl("ab\xC3\xA9", HTS_BUF(dest)) == -1);
  assertf(hts_unescapeUrl("a\xC3\xA9", HTS_BUF(dest)) == 0);
  assertf(strcmp(dest, "a\xC3\xA9") == 0);
  {
    /* %xx-encoded flush path (utfBufferJ = lastJ rollback) */
    char wide[8];

    assertf(hts_unescapeUrl("%C3%A9", HTS_BUF(wide)) == 0);
    assertf(strcmp(wide, "\xC3\xA9") == 0);
  }
  printf("unescape-bounds self-test OK\n");
  return 0;
}

/* A malformed escape must survive as text. */
static int st_unescape_form(httrackp *opt, int argc, char **argv) {
  /* compared by length, so a decoded NUL is not mistaken for a short string */
  static const struct {
    const char *in;
    const char *expected;
    size_t len;
    int ini; /* run hts_unescapeini() rather than http */
  } cases[] = {
      {"", "", 0, 0},
      {"a%41b", "aAb", 3, 0},
      {"%c3%a9", "\xc3\xa9", 2, 0},
      {"%C3%A9", "\xc3\xa9", 2, 0}, /* hex case does not matter */
      {"a+b", "a b", 3, 0},
      {"100%%", "100%", 4, 0},
      {"%00", "\0", 1, 0},  /* well-formed, so it really does decode to NUL */
      {"%ZZ", "%ZZ", 3, 0}, /* not hex: kept literal, not decoded to NUL */
      {"%zz", "%zz", 3, 0}, /* lower case too, or a widened 'a'-'f' arm hides */
      {"%4", "%4", 2, 0},   /* truncated: no second digit to read */
      {"%", "%", 1, 0},
      {"%%%", "%%", 2, 0},
      {"a%2Gb", "a%2Gb", 5, 0}, /* second digit not hex */
      {"", "", 0, 1},
      {"a+b", "a+b", 3, 1},          /* the ini form has no '+' rule */
      {"a%0d%0ab", "a\rb", 3, 1},    /* a decoded separator run collapses */
      {"a%0d%0a%0db", "a\rb", 3, 1}, /* however long the run is */
      {"a\r\nb", "a\r\nb", 4, 1},    /* but raw separators pass through */
      {"a%ZZb", "a%ZZb", 5, 1},
  };

  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    String out = STRING_EMPTY;
    const char *got;

    if (cases[i].ini) {
      hts_unescapeini(cases[i].in, &out);
    } else {
      hts_unescapehttp(cases[i].in, &out);
    }
    got = StringBuff(out);
    /* callers read the result with strcmp(), so the terminator is part of the
       contract */
    if (StringLength(out) != cases[i].len ||
        (cases[i].len != 0 &&
         memcmp(got, cases[i].expected, cases[i].len) != 0) ||
        (got != NULL && got[cases[i].len] != '\0')) {
      fprintf(stderr, "unescape-form: %s gave %d bytes, expected %d\n",
              cases[i].in, (int) StringLength(out), (int) cases[i].len);
      StringFree(out);
      return 1;
    }
    StringFree(out);
  }
  printf("unescape-form self-test OK\n");
  return 0;
}

/* escape_remove_control() compacts in place, so it has to terminate at the new
   end or the caller reads the compacted head plus the original tail (#974). */
/* The room left in dest can equal sizeof(void *) without a caller bug. */
static int st_escape_append_room(httrackp *opt, int argc, char **argv) {
  char buf[64];
  size_t room;

  for (room = 1; room <= 2 * sizeof(void *); room++) {
    const size_t used = sizeof(buf) - room;
    size_t ret;

    memset(buf, 'a', used);
    buf[used] = '\0';
    ret = append_escape_check_url("bc", HTS_BUF(buf));
    /* "bc" plus its NUL needs three bytes; the ambiguous size reports full */
    if (room < 3 || room == sizeof(void *)) {
      assertf(ret == room);
    } else {
      assertf(ret == 2);
      assertf(strlen(buf) == used + 2);
    }
    assertf(strlen(buf) <= used + 2);
  }
  printf("escape-append-room self-test OK\n");
  return 0;
}

static int st_escape_control(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *in;
    const char *out;
  } cases[] = {
      /* VT and FF are the ones that reach here: is_space() passes them */
      {"/a\013bc", "/abc"},
      {"\014abc", "abc"},
      /* nothing moves, but the end does */
      {"abc\013", "abc"},
      {"abc\001def", "abcdef"},
      {"\001\002\003", ""},
      /* untouched inputs: the terminator must stay where it was */
      {"abc", "abc"},
      {"", ""},
      /* only bytes below 32 go: DEL and high bytes are not control here */
      {"a\177\303\251", "a\177\303\251"},
      /* both sides of the >= 32 cut, and a shrink of more than one byte */
      {"a b", "a b"},
      {"a\037b\036c", "abc"},
  };

  const size_t ncases = sizeof(cases) / sizeof(cases[0]);
  char buf[1024];
  size_t k, m;

  if (argc > 0) {
    const size_t n = st_decode_body(argv[0], HTS_BUF(buf));

    assertf(n < sizeof(buf));
    escape_remove_control(buf);
    printf("escape-control: len=%d out=hex:", (int) strlen(buf));
    for (k = 0; buf[k] != '\0'; k++) {
      printf("%02x", (unsigned char) buf[k]);
    }
    printf("\n");
    return 0;
  }

  for (k = 0; k < ncases; k++) {
    const size_t inlen = strlen(cases[k].in);
    const size_t outlen = strlen(cases[k].out);

    /* poison, so a stray write shows up as a byte a zeroed buffer would hide */
    memset(buf, '#', sizeof(buf));
    memcpy(buf, cases[k].in, inlen + 1);
    escape_remove_control(buf);
    assertf(strlen(buf) == outlen);
    assertf(memcmp(buf, cases[k].out, outlen + 1) == 0);
    /* the terminator belongs inside the original string, never past its NUL */
    for (m = inlen + 1; m < sizeof(buf); m++) {
      assertf(buf[m] == '#');
    }
  }
  printf("escape-control self-test OK\n");
  return 0;
}

/* Each inplace_escape_*() must equal escape_*() on a copy. */
static int st_inplace_escape(httrackp *opt, int argc, char **argv) {
  /* >255 bytes forces the helper's malloct path, not the stack buffer */
  static char longstr[600];
  static const char *const samples[] = {
      "",          "abc",           "a b/c?d=e&f", "h\x8ello w\x94rld",
      "a%b\"c<d>", "/path to/file", longstr};
  static size_t (*const inplace[])(char *, size_t) = {
      inplace_escape_in_url, inplace_escape_spc_url, inplace_escape_uri_utf,
      inplace_escape_check_url, inplace_escape_uri};
  static size_t (*const plain[])(const char *, char *, size_t) = {
      escape_in_url, escape_spc_url, escape_uri_utf, escape_check_url,
      escape_uri};
  size_t i, f, cap;

  memset(longstr, 'a', sizeof(longstr) - 1);
  for (f = 0; f < sizeof(inplace) / sizeof(inplace[0]); f++) {
    for (i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
      char ref[4096], work[4096];
      size_t rret, iret;
      rret = plain[f](samples[i], ref, sizeof(ref));
      strcpybuff(work, samples[i]);
      iret = inplace[f](work, sizeof(work));
      assertf(iret == rret);
      assertf(strcmp(work, ref) == 0);
      // every capacity from the source's own size to the escaped one, clip
      // included
      for (cap = strlen(samples[i]) + 1; cap <= rret + 1; cap++) {
        char *w, *r;

        if (cap == sizeof(void *))
          continue;
        w = malloct(cap);
        r = malloct(cap);
        strlcpybuff(w, samples[i], cap);
        assertf(inplace[f](w, cap) == plain[f](samples[i], r, cap));
        assertf(strcmp(w, r) == 0);
        freet(w);
        freet(r);
      }
    }
  }
  printf("inplace-escape self-test OK\n");
  return 0;
}

static size_t esc_control_url_sized(const char *s, char *d, size_t n) {
  return escape_control_url(s, hts_buf_at(d, n));
}

/* At room = result + 1 the escape fits; at room = result it overflows. */
static void escape_exact_room(size_t (*esc)(const char *, char *, size_t)) {
  static const char src[] = "a b&\x01\xe9/?x";
  char full[256];
  const size_t r = esc(src, full, sizeof(full));
  char *dst = malloct(r + 1);

  assertf(r + 1 < sizeof(full));
  assertf(esc(src, dst, r + 1) == r && strcmp(dst, full) == 0);
  assertf(esc(src, dst, r) == r && strlen(dst) == r - 1);
  assertf(strncmp(dst, full, r - 1) == 0);
  freet(dst);
}

/* Pin HTS_HTMLESCAPE*_MAXEXP to each escaper's true max byte expansion. */
static int st_escape_room(httrackp *opt, int argc, char **argv) {
  /* N > 1023, where 6n outgrows 5n+1024 */
  enum { N = 2000 };

  char *src = malloct(N + 1);
  char *dst;
  size_t room, got;

  /* _full worst case: a high byte expands to "&#xHH;" (6 bytes) */
  memset(src, 0xE9, N);
  src[N] = '\0';
  room = (size_t) N * HTS_HTMLESCAPE_FULL_MAXEXP + 1024;
  dst = malloct(room);
  got = escape_for_html_print_full(src, dst, room);
  assertf(got == (size_t) N * HTS_HTMLESCAPE_FULL_MAXEXP);
  assertf(strlen(dst) == got);
  freet(dst);

  /* one factor short overflows, returns size, and truncates the page */
  room = (size_t) N * (HTS_HTMLESCAPE_FULL_MAXEXP - 1) + 1024;
  dst = malloct(room);
  got = escape_for_html_print_full(src, dst, room);
  assertf(got == room);
  freet(dst);

  /* plain escaper worst case: '&' -> "&amp;" (5); high bytes stay verbatim */
  memset(src, '&', N);
  src[N] = '\0';
  room = (size_t) N * HTS_HTMLESCAPE_MAXEXP + 1024;
  dst = malloct(room);
  got = escape_for_html_print(src, dst, room);
  assertf(got == (size_t) N * HTS_HTMLESCAPE_MAXEXP);
  assertf(strlen(dst) == got);
  freet(dst);

  freet(src);

  escape_exact_room(escape_for_html_print);
  escape_exact_room(escape_for_html_print_full);
  escape_exact_room(esc_control_url_sized);
  escape_exact_room(escape_spc_url);
  escape_exact_room(escape_uri);
  escape_exact_room(escape_uri_utf);
  printf("escape-room self-test OK\n");
  return 0;
}

/* A '?' starts the query wherever it sits, the first byte included, so a '+'
   after it decodes to a space there too. */
static int st_unescape_plus(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *src;
    const char *want;
  } cases[] = {
      {"?a+b", "?a b"},     /* the query opens on the first byte */
      {"x?a+b", "x?a b"},   /* and anywhere after it */
      {"a+b", "a+b"},       /* no query, so '+' stays literal */
      {"%3Fa+b", "?a+b"},   /* an escaped '?' does not open the query */
      {"?%41+%42", "?A B"}, /* %xx decoding runs inside the query */
      /* opening the query also cancels a pending UTF-8 pair at the '+' */
      {"?\xC3%+%\xA9", "?\xC3% %\xA9"},
  };

  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char dst[64];

    assertf(hts_unescapeUrlSpecial(cases[i].src, HTS_BUF(dst), 0) == 0);
    assertf(strcmp(dst, cases[i].want) == 0);
  }
  printf("unescape-plus self-test OK\n");
  return 0;
}

/* ASCII between two high bytes, escaped or a lone '%', ends the sequence. */
static int st_unescape_ascii(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *src;
    int flags;
    const char *want;
  } cases[] = {
      /* Big5 C5 40 B2 7A: C5 B2 alone would read as U+0172 */
      {"/%C5%40%B2z/", UNESCAPE_URL_NO_ASCII, "/%C5%40%B2z/"},
      {"/%C5%40%B2z/", 0, "/%C5@%B2z/"},
      {"%C5%0A%B2", 0, "%C5%0A%B2"},
      {"%C5%2F%B2", UNESCAPE_URL_NO_ASCII, "%C5%2F%B2"},
      {"%E8%AD%40%B7", UNESCAPE_URL_NO_ASCII, "%E8%AD%40%B7"},
      {"%C5%\xB2", UNESCAPE_URL_NO_ASCII, "%C5%\xB2"},
      {"%C5%z%B2", UNESCAPE_URL_NO_ASCII, "%C5%z%B2"},
      {"%C5%4%B2", UNESCAPE_URL_NO_ASCII, "%C5%4%B2"},
      {"%4\xC5\xB2", UNESCAPE_URL_NO_ASCII, "%4\xC5\xB2"},
      {"/100%x\xC3\xA9.txt", UNESCAPE_URL_NO_ASCII, "/100%x\xC3\xA9.txt"},
      {"100%?a+b", 0, "100%?a b"},
      /* a real sequence still decodes */
      {"/%C5%B2z/", UNESCAPE_URL_NO_ASCII, "/\xC5\xB2z/"},
      {"/\xC5%B2z/", UNESCAPE_URL_NO_ASCII, "/\xC5\xB2z/"},
      {"%25%C5%B2", UNESCAPE_URL_NO_ASCII, "%25\xC5\xB2"},
      {"%25%C5%B2", 0, "%\xC5\xB2"},
  };

  size_t i;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char dst[64];

    if (hts_unescapeUrlSpecial(cases[i].src, HTS_BUF(dst), cases[i].flags) !=
            0 ||
        strcmp(dst, cases[i].want) != 0) {
      fprintf(stderr, "unescape-ascii: case %d gave '%s', expected '%s'\n",
              (int) i, dst, cases[i].want);
      return 1;
    }
  }
  printf("unescape-ascii self-test OK\n");
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

/* hts_appendStringUTF8() clips to dest's room, on a sequence boundary. */
static int st_append_utf8_sized(httrackp *opt, int argc, char **argv) {
  /* "ab" then five two-byte u-umlauts */
  static const char src[] = "ab\xc3\xbc\xc3\xbc\xc3\xbc\xc3\xbc\xc3\xbc";

  const size_t no_budget = (size_t) -1 / 2; /* a byte budget that never binds */

  const struct {
    size_t cap;
    size_t budget;
    const char *want;
  } cases[] = {
      {8, no_budget, "dirab\xc3\xbc"}, /* 4 bytes of room, one u-umlaut fits */
      {9, no_budget, "dirab\xc3\xbc"}, /* 5 bytes, the second one would not */
      {4, no_budget, "dir"},           /* no room at all */
      {sizeof(src) + 3, no_budget,
       "dirab\xc3\xbc\xc3\xbc\xc3\xbc\xc3\xbc\xc3\xbc"},
      /* the budget binds before the room does */
      {32, 3, "dirab"},
      {32, 4, "dirab\xc3\xbc"},
      {32, 0, "dir"},
      /* the budget equals the room left, 4 then 5 bytes */
      {8, 4, "dirab\xc3\xbc"},
      {9, 5, "dirab\xc3\xbc"},
  };
  size_t i;
  int fail = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const size_t cap = cases[i].cap;
    char *buf = st_sized_alloc(cap);
    size_t n;

    strlcpybuff(buf, "dir", cap);
    n = hts_appendStringUTF8(hts_buf_at(buf, cap), src, cases[i].budget);
    if (n != strlen(cases[i].want) - 3 ||
        !st_sized_clip_ok(buf, cap, cases[i].want)) {
      printf("append-utf8-sized: into %u bytes gave '%.*s'\n", (unsigned) cap,
             (int) cap, buf);
      fail = 1;
    }
    freet(buf);
  }
  return st_verdict("append-utf8-sized", fail);
}

/* A Shift_JIS kanji whose second byte is '\', and the meta for Shift_JIS. */
#define SJ "\x95\x5c"
#define SJMETA HTS_CHARSET_META_OPEN "Shift_JIS" HTS_CHARSET_META_CLOSE
#define BOM8 "\xef\xbb\xbf"
/* A comment that ends past the 1024 bytes a browser prescans. */
#define C64 "<!-- 0123456789012345678901234567890123456789012345678901234 -->"
#define C1088                                                                  \
  C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64
/* C896 "<!-->" is 901 bytes, so SJMETA, 123 bytes, still ends at byte 1024 */
#define C896 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64 C64

/* hts_charset_script_to_utf8() decodes as a browser does, and gives up on
   bytes or charsets it cannot decode. Return the number of failures. */
static int st_script_utf8(void) {
#if (defined(HTS_USEICONV) && (HTS_USEICONV == 0))
  const hts_boolean multibyte = HTS_FALSE; /* the tables are single-byte */
#else
  const hts_boolean multibyte = HTS_TRUE;
#endif
  static const struct {
    const char *charset;
    const char *body;
    hts_boolean needs_multibyte;
    const char *want; /* NULL: no copy */
    hts_boolean failed;
  } cases[] = {
      /* 0x5C stays a backslash, so the escaped quote stays in the string */
      {"Shift_JIS", "var q = \"" SJ "\\\";x\";", HTS_TRUE,
       BOM8 "var q = \"\xe8\xa1\xa8\\\";x\";", HTS_FALSE},
      {"sjis", "\x82\xa0", HTS_TRUE, BOM8 "\xe3\x81\x82", HTS_FALSE},
      {"ISO-8859-1", "\x80\xe9", HTS_FALSE, BOM8 "\xe2\x82\xac\xc3\xa9",
       HTS_FALSE},
      /* browsers decode these labels as their supersets */
      {"gb2312", "\x81\x40", HTS_TRUE, BOM8 "\xe4\xb8\x82", HTS_FALSE},
      {"euc-kr", "\x81\x41", HTS_TRUE, BOM8 "\xea\xb0\x82", HTS_FALSE},
      {"us-ascii", "\x80", HTS_FALSE, BOM8 "\xe2\x82\xac", HTS_FALSE},
      {"Shift_JIS", "var s = \"a\";", HTS_FALSE, NULL, HTS_FALSE},
      {"Shift_JIS", BOM8 "var s = \"" SJ "\";", HTS_FALSE, NULL, HTS_FALSE},
      {"utf-8", "var s = \"\xe4\xb8\xad\";", HTS_FALSE, NULL, HTS_FALSE},
      {"x-no-such-charset", "\xe9", HTS_FALSE, NULL, HTS_TRUE},
  };

  size_t i;
  int fail = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const char *want = cases[i].want;
    hts_boolean failed = HTS_FALSE;
    hts_boolean want_failed = cases[i].failed;
    char *got;

    if (cases[i].needs_multibyte && !multibyte) {
      want = NULL;
      want_failed = HTS_TRUE;
    }
    got = hts_charset_script_to_utf8(cases[i].charset,
                                     hts_span_of(cases[i].body), &failed);
    if ((got == NULL) != (want == NULL) || failed != want_failed ||
        (got != NULL && strcmp(got, want) != 0)) {
      fprintf(stderr, "script case %d: got '%s', failed %d\n", (int) i,
              got != NULL ? got : "(null)", failed);
      fail++;
    }
    freet(got);
  }
  return fail;
}

static int st_charset_mark(httrackp *opt, int argc, char **argv) {
  static const struct {
    hts_mark_kind kind;
    const char *charset;
    const char *body;
    size_t len;       /* 0 for strlen(body) */
    const char *want; /* the saved copy, NULL for the body unchanged */
  } cases[] = {
      {HTS_MARK_HTML, "Shift_JIS", "<p>" SJ "</p>", 0, SJMETA "<p>" SJ "</p>"},
      /* the doctype stays first, else the page renders in quirks mode */
      {HTS_MARK_HTML, "Shift_JIS", "<!DOCTYPE html>\n<html>" SJ, 0,
       "<!DOCTYPE html>\n" SJMETA "<html>" SJ},
      {HTS_MARK_HTML, "Shift_JIS",
       " <?xml v?>\t<!-- a > b --!><!doctype x><p>" SJ, 0,
       " <?xml v?>\t<!-- a > b --!><!doctype x>" SJMETA "<p>" SJ},
      {HTS_MARK_HTML, "Shift_JIS", "<!-- a -- b --->x" SJ, 0,
       "<!-- a -- b --->" SJMETA "x" SJ},
      {HTS_MARK_HTML, "Shift_JIS", "<!-->x" SJ, 0, "<!-->" SJMETA "x" SJ},
      {HTS_MARK_HTML, "Shift_JIS", "<!--->x" SJ, 0, "<!--->" SJMETA "x" SJ},
      {HTS_MARK_HTML, "Shift_JIS", "<!-- open " SJ, 0, SJMETA "<!-- open " SJ},
      /* a 7-bit ISO-2022-JP shift can be guessed too */
      {HTS_MARK_HTML, "Shift_JIS", "<p>\x1b(J</p>", 0, SJMETA "<p>\x1b(J</p>"},
      /* the page says its own charset, or nothing can be misread */
      /* HTTP wins over the page's own meta, unless both say the same */
      {HTS_MARK_HTML, "Shift_JIS", "<meta charset=utf-8><p>" SJ, 0,
       SJMETA "<meta charset=utf-8><p>" SJ},
      {HTS_MARK_HTML, "Shift_JIS", "<meta charset=shift-jis><p>" SJ, 0, NULL},
      {HTS_MARK_HTML, "Shift_JIS", "<!-- x --><p>plain</p>", 0, NULL},
      {HTS_MARK_HTML, "Shift_JIS", " <!-- " SJ " --> ", 0, NULL},
      {HTS_MARK_HTML, "Shift_JIS", BOM8 "<p>" SJ, 0, NULL},
      {HTS_MARK_HTML, "UTF-16LE", "<\0p\0" SJ, 6, NULL},
      {HTS_MARK_HTML, "utf-16", "<p>" SJ, 0, NULL},
      {HTS_MARK_HTML, "Shift_JIS", "\xfe\xff\0<" SJ, 6, NULL},
      /* a NUL is content, not a sign of UTF-16 */
      {HTS_MARK_HTML, "Shift_JIS", "<p>\0" SJ, 6, SJMETA "<p>\0" SJ},
      /* the meta stays in the prescan window, after the doctype */
      {HTS_MARK_HTML, "Shift_JIS", C1088 "<p>" SJ, 0, SJMETA C1088 "<p>" SJ},
      {HTS_MARK_HTML, "Shift_JIS", "<!doctype html>" C1088 "<p>" SJ, 0,
       "<!doctype html>" SJMETA C1088 "<p>" SJ},
      {HTS_MARK_HTML, "Shift_JIS", C896 "<!--><p>" SJ, 0,
       C896 "<!-->" SJMETA "<p>" SJ},
      {HTS_MARK_HTML, "Shift_JIS", C896 "<!---><p>" SJ, 0,
       SJMETA C896 "<!---><p>" SJ},
      /* a meta past the window is not read */
      {HTS_MARK_HTML, "Shift_JIS", C1088 "<meta charset=shift-jis><p>" SJ, 0,
       SJMETA C1088 "<meta charset=shift-jis><p>" SJ},
      {HTS_MARK_HTML, "x\"><b>", "<p>" SJ, 0, NULL},
      {HTS_MARK_HTML, "", "<p>" SJ, 0, NULL},
      /* a script can only say UTF-8 */
      {HTS_MARK_SCRIPT, "utf-8", "var s = \"\xe4\xb8\xad\\\"\";", 0,
       BOM8 "var s = \"\xe4\xb8\xad\\\"\";"},
      {HTS_MARK_SCRIPT, "Shift_JIS", "var s = \"" SJ "\";", 0, NULL},
      {HTS_MARK_SCRIPT, "utf-8", "var s = \"a\";", 0, NULL},
      {HTS_MARK_SCRIPT, "utf-8", BOM8 "var s = \"\xe4\xb8\xad\";", 0, NULL},
      {HTS_MARK_STYLE, "Shift_JIS", "a { content: \"" SJ "\" }", 0,
       "@charset \"Shift_JIS\";a { content: \"" SJ "\" }"},
      {HTS_MARK_STYLE, "Shift_JIS", "@charset \"utf-8\";a{content:\"" SJ "\"}",
       0, "@charset \"Shift_JIS\";@charset \"utf-8\";a{content:\"" SJ "\"}"},
      {HTS_MARK_STYLE, "Shift_JIS",
       "@charset \"shift_jis\";a{content:\"" SJ "\"}", 0, NULL},
  };

  size_t i;
  int fail = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const size_t len = cases[i].len != 0 ? cases[i].len : strlen(cases[i].body);
    const hts_span body = hts_span_at(cases[i].body, len);
    const char *const want = cases[i].want;
    /* a NUL in body also cuts want, after the mark */
    const size_t want_len =
        want != NULL ? len + strlen(want) - strlen(cases[i].body) : len;
    char mark[256];
    char out[2048];
    size_t at = 7;
    hts_boolean got;

    memset(mark, 'X', sizeof(mark));
    got = hts_charset_mark(cases[i].kind, cases[i].charset, body, &at,
                           HTS_BUF(mark));
    if (got != (want != NULL) || at > len || len + strlen(mark) > sizeof(out) ||
        (!got && (at != 0 || mark[0] != '\0'))) {
      fprintf(stderr, "case %d: got %d, at %d, mark '%s'\n", (int) i, got,
              (int) at, mark);
      fail++;
      continue;
    }
    memcpy(out, body.p, at);
    memcpy(out + at, mark, strlen(mark));
    memcpy(out + at + strlen(mark), body.p + at, len - at);
    if (len + strlen(mark) != want_len ||
        memcmp(out, want != NULL ? want : body.p, want_len) != 0) {
      fprintf(stderr, "case %d: wrong copy, mark '%s' at %d\n", (int) i, mark,
              (int) at);
      fail++;
    }
  }
  fail += st_script_utf8();
  return st_verdict("charset-mark", fail);
}

/* Does uc read through hts_fsfold_next() as want, or as itself if NULL? */
static hts_boolean fsfold_reads(hts_UCS4 uc, const char *want) {
  char in[8];
  const size_t n = hts_writeUTF8(uc, HTS_BUF(in));
  hts_span rest = hts_span_at(in, n);
  const hts_span got = hts_fsfold_next(&rest);

  if (n != 0 && hts_span_empty(rest) &&
      hts_span_eq(got, want != NULL ? hts_span_of(want) : hts_span_at(in, n)))
    return HTS_TRUE;
  printf("fsfold: U+%04X read as '%.*s'\n", (unsigned) uc, (int) got.len,
         got.p);
  return HTS_FALSE;
}

/* Read the one code point uc through hts_fsfold_next(), encoded in IN. */
static hts_span fsfold_one(hts_UCS4 uc, hts_buf in) {
  hts_span rest = hts_span_at(in.p, hts_writeUTF8(uc, in));

  return hts_fsfold_next(&rest);
}

/* hts_fsfold_next() reads every mapped code point, and leaves its neighbours.
 */
static int st_fsfold(httrackp *opt, int argc, char **argv) {
  /* want NULL: the code point reads as its own bytes */
  static const struct {
    hts_UCS4 uc;
    const char *want;
  } folds[] = {
      {0xDF, "ss"},    {0x1E9E, "ss"},  {0x130, "i"},    {0x131, "i"},
      {0x17F, "s"},    {0x212A, "k"},   {0x37E, ";"},    {0x1FEF, "`"},
      {0xFB00, "ff"},  {0xFB01, "fi"},  {0xFB02, "fl"},  {0xFB03, "ffi"},
      {0xFB04, "ffl"}, {0xFB05, "st"},  {0xFB06, "st"},  {0xFAFF, NULL},
      {0xFB07, NULL},  {0xAD, ""},      {0x34F, ""},     {0x61C, ""},
      {0x115F, ""},    {0x1160, ""},    {0x17B4, ""},    {0x17B5, ""},
      {0x180B, ""},    {0x180F, ""},    {0x180A, NULL},  {0x1810, NULL},
      {0x200B, ""},    {0x200F, ""},    {0x200A, NULL},  {0x2010, NULL},
      {0x202A, ""},    {0x202E, ""},    {0x2029, NULL},  {0x202F, NULL},
      {0x2060, ""},    {0x206F, ""},    {0x205F, NULL},  {0x2070, NULL},
      {0x3164, ""},    {0xFE00, ""},    {0xFE0F, ""},    {0xFDFF, NULL},
      {0xFE10, NULL},  {0xFEFF, ""},    {0xFFA0, ""},    {0xFFF0, ""},
      {0xFFF8, ""},    {0xFFEF, NULL},  {0xFFF9, NULL},  {0x1BCA0, ""},
      {0x1BCA3, ""},   {0x1BC9F, NULL}, {0x1BCA4, NULL}, {0x1D173, ""},
      {0x1D17A, ""},   {0x1D172, NULL}, {0x1D17B, NULL}, {0xE0000, ""},
      {0xE0001, ""},   {0xE0FFF, ""},   {0xDFFFF, NULL}, {0xE1000, NULL},
      {0x3A3, NULL},
  };

  /* a Latin-1 letter reads lowercased and decomposed */
  static const struct {
    hts_UCS4 uc;
    const char *want;
  } latin1[] = {
      {0xC0, "a\xcc\x80"}, {0xC9, "e\xcc\x81"}, {0xE9, "e\xcc\x81"},
      {0xC7, "c\xcc\xa7"}, {0xFF, "y\xcc\x88"}, {0xC6, "\xc3\xa6"},
      {0xDE, "\xc3\xbe"},  {0xE6, NULL},        {0xD7, NULL},
      {0xF7, NULL},        {0xBF, NULL},        {0x100, NULL},
  };

  /* hts_fsfold_prefix(s, name), and how many bytes of s it reads */
  static const struct {
    const char *s, *name;
    size_t want;
  } prefixes[] = {
      {"HTS-cache", "hts-", 4},
      {"ht\xc5\xbf-cache", "hts-", 5},
      {"\xc2\xadhts\xe2\x80\x8c-x", "hts-", 9},
      {"hts\xe2\x80\x8c", "hts", 3},
      {"\xef\xac\x83x", "ffi", 3},
      {"\xef\xac\x83", "ff", 0},
      {"hts", "hts-", 0},
      {"hts\xff", "hts-", 0},
      {"", "a", 0},
  };

  size_t i;
  int fail = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(folds) / sizeof(folds[0]); i++)
    if (!fsfold_reads(folds[i].uc, folds[i].want))
      fail = 1;
  for (i = 0; i < sizeof(latin1) / sizeof(latin1[0]); i++)
    if (!fsfold_reads(latin1[i].uc, latin1[i].want))
      fail = 1;
  /* each Latin-1 capital reads as its small letter, 0x20 above it */
  for (i = 0xC0; i <= 0xDE; i++) {
    char up[8], low[8];
    const hts_span u = fsfold_one((hts_UCS4) i, HTS_BUF(up));
    const hts_span l = fsfold_one((hts_UCS4) i + 0x20, HTS_BUF(low));

    if (i != 0xD7 && (!hts_span_eq(u, l) || u.p == up)) {
      printf("fsfold: U+%04X does not read as U+%04X\n", (unsigned) i,
             (unsigned) i + 0x20);
      fail = 1;
    }
  }
  /* a byte that is not UTF-8 reads as itself, one at a time */
  {
    hts_span rest = hts_span_of("\xe2\x80x");
    const hts_span got = hts_fsfold_next(&rest);

    if (!hts_span_eq(got, hts_span_of("\xe2")) || rest.len != 2) {
      printf("fsfold: a truncated sequence read as %u bytes\n",
             (unsigned) got.len);
      fail = 1;
    }
  }
  for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
    const size_t got = hts_fsfold_prefix(hts_span_of(prefixes[i].s),
                                         hts_span_of(prefixes[i].name));

    if (got != prefixes[i].want) {
      printf("fsfold: prefix %s of '%s' is %u bytes\n", prefixes[i].name,
             prefixes[i].s, (unsigned) got);
      fail = 1;
    }
  }
  return st_verdict("fsfold", fail);
}

const struct selftest_entry selftests_charset[] = {
    {"charset-mark", "",
     "hts_charset_mark() keeps a saved copy's HTTP charset, or leaves it alone",
     st_charset_mark},
    {"append-utf8-sized", "",
     "hts_appendStringUTF8() clips to the room its buffer has left",
     st_append_utf8_sized},
    {"charset", "<charset> <hex:..|string>",
     "convert a string to UTF-8 from a charset", st_charset},
    {"syscharset", "", "UTF-8 <-> system codepage conversion (WIN32 only)",
     st_syscharset},
    {"nobestfit", "",
     "no best-fit substitute when converting from UTF-8 (WIN32 only)",
     st_nobestfit},
    {"metacharset", "<html>", "extract the <meta> charset from an HTML page",
     st_metacharset},
    {"isutf8", "<hex:..|string>", "is the string valid UTF-8 (1/0)", st_isutf8},
    {"isidna", "<host>", "has the host an xn-- label (1/0)", st_isidna},
    {"idna-encode", "<host>", "encode a hostname to IDNA/punycode",
     st_idna_encode},
    {"idna-decode", "<host>", "decode an IDNA/punycode hostname",
     st_idna_decode},
    {"idna-oom", "<encode|decode> <N> <host>",
     "an IDNA conversion whose Nth realloct is refused", st_idna_oom},
    {"host-ascii", "", "hts_host_to_ascii() converts, bounds and refuses",
     st_host_ascii},
    {"copy-utf8", "", "hts_copyStringUTF8() clips on a sequence boundary",
     st_copy_utf8},
    {"entities", "<string> [encoding]", "unescape HTML entities", st_entities},
    {"entities-sweep", "<file>",
     "decode each 'name cp' line of <file> and its one-byte misses",
     st_entities_sweep},
    {"utf8-strict", "",
     "every UTF-8 reader and writer refuses overlongs and surrogates",
     st_utf8_strict},
    {"unescape-bounds", "", "unescapers reserve the NUL byte (no 1-byte OOB)",
     st_unescape_bounds},
    {"unescape-plus", "",
     "a '?' opens the query even as the first byte, so a later '+' is a space",
     st_unescape_plus},
    {"unescape-form", "", "form/ini percent-decoding keeps a malformed escape",
     st_unescape_form},
    {"unescape-ascii", "",
     "an escaped ASCII byte or a lone '%' ends a UTF-8 sequence",
     st_unescape_ascii},
    {"escape-append-room", "",
     "append_escape_*() tolerates a pointer-sized remainder",
     st_escape_append_room},
    {"escape-control", "[hex:..|string]",
     "escape_remove_control() terminates at the compacted end",
     st_escape_control},
    {"inplace-escape", "", "inplace_escape_* vs escape_* equivalence self-test",
     st_inplace_escape},
    {"escape-room", "", "sink_add_htmlescaped* reservation-factor self-test",
     st_escape_room},
    {"fsfold", "", "hts_fsfold_next() reads a name as a case-folding FS does",
     st_fsfold},
    {NULL, NULL, NULL, NULL},
};
