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
/* File: htsfilters_selftest.c subroutines:                     */
/*       self-tests for the wildcard filter matcher             */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

/* ------------------------------------------------------------ */
/* The individual self-tests. Each runs over argv[0..argc-1] and returns the */
/* process exit code (0 == success); a result line goes to stdout. */
/* ------------------------------------------------------------ */

static int st_filter(httrackp *opt, int argc, char **argv) {
  char *str, *pat;
  int matched;

  if (argc < 1) {
    fprintf(stderr, "filter: needs a filter pattern and a string\n");
    return 1;
  }
  /* exact-size heap copies so a sanitizer traps an over-read; a missing
     subject means "" (not reachable as a CLI arg) */
  str = strdupt(argc >= 2 ? argv[1] : "");
  pat = strdupt(argv[0]);
  matched = strjoker(str, pat, NULL, NULL) != NULL;
  printf("%s does %s %s\n", str, matched ? "match" : "NOT match", argv[0]);
  freet(str);
  freet(pat);
  return 0;
}

/* Size-aware filter verdict via fa_strjoker: a negative <size> means the size
   is still unknown (scan time), so a size rule like -*.jpg*[<10] must stay
   neutral. */
static int st_filtersize(httrackp *opt, int argc, char **argv) {
  LLint sz;
  int size_flag = 0, verdict, known;

  known = (argv[0][0] != '-'); /* "-1"/"-" => size unknown */
  sz = -1;
  if (known)
    sscanf(argv[0], LLintP, &sz);
  verdict = fa_strjoker(HTS_JOKER_URL, &argv[2], argc - 2, argv[1],
                        known ? &sz : NULL, known ? &size_flag : NULL, NULL);
  printf("verdict=%s size_flag=%d\n",
         verdict > 0   ? "allowed"
         : verdict < 0 ? "forbidden"
                       : "unknown",
         size_flag);
  return 0;
}

/* Mime-type filter verdict via fa_strjoker(HTS_JOKER_MIME): only mime: rules
 * apply. */
static int st_filtermime(httrackp *opt, int argc, char **argv) {
  int verdict;

  verdict = fa_strjoker(HTS_JOKER_MIME, &argv[1], argc - 1, argv[0], NULL, NULL,
                        NULL);
  printf("verdict=%s\n", verdict > 0   ? "allowed"
                         : verdict < 0 ? "forbidden"
                                       : "unknown");
  return 0;
}

/* SplitMix64: deterministic, platform-independent case generator. */
static uint64_t st_mix64(uint64_t *state) {
  uint64_t z = (*state += UINT64_C(0x9E3779B97F4A7C15));

  z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4B5B9);
  z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
  return z ^ (z >> 31);
}

/* Differential test: memoized strjoker vs the no-memo oracle on seeded random
   pattern/subject/size cases must agree on result, *size and *size_flag. */
static int st_filtermemo(httrackp *opt, int argc, char **argv) {
  static const char *const pieces[] = {
      "a",       "b",        "A",    "c",      ".",       "/",
      "?",       "*",        "*[a]", "*[ab]",  "*[a-c]",  "*[A-Z]",
      "*[<5]",   "*[>5]",    "*(a)", "*(a,b)", "*[file]", "*[path]",
      "*[name]", "*[param]", "*[]",  "*[\\a]", "*[a-"};
  static const char subject_chars[] = "abAc./?";
  uint64_t rng = UINT64_C(0x501);
  int iters = 20000, matched = 0, unmatched = 0;
  int it;

  if (argc >= 1)
    sscanf(argv[0], "%d", &iters);
  for (it = 0; it < iters; it++) {
    char pat[64], str[16];
    size_t pl = 0;
    const int npieces = (int) (st_mix64(&rng) % 5);
    const int slen = (int) (st_mix64(&rng) % 13);
    const int szsel = (int) (st_mix64(&rng) % 4); /* none/unknown/3/20 */
    LLint sz1, sz2, off1, off2;
    int i, flag1 = 0, flag2 = 0;
    char *hpat, *hstr;
    const char *adr;

    for (i = 0; i < npieces; i++) {
      const char *p =
          pieces[st_mix64(&rng) % (sizeof(pieces) / sizeof(pieces[0]))];
      const size_t len = strlen(p);

      if (len >= sizeof(pat) - pl)
        break;
      memcpy(pat + pl, p, len);
      pl += len;
    }
    pat[pl] = '\0';
    for (i = 0; i < slen; i++)
      str[i] = subject_chars[st_mix64(&rng) % (sizeof(subject_chars) - 1)];
    str[slen] = '\0';
    sz1 = sz2 = (szsel <= 1) ? -1 : (szsel == 2) ? 3 : 20;
    /* exact-size heap copies per run so a sanitizer traps any over-read */
    hpat = strdupt(pat);
    hstr = strdupt(str);
    adr = strjoker(hstr, hpat, szsel ? &sz1 : NULL, szsel ? &flag1 : NULL);
    off1 = adr != NULL ? (LLint) (adr - hstr) : -1;
    freet(hpat);
    freet(hstr);
    hpat = strdupt(pat);
    hstr = strdupt(str);
    adr =
        strjoker_nomemo(hstr, hpat, szsel ? &sz2 : NULL, szsel ? &flag2 : NULL);
    off2 = adr != NULL ? (LLint) (adr - hstr) : -1;
    freet(hpat);
    freet(hstr);
    if (off1 != off2 || sz1 != sz2 || flag1 != flag2) {
      printf("filtermemo MISMATCH pat=[%s] str=[%s] szsel=%d: "
             "off %d/%d size %d/%d flag %d/%d\n",
             pat, str, szsel, (int) off1, (int) off2, (int) sz1, (int) sz2,
             flag1, flag2);
      return 1;
    }
    if (off1 >= 0)
      matched++;
    else
      unmatched++;
  }
  /* both polarities must occur or the test proves nothing */
  assertf(matched > 0 && unmatched > 0);
  printf("filtermemo: %d cases OK\n", iters);
  return 0;
}

/* Merged two-form filter verdict via fa_strjoker_dual (see htsfilters.h). */
static int st_filterdual(httrackp *opt, int argc, char **argv) {
  int depth = -1, verdict;

  verdict = fa_strjoker_dual(HTS_JOKER_URL, &argv[2], argc - 2, argv[0],
                             argv[1], NULL, NULL, &depth);
  printf("verdict=%s rule=%d\n",
         verdict > 0   ? "allowed"
         : verdict < 0 ? "forbidden"
                       : "unknown",
         depth);
  return 0;
}

/* Length/work caps stop a hostile pattern stack-overflowing or hanging the
   process (OSS-Fuzz 5060751291908096 / 5745936014573568). */
static int st_filterbounds(httrackp *opt, int argc, char **argv) {
  const size_t big = 100000; /* well past the length cap */
  const size_t stars = 1023; /* pattern len 2047, under the length cap */
  const size_t subjlen = 2048;
  char *subj = malloct(big + 1);
  char *pat = malloct(2 * stars + 2);
  size_t steps = 0, maxsteps = 0, depth = 0, maxdepth = 0, i;

  memset(subj, 'a', big);
  subj[big] = '\0';
  /* '*' matches anything, but an over-length subject trips the length cap */
  assertf(strjoker(subj, "*", NULL, NULL) == NULL);
  assertf(strjokerfind(subj, "*") == NULL);
  assertf(strjokerfind(NULL, "*") == NULL);
  /* Star-heavy dead-end at the length cap: unbounded it runs ~1.26e9 memo-steps
     (~6s). */
  for (i = 0; i < stars; i++) {
    pat[2 * i] = '*';
    pat[2 * i + 1] = 'a';
  }
  pat[2 * stars] = 'b'; /* never matches an all-'a' subject */
  pat[2 * stars + 1] = '\0';
  subj[subjlen] = '\0';
  /* Budget must fire and hold: steps > cap (deleting the budget zeroes the
     counter that is the enforcement), steps < 10*cap (unbudgeted ~1.26e9). */
  assertf(strjoker_bounds(subj, pat, &steps, &maxsteps, &depth, &maxdepth) ==
          NULL);
  assertf(steps > maxsteps && steps < 10 * maxsteps);
  /* Depth caps the stack: uncapped this recurses 2046 frames, ~900KB (#574). */
  assertf(depth == maxdepth);
  assertf(strjokerfind(subj, pat) == NULL);
  /* Pin the cap from below: 32 segments must still match, so a cap set so low
     it would break real multi-segment filters (which use far fewer) fails. */
  for (i = 0; i < 32; i++) {
    pat[2 * i] = '*';
    pat[2 * i + 1] = 'a';
  }
  pat[64] = '\0';
  memset(subj, 'a', 32);
  subj[32] = '\0';
  assertf(strjoker(subj, pat, NULL, NULL) != NULL);
  /* Same pin for the class-branch shape users actually write (*[..]), against a
     long subject: it must match with room to spare under the work cap. */
  {
    const char *seg = "*[A-Z,a-z,0-9]";
    const size_t seglen = strlen(seg), nseg = 16;

    for (i = 0; i < nseg; i++)
      memcpy(pat + i * seglen, seg, seglen);
    pat[nseg * seglen] = '\0';
    memset(subj, 'a', 512);
    subj[512] = '\0';
    assertf(strjoker_bounds(subj, pat, &steps, &maxsteps, NULL, NULL) != NULL);
    assertf(steps < maxsteps);
  }
  /* An unclosed class rescans on every call, which the slope across two
     lengths pins (OSS-Fuzz 5279208050589696). */
  {
    const size_t shortlen = 256, longlen = 768, decodes = 32;
    size_t steps2 = 0;

    memcpy(pat, "*[a-z]*(", 8);
    memset(pat + 8, '*', longlen);
    memset(subj, 'a', decodes);
    subj[decodes] = '\0';
    pat[8 + shortlen] = '\0';
    assertf(strjoker_bounds(subj, pat, &steps, &maxsteps, NULL, NULL) != NULL);
    pat[8 + shortlen] = '*';
    pat[8 + longlen] = '\0';
    assertf(strjoker_bounds(subj, pat, &steps2, &maxsteps, NULL, NULL) != NULL);
    assertf(steps2 - steps >= 8 * (longlen - shortlen));
  }
  /* Reserved-name classes cost ~512 bytes per call, so a long real URL must
     not exhaust the budget early. */
  {
    const char *seg = "segment-name/";
    const size_t seglen = strlen(seg);
    size_t n = 0;

    while (n + seglen < 2000) {
      memcpy(subj + n, seg, seglen);
      n += seglen;
    }
    memcpy(subj + n, "index.html", 11);
    assertf(strjoker_bounds(subj, "*[path]*[file]", &steps, &maxsteps, NULL,
                            NULL) != NULL);
    assertf(steps < maxsteps / 4);
  }
  /* A failed star must not walk the same tail again from a later start, so a
     two-star rule costs linear work in the URL length, not quadratic. */
  {
    const char *seg = ".com/";
    const size_t seglen = strlen(seg), shortn = 95, longn = 190;
    size_t steps2 = 0;

    for (i = 0; i < longn; i++)
      memcpy(subj + i * seglen, seg, seglen);
    subj[shortn * seglen] = '\0';
    assertf(strjoker_bounds(subj, "*.com/*.jpg", &steps, &maxsteps, NULL,
                            NULL) == NULL);
    subj[shortn * seglen] = seg[0];
    subj[longn * seglen] = '\0';
    assertf(strjoker_bounds(subj, "*.com/*.jpg", &steps2, &maxsteps, NULL,
                            NULL) == NULL);
    /* Under the budget, or NULL could be a cut-off rather than a no-match. */
    assertf(steps2 < maxsteps);
    assertf(steps2 < 3 * steps);
  }
  freet(pat);
  freet(subj);
  printf("filterbounds: OK\n");
  return 0;
}

/* non-zero, so a stray write into the slot above the last rule shows up */
#define POISON "-poison/*"

/* What the filter array did with one offered rule. */
typedef struct {
  hts_boolean taken;
  int verdict;
  hts_boolean warned;
} filter_offer;

/* Offer `pattern` and match `subject`. An abort reports the caller's line. */
static filter_offer offer_rule(httrackp *opt, const char *subject,
                               const char *label, const char *pattern,
                               int line) {
  FILE *const log = tmpfile();
  char BIGSTK logged[STRJOKER_MAXLEN + 256]; /* a warning quotes the rule */
  char want[64];
  filter_offer r;

  assertf(log != NULL);
  opt->log = log;
  r.taken = filters_insert(opt, *opt->filters.filptr, pattern);
  r.verdict = fa_strjoker(HTS_JOKER_URL, *opt->filters.filters,
                          *opt->filters.filptr, subject, NULL, NULL, NULL);
  rewind(log);
  if (fgets(logged, (int) sizeof(logged), log) == NULL)
    logged[0] = '\0';
  /* the reason, this rule's own length, and the rule itself */
  snprintf(want, sizeof(want), "%d bytes", (int) strlen(pattern));
  r.warned = strstr(logged, "could never match") != NULL &&
             strstr(logged, want) != NULL && strstr(logged, pattern) != NULL;
  /* nothing else may be logged */
  assertf_(logged[0] == '\0' || r.warned, __FILE__, line);
  fclose(log);
  printf("%s: stored=%d rules=%d verdict=%d warned=%d\n", label, r.taken != 0,
         *opt->filters.filptr, r.verdict, r.warned);
  return r;
}

/* A refusal leaves the count, the verdict and the slot above it untouched. */
static void assert_refused(const httrackp *opt, filter_offer r,
                           const char *kept, int line) {
  char **const filters = *opt->filters.filters;

  assertf_(!r.taken && *opt->filters.filptr == 1 && r.verdict == 1 && r.warned,
           __FILE__, line);
  assertf_(strcmp(filters[0], kept) == 0, __FILE__, line);
  assertf_(strcmp(filters[1], POISON) == 0, __FILE__, line);
}

/* #1270: filters_insert() refuses a rule the matcher would never read, and
   says so, instead of storing one that can never fire. */
static int st_filtercap(httrackp *opt, int argc, char **argv) {
  const htsfilters saved = opt->filters;
  const int savedwizard = opt->wizard_filters;
  const int saveddebug = opt->debug;
  FILE *const projectlog = opt->log;
  char BIGSTK atcap[HTS_FILTER_MAXLEN + 1];   /* "+a..a*", the longest rule */
  char BIGSTK overcap[HTS_FILTER_MAXLEN + 2]; /* the same, one byte too long */
  char BIGSTK toolong[STRJOKER_MAXLEN + 3];   /* and one the matcher skips */
  char BIGSTK subject[HTS_FILTER_MAXLEN];     /* a URL all three would match */
  char **filters = NULL;
  int filptr = 0;
  filter_offer r;

  memset(atcap, 'a', sizeof(atcap) - 1);
  atcap[0] = '+';
  atcap[sizeof(atcap) - 2] = '*';
  atcap[sizeof(atcap) - 1] = '\0';
  memset(overcap, 'a', sizeof(overcap) - 1);
  overcap[0] = '-';
  overcap[sizeof(overcap) - 2] = '*';
  overcap[sizeof(overcap) - 1] = '\0';
  memset(toolong, 'a', sizeof(toolong) - 1);
  toolong[0] = '-';
  toolong[sizeof(toolong) - 2] = '*';
  toolong[sizeof(toolong) - 1] = '\0';
  memset(subject, 'a', sizeof(subject) - 1);
  subject[sizeof(subject) - 1] = '\0';
  assertf(strlen(atcap) == HTS_FILTER_MAXLEN);
  assertf(strlen(overcap) == HTS_FILTER_MAXLEN + 1);
  assertf(strlen(toolong) > STRJOKER_MAXLEN);
  assertf(strlen(subject) <= STRJOKER_MAXLEN); /* else none could match */
  assertf(strjoker(subject, toolong + 1, NULL, NULL) == NULL);

  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;
  opt->wizard_filters = 0;
  opt->debug = LOG_NOTICE;
  /* a rule at the cap is stored and still matches */
  r = offer_rule(opt, subject, "at the cap", atcap, __LINE__);
  assertf(r.taken && filptr == 1 && r.verdict == 1 && !r.warned);
  assertf(strcmp(filters[0], atcap) == 0);

  /* the last match wins, so a stored overcap rule would forbid what the first
     rule allows */
  strlcpybuff(filters[1], POISON, HTS_FILTER_SLOT_SIZE);
  r = offer_rule(opt, subject, "one past the cap", overcap, __LINE__);
  assert_refused(opt, r, atcap, __LINE__);
  r = offer_rule(opt, subject, "past the matcher", toolong, __LINE__);
  assert_refused(opt, r, atcap, __LINE__);
  opt->log = projectlog;
  opt->debug = saveddebug;
  freet(filters[0]);
  freet(filters);
  opt->filters = saved;
  opt->wizard_filters = savedwizard;
  /* the two independent caps a rule meets, so a test reads them instead of
     hardcoding a number that drifts from the engine (#1288) */
  printf("filtercap: rule=%d argv=%d\n", (int) HTS_FILTER_MAXLEN,
         (int) HTS_CDLMAXSIZE);
  printf("filtercap self-test OK\n");
  return 0;
}

#undef POISON

/* ------------------------------------------------------------ */
/* hts_addfilter() queues only signed rules within HTS_FILTER_MAXLEN, stored
   decoded. */
static int st_addfilter(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *label;
    const char *rule; /* NULL: built at the length given below */
    size_t len;
    hts_boolean want;
    const char *stored; /* NULL: the rule as given */
  } cases[] = {
      {"minus", "-*/junk/*", 0, HTS_TRUE},
      {"plus", "+*.gif", 0, HTS_TRUE},
      {"unsigned", "*.gif", 0, HTS_FALSE},
      {"minus only", "-", 0, HTS_FALSE},
      {"plus only", "+", 0, HTS_FALSE},
      {"newline", "-a\nb", 0, HTS_FALSE},
      {"empty", "", 0, HTS_FALSE},
      {"at the cap", NULL, HTS_FILTER_MAXLEN, HTS_TRUE},
      {"past the cap", NULL, HTS_FILTER_MAXLEN + 1, HTS_FALSE},
      {"harmless escape", "+*%41*", 0, HTS_TRUE, "+*A*"},
      {"space escape", "-*a%20b*", 0, HTS_TRUE, "-*a b*"},
      {"space", "-*a b*", 0, HTS_TRUE},
      {"star escape", "-*%2a*", 0, HTS_TRUE},
      {"high escape", "-*%e9*", 0, HTS_TRUE},
      {"query", "+*%41?q=%41*", 0, HTS_TRUE, "+*A?q=%41*"},
  };

  char rule[HTS_FILTER_MAXLEN + 2];
  size_t k;
  int failed = 0;

  for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
    const char *const r = cases[k].rule != NULL ? cases[k].rule : rule;
    const char *const want = cases[k].stored != NULL ? cases[k].stored : r;
    char **taken;
    hts_boolean queued, kept;

    if (cases[k].rule == NULL) {
      memset(rule, 'x', cases[k].len);
      rule[0] = '-';
      rule[cases[k].len] = '\0';
    }
    queued = hts_addfilter(opt, r);
    taken = hts_addfilter_take(opt);
    kept = taken != NULL && taken[0] != NULL && strcmp(taken[0], want) == 0 &&
           taken[1] == NULL;
    hts_addurl_free(taken);
    printf("%s: queued=%d kept=%d\n", cases[k].label, queued, kept);
    if (queued != cases[k].want || kept != queued ||
        hts_filter_rule_ok(r) != cases[k].want)
      failed = 1;
  }
  /* the cap applies to the stored rule, not to the rule as given */
  {
    char *big = malloct(3 * HTS_FILTER_MAXLEN + 1);
    char **taken = NULL;
    hts_boolean ok = big != NULL;
    size_t i;

    if (ok) {
      big[0] = '-';
      for (i = 1; i < HTS_FILTER_MAXLEN; i++)
        memcpy(big + 3 * i - 2, "%41", 4);
      ok = hts_filter_rule_ok(big) && hts_addfilter(opt, big) &&
           (taken = hts_addfilter_take(opt)) != NULL &&
           strlen(taken[0]) == HTS_FILTER_MAXLEN && taken[0][1] == 'A';
      hts_addurl_free(taken);
      /* this one decodes one byte past the cap */
      memmove(big + 2, big + 1, strlen(big + 1) + 1);
      big[1] = 'x';
      ok = ok && !hts_filter_rule_ok(big) && !hts_addfilter(opt, big) &&
           hts_addfilter_take(opt) == NULL;
    }
    freet(big);
    printf("cap after decoding: ok=%d\n", ok);
    failed |= !ok;
  }
  /* two calls append in order */
  assertf(hts_addfilter(opt, "-a*"));
  assertf(hts_addfilter(opt, "+b*"));
  {
    char **const taken = hts_addfilter_take(opt);
    const hts_boolean ordered =
        taken != NULL && taken[0] != NULL && strcmp(taken[0], "-a*") == 0 &&
        taken[1] != NULL && strcmp(taken[1], "+b*") == 0 && taken[2] == NULL;

    hts_addurl_free(taken);
    printf("two rules: ordered=%d\n", ordered);
    if (!ordered)
      failed = 1;
  }
  /* a list with one bad rule queues nothing */
  {
    static const char *const bad[] = {"+*", "junk", NULL};
    static const char *const good[] = {"+*%41", "-*/junk/*", NULL};
    static const char *const none[] = {NULL};
    char **set, **adds;
    hts_boolean ok;

    ok = !hts_setfilters(opt, bad) && hts_setfilters_take(opt) == NULL;
    printf("set with a bad rule: refused=%d\n", ok);
    failed |= !ok;
    /* a list supersedes rules added before it, not after */
    assertf(hts_addfilter(opt, "-early*"));
    ok = hts_setfilters(opt, good);
    assertf(hts_addfilter(opt, "-late*"));
    set = hts_setfilters_take(opt);
    adds = hts_addfilter_take(opt);
    ok = ok && set != NULL && set[0] != NULL && strcmp(set[0], "+*A") == 0 &&
         set[1] != NULL && strcmp(set[1], "-*/junk/*") == 0 && set[2] == NULL &&
         adds != NULL && adds[0] != NULL && strcmp(adds[0], "-late*") == 0 &&
         adds[1] == NULL;
    hts_addurl_free(set);
    hts_addurl_free(adds);
    printf("set supersedes earlier adds: ok=%d\n", ok);
    failed |= !ok;
    /* an empty list clears the user's rules */
    ok = hts_setfilters(opt, none) &&
         (set = hts_setfilters_take(opt)) != NULL && set[0] == NULL;
    hts_addurl_free(set);
    printf("empty set: ok=%d\n", ok);
    failed |= !ok;
  }
  printf("addfilter self-test %s\n", failed ? "FAILED" : "OK");
  return failed;
}

/* Print one addurl check, and flag `failed` when it does not hold. */
static void addurl_expect(int *failed, const char *name, hts_boolean ok) {
  printf("%s: %s\n", name, ok ? "ok" : "FAILED");
  *failed |= !ok;
}

/* hts_addurl() appends a deep copy to the pending list, and a NULL or empty
   list only asks if one is pending. */
static int st_addurl(httrackp *opt, int argc, char **argv) {
  /* hts_addurl() takes char **, so the fixtures are writable buffers */
  static char a1[] = "a.com/1", b2[] = "b.com/2", c3[] = "c.com/3";
  char *one[] = {a1, NULL};
  char *two[] = {b2, c3, NULL};
  char *none[] = {NULL};

  enum { LONG_N = 10000 };

  char **taken, **big, *mut;
  int failed = 0;
  size_t i, n;

  addurl_expect(&failed, "idle", !hts_addurl(opt, NULL));
  addurl_expect(&failed, "empty list when idle", !hts_addurl(opt, none));
  addurl_expect(&failed, "empty list queues nothing",
                !hts_addurl(opt, NULL) && hts_addurl_take(opt) == NULL);
  addurl_expect(&failed, "first", hts_addurl(opt, one));
  addurl_expect(&failed, "pending", hts_addurl(opt, NULL));
  addurl_expect(&failed, "empty list when pending", hts_addurl(opt, none));
  addurl_expect(&failed, "second", hts_addurl(opt, two));
  taken = hts_addurl_take(opt);
  addurl_expect(&failed, "ordered, empty append kept the list",
                taken != NULL && taken[0] != NULL &&
                    strcmp(taken[0], "a.com/1") == 0 && taken[1] != NULL &&
                    strcmp(taken[1], "b.com/2") == 0 && taken[2] != NULL &&
                    strcmp(taken[2], "c.com/3") == 0 && taken[3] == NULL);
  hts_addurl_free(taken);
  addurl_expect(&failed, "drained", !hts_addurl(opt, NULL));

  /* the caller's strings are free to change once the call returns */
  big = (char **) calloct(2, sizeof(char *));
  assertf(big != NULL);
  big[0] = strdupt("keep.com/x");
  assertf(big[0] != NULL);
  mut = big[0];
  addurl_expect(&failed, "copy queued", hts_addurl(opt, big));
  memset(mut, 'Z', strlen(mut));
  freet(big[0]);
  freet(big);
  taken = hts_addurl_take(opt);
  addurl_expect(&failed, "deep copy",
                taken != NULL && taken[0] != NULL &&
                    strcmp(taken[0], "keep.com/x") == 0 && taken[1] == NULL);
  hts_addurl_free(taken);

  big = (char **) calloct(LONG_N + 1, sizeof(char *));
  assertf(big != NULL);
  for (i = 0; i < LONG_N; i++) {
    char buf[32];

    snprintf(buf, sizeof(buf), "h.com/%d", (int) i);
    big[i] = strdupt(buf);
    assertf(big[i] != NULL);
  }
  addurl_expect(&failed, "long list queued", hts_addurl(opt, big));
  addurl_expect(&failed, "append onto long list", hts_addurl(opt, one));
  hts_addurl_free(big);
  taken = hts_addurl_take(opt);
  for (n = 0; taken != NULL && taken[n] != NULL; n++)
    ;
  addurl_expect(&failed, "long list intact",
                n == LONG_N + 1 && strcmp(taken[0], "h.com/0") == 0 &&
                    strcmp(taken[LONG_N - 1], "h.com/9999") == 0 &&
                    strcmp(taken[LONG_N], "a.com/1") == 0);
  hts_addurl_free(taken);

  assertf(hts_addurl(opt, one));
  hts_resetaddurl(opt);
  addurl_expect(&failed, "reset",
                !hts_addurl(opt, NULL) && hts_addurl_take(opt) == NULL);
  printf("addurl self-test %s\n", failed ? "FAILED" : "OK");
  return failed;
}

/* filters_remove() closes the gap it leaves, and removing nothing keeps all. */
static int st_filterremove(httrackp *opt, int argc, char **argv) {
  const htsfilters saved = opt->filters;
  char **filters = NULL;
  int filptr = 0, ok;

  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;
  assertf(filters_insert(opt, 0, "-a*"));
  assertf(filters_insert(opt, 1, "-b*"));
  assertf(filters_insert(opt, 2, "-c*"));
  filters_remove(opt, 1, 0);
  ok = filptr == 3 && strcmp(filters[0], "-a*") == 0 &&
       strcmp(filters[1], "-b*") == 0 && strcmp(filters[2], "-c*") == 0;
  printf("remove none: ok=%d\n", ok);
  filters_remove(opt, 1, 1);
  ok = ok && filptr == 2 && strcmp(filters[0], "-a*") == 0 &&
       strcmp(filters[1], "-c*") == 0;
  printf("remove one: ok=%d\n", ok);
  filters_remove(opt, 0, 2);
  ok = ok && filptr == 0;
  printf("remove all: ok=%d\n", ok);
  opt->filters = saved;
  freet(filters[0]);
  freet(filters);
  printf("filterremove self-test %s\n", ok ? "OK" : "FAILED");
  return ok ? 0 : 1;
}

/* The filter list stops growing at HTS_FILTERS_MAX, and a full list drops a
   rule rather than writing past its end. */
static int st_filtergrow(httrackp *opt, int argc, char **argv) {
  const htsfilters saved = opt->filters;
  const int savedmax = opt->maxfilter;
  char **filters = NULL;
  int filptr, ok, all;

  ok = filters_may_grow(HTS_FILTERS_MAX) &&
       !filters_may_grow(HTS_FILTERS_MAX + 1);
  printf("growth bound: ok=%d\n", ok);
  all = ok;

  opt->maxfilter = 128;
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;
  filptr = opt->maxfilter - 1;
  ok = !filters_insert(opt, filptr, "+full*") && filptr == opt->maxfilter - 1 &&
       filters[filptr][0] == '\0';
  printf("full list drops a rule: ok=%d\n", ok);
  all = all && ok;

  strlcpybuff(filters[0], "+first*", HTS_FILTER_SLOT_SIZE);
  filters_make_room(opt, 1);
  ok = opt->maxfilter == 128 + HTS_FILTERSINC &&
       strcmp(filters[0], "+first*") == 0 &&
       filters_insert(opt, filptr, "+grown*") && filptr == 128;
  printf("a full list grows: ok=%d\n", ok);
  all = all && ok;

  /* Neither call reads the array here, so it need not be this large. */
  opt->maxfilter = HTS_FILTERS_MAX + 1;
  filptr = opt->maxfilter - 1;
  filters_make_room(opt, 1);
  ok = opt->maxfilter == HTS_FILTERS_MAX + 1 &&
       !filters_insert(opt, filptr, "+past*") && filptr == HTS_FILTERS_MAX;
  printf("no growth past the bound: ok=%d\n", ok);
  all = all && ok;

  opt->filters = saved;
  opt->maxfilter = savedmax;
  freet(filters[0]);
  freet(filters);
  printf("filtergrow self-test %s\n", all ? "OK" : "FAILED");
  return all ? 0 : 1;
}

/* A list that cannot grow stays as it was, whichever block fails. */
static int st_filtersoom(httrackp *opt, int argc, char **argv) {
  int fault, all = 1;

  for (fault = 1; fault <= 3; fault++) {
    char **filters = NULL;
    int size, ok;

    assertf(filters_init(&filters, 128, 0) == 128);
    strlcpybuff(filters[127], "+kept*", HTS_FILTER_SLOT_SIZE);
    hts_realloct_fault_selftest = fault;
    size = filters_init(&filters, 128 + HTS_FILTERSINC, HTS_FILTERSINC);
    hts_realloct_fault_selftest = 0;
    /* fault 3 is the control: both blocks grow */
    ok = filters != NULL && strcmp(filters[127], "+kept*") == 0 &&
         filters[127] == filters[0] + (size_t) 127 * HTS_FILTER_SLOT_SIZE &&
         size == (fault == 3 ? 128 + HTS_FILTERSINC : 0);
    printf("fault %d: size=%d ok=%d\n", fault, size, ok);
    all = all && ok;
    if (filters != NULL)
      freet(filters[0]);
    freet(filters);
  }

  /* filters_grow keeps maxfilter when the list cannot grow. */
  for (fault = 1; fault <= 3; fault++) {
    const htsfilters saved = opt->filters;
    const int savedmax = opt->maxfilter;
    char **filters = NULL;
    int filptr, i, grew, ok;

    opt->maxfilter = 128;
    assertf(filters_init(&filters, opt->maxfilter, 0) == 128);
    opt->filters.filters = &filters;
    opt->filters.filptr = &filptr;
    filptr = opt->maxfilter;
    for (i = 0; i < filptr; i++)
      snprintf(filters[i], HTS_FILTER_SLOT_SIZE, "+r%d*", i);
    hts_realloct_fault_selftest = fault;
    grew = filters_grow(opt, 1);
    hts_realloct_fault_selftest = 0;
    ok = grew == (fault == 3) &&
         opt->maxfilter == (fault == 3 ? 128 + HTS_FILTERSINC : 128);
    for (i = 0; i < filptr && ok; i++) {
      char want[16];

      snprintf(want, sizeof(want), "+r%d*", i);
      ok = filters[i] == filters[0] + (size_t) i * HTS_FILTER_SLOT_SIZE &&
           strcmp(filters[i], want) == 0;
    }
    printf("grow fault %d: grew=%d maxfilter=%d ok=%d\n", fault, grew,
           opt->maxfilter, ok);
    all = all && ok;
    opt->filters = saved;
    opt->maxfilter = savedmax;
    freet(filters[0]);
    freet(filters);
  }
  printf("filtersoom self-test %s\n", all ? "OK" : "FAILED");
  return all ? 0 : 1;
}

/* A live set replaces only the user's rules, and lands before the adds queued
   after it, between the wizard's rules and the engine's bans. */
static int st_filterlayout(httrackp *opt, int argc, char **argv) {
  static const char *const set[] = {"+s1*", NULL};
  const htsfilters saved = opt->filters;
  const int savedwizard = opt->wizard_filters;
  const int saveduser = opt->user_filters;
  char **filters = NULL;
  int filptr = 0, ok;

  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;
  assertf(filters_insert(opt, 0, "-wiz*"));
  assertf(filters_insert(opt, 1, "-user*"));
  assertf(filters_insert(opt, 2, "-ban*"));
  opt->wizard_filters = 1;
  opt->user_filters = 1;
  assertf(hts_setfilters(opt, set));
  assertf(hts_addfilter(opt, "-a*"));
  /* no link is queued past ptr, so no backing pool is needed */
  hts_apply_live_filters(opt, NULL, opt->lien_tot - 1);
  ok = filptr == 4 && strcmp(filters[0], "-wiz*") == 0 &&
       strcmp(filters[1], "+s1*") == 0 && strcmp(filters[2], "-a*") == 0 &&
       strcmp(filters[3], "-ban*") == 0 && opt->user_filters == 2;
  printf("layout after set and add: ok=%d\n", ok);
  opt->filters = saved;
  opt->wizard_filters = savedwizard;
  opt->user_filters = saveduser;
  freet(filters[0]);
  freet(filters);
  return ok ? 0 : 1;
}

/* A live rule drops only the queued links its own change refuses, never one
   the crawl queued although the rules already refused it. */
static int st_filterkeep(httrackp *opt, int argc, char **argv) {
  static const char *const box[] = {"+*", "-*/pic/*", "+*/keep/*", "-*/junk/*",
                                    NULL};
  const htsfilters saved = opt->filters;
  const int savedwizard = opt->wizard_filters;
  const int saveduser = opt->user_filters;
  struct_back *sback = NULL;
  hash_struct hash;
  cache_back cache;
  char **filters = NULL;
  int filptr = 0, ok;

  memset(&cache, 0, sizeof(cache));
  st_mirror_wiring(opt, &sback, &hash, HTS_TRUE);
  assertf(filters_init(&filters, opt->maxfilter, 0) != 0);
  opt->filters.filters = &filters;
  opt->filters.filptr = &filptr;
  assertf(filters_insert(opt, 0, "+*"));
  assertf(filters_insert(opt, 1, "-*/pic/*"));
  assertf(filters_insert(opt, 2, "-banned.example/*")); /* an engine host ban */
  opt->wizard_filters = 0;
  opt->user_filters = 2;
  /* a start URL the rules refuse, a link they allow, one on a banned host */
  assertf(hts_record_link(opt, "www.example.com", "/pic/s.gif", "/p/s.gif", "",
                          "", ""));
  assertf(hts_record_link(opt, "www.example.com", "/junk/j.html", "/p/j.html",
                          "", "", ""));
  assertf(hts_record_link(opt, "banned.example", "/b.html", "/p/b.html", "", "",
                          ""));
  assertf(hts_addfilter(opt, "+*/keep/*"));
  hts_apply_live_filters(opt, sback, -1);
  ok = opt->liens[0]->pass2 != -1 && opt->liens[1]->pass2 != -1 &&
       opt->liens[2]->pass2 != -1;
  printf("unrelated rule keeps all: ok=%d\n", ok);
  /* the box resent with one new rule */
  assertf(hts_setfilters(opt, box));
  hts_apply_live_filters(opt, sback, -1);
  ok = opt->liens[0]->pass2 != -1 && opt->liens[1]->pass2 == -1 &&
       opt->liens[2]->pass2 != -1;
  printf("resent box drops only junk: ok=%d\n", ok);
  /* a new rule aimed at the link drops it, refused before or not */
  assertf(hts_addfilter(opt, "-*s.gif"));
  hts_apply_live_filters(opt, sback, -1);
  ok = opt->liens[0]->pass2 == -1 && opt->liens[2]->pass2 != -1;
  printf("rule aimed at it drops it: ok=%d\n", ok);
  opt->filters = saved;
  opt->wizard_filters = savedwizard;
  opt->user_filters = saveduser;
  freet(filters[0]);
  freet(filters);
  st_mirror_wiring_free(opt, &cache, &sback, &hash);
  return 0;
}

/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_filters[] = {
    {"filter", "<pattern> [string]", "match a string against a wildcard filter",
     st_filter},
    {"filtersize", "<size> <string> <filter>...",
     "size-aware filter verdict (negative size = unknown/scan time)",
     st_filtersize},
    {"filtermime", "<mime> <filter>...",
     "mime-type filter verdict (fa_strjoker HTS_JOKER_MIME)", st_filtermime},
    {"filtermemo", "[iterations]",
     "memoized vs unmemoized matcher differential", st_filtermemo},
    {"filterdual", "<string1> <string2> <filter>...",
     "merged two-form filter verdict (fa_strjoker_dual)", st_filterdual},
    {"filterbounds", "", "matcher length/work caps reject hostile patterns",
     st_filterbounds},
    {"filtercap", "", "an over-long filter rule is refused, not stored dead",
     st_filtercap},
    {"addfilter", "", "hts_addfilter() queues a signed rule within the cap",
     st_addfilter},
    {"addurl", "", "hts_addurl() appends to the pending list", st_addurl},
    {"filterremove", "", "filters_remove() closes the gap it leaves",
     st_filterremove},
    {"filtergrow", "", "the filter list stops growing at HTS_FILTERS_MAX",
     st_filtergrow},
    {"filtersoom", "", "a filter list that cannot grow stays as it was",
     st_filtersoom},
    {"filterlayout", "", "a live set replaces only the user's rules",
     st_filterlayout},
    {"filterkeep", "", "a live rule drops only what its change refuses",
     st_filterkeep},
    {NULL, NULL, NULL, NULL},
};
