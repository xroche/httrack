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
/* File: htswizard_selftest.c subroutines:                      */
/*       self-tests for the interactive wizard                  */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include <limits.h>

/* The pattern answer n owes (adr, fil): a second implementation of the builder,
   with no bound of its own, to compare it against. */
static void wizardfilter_want(htsbuff *w, int n, const char *adr,
                              const char *fil, hts_boolean up) {
  htsbuff_cpy(w, n <= 2 ? "-" : "+");
  htsbuff_cat(w, adr);
  if (n == 2 || n == 6 || (n == 5 && up)) {
    htsbuff_cat(w, "/*");
    return;
  }
  if (*fil != '/')
    htsbuff_cat(w, "/");
  htsbuff_cat(w, fil);
  if (n == 1 || n == 5)
    htsbuff_cat(w, "*");
  else if (n == 7)
    htsbuff_cat(w, HTS_WIZARD_FILTER_SUFFIX);
}

/* A link of the given lengths: adr all 'a', fil a directory of 'b' ending on a
   slash for answers 1, 5 and 7 to anchor on, led by one when `slash`. */
static void wizardfilter_link(hts_buf adr, size_t adrlen, hts_buf fil,
                              size_t fillen, hts_boolean slash) {
  assertf(adrlen < adr.size && fillen >= 1 && fillen < fil.size);
  memset(adr.p, 'a', adrlen);
  adr.p[adrlen] = '\0';
  memset(fil.p, 'b', fillen);
  fil.p[0] = slash ? '/' : 'b';
  fil.p[fillen - 1] = '/';
  fil.p[fillen] = '\0';
}

/* Asserts every answer that emits a filter for (adr, fil) emits exactly what
   wizardfilter_want() owes, and returns the longest pattern seen. */
static size_t wizardfilter_emits(htsbuff *f, char *expect, const char *adr,
                                 const char *fil) {
  static const int answers[] = {0, 1, 2, 5, 6, 7};
  size_t i, up, longest = 0;

  for (i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
    for (up = 0; up < 2; up++) {
      const hts_boolean seek = up != 0 ? HTS_TRUE : HTS_FALSE;
      htsbuff w = htsbuff_ptr(expect, HTS_FILTER_SLOT_SIZE);

      wizardfilter_want(&w, answers[i], adr, fil, seek);
      hts_wizard_answer_filter(f, 0, answers[i], adr, fil, seek);
      assertf(strcmp(f->buf, expect) == 0);
      longest = f->len > longest ? f->len : longest;
    }
  }
  return longest;
}

/* Asserts answer `n` in `slot` emits `expect` for (adr, fil). */
static void emits(htsbuff *f, int slot, int n, const char *adr, const char *fil,
                  hts_boolean up, const char *expect, int line) {
  hts_wizard_answer_filter(f, slot, n, adr, fil, up);
  assertf_(strcmp(f->buf, expect) == 0, __FILE__, line);
}

/* Prints the filter answer <n> emits for (adr, fil) [up] in [slot]; with no
   arguments, asserts every answer against its expected pattern (#1119). */
static int st_wizardfilter(httrackp *opt, int argc, char **argv) {
  char pattern[HTS_FILTER_SLOT_SIZE];
  htsbuff f = htsbuff_array(pattern);

  if (argc >= 3) {
    hts_wizard_answer_filter(
        &f, argc >= 5 ? atoi(argv[4]) : 0, atoi(argv[0]), argv[1], argv[2],
        argc >= 4 && atoi(argv[3]) != 0 ? HTS_TRUE : HTS_FALSE);
    printf("%s\n", pattern);
    return 0;
  }
  /* the host-wide answers: 2 forbids, 5 (allowed to go up) and 6 authorize */
  emits(&f, 0, 2, "foo.com", "/index.html", HTS_FALSE, "-foo.com/*", __LINE__);
  emits(&f, 0, 5, "foo.com", "/dir/page.html", HTS_TRUE, "+foo.com/*",
        __LINE__);
  emits(&f, 0, 6, "foo.com", "/dir/page.html", HTS_FALSE, "+foo.com/*",
        __LINE__);
  /* the port is part of the host, the credentials are not */
  emits(&f, 0, 2, "foo.com:8080", "/x", HTS_FALSE, "-foo.com:8080/*", __LINE__);
  emits(&f, 0, 2, "user:pass@foo.com", "/x", HTS_FALSE, "-foo.com/*", __LINE__);
  emits(&f, 0, 5, "foo.com:8080", "/x", HTS_TRUE, "+foo.com:8080/*", __LINE__);
  emits(&f, 0, 5, "user:pass@foo.com", "/x", HTS_TRUE, "+foo.com/*", __LINE__);
  emits(&f, 0, 6, "foo.com:8080", "/x", HTS_FALSE, "+foo.com:8080/*", __LINE__);
  emits(&f, 0, 6, "user:pass@foo.com", "/x", HTS_FALSE, "+foo.com/*", __LINE__);

  /* the trailing slash is what keeps a longer host out */
  assertf(strjoker("foo.com/index.html", pattern + 1, NULL, NULL) != NULL);
  assertf(strjoker("foo.com/", pattern + 1, NULL, NULL) != NULL);
  assertf(strjoker("foo.com.evil.org/x", pattern + 1, NULL, NULL) == NULL);
  assertf(strjoker("foo.com:8080/x", pattern + 1, NULL, NULL) == NULL);

  /* the link and directory answers */
  emits(&f, 0, 0, "foo.com", "/dir/page.html", HTS_FALSE,
        "-foo.com/dir/page.html", __LINE__);
  emits(&f, 0, 0, "foo.com", "index.html", HTS_FALSE, "-foo.com/index.html",
        __LINE__);
  /* #1251: an answer we could not read records that same default, separator
     included */
  emits(&f, 0, -999, "foo.com", "/dir/page.html", HTS_FALSE,
        "-foo.com/dir/page.html", __LINE__);
  emits(&f, 0, -999, "foo.com", "index.html", HTS_FALSE, "-foo.com/index.html",
        __LINE__);
  emits(&f, 0, 1, "foo.com", "/dir/page.html", HTS_FALSE, "-foo.com/dir/*",
        __LINE__);
  emits(&f, 0, 1, "foo.com", "/page.html", HTS_FALSE, "-foo.com/*", __LINE__);
  emits(&f, 0, 5, "foo.com", "/dir/page.html", HTS_FALSE, "+foo.com/dir/*",
        __LINE__);
  emits(&f, 0, 7, "foo.com", "/dir/page.html", HTS_FALSE,
        "+foo.com/dir/*[file]", __LINE__);
  /* answer 1 collapses a doubled trailing slash, answers 5 and 7 keep it */
  emits(&f, 0, 1, "foo.com", "/dir//page.html", HTS_FALSE, "-foo.com/dir/*",
        __LINE__);
  emits(&f, 0, 5, "foo.com", "/dir//page.html", HTS_FALSE, "+foo.com/dir//*",
        __LINE__);
  emits(&f, 0, 7, "foo.com", "/dir//page.html", HTS_FALSE,
        "+foo.com/dir//*[file]", __LINE__);
  /* no directory to anchor on, so answers 1, 5 and 7 emit nothing */
  emits(&f, 0, 1, "foo.com", "page.html", HTS_FALSE, "", __LINE__);
  emits(&f, 0, 5, "foo.com", "page.html", HTS_FALSE, "", __LINE__);
  emits(&f, 0, 7, "foo.com", "page.html", HTS_FALSE, "", __LINE__);

  /* A long link must emit its full pattern, because clipping would widen it. */
  {
    const size_t urlmax = HTS_URLMAXSIZE * 2 - 1; /* the engine's adr and fil */
    char *adr = malloct(urlmax + 1);
    char *fil = malloct(urlmax + 1);
    const hts_buf adrb = hts_buf_at(adr, urlmax + 1);
    const hts_buf filb = hts_buf_at(fil, urlmax + 1);
    char *expect = malloct(HTS_FILTER_SLOT_SIZE);
    size_t total;

    for (total = 2040; total <= 2048; total++) {
      const size_t adrlen = total / 2, fillen = total - 1 - adrlen;

      wizardfilter_link(adrb, adrlen, filb, fillen, HTS_TRUE);
      wizardfilter_emits(&f, expect, adr, fil);
    }
    /* the maximum fills both buffers and the slot, NUL included */
    wizardfilter_link(adrb, urlmax, filb, urlmax, HTS_FALSE);
    assertf(wizardfilter_emits(&f, expect, adr, fil) ==
            HTS_FILTER_SLOT_SIZE - 1);
    freet(adr);
    freet(fil);
    freet(expect);
  }

  /* a '*' of the link stays a literal byte in the rule, never a wildcard */
  emits(&f, 0, 5, "h.example", "/a*b/r", HTS_FALSE, "+h.example/a*(\\*)b/*",
        __LINE__);
  assertf(strjoker("h.example/a*b/x", pattern + 1, NULL, NULL) != NULL);
  assertf(strjoker("h.example/aZZb/x", pattern + 1, NULL, NULL) == NULL);
  assertf(strjoker("h.example/a**b/x", pattern + 1, NULL, NULL) == NULL);
  emits(&f, 0, 2, "u:p*@h*.example", "/x", HTS_FALSE, "-h*(\\*).example/*",
        __LINE__);
  emits(&f, 0, HTS_WIZARD_SCOPE_INCLUDE, "w*.example.org", "/x", HTS_FALSE,
        "+*.w*(\\*).example.org/*", __LINE__);
  /* so a server cannot make every later link pay for its pattern */
  {
    char fil[3 * HTS_WIZARD_STARS_MAX + 8], url[512], want[512];
    size_t i, steps = 0, maxsteps = 0;

    fil[0] = '/';
    strcpybuff(want, "+h.example/");
    for (i = 0; i < HTS_WIZARD_STARS_MAX; i++) {
      memcpy(fil + 1 + 2 * i, "*a", 2);
      strcatbuff(want, "*(\\*)a");
    }
    memcpy(fil + 1 + 2 * HTS_WIZARD_STARS_MAX, "0/r", 4);
    strcatbuff(want, "0/*");
    emits(&f, 0, 5, "h.example", fil, HTS_FALSE, want, __LINE__);
    strcpybuff(url, "h.example/");
    for (i = 0; i < 200; i++)
      strcatbuff(url, "a");
    strcatbuff(url, "/b");
    assertf(strjoker_bounds(url, pattern + 1, &steps, &maxsteps, NULL, NULL) ==
            NULL);
    assertf(steps < maxsteps / 1000);
    /* one star more than a rule copies: no rule at all */
    memmove(fil + 3, fil + 1, strlen(fil + 1) + 1);
    memcpy(fil + 1, "*a", 2);
    emits(&f, 0, 5, "h.example", fil, HTS_FALSE, "", __LINE__);
    emits(&f, 0, 1, "h.example", fil, HTS_FALSE, "", __LINE__);
    emits(&f, 0, 7, "h.example", fil, HTS_FALSE, "", __LINE__);
    /* a '*' the rule does not copy does not count */
    strcpybuff(fil, "/d/p?q=");
    for (i = 0; i <= HTS_WIZARD_STARS_MAX; i++)
      strcatbuff(fil, "*");
    emits(&f, 0, 5, "h.example", fil, HTS_FALSE, "+h.example/d/*", __LINE__);
    emits(&f, 0, 6, "h.example", fil, HTS_FALSE, "+h.example/*", __LINE__);
    emits(&f, 0, 7, "h.example", fil, HTS_FALSE, "+h.example/d/*[file]",
          __LINE__);
    emits(&f, 0, 0, "h.example", fil, HTS_FALSE, "", __LINE__);
    /* a scope rule counts only the '*' of the suffix it copies */
    url[0] = '\0';
    for (i = 0; i <= HTS_WIZARD_STARS_MAX; i++)
      strcatbuff(url, "*");
    strcatbuff(url, ".w*.example.org");
    emits(&f, 0, HTS_WIZARD_SCOPE_INCLUDE + 1, url, "/x", HTS_FALSE,
          "+*.w*(\\*).example.org/*", __LINE__);
  }
  /* a starry rule one byte too long for the slot is refused, not clipped */
  {
    const size_t urlmax = HTS_URLMAXSIZE * 2 - 1;
    char *adr = malloct(urlmax + 1);
    char *fil = malloct(urlmax + 1);
    size_t fillen;

    memset(adr, 'a', urlmax);
    adr[urlmax] = '\0';
    for (fillen = urlmax - 4; fillen <= urlmax - 3; fillen++) {
      /* "-", adr, then fil with its three '*' grown to WIZARD_STAR */
      const size_t len = 1 + urlmax + fillen + 3 * 4;

      memset(fil, 'b', fillen);
      memcpy(fil, "/***", 4);
      fil[fillen] = '\0';
      hts_wizard_answer_filter(&f, 0, HTS_WIZARD_IGNORE_LINK, adr, fil,
                               HTS_FALSE);
      assertf(f.len == (len < HTS_FILTER_SLOT_SIZE ? len : 0));
    }
    freet(adr);
    freet(fil);
  }

  /* the answers that add no filter at all */
  emits(&f, 0, -1, "foo.com", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 0, 3, "foo.com", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 0, 4, "foo.com", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 0, 50, "foo.com", "/x", HTS_FALSE, "", __LINE__);
  /* only slot 0 is ever filled outside the host-scope answers */
  emits(&f, 1, 2, "foo.com", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 1, 6, "foo.com", "/x", HTS_FALSE, "", __LINE__);

  /* the host-scope answers (#1117): both slots, the starred one missing the
     apex is why the second exists */
#define SCOPE_IN HTS_WIZARD_SCOPE_INCLUDE
#define SCOPE_EX HTS_WIZARD_SCOPE_EXCLUDE
  emits(&f, 0, SCOPE_IN, "www.example.co.uk", "/x", HTS_FALSE,
        "+*.www.example.co.uk/*", __LINE__);
  emits(&f, 1, SCOPE_IN, "www.example.co.uk", "/x", HTS_FALSE,
        "+www.example.co.uk/*", __LINE__);
  emits(&f, 0, SCOPE_IN + 1, "www.example.co.uk", "/x", HTS_FALSE,
        "+*.example.co.uk/*", __LINE__);
  emits(&f, 1, SCOPE_IN + 1, "www.example.co.uk", "/x", HTS_FALSE,
        "+example.co.uk/*", __LINE__);
  emits(&f, 0, SCOPE_EX + 1, "www.example.co.uk", "/x", HTS_FALSE,
        "-*.example.co.uk/*", __LINE__);
  emits(&f, 1, SCOPE_EX + 1, "www.example.co.uk", "/x", HTS_FALSE,
        "-example.co.uk/*", __LINE__);
  /* the port rides along, the credentials do not */
  emits(&f, 0, SCOPE_IN + 1, "www.foo.com:8080", "/x", HTS_FALSE,
        "+*.foo.com:8080/*", __LINE__);
  emits(&f, 1, SCOPE_IN, "user:pass@www.foo.com", "/x", HTS_FALSE,
        "+www.foo.com/*", __LINE__);
  /* #1251: a host with no domain below takes the answer on the host itself */
  emits(&f, 0, SCOPE_IN + 2, "www.foo.com", "/x", HTS_FALSE, "+www.foo.com/*",
        __LINE__);
  emits(&f, 1, SCOPE_IN + 2, "www.foo.com", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 0, SCOPE_IN, "127.0.0.1:8080", "/x", HTS_FALSE, "+127.0.0.1:8080/*",
        __LINE__);
  emits(&f, 0, SCOPE_IN, "user:pass@127.0.0.1", "/x", HTS_FALSE, "+127.0.0.1/*",
        __LINE__);
  emits(&f, 1, SCOPE_IN, "127.0.0.1:8080", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 0, SCOPE_EX, "localhost", "/x", HTS_FALSE, "-localhost/*",
        __LINE__);
  emits(&f, 0, SCOPE_EX, "[::1]", "/x", HTS_FALSE, "-[::1]/*", __LINE__);
  /* slot 2 is past the pair either way */
  emits(&f, 2, SCOPE_IN, "www.foo.com", "/x", HTS_FALSE, "", __LINE__);
  emits(&f, 2, SCOPE_IN, "127.0.0.1", "/x", HTS_FALSE, "", __LINE__);

  /* what the pair must and must not catch */
  emits(&f, 0, SCOPE_IN + 1, "www.example.co.uk", "/x", HTS_FALSE,
        "+*.example.co.uk/*", __LINE__);
  assertf(strjoker("a.b.example.co.uk/x", pattern + 1, NULL, NULL) != NULL);
  assertf(strjoker("example.co.uk/x", pattern + 1, NULL, NULL) == NULL);
  assertf(strjoker("notexample.co.uk/x", pattern + 1, NULL, NULL) == NULL);
  assertf(strjoker("example.co.uk.evil.com/x", pattern + 1, NULL, NULL) ==
          NULL);
  emits(&f, 1, SCOPE_IN + 1, "www.example.co.uk", "/x", HTS_FALSE,
        "+example.co.uk/*", __LINE__);
  assertf(strjoker("example.co.uk/x", pattern + 1, NULL, NULL) != NULL);
  assertf(strjoker("notexample.co.uk/x", pattern + 1, NULL, NULL) == NULL);
#undef SCOPE_IN
#undef SCOPE_EX
  printf("wizardfilter self-test OK\n");
  return 0;
}

/* Asserts scope `k` of `question` is `expect`. */
static void scope_is(const char *question, int k, const char *expect,
                     int line) {
  char scope[HTS_URLMAXSIZE];

  assertf_(hts_wizard_host_scope(question, k, scope, sizeof(scope)), __FILE__,
           line);
  assertf_(strcmp(scope, expect) == 0, __FILE__, line);
}

/* Asserts `question` has no scope `k` in `size` bytes. Poisoned first, because
   comparing against '\0' cannot see a clear that never ran. */
static void no_scope_sized(const char *question, int k, size_t size, int line) {
  char scope[HTS_URLMAXSIZE];

  memset(scope, 'X', sizeof(scope));
  assertf_(!hts_wizard_host_scope(question, k, scope, size), __FILE__, line);
  assertf_(scope[0] == '\0', __FILE__, line);
}

static void no_scope(const char *question, int k, int line) {
  no_scope_sized(question, k, HTS_URLMAXSIZE, line);
}

/* Prints the domain scopes offered for <question>; with no argument, asserts
   the enumeration (#1117). */
static int st_wizardscope(httrackp *opt, int argc, char **argv) {
  char scope[HTS_URLMAXSIZE];
  int k;

  if (argc >= 1) {
    for (k = 0; hts_wizard_host_scope(argv[0], k, scope, sizeof(scope)); k++)
      printf("%d %s\n", k, scope);
    return 0;
  }
  /* k widens by one label at a time, starting at the host itself */
  scope_is("download.example.co.uk/x", 0, "download.example.co.uk", __LINE__);
  scope_is("download.example.co.uk/x", 1, "example.co.uk", __LINE__);
  scope_is("download.example.co.uk/x", 2, "co.uk", __LINE__);
  no_scope("download.example.co.uk/x", 3, __LINE__); /* "uk" is a bare TLD */
  scope_is("example.com", 0, "example.com",
           __LINE__); /* an adr with no fil works */
  no_scope("example.com", 1, __LINE__);
  no_scope("localhost/x", 0, __LINE__); /* nothing to widen into */
  no_scope("download.example.co.uk/x", -1, __LINE__);

  /* protocol and credentials are stripped, the port kept */
  scope_is("ftp://user:pass@www.foo.com/x", 1, "foo.com", __LINE__);
  scope_is("www.foo.com:8080/x", 0, "www.foo.com:8080", __LINE__);
  scope_is("www.foo.com:8080/x", 1, "foo.com:8080", __LINE__);
  no_scope("www.foo.com:8080/x", 2, __LINE__);
  /* a path that carries dots or a colon must not be read as host labels */
  scope_is("foo.com/a.b.c/d:e", 0, "foo.com", __LINE__);
  no_scope("foo.com/a.b.c/d:e", 1, __LINE__);

  /* the shared predicate: a dotless run of digits is a hostname, not an IP */
  assertf(hts_host_is_ipv4(hts_span_of("1.2.3.4")));
  assertf(!hts_host_is_ipv4(hts_span_of("12345")));
  assertf(!hts_host_is_ipv4(hts_span_of("foo.com")));

  /* an IP literal splits on dots without being a domain */
  no_scope("192.168.1.1/x", 0, __LINE__);
  no_scope("192.168.1.1:8080/x", 0, __LINE__);
  no_scope("[3ffe:b80:1234::1]/x", 0, __LINE__);
  /* the dots inside this one reach the label walk unless brackets are refused
   */
  no_scope("[::ffff:1.2.3.4]/x", 0, __LINE__);

  /* the root label of a fully-qualified host is not a label */
  scope_is("www.foo.com./x", 0, "www.foo.com.", __LINE__);
  scope_is("www.foo.com./x", 1, "foo.com.", __LINE__);
  no_scope("www.foo.com./x", 2, __LINE__); /* "com." is still a bare TLD */
  no_scope(".", 0, __LINE__);

  /* the destination must fit the scope and its terminator, and never truncate
   */
  {
    const char *q = "www.example.com/x";
    const size_t need = strlen("www.example.com");

    memset(scope, 'X', sizeof(scope));
    assertf(hts_wizard_host_scope(q, 0, scope, need + 1));
    assertf(strcmp(scope, "www.example.com") == 0);
    no_scope_sized(q, 0, need, __LINE__);
    no_scope_sized(q, 0, 4, __LINE__);
    no_scope_sized(q, 0, 1, __LINE__);
  }
  printf("wizardscope self-test OK\n");
  return 0;
}

/* #1117: which host-scope range an answer falls in. */
static int st_wizardscopeanswer(httrackp *opt, int argc, char **argv) {
#define ANSWER(n, expect) assertf(hts_wizard_scope_answer(n) == (expect))
  /* the plain answers, and the boundary just below the first range */
  ANSWER(-999, HTS_DEFAULT);
  ANSWER(-1, HTS_DEFAULT);
  ANSWER(0, HTS_DEFAULT);
  ANSWER(7, HTS_DEFAULT);
  ANSWER(50, HTS_DEFAULT);
  ANSWER(HTS_WIZARD_SCOPE_INCLUDE - 1, HTS_DEFAULT);
  /* include runs up to the exclude base, and exclude has no upper end */
  ANSWER(HTS_WIZARD_SCOPE_INCLUDE, HTS_FALSE);
  ANSWER(HTS_WIZARD_SCOPE_EXCLUDE - 1, HTS_FALSE);
  ANSWER(HTS_WIZARD_SCOPE_EXCLUDE, HTS_TRUE);
  ANSWER(INT_MAX, HTS_TRUE);
#undef ANSWER
  printf("wizardscopeanswer self-test OK\n");
  return 0;
}

/* Poison: comparing the recursion cap against 0 would not see a stray write of
   the level the crawl uses. */
#define PRIO_UNSET 42

/* Answers `n` over a link left at `in`, then checks the verdict. */
static void applies(httrackp *opt, int n, int in, int forbidden, int stop,
                    int prio, int line) {
  int url = in, depth = PRIO_UNSET;

  opt->wizard = HTS_WIZARD_ASK;
  hts_wizard_apply_verdict(opt, n, "foo.com", "/a/b.html", &url, &depth);
  assertf_(url == forbidden, __FILE__, line);
  assertf_(opt->wizard == (stop ? HTS_WIZARD_AUTO : HTS_WIZARD_ASK), __FILE__,
           line);
  assertf_(depth == prio, __FILE__, line);
}

/* Asserts the one log line answer `n` leaves for `adr`, "" for none. */
static void warns(httrackp *opt, int n, const char *adr, const char *expect,
                  int line) {
  char text[HTS_URLMAXSIZE];
  FILE *const log = tmpfile();
  int url = 0, depth = PRIO_UNSET;

  assertf_(log != NULL, __FILE__, line);
  opt->log = log;
  hts_wizard_apply_verdict(opt, n, adr, "/a/b.html", &url, &depth);
  rewind(log);
  if (fgets(text, (int) sizeof(text), log) == NULL)
    text[0] = '\0';
  /* the wanted text, an empty log where there is none, nothing after it */
  assertf_(strstr(text, expect) != NULL &&
               (expect[0] != '\0') == (text[0] != '\0') &&
               fgets(text, (int) sizeof(text), log) == NULL,
           __FILE__, line);
  fclose(log);
}

/* Prints what answer `n` does to the crawl; with no arguments, asserts every
   answer, on an undecided, an allowed and an already refused link. */
static int st_wizardverdict(httrackp *opt, int argc, char **argv) {
  const hts_wizard asked = opt->wizard;
  FILE *const projectlog = opt->log;
  int url, depth;

  url = -1; /* the undecided verdict the wizard is asked about */
  depth = PRIO_UNSET;
  opt->wizard = HTS_WIZARD_ASK;
  if (argc >= 1) {
    hts_wizard_apply_verdict(opt, atoi(argv[0]), "foo.com", "/a/b.html", &url,
                             &depth);
    printf("forbidden=%d stop=%d prio=%d\n", url,
           opt->wizard == HTS_WIZARD_AUTO, depth);
    opt->wizard = asked;
    return 0;
  }
  opt->log = NULL; /* the battery walks the answers that warn */
  /* '*' refuses and stops the questions */
  applies(opt, -1, 0, 1, 1, PRIO_UNSET, __LINE__);
  applies(opt, -1, 1, 1, 1, PRIO_UNSET, __LINE__);
  /* the refusing answers, 3 included although it emits no filter yet */
  applies(opt, 0, 0, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 1, 0, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 2, 0, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 3, 0, 1, 0, PRIO_UNSET, __LINE__);
  /* 4 caps the recursion, and takes the link like any accepting answer */
  applies(opt, 4, 0, 0, 0, 1, __LINE__);
  applies(opt, 4, 1, 1, 0, 1, __LINE__);
  /* an accepting answer never clears a refusal the crawl already computed */
  applies(opt, 5, 1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 6, 1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 7, 1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 50, 1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 6, 0, 0, 0, PRIO_UNSET, __LINE__);
  /* #1251: an answer we could not read refuses, like the empty one */
  applies(opt, -999, 0, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, -999, 1, 1, 0, PRIO_UNSET, __LINE__);
  /* both ends of each scope range: include allows, exclude forbids */
  applies(opt, HTS_WIZARD_SCOPE_INCLUDE, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, HTS_WIZARD_SCOPE_EXCLUDE - 1, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, HTS_WIZARD_SCOPE_EXCLUDE, 0, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, INT_MAX, 0, 1, 0, PRIO_UNSET, __LINE__);
  /* an answer in no range never overturns an accept or a refusal */
  applies(opt, 8, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, 8, 1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 999, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, -2, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, -1000, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, INT_MIN, 0, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, HTS_WIZARD_SCOPE_INCLUDE - 1, 0, 0, 0, PRIO_UNSET, __LINE__);
  /* an answer that does not refuse leaves the link allowed, never undecided */
  applies(opt, 4, -1, 0, 0, 1, __LINE__);
  applies(opt, 5, -1, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, 6, -1, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, 7, -1, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, 50, -1, 0, 0, PRIO_UNSET, __LINE__);
  applies(opt, 8, -1, 0, 0, PRIO_UNSET,
          __LINE__); /* -999 is #1259's, not asserted here */
  applies(opt, HTS_WIZARD_SCOPE_INCLUDE, -1, 0, 0, PRIO_UNSET, __LINE__);
  /* and one that does refuse must still refuse it */
  applies(opt, -1, -1, 1, 1, PRIO_UNSET, __LINE__);
  applies(opt, 0, -1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 1, -1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 2, -1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, 3, -1, 1, 0, PRIO_UNSET, __LINE__);
  applies(opt, HTS_WIZARD_SCOPE_EXCLUDE, -1, 1, 0, PRIO_UNSET, __LINE__);
  /* an answer the engine can honour in full says nothing */
  warns(opt, 6, "foo.com", "", __LINE__);
  warns(opt, 8, "foo.com", "unknown answer 8", __LINE__);
  warns(opt, HTS_WIZARD_SCOPE_INCLUDE, "www.foo.com", "", __LINE__);
  /* #1251: the answers the engine cannot honour as asked */
  warns(opt, -999, "foo.com", "could not read your answer", __LINE__);
  warns(opt, HTS_WIZARD_SCOPE_INCLUDE, "127.0.0.1", "has no domain above it",
        __LINE__);
  warns(opt, HTS_WIZARD_SCOPE_EXCLUDE + 5, "www.foo.com",
        "has no domain above it", __LINE__);

  opt->log = projectlog;
  opt->wizard = asked;
  printf("wizardverdict self-test OK\n");
  return 0;
}

#undef PRIO_UNSET

/* Prints the answer code of the reply <text>; with no argument, asserts the
   empty and NULL replies. */
static int st_wizardreply(httrackp *opt, int argc, char **argv) {
  if (argc >= 1) {
    printf("%d\n", hts_wizard_parse_reply(argv[0]));
    return 0;
  }
  assertf(hts_wizard_parse_reply(NULL) == 0);
  assertf(hts_wizard_parse_reply("") == 0);
  printf("wizardreply self-test OK\n");
  return 0;
}

/* Prints the -l verdict for hosts <a> <b>: 1 same TLD, 0 not, -1 unknown. */
static int st_wizardtld(httrackp *opt, int argc, char **argv) {
  (void) opt;
  if (argc != 2)
    return 1;
  printf("%d\n", hts_travel_same_tld(argv[0], argv[1]));
  return 0;
}

/* Asserts the prompt asked about (adr, fil) is `expect`. */
static void asks(const char *adr, const char *fil, const char *expect,
                 int line) {
  char prompt[HTS_URLMAXSIZE * 2];

  hts_wizard_prompt_url(HTS_BUF(prompt), adr, fil);
  assertf_(strcmp(prompt, expect) == 0, __FILE__, line);
}

/* Prints the prompt the wizard asks about <adr> <fil>; with no argument,
   asserts it. */
static int st_wizardprompt(httrackp *opt, int argc, char **argv) {
  char prompt[HTS_URLMAXSIZE * 2];
  char adr[HTS_URLMAXSIZE], fil[HTS_URLMAXSIZE * 2];

  if (argc >= 2) {
    hts_wizard_prompt_url(HTS_BUF(prompt), argv[0], argv[1]);
    printf("%s\n", prompt);
    return 0;
  }
  asks("foo.com", "/dir/page.html", "foo.com/dir/page.html", __LINE__);
  asks("foo.com:8080", "/", "foo.com:8080/", __LINE__);
  asks("user:pass@foo.com", "/x", "user:pass@foo.com/x", __LINE__);
  /* the separator, for the slash-less forms the parser does not emit today */
  asks("foo.com", "index.html", "foo.com/index.html", __LINE__);
  asks("foo.com", "", "foo.com/", __LINE__);

  /* #1251: a clipped link still names its host in the prompt */
  memset(adr, 'a', sizeof(adr) - 1);
  adr[sizeof(adr) - 1] = '\0';
  memset(fil, 'b', sizeof(fil) - 1);
  fil[sizeof(fil) - 1] = '\0';
  fil[0] = '/';
  hts_wizard_prompt_url(HTS_BUF(prompt), adr, fil);
  assertf(strlen(prompt) == sizeof(prompt) - 1);
  assertf(strncmp(prompt, adr, sizeof(adr) - 1) == 0);
  assertf(prompt[sizeof(adr) - 1] == '/');
  /* and again with the separator to insert, which eats one more byte */
  fil[0] = 'b';
  hts_wizard_prompt_url(HTS_BUF(prompt), adr, fil);
  assertf(strlen(prompt) == sizeof(prompt) - 1);
  assertf(strncmp(prompt, adr, sizeof(adr) - 1) == 0);
  assertf(prompt[sizeof(adr) - 1] == '/');
  assertf(prompt[sizeof(adr)] == 'b');
  /* a host alone long enough to fill it leaves no room for either */
  memset(fil, 'b', sizeof(fil) - 1);
  fil[0] = '/';
  hts_wizard_prompt_url(HTS_BUF(prompt), fil, fil);
  assertf(strlen(prompt) == sizeof(prompt) - 1);
  assertf(strncmp(prompt, fil, sizeof(prompt) - 1) == 0);

  printf("wizardprompt self-test OK\n");
  return 0;
}

/* Resets the wizard's filter array to the command-line filters `cmd`
   (NULL-terminated). */
static void wz_seed(httrackp *opt, char **filters, int *filptr,
                    const char *const *cmd) {
  int i;

  *filptr = 0;
  opt->wizard_filters = 0;
  for (i = 0; cmd != NULL && cmd[i] != NULL; i++)
    strlcpybuff(filters[(*filptr)++], cmd[i], HTS_FILTER_SLOT_SIZE);
}

/* Asserts the array holds exactly `want`, in order, naming the slot that
   differs. */
static void wz_holds(char **filters, int filptr, const char *const *want,
                     int line) {
  int i;

  for (i = 0; want[i] != NULL; i++) {
    if (i >= filptr || strcmp(filters[i], want[i]) != 0)
      fprintf(stderr, "filter %d: got [%s], want [%s]\n", i,
              i < filptr ? filters[i] : "<past the end>", want[i]);
    assertf_(i < filptr, __FILE__, line);
    assertf_(strcmp(filters[i], want[i]) == 0, __FILE__, line);
  }
  if (filptr != i)
    fprintf(stderr, "filter %d: got [%s], want nothing\n", i,
            i < filptr ? filters[i] : "<past the end>");
  assertf_(filptr == i, __FILE__, line);
}

/* The verdict the array as it stands gives `url`. */
static int wz_verdict(char **filters, int filptr, const char *url) {
  return fa_strjoker(HTS_JOKER_URL, filters, filptr, url, NULL, NULL, NULL);
}

/* Inserts answer `n` for (adr, fil), with seeker_up off. */
static int insert(httrackp *opt, int n, const char *adr, const char *fil) {
  return hts_wizard_insert_filters(opt, n, adr, fil, HTS_FALSE);
}

/* Drives hts_wizard_insert_filters(): prints the array the given answers build
   over the command-line filters, or asserts the precedence rules. */
static int st_wizardinsert(httrackp *opt, int argc, char **argv) {
  const htsfilters saved = opt->filters;
  const int savedwizard = opt->wizard_filters;
  const int savedmax = opt->maxfilter;
  char **filters = NULL;
  int filptr = 0;
  int i;

  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;
  opt->wizard_filters = 0;
  /* Answers are httrack.c's query3 codes; seeker_up is pinned off, so answer 5
     takes its directory branch (tests/264 covers the host one). */
#define HOLDS(filters, filptr, ...)                                            \
  do {                                                                         \
    const char *const want[] = {__VA_ARGS__, NULL};                            \
    wz_holds((filters), (filptr), want, __LINE__);                             \
  } while (0)
#define SEED(opt, filters, filptr, ...)                                        \
  do {                                                                         \
    const char *const cmd[] = {__VA_ARGS__, NULL};                             \
    wz_seed((opt), (filters), (filptr), cmd);                                  \
  } while (0)

  if (argc >= 2) {
    int sep = argc;

    for (i = 2; i < argc; i++) {
      if (strcmp(argv[i], "@") == 0) {
        sep = i;
        break;
      }
    }
    for (i = sep + 1;
         i < argc && filptr + HTS_WIZARD_MAX_FILTERS < opt->maxfilter; i++)
      strlcpybuff(filters[filptr++], argv[i], HTS_FILTER_SLOT_SIZE);
    for (i = 2; i < sep; i++)
      insert(opt, atoi(argv[i]), argv[0], argv[1]);
    for (i = 0; i < filptr; i++)
      printf("%s%s", i != 0 ? " " : "", filters[i]);
    printf("\n");
    goto done;
  }

  /* wizard_filters indexes one crawl's array, so binding another resets it */
  {
    char **other = NULL;
    int otherptr = 7;

    opt->wizard_filters = 3;
    filters_bind(opt, &other, &otherptr);
    assertf(opt->wizard_filters == 0);
    assertf(opt->filters.filters == &other && opt->filters.filptr == &otherptr);
    filters_bind(opt, &filters, &filptr);
  }

  /* a counter that outlived its array still cannot index past the end */
  SEED(opt, filters, &filptr, "-*.zip");
  opt->wizard_filters = 99;
  insert(opt, 6, "h", "/dir/two.html");
  assertf(opt->wizard_filters <= filptr);

  /* the user corrects "ignore this link" to "mirror the whole host" */
  wz_seed(opt, filters, &filptr, NULL);
  assertf(insert(opt, 0, "h", "/dir/one.html") == 1);
  HOLDS(filters, filptr, "-h/dir/one.html");
  assertf(opt->wizard_filters == 1);
  assertf(wz_verdict(filters, filptr, "h/dir/one.html") == -1);
  insert(opt, 6, "h", "/dir/two.html");
  HOLDS(filters, filptr, "-h/dir/one.html", "+h/*");
  assertf(opt->wizard_filters == 2);
  assertf(wz_verdict(filters, filptr, "h/dir/one.html") == 1);

  /* reversing the answers reverses the outcome, or the block is not ordered */
  wz_seed(opt, filters, &filptr, NULL);
  insert(opt, 6, "h", "/dir/two.html");
  insert(opt, 0, "h", "/dir/one.html");
  HOLDS(filters, filptr, "+h/*", "-h/dir/one.html");
  assertf(wz_verdict(filters, filptr, "h/dir/one.html") == -1);
  assertf(wz_verdict(filters, filptr, "h/dir/two.html") == 1);

  /* no answer reaches above the command line */
  SEED(opt, filters, &filptr, "-h/*.zip", "+h/keep/*");
  insert(opt, 6, "h", "/dir/two.html");
  HOLDS(filters, filptr, "+h/*", "-h/*.zip", "+h/keep/*");
  assertf(opt->wizard_filters == 1);
  assertf(wz_verdict(filters, filptr, "h/a.zip") == -1);
  assertf(wz_verdict(filters, filptr, "h/dir/two.html") == 1);

  /* the primary link records its scope first, so a later answer overrides it */
  wz_seed(opt, filters, &filptr, NULL);
  insert(opt, 7, "h", "/dir/index.html");
  insert(opt, 0, "h", "/dir/one.html");
  HOLDS(filters, filptr, "+h/dir/*[file]", "-h/dir/one.html");
  assertf(wz_verdict(filters, filptr, "h/dir/one.html") == -1);

  /* both halves of a host-scope answer land in the block, in emission order.
     The count returned is what the caller slices the block by, so assert it. */
  SEED(opt, filters, &filptr, "-*.zip");
  assertf(insert(opt, HTS_WIZARD_SCOPE_INCLUDE + 1, "www.example.co.uk",
                 "/x.html") == 2);
  HOLDS(filters, filptr, "+*.example.co.uk/*", "+example.co.uk/*", "-*.zip");
  assertf(opt->wizard_filters == 2);

  /* an answer that emits nothing leaves the block and the array unchanged */
  SEED(opt, filters, &filptr, "-*.zip");
  assertf(insert(opt, 4, "h", "/dir/one.html") == 0);
  assertf(insert(opt, 50, "h", "/dir/one.html") == 0);
  assertf(insert(opt, 3, "h", "/dir/one.html") == 0);
  HOLDS(filters, filptr, "-*.zip");
  assertf(opt->wizard_filters == 0);

  /* answers 1, 5 and 7 emit nothing when the file part has no directory */
  wz_seed(opt, filters, &filptr, NULL);
  insert(opt, 1, "h", "one.html");
  insert(opt, 5, "h", "one.html");
  insert(opt, 7, "h", "one.html");
  assertf(filptr == 0 && opt->wizard_filters == 0);

  printf("wizardinsert self-test OK\n");
done:
#undef HOLDS
#undef SEED
  freet(filters[0]);
  freet(filters);
  opt->filters = saved;
  opt->wizard_filters = savedwizard;
  opt->maxfilter = savedmax;
  return 0;
}

/* hts_acceptlink()'s verdict on a link found by the primary page, under -p
   `getmode` and -n `near`: 1 forbidden, 0 allowed, -1 no opinion. */
static int st_wizardnonhtml(httrackp *opt, int argc, char **argv) {
  const hts_wizard savedwizard = opt->wizard;
  const int savedgetmode = opt->getmode;
  const hts_tristate savednear = opt->nearlink;
  const hts_robots savedrobots = opt->robots;
  const int savedtravel = opt->travel;
  lien_url **savedliens = opt->liens;
  char adr[] = "www.example.com", fil[] = "/", sav[] = "index.html";
  lien_url primary, *liens[1];
  int prio = 0;

  if (argc != 4) {
    fprintf(stderr, "wizardnonhtml: <getmode> <near> <adr> <fil>\n");
    return 1;
  }
  memset(&primary, 0, sizeof(primary));
  primary.adr = adr;
  primary.fil = fil;
  primary.sav = sav;
  primary.depth = 5;
  liens[0] = &primary;
  opt->liens = liens;
  opt->wizard = HTS_WIZARD_NONE;
  opt->getmode = atoi(argv[0]);
  opt->nearlink = atoi(argv[1]) ? HTS_TRUE : HTS_FALSE;
  opt->robots = HTS_ROBOTS_NEVER;
  opt->travel = HTS_TRAVEL_SAME_ADDRESS;
  printf("verdict=%d\n", hts_acceptlink(opt, 0, argv[2], argv[3], NULL, NULL,
                                        HTS_FALSE, &prio, NULL));
  opt->liens = savedliens;
  opt->wizard = savedwizard;
  opt->getmode = savedgetmode;
  opt->nearlink = savednear;
  opt->robots = savedrobots;
  opt->travel = savedtravel;
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_wizard[] = {
    {"wizardfilter", "[<answer> <adr> <fil> [up [slot]]]",
     "filter emitted by a wizard answer", st_wizardfilter},
    {"wizardscope", "[<question>]",
     "domain scopes the wizard can offer for a host", st_wizardscope},
    {"wizardscopeanswer", "", "host-scope range of a wizard answer",
     st_wizardscopeanswer},
    {"wizardverdict", "[<answer>]", "what a wizard answer applies",
     st_wizardverdict},
    {"wizardprompt", "[<adr> <fil>]", "URL the wizard prompt asks about",
     st_wizardprompt},
    {"wizardreply", "[<text>]", "answer code of a wizard reply",
     st_wizardreply},
    {"wizardtld", "<a> <b>", "-l verdict on two hosts", st_wizardtld},
    {"wizardinsert", "[<adr> <fil> [answer...] [@ filter...]]",
     "where a wizard answer lands in the filter array", st_wizardinsert},
    {"wizardnonhtml", "<getmode> <near> <adr> <fil>",
     "-p and -n verdict on a link from the primary page", st_wizardnonhtml},
    {NULL, NULL, NULL, NULL},
};
