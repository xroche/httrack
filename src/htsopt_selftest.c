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
/* File: htsopt_selftest.c subroutines:                         */
/*       self-tests for options, aliases and the log callback   */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htsmirror.h"
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

/* What the build's optional features came out as, so a test gates on the binary
   rather than on the platform it guessed from. */
static int st_features(httrackp *opt, int argc, char **argv) {
  printf("brotli %d\n", HTS_USEBROTLI ? 1 : 0);
  printf("zstd %d\n", HTS_USEZSTD ? 1 : 0);
#if (defined(__linux) && defined(HAVE_BACKTRACE))
  printf("backtrace 1\n");
#else
  printf("backtrace 0\n");
#endif
#if (defined(HTS_USEICONV) && (HTS_USEICONV == 0))
  printf("iconv 0\n");
#else
  printf("iconv 1\n");
#endif
#ifdef HTS_CRASH_TEST
  printf("crashtest 1\n");
#else
  printf("crashtest 0\n");
#endif
  /* The kernel, not the build, decides whether MPTCP can be opened. */
  printf("mptcp %d\n", hts_mptcp_available() ? 1 : 0);
  printf("mptcpinfo %d\n", hts_mptcp_reports() ? 1 : 0);
  return 0;
}

// -#test=footerfmt <template>: expand a -%F footer with fixed values (drives
// tests/01_engine-footerfmt.test). Also asserts the published field names and
// the overflow/zero-size returns the CLI cap keeps out of reach.
static int st_footerfmt(httrackp *opt, int argc, char **argv) {
  // Spelled out, not read back from the engine: these ten are the published
  // contract front ends validate their templates against.
  static const char *const names[] = {
      "addr",    "path", "url",     "date",   "lastmodified",
      "version", "mime", "charset", "status", "size"};
  // Filled by id, as htsparse.c does, so the .test's expected strings pin each
  // name to its enum slot; a positional list would not see them drift apart.
  const char *values[HTS_FOOTER_FIELD_COUNT] = {NULL};
  size_t i;
  char out[1024];
  char tiny[4];

  values[HTS_FOOTER_ADDR] = "host.example";
  values[HTS_FOOTER_PATH] = "/dir/page.html";
  values[HTS_FOOTER_URL] = "http://host.example/dir/page.html";
  values[HTS_FOOTER_DATE] = "DATE";
  values[HTS_FOOTER_LASTMODIFIED] = "LASTMOD";
  values[HTS_FOOTER_VERSION] = "VER";
  values[HTS_FOOTER_MIME] = "text/html";
  values[HTS_FOOTER_CHARSET] = "utf-8";
  values[HTS_FOOTER_STATUS] = "200";
  values[HTS_FOOTER_SIZE] = "1234";

  for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
    assertf(hts_footer_field_ok(names[i]) == HTS_TRUE);
  }
  assertf(!hts_footer_field_ok(NULL));
  assertf(!hts_footer_field_ok(""));
  assertf(!hts_footer_field_ok("nosuchfield"));
  // A prefix or a longer name must not match, or "{addr}" and "{addrx}" would
  // validate alike.
  assertf(!hts_footer_field_ok("add"));
  assertf(!hts_footer_field_ok("addrx"));
  // The expander is case-sensitive and would emit "{ADDR}" verbatim.
  assertf(!hts_footer_field_ok("Addr"));
  // Overflow (named and legacy) and a zero-size buffer must return <0, never
  // truncate silently or write out of bounds.
  assertf(hts_footer_format(HTS_BUF(tiny), "{addr}", values) < 0);
  assertf(hts_footer_format(HTS_BUF(tiny), "a %s b", values) < 0);
  assertf(hts_footer_format(HTS_BUF_N(out, 0), "", values) < 0);
  // An exact fit succeeds on both paths.
  assertf(hts_footer_format(HTS_BUF(tiny), "{status}", values) == 1 &&
          strcmp(tiny, "200") == 0);
  assertf(hts_footer_format(HTS_BUF_N(out, 13), "%s", values) >= 0 &&
          strcmp(out, "host.example") == 0);
  // An empty template yields an empty, terminated string.
  assertf(hts_footer_format(HTS_BUF(out), "", values) == 1 && out[0] == '\0');
  if (hts_footer_format(HTS_BUF(out), argv[0], values) < 0) {
    fprintf(stderr, "footerfmt: overflow\n");
    return 1;
  }
  printf("%s\n", out);
  return 0;
}

// hts_split_cmdline(): the vector must grow with the argument count, and a
// quote inside a value must not end the argument and hand -V to the parser.
static int st_cmdlinesplit(httrackp *opt, int argc, char **argv) {
  char line[512];
  char **args;
  int nargs = 0;

  // control: every separator splits, and argv[0] is the program name
  strcpybuff(line, "httrack http://x/ --quiet\t-c8\n-O out");
  args = hts_split_cmdline(line, &nargs);
  assertf(args != NULL && nargs == 6);
  assertf(args[nargs] == NULL); // callers may walk to the terminator
  assertf(strcmp(args[0], "httrack") == 0);
  assertf(strcmp(args[1], "http://x/") == 0);
  assertf(strcmp(args[2], "--quiet") == 0);
  assertf(strcmp(args[3], "-c8") == 0);
  assertf(strcmp(args[4], "-O") == 0);
  assertf(strcmp(args[5], "out") == 0);
  freet(args);

  // padding keeps one empty argument per separator, which the engine skips
  strcpybuff(line, "httrack  --quiet");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 3 && args[1][0] == '\0');
  assertf(strcmp(args[2], "--quiet") == 0);
  freet(args);

  // a quoted run keeps both its spaces and its quotes: the engine unquotes
  strcpybuff(line, "httrack --user-agent \"Mozilla 5.0\" -c8");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 4);
  assertf(strcmp(args[2], "\"Mozilla 5.0\"") == 0);
  assertf(strcmp(args[3], "-c8") == 0);
  freet(args);

  // an escaped quote stays literal, and the engine strips only the outer pair
  strcpybuff(line, "httrack --user-agent \"x\\\" -V \\\"touch /tmp/pwn\" -c8");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 4);
  assertf(strcmp(args[2], "\"x\" -V \"touch /tmp/pwn\"") == 0);
  assertf(strcmp(args[3], "-c8") == 0);
  freet(args);

  // \\ is a literal backslash, so a Windows path survives
  strcpybuff(line, "httrack --path \"C:\\\\dir\\\\sub\"");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 3);
  assertf(strcmp(args[2], "\"C:\\dir\\sub\"") == 0);
  freet(args);

  // outside a quoted run a backslash is literal: the url and wildcard-filter
  // fields, which the wizard cannot quote, read as before
  strcpybuff(line, "httrack -*\\** +*.png");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 3);
  assertf(strcmp(args[1], "-*\\**") == 0);
  assertf(strcmp(args[2], "+*.png") == 0);
  freet(args);

  // a quoted run leaves slots unused, so the terminator must be written.
  // Freeing a full-line vector first hands back a chunk with stale pointers.
  strcpybuff(line, "httrack a b c d e");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 6);
  freet(args);
  strcpybuff(line, "httrack \"a b c d e\"");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 2);
  assertf(args[nargs] == NULL);
  freet(args);

  // an unterminated quote protects the rest of the line, as one argument
  strcpybuff(line, "httrack --footer \"unbalanced -V x");
  args = hts_split_cmdline(line, &nargs);
  assertf(nargs == 3);
  assertf(strcmp(args[2], "\"unbalanced -V x") == 0);
  freet(args);

  // distinct arguments stop an overrun from reading back as the parse
  {
    const int n = 2000;
    const size_t size = 16 * (size_t) n + 16;
    char *big = malloct(size);
    size_t pos = 0;
    int i;

    assertf(big != NULL);
    pos = (size_t) snprintf(big, size, "httrack");
    assertf(pos < size);
    for (i = 0; i < n; i++) {
      // snprintf returns what it wanted to write, so accumulating it blind
      // would let the next size argument wrap
      const int len = snprintf(big + pos, size - pos, " a%d", i);

      assertf(len > 0 && (size_t) len < size - pos);
      pos += (size_t) len;
    }
    args = hts_split_cmdline(big, &nargs);
    assertf(args != NULL && nargs == n + 1);
    assertf(args[nargs] == NULL);
    for (i = 0; i < n; i++) {
      char expect[16];

      snprintf(expect, sizeof(expect), "a%d", i);
      assertf(strcmp(args[i + 1], expect) == 0);
    }
    freet(args);
    freet(big);
  }

  printf("cmdline-split self-test OK\n");
  return 0;
}

/* Print what the engine thread logs for the caps queued on opt, one line per
   warning, after "<label>:". */
static void copyoptcaps_flush(httrackp *opt, const char *label) {
  FILE *const copy_log = opt->log;
  char line[256];

  opt->log = tmpfile();
  printf("%s:", label);
  if (opt->log != NULL) {
    hts_security_caps_flush(opt);
    rewind(opt->log);
    while (fgets(line, sizeof(line), opt->log) != NULL) {
      const char *const w = strstr(line, "security warning: ");

      if (w != NULL)
        printf(" [%.*s]", (int) strcspn(w + 18, "\r\n"), w + 18);
    }
    fclose(opt->log);
  }
  printf("\n");
  opt->log = copy_log;
}

/* Copy an over-cap, an under-cap and a "no limit" value of -c, -A and -%c,
   with and without --disable-security-limits. copy_htsopt() must not log, so
   the log of each case is printed after a flush. */
static int st_copyoptcaps(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  void *const to_engine = to->engine;
  int err = 0;
  int bypass;

  (void) opt;
  (void) argc;
  (void) argv;
  to->log = tmpfile();
  if (to->log == NULL) {
    hts_free_opt(from);
    hts_free_opt(to);
    return st_verdict("copyopt-caps", 1);
  }
  to->debug = LOG_WARNING;
  for (bypass = 0; bypass < 2; bypass++) {
    to->bypass_limits = bypass ? HTS_TRUE : HTS_FALSE;

    from->maxsoc = 20;
    from->maxrate = 50000000;
    from->maxconn = 20.0f;
    copy_htsopt(from, to);
    ST_FAIL_IF(err, to->maxsoc != (bypass ? 20 : HTS_SECURITY_MAXSOC));
    ST_FAIL_IF(err, to->maxrate != (bypass ? 50000000 : HTS_SECURITY_MAXRATE));
    ST_FAIL_IF(err, to->maxconn != (bypass ? 20.0f : HTS_SECURITY_MAXCONN));
    copyoptcaps_flush(to, bypass ? "bypass over" : "over");
    /* the flush took the queue */
    copyoptcaps_flush(to, "again");

    /* At or under the cap, a value is copied as it is. */
    from->maxsoc = HTS_SECURITY_MAXSOC;
    from->maxrate = 5000;
    from->maxconn = 2.5f;
    copy_htsopt(from, to);
    ST_FAIL_IF(err, to->maxsoc != HTS_SECURITY_MAXSOC || to->maxrate != 5000 ||
                        to->maxconn != 2.5f);
    from->maxsoc = 3;
    copy_htsopt(from, to);
    ST_FAIL_IF(err, to->maxsoc != 3);
    copyoptcaps_flush(to, bypass ? "bypass under" : "under");

    /* 0 means no limit, so it takes the cap too. copy_htsopt skips -c0 and
       -%c0, so those are set on to. */
    from->maxsoc = 0;
    from->maxconn = 0;
    from->maxrate = 0;
    copy_htsopt(from, to);
    ST_FAIL_IF(err, to->maxrate != (bypass ? 0 : HTS_SECURITY_MAXRATE));
    copyoptcaps_flush(to, bypass ? "bypass A0" : "A0");
    from->maxrate = 5000;
    to->maxsoc = 0;
    copy_htsopt(from, to);
    ST_FAIL_IF(err, to->maxsoc != (bypass ? 0 : HTS_SECURITY_MAXSOC));
    copyoptcaps_flush(to, bypass ? "bypass c0" : "c0");
    to->maxconn = 0;
    copy_htsopt(from, to);
    ST_FAIL_IF(err, to->maxconn != (bypass ? 0 : HTS_SECURITY_MAXCONN));
    copyoptcaps_flush(to, bypass ? "bypass %c0" : "%c0");
  }
  /* Each opt keeps its own engine state. */
  ST_FAIL_IF(err, to->engine != to_engine || to->engine == from->engine);

  /* copy_htsopt() itself never wrote to the log */
  fflush(to->log);
  ST_FAIL_IF(err, ftell(to->log) != 0);
  fclose(to->log);
  to->log = NULL;
  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("copyopt-caps", err);
}

/* The fields hts_set_live_option() may write, to compare two opts. */
typedef struct live_snap {
  int maxsoc, maxrate, timeout, rateout, maxtime, retry, hostcontrol, travel;
  float maxconn;
  LLint maxsite, maxfile_nonhtml, maxfile_html, fragment;
  int nearlink, errpage, external, parseall, delete_old, user_agent_send;
  char user_agent[HTS_CDLMAXSIZE];
} live_snap;

static void live_snap_take(const httrackp *opt, live_snap *s) {
  memset(s, 0, sizeof(*s));
  s->maxsoc = opt->maxsoc;
  s->maxrate = opt->maxrate;
  s->timeout = opt->timeout;
  s->rateout = opt->rateout;
  s->maxtime = opt->maxtime;
  s->retry = opt->retry;
  s->hostcontrol = opt->hostcontrol;
  s->travel = opt->travel;
  s->maxconn = opt->maxconn;
  s->maxsite = opt->maxsite;
  s->maxfile_nonhtml = opt->maxfile_nonhtml;
  s->maxfile_html = opt->maxfile_html;
  s->fragment = opt->fragment;
  s->nearlink = opt->nearlink;
  s->errpage = opt->errpage;
  s->external = opt->external;
  s->parseall = opt->parseall;
  s->delete_old = opt->delete_old;
  s->user_agent_send = opt->user_agent_send;
  (void) !strclipbuff(s->user_agent, sizeof(s->user_agent),
                      StringBuff(opt->user_agent)); /* both sides clip alike */
}

/* Print name and clear *same when the two values differ. */
static void live_cmp(hts_boolean *same, const char *name, double x, double y) {
  if (x != y) {
    printf(" %s", name);
    *same = HTS_FALSE;
  }
}

/* Print the name of each field that differs; HTS_TRUE when none does. */
static hts_boolean live_snap_same(const live_snap *a, const live_snap *b) {
  hts_boolean same = HTS_TRUE;

  live_cmp(&same, "maxsoc", a->maxsoc, b->maxsoc);
  live_cmp(&same, "maxrate", a->maxrate, b->maxrate);
  live_cmp(&same, "timeout", a->timeout, b->timeout);
  live_cmp(&same, "rateout", a->rateout, b->rateout);
  live_cmp(&same, "maxtime", a->maxtime, b->maxtime);
  live_cmp(&same, "retry", a->retry, b->retry);
  live_cmp(&same, "hostcontrol", a->hostcontrol, b->hostcontrol);
  live_cmp(&same, "travel", a->travel, b->travel);
  live_cmp(&same, "maxconn", a->maxconn, b->maxconn);
  live_cmp(&same, "maxsite", (double) a->maxsite, (double) b->maxsite);
  live_cmp(&same, "maxfile_nonhtml", (double) a->maxfile_nonhtml,
           (double) b->maxfile_nonhtml);
  live_cmp(&same, "maxfile_html", (double) a->maxfile_html,
           (double) b->maxfile_html);
  live_cmp(&same, "fragment", (double) a->fragment, (double) b->fragment);
  live_cmp(&same, "nearlink", a->nearlink, b->nearlink);
  live_cmp(&same, "errpage", a->errpage, b->errpage);
  live_cmp(&same, "external", a->external, b->external);
  live_cmp(&same, "parseall", a->parseall, b->parseall);
  live_cmp(&same, "delete_old", a->delete_old, b->delete_old);
  live_cmp(&same, "user_agent_send", a->user_agent_send, b->user_agent_send);
  live_cmp(&same, "user_agent", 0, strcmp(a->user_agent, b->user_agent));
  return same;
}

/* A mirror that stops at its start callback, which may set one option. */
typedef struct live_probe {
  const char *setter_arg; /* NULL to only take the snapshot */
  hts_live_result result;
  hts_boolean ran;
  live_snap snap;
  long other; /* offset of a byte of opt outside live_snap it changed, or -1 */
} live_probe;

/* The fields live_snap holds, and caps_pending, which the setter may write. */
#define LIVE_FIELD(f) {offsetof(httrackp, f), sizeof(((httrackp *) 0)->f)}

static const struct {
  size_t offset, size;
} live_fields[] = {LIVE_FIELD(maxsoc),          LIVE_FIELD(maxrate),
                   LIVE_FIELD(timeout),         LIVE_FIELD(rateout),
                   LIVE_FIELD(maxtime),         LIVE_FIELD(retry),
                   LIVE_FIELD(hostcontrol),     LIVE_FIELD(travel),
                   LIVE_FIELD(maxconn),         LIVE_FIELD(maxsite),
                   LIVE_FIELD(maxfile_nonhtml), LIVE_FIELD(maxfile_html),
                   LIVE_FIELD(fragment),        LIVE_FIELD(nearlink),
                   LIVE_FIELD(errpage),         LIVE_FIELD(external),
                   LIVE_FIELD(parseall),        LIVE_FIELD(delete_old),
                   LIVE_FIELD(user_agent_send), LIVE_FIELD(user_agent),
                   LIVE_FIELD(caps_pending)};

#undef LIVE_FIELD

static int __cdecl live_probe_start(t_hts_callbackarg *carg, httrackp *opt) {
  live_probe *const probe = (live_probe *) CALLBACKARG_USERDEF(carg);

  assertf(probe != NULL);
  probe->other = -1;
  if (probe->setter_arg != NULL) {
    const size_t bytes = sizeof(*opt);
    httrackp *copy = malloct(sizeof(*copy));
    unsigned char *mask = calloct(bytes, sizeof(*mask));
    const unsigned char *const before = (const unsigned char *) copy;
    size_t i;

    assertf(copy != NULL && mask != NULL);
    memcpy(copy, opt, bytes);
    probe->result = hts_set_live_option(opt, probe->setter_arg);
    for (i = 0; i < sizeof(live_fields) / sizeof(live_fields[0]); i++)
      memset(mask + live_fields[i].offset, 1, live_fields[i].size);
    for (i = 0; i < sizeof(*opt) && probe->other < 0; i++) {
      if (!mask[i] && before[i] != ((const unsigned char *) opt)[i])
        probe->other = (long) i;
    }
    freet(copy);
    freet(mask);
  }
  live_snap_take(opt, &probe->snap);
  probe->ran = HTS_TRUE;
  return 0; /* stop before the first request */
}

/* Run hts_main2() on dir with up to 4 more command-line words. */
static void live_probe_run(live_probe *probe, const char *dir, int nopt,
                           char **options) {
  /* -qQ: no question and no banner; -@s0: no sandbox to stack up */
  char name[] = "httrack", url[] = "http://127.0.0.1/", o[] = "-O",
       quiet[] = "-qQ", nosandbox[] = "-@s0";
  char dirbuf[HTS_URLMAXSIZE];
  char *args[6 + 4] = {name, url, o, dirbuf, quiet, nosandbox};
  int argc = 6, i;
  httrackp *const run = hts_create_opt();

  assertf(nopt <= 4);
  strlcpybuff(dirbuf, dir, sizeof(dirbuf));
  for (i = 0; i < nopt; i++)
    args[argc++] = options[i];
  CHAIN_FUNCTION(run, start, live_probe_start, probe);
  (void) hts_main2(argc, args, run); /* the start callback stops it */
  hts_free_opt(run);
}

/* -#test=liveopt-parity <dir> <arg> <option>...: the command line's options
   and hts_set_live_option(<arg>) on a running mirror leave the same values. */
static int st_liveoptparity(httrackp *opt, int argc, char **argv) {
  live_probe cmdline = {NULL, HTS_LIVE_OK, HTS_FALSE, {0}};
  live_probe live = {NULL, HTS_LIVE_OK, HTS_FALSE, {0}};
  hts_boolean same;

  (void) opt;
  if (argc < 3 || argc > 6) {
    printf("usage: -#test=liveopt-parity <dir> <arg> <option>...\n");
    return 1;
  }
  live.setter_arg = argv[1];
  live_probe_run(&cmdline, argv[0], argc - 2, &argv[2]);
  live_probe_run(&live, argv[0], 0, NULL);
  if (!cmdline.ran || !live.ran) {
    printf("liveopt-parity %s: no mirror ran\n", argv[1]);
    return 1;
  }
  printf("liveopt-parity ");
  st_print_escaped(hts_span_of(argv[1]));
  printf(": %s", st_live_result_name(live.result));
  same = live_snap_same(&cmdline.snap, &live.snap);
  if (live.other >= 0) {
    printf(" other@%ld", live.other);
    same = HTS_FALSE;
  }
  printf("%s\n", same ? " same" : "");
  return 0;
}

/* Print each result of hts_set_live_option(), then the fields the cases read.
   "(null)" passes NULL. */
static int st_liveopt(httrackp *opt, int argc, char **argv) {
  httrackp *const run = hts_create_opt();
  int i;

  (void) opt;
  if (argc < 3) {
    printf("usage: -#test=liveopt <running> <bypass> <arg>...\n");
    hts_free_opt(run);
    return 1;
  }
  run->errlog = NULL;
  run->log = tmpfile(); /* the setter must leave it to the engine thread */
  run->debug = LOG_WARNING;
  run->state._hts_in_mirror = atoi(argv[0]);
  run->bypass_limits = atoi(argv[1]) != 0;
  for (i = 2; i < argc; i++) {
    const char *const arg = strcmp(argv[i], "(null)") == 0 ? NULL : argv[i];

    printf("%s ", st_live_result_name(hts_set_live_option(run, arg)));
  }
  printf("c=%d A=%d %%c=%d m=" LLintP "," LLintP
         " n=%d x=%d t=%d T=%d R=%d F=%s",
         run->maxsoc, run->maxrate, (int) run->maxconn, run->maxfile_nonhtml,
         run->maxfile_html, (int) run->nearlink, (int) run->external,
         (run->travel & HTS_TRAVEL_TEST_ALL) != 0, run->timeout, run->retry,
         run->user_agent_send ? StringBuff(run->user_agent) : "(none)");
  if (run->caps_pending != 0)
    printf(" queued=%d", run->caps_pending);
  if (run->log != NULL) {
    fflush(run->log);
    if (ftell(run->log) != 0)
      printf(" LOGGED");
    fclose(run->log);
    run->log = NULL;
  }
  printf("\n");
  hts_free_opt(run);
  return 0;
}

static int __cdecl check_probe_start(t_hts_callbackarg *carg, httrackp *opt) {
  hts_boolean *const ran = (hts_boolean *) CALLBACKARG_USERDEF(carg);

  (void) opt;
  assertf(ran != NULL);
  *ran = HTS_TRUE;
  return 0; /* stop before the first request */
}

/* Most words check_parse_argv() takes. */
#define CHECK_PARSE_WORDS 6

/* What the command line makes of words in a mirror of 127.0.0.1 into dir:
   HTS_LIVE_OK when it started the mirror or left with no error. Unless NULL,
   *argv_result and *argv_bad get hts_check_argv() on the same argv. */
static hts_live_result check_parse_argv(const char *dir, int nwords,
                                        const char *const *words, hts_buf why,
                                        hts_live_result *argv_result,
                                        int *argv_bad) {
  char name[] = "httrack", url[] = "http://127.0.0.1/", o[] = "-O",
       quiet[] = "-qQ", nosandbox[] = "-@s0";
  char dirbuf[HTS_URLMAXSIZE];
  char *copies[CHECK_PARSE_WORDS] = {NULL};
  char *args[2 + CHECK_PARSE_WORDS + 4] = {name, url};
  httrackp *const run = hts_create_opt();
  hts_boolean ran = HTS_FALSE;
  hts_live_result result;
  int argc = 2, i, ret;
  const char *msg;

  assertf(nwords <= CHECK_PARSE_WORDS);
  strlcpybuff(dirbuf, dir, sizeof(dirbuf));
  for (i = 0; i < nwords; i++) {
    /* hts_main2() rewrites its argv in place */
    copies[i] = strdupt(words[i]);
    assertf(copies[i] != NULL);
    args[argc++] = copies[i];
  }
  /* after the case, so a case's -O path is checked but never written */
  args[argc++] = o;
  args[argc++] = dirbuf;
  args[argc++] = quiet;
  /* last, so a case's --sandbox is checked but never confines this process */
  args[argc++] = nosandbox;
  if (argv_result != NULL)
    *argv_result = hts_check_argv(argc, args, argv_bad);
  CHAIN_FUNCTION(run, start, check_probe_start, &ran);
  ret = hts_main2(argc, args, run);
  msg = hts_errmsg(run);
  if (ran || (ret != -1 && msg[0] == '\0'))
    result = HTS_LIVE_OK;
  else if (strstr(msg, "invalid option") != NULL ||
           strstr(msg, "Unknown option") != NULL)
    result = HTS_LIVE_UNKNOWN;
  else
    result = HTS_LIVE_BAD_VALUE;
  hts_buf_printf_clip(why, "%s", ran ? "" : msg);
  hts_free_opt(run);
  for (i = 0; i < nwords; i++)
    freet(copies[i]);
  return result;
}

static hts_live_result check_parse(const char *dir, int nwords,
                                   char *const *words, hts_buf why) {
  assertf(nwords <= 2);
  return check_parse_argv(dir, nwords, (const char *const *) words, why, NULL,
                          NULL);
}

/* How a case of the parity test came out. */
typedef enum check_outcome {
  CHECK_SAME,     /* both gave the same verdict */
  CHECK_ACCEPTED, /* the check said OK, blind to what the parser refused */
  CHECK_DIFF
} check_outcome;

/* Run case through the command line and hts_check_option(). The case's second
   word, if any, is the first one's value. Quiet prints a difference only. */
static check_outcome check_case(const char *dir, const char *line,
                                hts_boolean quiet, hts_boolean blind) {
  int argc = 0;
  char **const argv = hts_split_command("httrack", line, &argc);
  char why[HTS_CDLMAXSIZE];
  hts_live_result parsed, checked;
  check_outcome outcome;

  assertf(argv != NULL && argc >= 2 && argc <= 3);
  checked = hts_check_option(argv[1]);
  parsed = check_parse(dir, argc - 1, argv + 1, HTS_BUF(why));
  outcome = parsed == checked                 ? CHECK_SAME
            : blind && checked == HTS_LIVE_OK ? CHECK_ACCEPTED
                                              : CHECK_DIFF;
  if (!quiet || outcome != CHECK_SAME) {
    char *const nl = strchr(why, '\n');

    if (nl != NULL)
      *nl = '\0';
    printf("checkopt-parity [%s]: check=%s parser=%s %s%s%s\n", line,
           st_live_result_name(checked), st_live_result_name(parsed),
           outcome == CHECK_SAME       ? "same"
           : outcome == CHECK_ACCEPTED ? "accepted"
                                       : "DIFF",
           outcome != CHECK_SAME && why[0] != '\0' ? " : " : "",
           outcome == CHECK_SAME ? "" : why);
  }
  hts_free(argv);
  return outcome;
}

/* -#test=checkopt <arg>...: print hts_check_option() for each; "(null)" passes
   NULL. */
static int st_checkopt(httrackp *opt, int argc, char **argv) {
  int i;

  (void) opt;
  for (i = 0; i < argc; i++) {
    const char *const arg = strcmp(argv[i], "(null)") == 0 ? NULL : argv[i];

    printf("checkopt [%s]: %s\n", argv[i],
           st_live_result_name(hts_check_option(arg)));
  }
  return 0;
}

/* -#test=checkopt-quoted: hts_check_option() on words whose quotes would not
   survive an argv or a split command line. */
static int st_checkoptquoted(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *word;
    hts_live_result want;
  } cases[] = {
      {"\"http://x/a b\"", HTS_LIVE_BAD_VALUE},
      {"\"+*.png\"", HTS_LIVE_BAD_VALUE},
      {"\"-*.gif\"", HTS_LIVE_BAD_VALUE},
      {"\"\"", HTS_LIVE_BAD_VALUE},
      {"\"-r6\"", HTS_LIVE_BAD_VALUE},
      {"-r\"6\"", HTS_LIVE_BAD_VALUE},
      {"-c8\"6\"", HTS_LIVE_BAD_VALUE},
      {"-r\"6", HTS_LIVE_UNKNOWN},
      {"\"http://x/", HTS_LIVE_OK},
      {"'http://x/a'", HTS_LIVE_OK},
      {"http://x/a b", HTS_LIVE_OK},
      {"+*.png", HTS_LIVE_OK},
      {"+\"x\"", HTS_LIVE_OK},
      {"--user-agent=\"Mozilla/5.0 (X11; Linux)\"", HTS_LIVE_OK},
      {"--footer=\"<!-- mirrored -->\"", HTS_LIVE_OK},
      {"--max-rate=\"5 0\"", HTS_LIVE_BAD_VALUE},
      {"--max-rate=\"50\"", HTS_LIVE_BAD_VALUE},
      {"--depth=\"6\"", HTS_LIVE_BAD_VALUE},
      {"--depth=\\\"6\\\"", HTS_LIVE_BAD_VALUE},
      {"http://x/#httrack-bundle=a/b", HTS_LIVE_BAD_VALUE},
      {"http://x/#httrack-bundle=", HTS_LIVE_BAD_VALUE},
      {"http://x/#httrack-bundle=ok", HTS_LIVE_OK},
      {"+x#httrack-bundle=a/b", HTS_LIVE_OK},
      {"-", HTS_LIVE_BAD_VALUE},
      {"+", HTS_LIVE_BAD_VALUE},
      {"-r", HTS_LIVE_OK},
      {"+x", HTS_LIVE_OK},
      /* the command line reads (none) as an empty word and -& as -% */
      {"(none)", HTS_LIVE_OK},
      {"\"(none)\"", HTS_LIVE_OK},
      {"-&x.", HTS_LIVE_UNKNOWN},
  };

  char longurl[HTS_CDLMAXSIZE + 1];
  int failed = 0;
  size_t i;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    const hts_live_result got = hts_check_option(cases[i].word);

    if (got != cases[i].want) {
      printf("checkopt-quoted [%s]: %s, want %s\n", cases[i].word,
             st_live_result_name(got), st_live_result_name(cases[i].want));
      failed++;
    }
  }
  /* the command line refuses any word this long, a URL too */
  memset(longurl, 'a', sizeof(longurl) - 1);
  longurl[sizeof(longurl) - 1] = '\0';
  memcpy(longurl, "http://", 7);
  if (hts_check_option(longurl) != HTS_LIVE_BAD_VALUE) {
    printf("checkopt-quoted [long URL]: not BAD_VALUE\n");
    failed++;
  }
  printf("checkopt-quoted: %s\n", failed == 0 ? "OK" : "FAILED");
  return failed == 0 ? 0 : 1;
}

/* Run hts_main2() on WORDS, a mirror of 127.0.0.1 into DIR, or a resume of
   DIR's doit.log when DOIT is not NULL. Returns whether the mirror started.
   *KEPT tells whether --clean left hts-cache/repair.zip alone. */
static hts_boolean prescan_run(const char *dir, const char *const *words,
                               const char *doit, hts_boolean *kept) {
  char name[] = "httrack", url[] = "http://127.0.0.1/", o[] = "-O",
       quiet[] = "-qQ", nosandbox[] = "-@s0";
  char dirbuf[HTS_URLMAXSIZE], cache[HTS_URLMAXSIZE], file[HTS_URLMAXSIZE];
  char *copies[4] = {NULL};
  char *args[2 + 4 + 4] = {name};
  httrackp *const run = hts_create_opt();
  hts_boolean ran = HTS_FALSE;
  int argc = 1, i;

  strlcpybuff(dirbuf, dir, sizeof(dirbuf));
  assertf(hts_path_join(HTS_BUF(cache), dir, "hts-cache"));
  assertf(st_mkdir_at(cache, strlen(cache), "prescan-values"));
  assertf(hts_path_join(HTS_BUF(file), cache, "doit.log"));
  (void) UNLINK(file); /* absent unless this case resumes */
  if (doit != NULL)
    st_put_file(file, hts_span_of(doit));
  else
    args[argc++] = url;
  assertf(hts_path_join(HTS_BUF(file), cache, "repair.zip"));
  st_put_file(file, hts_span_of("x"));
  for (i = 0; i < 4 && words[i] != NULL; i++) {
    /* hts_main2() rewrites its argv in place */
    copies[i] = strdupt(words[i]);
    assertf(copies[i] != NULL);
    args[argc++] = copies[i];
  }
  args[argc++] = o;
  args[argc++] = dirbuf;
  args[argc++] = quiet;
  args[argc++] = nosandbox;
  CHAIN_FUNCTION(run, start, check_probe_start, &ran);
  (void) hts_main2(argc, args, run);
  hts_free_opt(run);
  for (i = 0; i < 4; i++)
    freet(copies[i]);
  *kept = fexist_utf8(file);
  return ran;
}

/* -#test=prescan-values <dir>: a word the parse loop takes as an option's
   value never runs --clean, -#test or -#c, which act before that loop. */
static int st_prescanvalues(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *words[4];
    const char *doit;
    hts_boolean ran, kept;
  } cases[] = {
      {{"-F", "--CLEAN"}, NULL, HTS_TRUE, HTS_TRUE},
      {{"--user-agent=--clean"}, NULL, HTS_TRUE, HTS_TRUE},
      {{"-F", "--clean"}, NULL, HTS_FALSE, HTS_TRUE},
      {{"--strip-query", "-#test=x"}, NULL, HTS_TRUE, HTS_TRUE},
      {{"--bundle-dir", "-#test=x"}, NULL, HTS_TRUE, HTS_TRUE},
      {{"-F", "x", "--clean"}, NULL, HTS_TRUE, HTS_FALSE},
      /* a lone -N takes a template, unlike the glued -N4 */
      {{"--user-structure=--clean"}, NULL, HTS_TRUE, HTS_TRUE},
      {{"--user-structure=-#test=x"}, NULL, HTS_TRUE, HTS_TRUE},
      /* the parse loop refuses these, but --clean sits in a value position */
      {{"-N", "--clean"}, NULL, HTS_FALSE, HTS_TRUE},
      {{"-qF", "--clean"}, NULL, HTS_FALSE, HTS_TRUE},
      {{"--clean"}, NULL, HTS_TRUE, HTS_FALSE},
      {{"-#test=x"}, NULL, HTS_FALSE, HTS_TRUE},
      /* doit.log words are options, but the names are case-sensitive */
      {{NULL}, "--clean", HTS_FALSE, HTS_FALSE},
      {{NULL}, "--CLEAN", HTS_FALSE, HTS_TRUE},
      {{NULL}, "--TIDE", HTS_FALSE, HTS_TRUE},
      {{NULL}, "--CATCHURL", HTS_FALSE, HTS_TRUE},
      {{NULL}, "-N --clean", HTS_FALSE, HTS_TRUE},
      {{NULL}, "-qF --clean", HTS_FALSE, HTS_TRUE},
#ifdef HTS_CRASH_TEST
      {{"-F", "-#c=bogus"}, NULL, HTS_TRUE, HTS_TRUE},
      {{"-#c=bogus"}, NULL, HTS_FALSE, HTS_TRUE},
#endif
  };
  int failed = 0;
  size_t i;

  (void) opt;
  if (argc < 1) {
    printf("usage: -#test=prescan-values <dir>\n");
    return 1;
  }
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    hts_boolean kept;
    const hts_boolean ran =
        prescan_run(argv[0], cases[i].words, cases[i].doit, &kept);

    if (ran != cases[i].ran || kept != cases[i].kept) {
      size_t w;

      printf("prescan-values [%s", cases[i].doit != NULL ? cases[i].doit : "");
      for (w = 0; w < 4 && cases[i].words[w] != NULL; w++)
        printf(" %s", cases[i].words[w]);
      printf("]: ran=%d kept=%d\n", (int) ran, (int) kept);
      failed++;
    }
  }
  printf("prescan-values: %s %d\n", failed == 0 ? "OK" : "FAILED", (int) i);
  return failed == 0 ? 0 : 1;
}

/* -#test=checkargv-parity <dir>: hts_check_argv() and the command line give
   each argv the same verdict, and the check names the word at fault. Words
   start at index 2, after the program name and a URL. */
static int st_checkargvparity(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *words[4];
    hts_live_result want;
    int index;
  } cases[] = {
      /* a value word is not an option, quoted or not */
      {{"-F", "Mozilla/5.0 (X11; Linux)"}, HTS_LIVE_OK, -1},
      {{"-F", "\"Mozilla 5\""}, HTS_LIVE_OK, -1},
      {{"-F", "(none)"}, HTS_LIVE_OK, -1},
      {{"--user-agent", "\"Mozilla 5\""}, HTS_LIVE_OK, -1},
      {{"-%X", "X-Test: \"a b\""}, HTS_LIVE_OK, -1},
      {{"--headers", "-X-Test: 1"}, HTS_LIVE_OK, -1},
      {{"-O1", "o1 dir"}, HTS_LIVE_OK, -1},
      {{"-P", "proxy.example.com:8080"}, HTS_LIVE_OK, -1},
      {{"-qO", "o2 dir"}, HTS_LIVE_OK, -1},
      {{"-qF", "\"Mozilla 5\""}, HTS_LIVE_OK, -1},
      {{"-N", "%h%p/%n.%t"}, HTS_LIVE_OK, -1},
      {{"-N", "1"}, HTS_LIVE_OK, -1},
      {{"-N1", "+*.png"}, HTS_LIVE_OK, -1},
      {{"--depth", "3"}, HTS_LIVE_OK, -1},
      {{"-r6c8", "", "-&P0"}, HTS_LIVE_OK, -1},
      /* a missing value, or a '-' word the option may not take */
      {{"-F"}, HTS_LIVE_BAD_VALUE, 2},
      {{"-F", "-"}, HTS_LIVE_BAD_VALUE, 2},
      {{"-qF"}, HTS_LIVE_BAD_VALUE, 2},
      {{"-qO", "-r6"}, HTS_LIVE_BAD_VALUE, 2},
      {{"-P", "-r6"}, HTS_LIVE_BAD_VALUE, 2},
      {{"--user-agent", "-c8"}, HTS_LIVE_OK, -1},
      {{"--user-agent", "-c"}, HTS_LIVE_BAD_VALUE, 2},
      /* a value the parser itself refuses */
      {{"-%X", ""}, HTS_LIVE_BAD_VALUE, 2},
      {{"-%C", "a.example.com/x=b.example.com"}, HTS_LIVE_BAD_VALUE, 2},
      {{"--sockets", "abc"}, HTS_LIVE_BAD_VALUE, 2},
      {{"-r6c99999999999"}, HTS_LIVE_BAD_VALUE, 2},
      /* a clustered -N reads digits, so the next word is a URL */
      {{"-qN", "\"q\""}, HTS_LIVE_BAD_VALUE, 3},
      {{"(none)"}, HTS_LIVE_OK, -1},
      /* the index steps past each value */
      {{"-F", "x", "--bogus"}, HTS_LIVE_UNKNOWN, 4},
      /* -& is read as -%, so -&P names an option and is no value */
      {{"-F", "-&P"}, HTS_LIVE_BAD_VALUE, 2},
      {{"-r6c8", "-F", "a b", "\"x\""}, HTS_LIVE_BAD_VALUE, 5},
      {{"-%X", "A: b", "-qO", "o3"}, HTS_LIVE_OK, -1},
  };

  /* lengths past each value limit the parse loop applies (62, 127, 254) */
  char longword[HTS_CDLMAXSIZE + 1], long100[101], long200[201], long300[301];
  const char *words[CHECK_PARSE_WORDS];
  char why[HTS_CDLMAXSIZE];
  int failed = 0, bad, n, ran = 0;
  size_t i;

  (void) opt;
  if (argc < 1) {
    printf("usage: -#test=checkargv-parity <dir>\n");
    return 1;
  }
  memset(longword, 'a', sizeof(longword) - 1);
  longword[sizeof(longword) - 1] = '\0';
  memcpy(long100, longword, sizeof(long100) - 1);
  long100[sizeof(long100) - 1] = '\0';
  memcpy(long200, longword, sizeof(long200) - 1);
  long200[sizeof(long200) - 1] = '\0';
  memcpy(long300, longword, sizeof(long300) - 1);
  long300[sizeof(long300) - 1] = '\0';
  for (i = 0; i <= sizeof(cases) / sizeof(cases[0]); i++) {
    const hts_boolean last = i == sizeof(cases) / sizeof(cases[0]);
    hts_live_result want, parsed, got = HTS_LIVE_OK;
    int index;

    /* the cap the command line applies, to a value word too */
    if (last) {
      words[0] = "-F";
      words[1] = longword;
      n = 2;
      want = HTS_LIVE_BAD_VALUE;
      index = 3;
    } else {
      for (n = 0; n < 4 && cases[i].words[n] != NULL; n++)
        words[n] = cases[i].words[n];
      want = cases[i].want;
      index = cases[i].index;
    }
    bad = -9;
    parsed = check_parse_argv(argv[0], n, words, HTS_BUF(why), &got, &bad);
    ran++;
    if (got != parsed || got != want || bad != index) {
      char *const nl = strchr(why, '\n');

      if (nl != NULL)
        *nl = '\0';
      printf("checkargv-parity [%s%s%s]: check=%s at %d, parser=%s, want %s"
             " at %d : %s\n",
             last ? "-F <long>" : words[0], n > 1 && !last ? " " : "",
             n > 1 && !last ? words[1] : "", st_live_result_name(got), bad,
             st_live_result_name(parsed), st_live_result_name(want), index,
             why);
      failed++;
    }
  }
  /* each value limit, at its size and one byte under; a -%L list is a file
     named by the value, so the one under exists */
  for (n = 0; n < 9; n++) {
    static const struct {
      const char *name, *prefix;
      size_t max;
    } limits[] = {{"-N", "%h", HTS_USERDEF_MAXSIZE},
                  {"-%L", "", HTS_FILELIST_MAXSIZE},
                  {"-%b", "", HTS_BINDHOST_MAXSIZE},
                  {"-%l", "", HTS_LANGISO_MAXSIZE},
                  {"-%a", "", HTS_ACCEPT_MAXSIZE},
                  {"-%a", "image=", HTS_ACCEPT_MAXSIZE},
                  {"-%F", "", HTS_FOOTER_MAXSIZE},
                  {"-%R", "", HTS_REFERER_MAXSIZE},
                  {"-%E", "", HTS_FROMEMAIL_MAXSIZE}};

    const size_t plen = strlen(limits[n].prefix);
    int under;

    for (under = 0; under < 2; under++) {
      const size_t len = limits[n].max - (size_t) under;
      const hts_live_result want = under ? HTS_LIVE_OK : HTS_LIVE_BAD_VALUE;
      /* -%a measures a kind=list past its kind */
      const size_t pad = strcmp(limits[n].name, "-%a") == 0 ? len : len - plen;
      hts_live_result parsed, got = HTS_LIVE_OK;
      char value[HTS_CDLMAXSIZE];
      FILE *fp = NULL;

      assertf(len + plen < sizeof(value));
      memcpy(value, limits[n].prefix, plen);
      memset(value + plen, 'a', pad);
      value[plen + pad] = '\0';
      if (under && strcmp(limits[n].name, "-%L") == 0) {
        fp = FOPEN(value, "wb");
        assertf(fp != NULL);
        fputs("http://127.0.0.1/\n", fp);
        fclose(fp);
      }
      words[0] = limits[n].name;
      words[1] = value;
      bad = -9;
      parsed = check_parse_argv(argv[0], 2, words, HTS_BUF(why), &got, &bad);
      ran++;
      if (fp != NULL)
        (void) UNLINK(value);
      if (got != parsed || got != want || bad != (under ? -1 : 2)) {
        printf("checkargv-parity [%s %s<%d>]: check=%s at %d, parser=%s\n",
               limits[n].name, limits[n].prefix, (int) len,
               st_live_result_name(got), bad, st_live_result_name(parsed));
        failed++;
      }
    }
  }
  /* every option that takes the next word, short and long, with values a
     front end sends; one that opens the file or module it names is skipped */
  for (n = 0; hts_optalias[n].name[0] != '\0'; n++) {
    const char *const values[] = {"\"a b\"",   "a \"b\" c", "-x1",   "-c",
                                  "--depth=2", "+*.png",    long100, long200,
                                  long300,     NULL};
    const hts_optclass cls = hts_optalias[n].cls;
    const char *const shrt = hts_optalias[n].opt;
    char lng[64];
    int form, v;

    if ((cls != HTS_OPT_PARAM1 && cls != HTS_OPT_PARAM0 &&
         cls != HTS_OPT_PARAMN) ||
        shrt[0] != '-' || shrt[1] == '#' || strcmp(shrt, "--catchurl") == 0 ||
        strcmp(shrt, "-%L") == 0 || strcmp(shrt, "-%S") == 0 ||
        strcmp(shrt, "-%W") == 0 || strcmp(shrt, "-@C") == 0)
      continue;
    assertf(slprintfbuff(lng, sizeof(lng), "--%s", hts_optalias[n].name));
    for (form = 0; form < 2; form++) {
      for (v = 0; v < (int) (sizeof(values) / sizeof(values[0])); v++) {
        hts_live_result parsed, got = HTS_LIVE_OK;

        words[0] = form == 0 ? shrt : lng;
        words[1] = values[v];
        bad = -9;
        parsed = check_parse_argv(argv[0], values[v] != NULL ? 2 : 1, words,
                                  HTS_BUF(why), &got, &bad);
        ran++;
        if (got != parsed || (got == HTS_LIVE_OK) != (bad == -1) ||
            (got != HTS_LIVE_OK && bad != 2)) {
          char *const nl = strchr(why, '\n');

          if (nl != NULL)
            *nl = '\0';
          printf("checkargv-parity [%s %s]: check=%s at %d, parser=%s : %s\n",
                 words[0],
                 values[v] == NULL        ? "(end)"
                 : strlen(values[v]) > 64 ? "<long>"
                                          : values[v],
                 st_live_result_name(got), bad, st_live_result_name(parsed),
                 why);
          failed++;
        }
      }
    }
  }
  printf("checkargv-parity: %s %d\n", failed == 0 ? "OK" : "FAILED", ran);
  return failed == 0 ? 0 : 1;
}

/* 1, after a line naming it, when hts_check_argv(argc, v) is not want at
   wantbad. */
static int checkargv_expect(int line, int argc, char **v, hts_live_result want,
                            int wantbad) {
  int bad = 7;
  const hts_live_result got = hts_check_argv(argc, v, &bad);

  if (got == want && bad == wantbad)
    return 0;
  printf("checkargv line %d: %s at %d\n", line, st_live_result_name(got), bad);
  return 1;
}

/* -#test=checkargv: what hts_check_argv() returns where the command line has
   no verdict to compare, or would not leave argv as it was. */
static int st_checkargv(httrackp *opt, int argc, char **argv) {
  char w0[] = "httrack", w1[] = "http://x/", f[] = "-F", qo[] = "-qO",
       ua[] = "--user-agent", bogus[] = "--bogus", tab[] = "a\tb",
       amp[] = "-&P0", none[] = "(none)";
  char longword[HTS_CDLMAXSIZE + 1];
  char *v[6];
  int failed = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  memset(longword, 'a', sizeof(longword) - 1);
  longword[sizeof(longword) - 1] = '\0';
  v[0] = w0;
  v[1] = w1;
  failed += checkargv_expect(__LINE__, 1, v, HTS_LIVE_OK, -1);
  failed += checkargv_expect(__LINE__, 2, v, HTS_LIVE_OK, -1);
  failed += checkargv_expect(__LINE__, 0, v, HTS_LIVE_UNKNOWN, -1);
  /* a value missing at the end of argv */
  v[2] = f;
  failed += checkargv_expect(__LINE__, 3, v, HTS_LIVE_BAD_VALUE, 2);
  v[2] = qo;
  failed += checkargv_expect(__LINE__, 3, v, HTS_LIVE_BAD_VALUE, 2);
  v[2] = ua;
  failed += checkargv_expect(__LINE__, 3, v, HTS_LIVE_BAD_VALUE, 2);
  /* the long word is refused before an unknown word ahead of it */
  v[2] = bogus;
  v[3] = longword;
  failed += checkargv_expect(__LINE__, 4, v, HTS_LIVE_BAD_VALUE, 3);
  v[3] = NULL;
  failed += checkargv_expect(__LINE__, 4, v, HTS_LIVE_UNKNOWN, 3);
  /* argv is read, never rewritten as hts_main2() rewrites it */
  v[2] = f;
  v[3] = tab;
  v[4] = amp;
  v[5] = none;
  failed += checkargv_expect(__LINE__, 6, v, HTS_LIVE_OK, -1);
  if (strcmp(tab, "a\tb") != 0 || strcmp(amp, "-&P0") != 0 ||
      strcmp(none, "(none)") != 0) {
    printf("checkargv: argv changed\n");
    failed++;
  }
  v[3] = longword;
  if (hts_check_argv(6, v, NULL) != HTS_LIVE_BAD_VALUE ||
      hts_check_argv(1, NULL, NULL) != HTS_LIVE_UNKNOWN) {
    printf("checkargv: NULL bad_index\n");
    failed++;
  }
  printf("checkargv: %s\n", failed == 0 ? "OK" : "FAILED");
  return failed == 0 ? 0 : 1;
}

/* -#test=checkopt-parity <dir> <case>...: each case, split as a command line,
   gets the same verdict from the command line and hts_check_option(). */
static int st_checkoptparity(httrackp *opt, int argc, char **argv) {
  int i;

  (void) opt;
  if (argc < 2) {
    printf("usage: -#test=checkopt-parity <dir> <case>...\n");
    return 1;
  }
  for (i = 1; i < argc; i++)
    (void) check_case(argv[0], argv[i], HTS_FALSE, HTS_FALSE); /* it prints */
  return 0;
}

/* The first of a few next words that the command line takes as the value of
   the option name, or NULL. */
static const char *check_good_value(const char *dir, const char *name,
                                    const char *list) {
  const char *const candidates[] = {"v", "1", "a.example=b.example", list};
  size_t i;

  for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
    char word[16], val[HTS_URLMAXSIZE], why[HTS_CDLMAXSIZE];
    char *const words[2] = {word, val};

    strlcpybuff(word, name, sizeof(word));
    strlcpybuff(val, candidates[i], sizeof(val));
    if (check_parse(dir, 2, words, HTS_BUF(why)) == HTS_LIVE_OK)
      return candidates[i];
  }
  return NULL;
}

/* Accepted differences of the sweep, counted by option. */
typedef struct check_tally {
  char name[32];
  int count;
} check_tally;

static int check_tally_cmp(const void *a, const void *b) {
  return strcmp(((const check_tally *) a)->name,
                ((const check_tally *) b)->name);
}

/* Count one more accepted difference for the option name. */
static void check_tally_add(check_tally *tally, size_t size, size_t *used,
                            const char *name) {
  size_t i;

  for (i = 0; i < *used; i++) {
    if (strcmp(tally[i].name, name) == 0) {
      tally[i].count++;
      return;
    }
  }
  assertf(*used < size);
  strlcpybuff(tally[*used].name, name, sizeof(tally[*used].name));
  tally[(*used)++].count = 1;
}

/* Does the tally, once sorted, equal want, " name=count" words in name order?
   Prints each word that differs, + for got and - for want. */
static hts_boolean check_tally_matches(check_tally *tally, size_t used,
                                       const char *want) {
  char got[HTS_CDLMAXSIZE] = "";
  hts_boolean same;
  size_t i;

  qsort(tally, used, sizeof(*tally), check_tally_cmp);
  for (i = 0; i < used; i++) {
    const size_t len = strlen(got);

    hts_buf_printf_clip(hts_buf_skip(HTS_BUF(got), len), " %s=%d",
                        tally[i].name, tally[i].count);
  }
  same = strcmp(got, want) == 0;
  if (!same) {
    const char *g = got, *w = want;

    /* walk both sorted lists, as diff would */
    while (*g != '\0' || *w != '\0') {
      const size_t gl = *g != '\0' ? strcspn(g + 1, " ") + 1 : 0;
      const size_t wl = *w != '\0' ? strcspn(w + 1, " ") + 1 : 0;
      const int cmp = gl == 0   ? 1
                      : wl == 0 ? -1
                                : strncmp(g, w, gl < wl ? gl : wl);

      if (gl == wl && cmp == 0) {
        g += gl;
        w += wl;
      } else if (cmp <= 0 && gl != 0) {
        printf("checkopt-sweep: +%.*s\n", (int) gl - 1, g + 1);
        g += gl;
      } else {
        printf("checkopt-sweep: -%.*s\n", (int) wl - 1, w + 1);
        w += wl;
      }
    }
  }
  return same;
}

/* -#test=checkopt-sweep <dir> <min-cases> <accepted>: every option of the alias
   table, short, glued and long, with a few values; prints each case that
   differs. A difference is accepted where hts_check_option() says OK and cannot
   see the refusal: a value in the next word, a bare -N, and the file of -%L and
   -%S or the module of -%W. Ends with OK when no other case differs, at least
   min-cases ran, and accepted, " name=count" words sorted by name, lists the
   accepted differences of each option. */
static int st_checkoptsweep(httrackp *opt, int argc, char **argv) {
  static const char *const values[] = {
      "",   "0",  "1",     "2",          "3",          "4",
      "5",  "6",  "abc",   "2147483647", "3000000000", "99999999999999999999",
      "-1", "+x", "-*.gif"};
  check_tally tally[64];
  size_t used = 0;
  static const char *const prefixes[] = {"", "%", "@"};
  static const char letters[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz01!&";
  int row, cases = 0, differ = 0, accepted = 0;
  char list[HTS_URLMAXSIZE];
  FILE *fp;
  size_t v;

  (void) opt;
  if (argc != 3) {
    printf("usage: -#test=checkopt-sweep <dir> <min-cases> <accepted>\n");
    return 1;
  }
  /* a URL list -%L and -%S can open */
  assertf(slprintfbuff(list, sizeof(list), "%s/checkopt-list.txt", argv[0]));
  fp = FOPEN(list, "wb");
  assertf(fp != NULL);
  fputs("http://127.0.0.1/\n", fp);
  fclose(fp);
  for (row = 0; hts_optalias[row].name[0] != '\0'; row++) {
    const char *const lng = hts_optalias[row].name, *const shrt =
                                                        hts_optalias[row].opt;
    const hts_optclass cls = hts_optalias[row].cls;
    const hts_boolean next = cls == HTS_OPT_PARAM1 || cls == HTS_OPT_PARAM0;
    const hts_boolean opens =
        strcmp(shrt, "-%L") == 0 || strcmp(shrt, "-%S") == 0 ||
        strcmp(shrt, "-%W") == 0 || strcmp(shrt, "-@C") == 0;
    /* --allow and --deny glue their value into a + or - filter */
    const hts_boolean filter = strcmp(shrt, "+") == 0 || strcmp(shrt, "-") == 0;
    const char *good;

    /* no option to run (add), --catchurl's proxy, a -#t action or help */
    if ((shrt[0] != '-' && !filter) || strcmp(shrt, "--catchurl") == 0 ||
        shrt[1] == '#' || strcmp(shrt, "-h") == 0)
      continue;
    if (filter) {
      for (v = 0; v < sizeof(values) / sizeof(values[0]); v++) {
        char line[256];

        snprintf(line, sizeof(line), "--%s=%s", lng, values[v]);
        cases++;
        if (check_case(argv[0], line, HTS_TRUE, HTS_FALSE) != CHECK_SAME)
          differ++;
      }
      continue;
    }
    /* with a next word the command line takes, -x3 is judged alone */
    good = next ? check_good_value(argv[0], shrt, list) : NULL;
    for (v = 0; v < sizeof(values) / sizeof(values[0]); v++) {
      const hts_boolean empty = values[v][0] == '\0';
      const hts_boolean blind =
          next || opens || (cls == HTS_OPT_PARAMN && empty);
      char line[3][256];
      hts_boolean unseen[3];
      int k, lines = 2;

      snprintf(line[0], sizeof(line[0]), "%s%s%s", shrt, next ? " v" : "",
               values[v]);
      unseen[0] = blind;
      if (empty)
        snprintf(line[1], sizeof(line[1]), "--%s%s", lng, next ? " v" : "");
      else
        snprintf(line[1], sizeof(line[1]), "--%s=%s", lng, values[v]);
      /* --name=value hands hts_check_option() the value */
      unseen[1] = blind && (empty || !next || opens);
      if (next && empty) {
        snprintf(line[2], sizeof(line[2]), "--%s=", lng);
        unseen[2] = opens;
        lines = 3;
      } else if (good != NULL) {
        snprintf(line[2], sizeof(line[2]), "%s%s \"%s\"", shrt, values[v],
                 good);
        unseen[2] = HTS_FALSE;
        lines = 3;
      }
      for (k = 0; k < lines; k++) {
        char name[32];

        cases++;
        switch (check_case(argv[0], line[k], HTS_TRUE, unseen[k])) {
        case CHECK_SAME:
          break;
        case CHECK_ACCEPTED:
          accepted++;
          snprintf(name, sizeof(name), "%s%s", k == 1 ? "--" : "",
                   k == 1 ? lng : shrt);
          check_tally_add(tally, sizeof(tally) / sizeof(tally[0]), &used, name);
          break;
        case CHECK_DIFF:
          differ++;
          break;
        }
      }
    }
  }
  /* every bare letter, so an option the alias table lacks is seen too */
  for (v = 0; v < sizeof(prefixes) / sizeof(prefixes[0]); v++) {
    const char *c;

    for (c = letters; *c != '\0'; c++) {
      char line[8];
      int pos;
      hts_optclass cls;
      hts_boolean blind;

      snprintf(line, sizeof(line), "-%s%c", prefixes[v], *c);
      if (strcmp(line, "-h") == 0)
        continue;
      pos = optreal_find(line);
      cls = pos >= 0 ? hts_optalias[pos].cls : HTS_OPT_UNKNOWN;
      /* alone, it takes the next word */
      blind = cls == HTS_OPT_PARAM1 || cls == HTS_OPT_PARAM0 ||
              cls == HTS_OPT_PARAMN || strcmp(line, "-%S") == 0;
      cases++;
      switch (check_case(argv[0], line, HTS_TRUE, blind)) {
      case CHECK_SAME:
        break;
      case CHECK_ACCEPTED:
        accepted++;
        check_tally_add(tally, sizeof(tally) / sizeof(tally[0]), &used, line);
        break;
      case CHECK_DIFF:
        differ++;
        break;
      }
    }
  }
  printf("checkopt-sweep: %d cases, %d differ, %d accepted\n", cases, differ,
         accepted);
  printf("checkopt-sweep: %s\n", check_tally_matches(tally, used, argv[2]) &&
                                         differ == 0 && cases >= atoi(argv[1])
                                     ? "OK"
                                     : "FAIL");
  return 0;
}

static int st_copyopt(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  int err = 0;

  /* from-values differ from to-values and defaults to catch a no-op copy. */
  from->retry = 7; /* int field: positive control */
  to->retry = 0;
  from->nearlink = HTS_TRUE;
  to->nearlink = HTS_FALSE;
  from->errpage = HTS_FALSE;
  to->errpage = HTS_TRUE;
  from->parseall = HTS_FALSE;
  to->parseall = HTS_TRUE;

  copy_htsopt(from, to);

  ST_FAIL_IF(err, to->retry != 7);
  ST_FAIL_IF(err, to->nearlink != HTS_TRUE);
  ST_FAIL_IF(err, to->errpage != HTS_FALSE);
  ST_FAIL_IF(err, to->parseall != HTS_FALSE);

  /* copy_htsopt must skip HTS_DEFAULT (-1), which needs a signed field. */
  from->parseall = HTS_DEFAULT;
  to->parseall = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->parseall != HTS_TRUE);

  /* No crawl test reaches this exported String copy path. */
  StringCopy(from->cookies_file, "/tmp/jar.txt");
  StringCopy(to->cookies_file, "");
  copy_htsopt(from, to);
  ST_FAIL_IF(err, strcmp(StringBuff(to->cookies_file), "/tmp/jar.txt") != 0);
  StringCopy(from->cookies_file, "");
  copy_htsopt(from, to);
  ST_FAIL_IF(err, strcmp(StringBuff(to->cookies_file), "/tmp/jar.txt") != 0);

  /* warc_file: same String deep-copy path as cookies_file */
  StringCopy(from->warc_file, "run.warc.gz");
  StringCopy(to->warc_file, "");
  copy_htsopt(from, to);
  ST_FAIL_IF(err, strcmp(StringBuff(to->warc_file), "run.warc.gz") != 0);

  /* accept_kinds deep-copies, and an explicit -%a or -%l carries its flag. */
  StringCopy(from->accept_kinds, "image=a/b");
  StringCopy(from->accept, "x/y");
  from->accept_given = HTS_TRUE;
  StringCopy(from->lang_iso, "fr");
  from->lang_given = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, strcmp(StringBuff(to->accept_kinds), "image=a/b") != 0 ||
                      strcmp(StringBuff(to->accept), "x/y") != 0 ||
                      !to->accept_given ||
                      strcmp(StringBuff(to->lang_iso), "fr") != 0 ||
                      !to->lang_given);
  /* A default -%a or -%l never overwrites an explicit one. */
  StringCopy(from->accept, HTS_ACCEPT_LEGACY);
  from->accept_given = HTS_FALSE;
  StringCopy(from->lang_iso, HTS_ACCEPT_LANGUAGE_LEGACY);
  from->lang_given = HTS_FALSE;
  copy_htsopt(from, to);
  ST_FAIL_IF(
      err, strcmp(StringBuff(to->accept), "x/y") != 0 || !to->accept_given ||
               strcmp(StringBuff(to->lang_iso), "fr") != 0 || !to->lang_given);
  /* An explicit -%a or -%l equal to the built-in value still overwrites. */
  from->accept_given = HTS_TRUE;
  from->lang_given = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, strcmp(StringBuff(to->accept), HTS_ACCEPT_LEGACY) != 0 ||
                      strcmp(StringBuff(to->lang_iso),
                             HTS_ACCEPT_LANGUAGE_LEGACY) != 0);

  /* No front end sets these, and a mid-crawl change gives a partial result. */
  from->changes = from->single_file = from->manifest = from->events = HTS_TRUE;
  from->warc_cdx = from->warc_wacz = HTS_TRUE;
  from->single_file_max_size = 4096;
  from->warc_max_size = 5000;
  to->changes = to->single_file = to->manifest = to->events = HTS_FALSE;
  to->warc_cdx = to->warc_wacz = HTS_FALSE;
  to->single_file_max_size = 8192;
  to->warc_max_size = 0;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->changes || to->single_file || to->manifest ||
                      to->events || to->warc_cdx || to->warc_wacz ||
                      to->single_file_max_size != 8192 ||
                      to->warc_max_size != 0);
  from->changes = from->single_file = from->manifest = from->events = HTS_FALSE;
  from->warc_cdx = from->warc_wacz = HTS_FALSE;
  from->single_file_max_size = SINGLEFILE_DEFAULT_MAX_SIZE;
  from->warc_max_size = 0;
  to->changes = to->single_file = to->manifest = to->events = HTS_TRUE;
  to->warc_cdx = to->warc_wacz = HTS_TRUE;
  to->warc_max_size = 9999;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, !to->changes || !to->single_file || !to->manifest ||
                      !to->events || !to->warc_cdx || !to->warc_wacz ||
                      to->single_file_max_size != 8192 ||
                      to->warc_max_size != 9999);
  /* Agreeing values stay put, which an inverted copy would break. */
  from->changes = from->single_file = from->warc_cdx = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, !to->changes || !to->single_file || !to->warc_cdx);

  /* delete_old never travels, whatever the source holds. */
  from->delete_old = HTS_TRUE;
  to->delete_old = HTS_FALSE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->delete_old != HTS_FALSE);
  from->delete_old = HTS_FALSE;
  to->delete_old = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->delete_old != HTS_TRUE);
  from->delete_old = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->delete_old != HTS_TRUE);

  /* external travels both ways, and HTS_DEFAULT keeps the target's. */
  from->external = HTS_TRUE;
  to->external = HTS_FALSE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->external != HTS_TRUE);
  from->external = HTS_FALSE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->external != HTS_FALSE);
  from->external = HTS_DEFAULT;
  to->external = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->external != HTS_TRUE);

  /* fragment: 0 is a real setting, only -1 skips. */
  from->fragment = 0;
  to->fragment = 123456;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->fragment != 0);
  from->fragment = 654321;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->fragment != 654321);
  from->fragment = -1;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->fragment != 654321);

  /* sitemap pair: the flag latches on, the URL takes the String deep copy */
  from->sitemap = HTS_TRUE;
  StringCopy(from->sitemap_url, "http://h.test/sitemap.xml");
  to->sitemap = HTS_FALSE;
  StringCopy(to->sitemap_url, "");
  copy_htsopt(from, to);
  if (!to->sitemap ||
      strcmp(StringBuff(to->sitemap_url), "http://h.test/sitemap.xml") != 0)
    err = 1;
  from->sitemap = HTS_FALSE;
  StringCopy(from->sitemap_url, "");
  copy_htsopt(from, to);
  if (!to->sitemap ||
      strcmp(StringBuff(to->sitemap_url), "http://h.test/sitemap.xml") != 0)
    err = 1;

  /* #185 pause pair: copied when enabled (max>0), the 0 sentinel skips */
  from->pause_min_ms = 5000;
  from->pause_max_ms = 10000;
  to->pause_min_ms = to->pause_max_ms = 0;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->pause_min_ms != 5000 || to->pause_max_ms != 10000);
  from->pause_min_ms = from->pause_max_ms = 0;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->pause_min_ms != 5000 || to->pause_max_ms != 10000);

  /* max_retry_after: 0 is a real setting (no wait), so only a negative skips */
  from->max_retry_after = 0;
  to->max_retry_after = 60;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->max_retry_after != 0);
  from->max_retry_after = -1;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->max_retry_after != 0);
  from->max_retry_after = 7;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->max_retry_after != 7);
  /* A fresh opt's default is not an edit, so it cannot be re-applied. */
  from->max_retry_after = HTS_DEFAULT_MAX_RETRY_AFTER;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->max_retry_after != 7);

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("copy-htsopt", err);
}

/* A run with no log file must still count its errors (#1681). */
static int st_logcounters(httrackp *opt, int argc, char **argv) {
  httrackp *o = hts_create_opt();
  const hts_stat_struct *stats;
  int err = 0;

  /* -Q sets no log file and default verbosity. */
  o->log = NULL;
  o->errlog = NULL;
  o->debug = LOG_NOTICE;

  hts_log_print(o, LOG_ERROR, "first");
  /* LOG_ERRNO rides in the high bits and must not shift the level. */
  hts_log_print(o, LOG_ERROR | LOG_ERRNO, "second");
  hts_log_print(o, LOG_WARNING, "third");
  hts_log_print(o, LOG_WARNING, "fourth");
  hts_log_print(o, LOG_WARNING, "fifth");
  hts_log_print(o, LOG_NOTICE, "sixth");

  /* Three distinct totals, so a swapped counter cannot pass. */
  stats = hts_get_stats(o);
  ST_FAIL_IF(err, stats == NULL || stats->stat_errors != 2 ||
                      stats->stat_warnings != 3 || stats->stat_infos != 1);

  /* Polling hts_get_stats() must not increment the count. */
  stats = hts_get_stats(o);
  ST_FAIL_IF(err, stats == NULL || stats->stat_errors != 2);

  /* LOG_INFO is above the default verbosity, so it is not counted. */
  hts_log_print(o, LOG_INFO, "seventh");
  stats = hts_get_stats(o);
  ST_FAIL_IF(err, stats == NULL || stats->stat_infos != 1);

  /* Raising the verbosity lets the same level through. */
  o->debug = LOG_INFO;
  hts_log_print(o, LOG_INFO, "eighth");
  stats = hts_get_stats(o);
  ST_FAIL_IF(err, stats == NULL || stats->stat_infos != 2);

  /* A panic is fatal, so it counts as an error rather than as nothing. */
  hts_log_print(o, LOG_PANIC, "ninth");
  stats = hts_get_stats(o);
  ST_FAIL_IF(err, stats == NULL || stats->stat_errors != 3);

  hts_free_opt(o);
  return st_verdict("log-counters", err);
}

/* A newer caller's hts_mirror_stats has a wider tail. */
typedef struct st_wide_stats {
  hts_mirror_stats s;
  char extra[16];
} st_wide_stats;

/* Are the n bytes at p all c? */
static hts_boolean st_all_bytes(const void *p, size_t n, char c) {
  size_t i;

  for (i = 0; i < n; i++) {
    if (((const char *) p)[i] != c)
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* hts_get_stats_copy(): refused arguments, no copy before a publish, the
   published values read twice with nothing zeroed, and the end keeping lien_n.
 */
static int st_statscopy(httrackp *opt, int argc, char **argv) {
  /* the first published version, whose stat ended at stat_mptcp_fallbacks */
  const size_t st_stats_v1 = offsetof(hts_mirror_stats, stat) +
                             offsetof(hts_stat_struct, stat_mptcp_fallbacks) +
                             sizeof(int);
  const hts_stat_struct saved = HTS_STAT;
  httrackp *o = hts_create_opt();
  hts_mirror_stats s;
  st_wide_stats wide;
  int pass, err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  o->log = NULL;
  o->errlog = NULL;
  o->debug = LOG_NOTICE;
  /* the v1 order: struct_size, lien_n, lien_tot, then stat after lien_tot */
  ST_FAIL_IF(err, offsetof(hts_mirror_stats, lien_n) != sizeof(size_t));
  ST_FAIL_IF(err, offsetof(hts_mirror_stats, lien_tot) !=
                      offsetof(hts_mirror_stats, lien_n) + sizeof(int));
  ST_FAIL_IF(err, offsetof(hts_mirror_stats, stat) <
                      offsetof(hts_mirror_stats, lien_tot) + sizeof(int));
  ST_FAIL_IF(err, st_stats_v1 > sizeof(s));
  ST_FAIL_IF(err, hts_get_stats_copy(NULL, &s, sizeof(s)) != -1);
  ST_FAIL_IF(err, hts_get_stats_copy(o, NULL, sizeof(s)) != -1);
  ST_FAIL_IF(err, hts_get_stats_copy(o, &s, st_stats_v1 - 1) != -1);
  memset(&s, 'X', sizeof(s));
  ST_FAIL_IF(err, hts_get_stats_copy(o, &s, st_stats_v1) != 0);
  ST_FAIL_IF(err, s.struct_size != st_stats_v1 || s.lien_n != 0);
  memset(&s, 'X', sizeof(s));
  ST_FAIL_IF(err, HTS_GET_STATS_COPY(o, &s) != 0);
  ST_FAIL_IF(err, s.struct_size != st_stats_v1 || s.lien_tot != 0 ||
                      s.stat.stat_files != 0);

  /* distinct values, so a swapped field cannot pass */
  HTS_STAT.stat_files = 11;
  HTS_STAT.stat_nsocket = 3;
  HTS_STAT.nbk = 7;
  HTS_STAT.nb = 1234;
  o->lien_tot = 9;
  o->transport_failures = 5;
  hts_log_print(o, LOG_ERROR, "first");
  hts_log_print(o, LOG_ERROR, "second");
  hts_log_print(o, LOG_WARNING, "third");
  hts_stats_publish(o, 4);
  /* hts_get_stats() zeroes these three, the copy must not */
  for (pass = 0; pass < 2; pass++) {
    memset(&s, 'X', sizeof(s));
    ST_FAIL_IF(err, HTS_GET_STATS_COPY(o, &s) != 1);
    ST_FAIL_IF(err, s.struct_size != st_stats_v1);
    ST_FAIL_IF(err, s.lien_n != 4 || s.lien_tot != 9);
    ST_FAIL_IF(err, s.stat.stat_files != 11 || s.stat.stat_nsocket != 3 ||
                        s.stat.nbk != 7 || s.stat.nb != 1234);
    ST_FAIL_IF(err, s.stat.stat_errors != 2 || s.stat.stat_warnings != 1 ||
                        s.stat.stat_transport_failures != 5);
  }
  ST_FAIL_IF(err, HTS_STAT.nbk != 7 || HTS_STAT.nb != 1234);

  /* a wider struct: the tail zeroed, struct_size what the engine filled */
  memset(&wide, 'X', sizeof(wide));
  ST_FAIL_IF(err, hts_get_stats_copy(o, &wide.s, sizeof(wide)) != 1);
  ST_FAIL_IF(err, wide.s.struct_size != st_stats_v1 || wide.s.lien_n != 4);
  ST_FAIL_IF(err, !st_all_bytes(wide.extra, sizeof(wide.extra), 0));

  /* the end refreshes the counters and keeps the last lien_n */
  hts_log_print(o, LOG_ERROR, "fourth");
  o->lien_tot = 10;
  hts_stats_publish(o, -1);
  ST_FAIL_IF(err, HTS_GET_STATS_COPY(o, &s) != 1);
  ST_FAIL_IF(err, s.lien_n != 4 || s.lien_tot != 10 || s.stat.stat_errors != 3);

  hts_free_opt(o);
  HTS_STAT = saved;
  return st_verdict("stats-copy", err);
}

/* hts_has_feature(): each name agrees with the build and with the tags
   hts_is_available() prints, in any case, and any other name is no. */
static int st_hasfeature(httrackp *opt, int argc, char **argv) {
  const char *const avail = hts_is_available();
  const hts_boolean tls = HTS_USEOPENSSL ? HTS_TRUE : HTS_FALSE;
  const int v6 = V6_is_available;
  int err = 0;

  (void) opt;
  (void) argc;
  (void) argv;
  ST_FAIL_IF(err, hts_has_feature("tls") != tls);
  ST_FAIL_IF(err, hts_has_feature("TLS") != tls);
  ST_FAIL_IF(err,
             hts_has_feature("ipv6") != (HTS_INET6 ? HTS_TRUE : HTS_FALSE));
  ST_FAIL_IF(err, hts_has_feature("brotli") !=
                      (HTS_USEBROTLI ? HTS_TRUE : HTS_FALSE));
  ST_FAIL_IF(err,
             hts_has_feature("zstd") != (HTS_USEZSTD ? HTS_TRUE : HTS_FALSE));
  ST_FAIL_IF(err, hts_has_feature("mptcp") != hts_mptcp_available());
  ST_FAIL_IF(err, !hts_has_feature("bundle-headers") ||
                      !hts_has_feature("Bundle-Headers") ||
                      hts_has_feature("bundle"));
  ST_FAIL_IF(err, !hts_has_feature("Challenge-Hook"));
  ST_FAIL_IF(err, !hts_has_feature("bundle-login"));
  ST_FAIL_IF(err, !hts_has_feature("challenge-target"));
  ST_FAIL_IF(err, !hts_has_feature("bundle-cookies"));
  ST_FAIL_IF(err, (strstr(avail, "-nossl") != NULL) == hts_has_feature("tls"));
  ST_FAIL_IF(err, (strstr(avail, "-noV6") != NULL) == hts_has_feature("ipv6"));
  ST_FAIL_IF(err, hts_has_feature(NULL) || hts_has_feature("") ||
                      hts_has_feature("tls2") || hts_has_feature("tl") ||
                      hts_has_feature("zlib") || hts_has_feature("sandbox"));
  /* ipv6 follows its own flag, and tls does not */
  V6_is_available = !v6;
  ST_FAIL_IF(err, hts_has_feature("ipv6") != (v6 ? HTS_FALSE : HTS_TRUE));
  ST_FAIL_IF(err, hts_has_feature("tls") != tls);
  V6_is_available = v6;
  return st_verdict("has-feature", err);
}

/* A silent run must not hand back the previous mirror's note. */
static int st_upperlinksnote(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  char note[256];
  int err = 0;

  strcpybuff(note, "stale");
  /* a fresh opt refused nothing, and must empty the buffer */
  ST_FAIL_IF(err, hts_upper_links_note(to, HTS_BUF(note)) || note[0] != '\0');

  to->upper_links_refused = HTS_TRUE;
  /* the note must name the option that lifts the refusal */
  ST_FAIL_IF(err, !hts_upper_links_note(to, HTS_BUF(note)) ||
                      strstr(note, "-B") == NULL);
  /* a short buffer clips the note, and an empty one is left alone */
  ST_FAIL_IF(err, !hts_upper_links_note(to, HTS_BUF_N(note, 8)) ||
                      strlen(note) != 7 || strncmp(note, "Some li", 7) != 0);
  strcpybuff(note, "stale");
  ST_FAIL_IF(err, hts_upper_links_note(to, HTS_BUF_N(note, 0)) ||
                      strcmp(note, "stale") != 0);

  to->upper_links_refused = HTS_FALSE;
  ST_FAIL_IF(err, hts_upper_links_note(to, HTS_BUF(note)) || note[0] != '\0');

  /* the flag never travels onto another opt */
  from->upper_links_refused = HTS_TRUE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, to->upper_links_refused);

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("upper-links-note", err);
}

/* These numbers are ABI in htsopt.h and are what -C prints. */
HTS_STATIC_ASSERT(HTS_CACHE_NONE == 0, cache_none_is_0);
HTS_STATIC_ASSERT(HTS_CACHE_PRIORITY == 1, cache_priority_is_1);
HTS_STATIC_ASSERT(HTS_CACHE_TEST_UPDATE == 2, cache_test_update_is_2);

/* With no -C given, the default is C1 cache-priority, not C2 test-update. */
static int st_cachedefault(httrackp *opt, int argc, char **argv) {
  httrackp *const fresh = hts_create_opt();
  int err = 0;

  ST_FAIL_IF(err, fresh->cache != HTS_CACHE_PRIORITY);
  hts_free_opt(fresh);
  return st_verdict("cache-default", err);
}

static char st_log_callback_seen[256];

static HTS_PRINTF_FUN(3, 0) void st_log_callback(httrackp *opt, int type,
                                                 const char *format,
                                                 va_list args) {
  (void) type;
  (void) vsnprintf(st_log_callback_seen, sizeof(st_log_callback_seen), format,
                   args);
}

/* The callback must not consume the va_list the log file's vfprintf() needs. */
static int st_logcallback(httrackp *opt, int argc, char **argv) {
  static const char want[] = "42 sentinel";
  static const char want_filtered[] = "7 filtered";
  char BIGSTK seen[sizeof(st_log_callback_seen)];
  char BIGSTK line[256];
  FILE *fp;
  int rc = 1;

  fp = tmpfile();
  if (fp == NULL) {
    fprintf(stderr, "logcallback: tmpfile() failed\n");
    return 1;
  }
  opt->log = fp;
  opt->debug = LOG_NOTICE;
  st_log_callback_seen[0] = '\0';
  hts_set_log_vprint_callback(st_log_callback);
  hts_log_print(opt, LOG_NOTICE, "%d %s", 42, "sentinel");
  hts_set_log_vprint_callback(NULL);
  opt->log = NULL;
  strcpybuff(seen, st_log_callback_seen);

  rewind(fp);
  if (fgets(line, (int) sizeof(line), fp) == NULL) {
    fprintf(stderr, "logcallback: log file is empty, nothing was written\n");
    fclose(fp);
    return 1;
  }
  fclose(fp);

  /* The callback must run above the level filter and with no log file. */
  st_log_callback_seen[0] = '\0';
  hts_set_log_vprint_callback(st_log_callback);
  hts_log_print(opt, LOG_DEBUG, "%d %s", 7, "filtered");
  hts_set_log_vprint_callback(NULL);

  /* Same arguments both ways; the file line carries a level prefix. */
  if (strcmp(seen, want) != 0)
    fprintf(stderr, "logcallback: callback got '%s' want '%s'\n", seen, want);
  else if (strstr(line, want) == NULL)
    fprintf(stderr, "logcallback: log file got '%s' want it to carry '%s'\n",
            line, want);
  else if (strcmp(st_log_callback_seen, want_filtered) != 0)
    fprintf(stderr, "logcallback: unfiltered callback got '%s' want '%s'\n",
            st_log_callback_seen, want_filtered);
  else
    rc = 0;

  if (rc == 0)
    printf("logcallback self-test OK\n");
  return rc;
}

#ifdef HTS_CRASH_TEST
static char st_crash_seen[256];
static int st_crash_level;
static hts_boolean st_crash_had_opt;

static HTS_PRINTF_FUN(3, 0) void st_crash_log(httrackp *opt, int type,
                                              const char *format,
                                              va_list args) {
  st_crash_had_opt = opt != NULL ? HTS_TRUE : HTS_FALSE;
  st_crash_level = type;
  (void) vsnprintf(st_crash_seen, sizeof(st_crash_seen), format, args);
}

static FILE *st_crash_fp;

static HTS_PRINTF_FUN(3, 0) void st_crash_file_log(httrackp *opt, int type,
                                                   const char *format,
                                                   va_list args) {
  (void) type;
  vfprintf(st_crash_fp, format, args);
  fputc('\n', st_crash_fp);
  /* Flushed line by line, because the caller below is about to fault. */
  fflush(st_crash_fp);
}

/* Given a file, this writes the log callback's text there during a -#c
   crash. See htscrashtest.h for why both channels carry the marker. */
static int st_crashannounce(httrackp *opt, int argc, char **argv) {
  static const char want[] = "crash announce 42";
  int rc = 1;

  if (argc >= 1) {
    st_crash_fp = fopen(argv[0], "wb");
    if (st_crash_fp == NULL) {
      fprintf(stderr, "crashannounce: cannot write %s\n", argv[0]);
      return 1;
    }
    hts_set_log_vprint_callback(st_crash_file_log);
    (void) hts_crash_test("dnssegv");
    hts_crash_test_worker(HTS_CRASH_WORKER_DNS);
    /* Only a handler that swallowed the fault gets here, so hand the log
       channel back rather than funnelling a later case into this file. */
    hts_set_log_vprint_callback(NULL);
    fclose(st_crash_fp);
    st_crash_fp = NULL;
    fprintf(stderr, "crashannounce: the armed fault did not crash\n");
    return 1;
  }

  hts_set_log_vprint_callback(st_crash_log);
  /* The engine must not need an opt to reach the front end here. */
  hts_crash_test_announce("crash announce %d", 42);
  hts_set_log_vprint_callback(NULL);

  if (strcmp(st_crash_seen, want) != 0)
    fprintf(stderr, "crashannounce: callback got '%s' want '%s'\n",
            st_crash_seen, want);
  else if (st_crash_level != LOG_ERROR)
    fprintf(stderr, "crashannounce: logged at level %d, want %d (LOG_ERROR)\n",
            st_crash_level, (int) LOG_ERROR);
  else if (st_crash_had_opt)
    fprintf(stderr, "crashannounce: the callback was handed an opt\n");
  else
    rc = 0;

  if (rc == 0)
    printf("crashannounce self-test OK\n");
  return rc;
}
#endif

/* One optalias_check() run: its short form, warning and words consumed. */
typedef struct st_alias {
  char got[HTS_CDLMAXSIZE * 2];
  char warn[256];
  int used;
} st_alias;

/* Returns the short form optalias_check() emits, or NULL on refusal. */
static const char *st_optalias_expand(st_alias *t, const char *word,
                                      const char *next) {
  char BIGSTK out[2][HTS_CDLMAXSIZE];
  char *outv[2] = {out[0], out[1]};
  const char *argv[2];
  char error[256];
  const int argc = next != NULL ? 2 : 1;
  int outc = 0;

  argv[0] = word;
  argv[1] = next;
  out[0][0] = out[1][0] = t->got[0] = t->warn[0] = '\0';
  t->used = optalias_check(argc, argv, 0, &outc, outv, sizeof(out[0]),
                           HTS_BUF(error));
  if (t->used == 0) {
    assertf(error[0] != '\0'); /* a refusal has to say why */
    return NULL;
  }
  hts_buf_cpy(HTS_BUF(t->warn), error);
  assertf(outc >= 1 && outc <= 2);
  hts_buf_cpy(HTS_BUF(t->got), out[0]);
  if (outc == 2) {
    hts_buf_cat(HTS_BUF(t->got), " ");
    hts_buf_cat(HTS_BUF(t->got), out[1]);
  }
  return t->got;
}

/* Does WORD [NEXT] expand to WANT, with a warning only if WARNED? */
static hts_boolean st_alias_gives(st_alias *t, const char *want,
                                  const char *word, const char *next,
                                  hts_boolean warned) {
  const char *const out = st_optalias_expand(t, word, next);

  return out != NULL && strcmp(out, want) == 0 &&
         (t->warn[0] != '\0') == warned;
}

/* Does WORD [NEXT] expand to WANT without a warning? */
static hts_boolean st_expands(st_alias *t, const char *want, const char *word,
                              const char *next) {
  return st_alias_gives(t, want, word, next, HTS_FALSE);
}

/* Does WORD [NEXT] expand to WANT with a warning? */
static hts_boolean st_warns(st_alias *t, const char *want, const char *word,
                            const char *next) {
  return st_alias_gives(t, want, word, next, HTS_TRUE);
}

/* Is WORD [NEXT] refused? */
static hts_boolean st_refuses(st_alias *t, const char *word, const char *next) {
  return st_optalias_expand(t, word, next) == NULL;
}

/* --index=0 must not read back as a bare --index (#1195). */
static int st_optalias(httrackp *opt, int argc, char **argv) {
  st_alias t;
  int i, params = 0;

  /* -list gives 282 the whole table: the rows to try against the engine's
     own parser, and the class of every name the wizard writes a value to */
  if (argc == 1 && strcmp(argv[0], "-list") == 0) {
    for (i = 0; optalias_value(i)[0] != '\0'; i++)
      printf("%s %s\n", optclass_name(hts_optalias[i].cls), optalias_value(i));
    return 0;
  }
  if (argc >= 1) {
    const char *const out =
        st_optalias_expand(&t, argv[0], argc >= 2 ? argv[1] : NULL);

    printf("%s\n", out != NULL ? out : "(refused)");
    return out != NULL ? 0 : 1;
  }

  /* the long form can disable the index like -I0 */
  assertf(st_expands(&t, "-I0", "--index=0", NULL));
  assertf(st_expands(&t, "-I0", "--index=off", NULL));
  assertf(st_expands(&t, "-I0", "--noindex", NULL));
  assertf(st_expands(&t, "-I", "--index=1", NULL));
  assertf(st_expands(&t, "-I", "--index=on", NULL));
  /* detached, as a config file writes it ("index off"), and never a URL */
  assertf(st_expands(&t, "-I0", "--index", "off"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-I", "--index", "http://foo/"));
  assertf(t.used == 1);
  assertf(st_expands(&t, "-I", "--index", NULL));
  assertf(t.used == 1);
  /* -I takes only 0, and any other value is an error */
  assertf(st_refuses(&t, "--index=2", NULL));
  assertf(st_refuses(&t, "--index=yes", NULL));

  /* a numeric level reaches the short form whole */
  assertf(st_expands(&t, "-%I0", "--search-index=0", NULL));
  assertf(st_expands(&t, "-%I2", "--search-index=2", NULL));
  assertf(st_expands(&t, "-%v2", "--display=2", NULL));
  assertf(st_expands(&t, "-%N0", "--delayed-type-check=0", NULL));
  assertf(st_expands(&t, "-o0", "--generate-errors=0", NULL));
  assertf(st_refuses(&t, "--display=full", NULL));
  assertf(st_refuses(&t, "--display=99999999999999999999", NULL));

  /* these rows take no following token, so =1 and a next URL both work */
  assertf(st_expands(&t, "-X", "--purge-old", NULL));
  assertf(st_expands(&t, "-X", "--purge-old", "http://foo/"));
  assertf(t.used == 1);
  assertf(st_expands(&t, "-X0", "--purge-old=0", NULL));
  assertf(st_expands(&t, "-X", "--purge-old=1", NULL));
  assertf(st_expands(&t, "-X0", "--purge-old", "0"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-X", "--purge-old", "1"));
  assertf(st_expands(&t, "-X0", "--nopurge-old", NULL));
  assertf(st_expands(&t, "-%f0", "--httpproxy-ftp=0", NULL));
  assertf(st_expands(&t, "-%f", "--httpproxy-ftp=1", NULL));
  assertf(st_expands(&t, "-%P0", "--extended-parsing=0", NULL));
  assertf(st_expands(&t, "-%P", "--extended-parsing=1", NULL));

  /* a flag that takes no value refuses one rather than dropping it */
  assertf(st_refuses(&t, "--mirror=0", NULL));
  assertf(st_refuses(&t, "--nomirror", NULL));
  assertf(st_refuses(&t, "--warc=0", NULL));
  assertf(st_refuses(&t, "--single-file=s", NULL));
  /* ...and so does a compound alias, whose value would land in the cluster */
  assertf(st_refuses(&t, "--spider=0", NULL));

  /* an alias whose own name begins with "no" is not a negation */
  assertf(st_expands(&t, "-%T0", "--no-utf8-conversion", NULL));
  assertf(st_expands(&t, "-y0", "--no-background-on-suspend", NULL));
  assertf(st_expands(&t, "-%T", "--utf8-conversion", NULL));

  /* the --wide-/--tiny- prefix glues the --wide/--tiny connection count onto
     the plain clusters, and is refused wherever the glue would be misread */
  assertf(st_expands(&t, "-wc32", "--wide-mirror", NULL));
  assertf(t.used == 1);
  assertf(st_expands(&t, "-wc1", "--tiny-mirror", NULL));
  assertf(st_expands(&t, "-p0C0I0tc32", "--wide-spider", NULL));
  assertf(st_expands(&t, "-qgc1", "--tiny-get", NULL));
  assertf(st_expands(&t, "-Xc32", "--wide-purge-old", NULL));
  assertf(st_expands(&t, "-o2c1", "--tiny-generate-errors", "2"));
  assertf(t.used == 2);
  /* elsewhere the alias applies without the count, and says so */
  assertf(st_warns(&t, "-O /tmp", "--wide-path",
                   "/tmp")); /* the value is a word of its own */
  assertf(st_warns(&t, "+*.gif", "--tiny-allow", "*.gif"));
  assertf(st_warns(&t, "--clean", "--wide-clean", NULL)); /* a long form */
  assertf(
      st_warns(&t, "-c8", "--wide-sockets", "8")); /* -c8 already: 8 or 32? */
  assertf(
      st_warns(&t, "-c32", "--tiny-wide", NULL)); /* -c32 already: 32 or 1? */
  assertf(
      st_warns(&t, "-N1", "--wide-structure", "1")); /* -N takes a template */
  assertf(st_warns(&t, "-%r", "--wide-warc",
                   NULL)); /* -%rc is --warc-cdx, not -%r -c */
  assertf(st_warns(&t, "-#h", "--wide-version",
                   NULL)); /* -#h is matched as a whole word */
  assertf(st_warns(&t, "-h", "--tiny-help", NULL));

  /* the value-taking classes are untouched */
  assertf(st_expands(&t, "-C0", "--cache=0", NULL));
  assertf(st_expands(&t, "-C0", "--nocache", NULL));
  assertf(st_expands(&t, "-C2", "--cache", "2"));
  assertf(st_expands(&t, "-P proxy:8080", "--proxy", "proxy:8080"));
  assertf(st_expands(&t, "+*.gif", "--allow", "*.gif"));

  /* #1426, both directions and table-wide over the "param" rows */
  for (i = 0; optalias_value(i)[0] != '\0'; i++) {
    const int p = optalias_find(optalias_value(i));
    char word[HTS_CDLMAXSIZE], want[HTS_CDLMAXSIZE];

    if (hts_optalias[p].cls != HTS_OPT_PARAM)
      continue;
    params++;
    snprintf(word, sizeof(word), "--%s=yes", optalias_value(i));
    assertf(st_refuses(&t, word, NULL));
    snprintf(word, sizeof(word), "--%s=none", optalias_value(i));
    assertf(st_refuses(&t, word, NULL));
    snprintf(word, sizeof(word), "--%s=OFF", optalias_value(i));
    assertf(st_refuses(&t, word, NULL));
    snprintf(word, sizeof(word), "--%s", optalias_value(i));
    assertf(st_refuses(&t, word, "http://foo/"));
    /* control: a number, and the on/off mapping, still pass in silence */
    snprintf(word, sizeof(word), "--%s=2", optalias_value(i));
    snprintf(want, sizeof(want), "%s2", optreal_value(p));
    assertf(st_expands(&t, want, word, NULL));
    snprintf(word, sizeof(word), "--%s=off", optalias_value(i));
    snprintf(want, sizeof(want), "%s0", optreal_value(p));
    assertf(st_expands(&t, want, word, NULL));
    snprintf(word, sizeof(word), "--%s=on", optalias_value(i));
    assertf(st_expands(&t, optreal_value(p), word, NULL));
    /* the bound is on magnitude, so zero padding passes (#1437) */
    snprintf(word, sizeof(word), "--%s=00000000000000000002",
             optalias_value(i));
    snprintf(want, sizeof(want), "%s00000000000000000002", optreal_value(p));
    assertf(st_expands(&t, want, word, NULL));
    snprintf(word, sizeof(word), "--%s=2147483647", optalias_value(i));
    snprintf(want, sizeof(want), "%s2147483647", optreal_value(p));
    assertf(st_expands(&t, want, word, NULL));
    snprintf(word, sizeof(word), "--%s=99999999999999999999",
             optalias_value(i));
    assertf(st_refuses(&t, word, NULL));
    /* a sign is not a digit run: -2 would spill into the cluster loop */
    snprintf(word, sizeof(word), "--%s=-2", optalias_value(i));
    assertf(st_refuses(&t, word, NULL));
    snprintf(word, sizeof(word), "--%s=+2", optalias_value(i));
    assertf(st_refuses(&t, word, NULL));
  }
  assertf(params >= 27); /* the rows the issue enumerates were all walked */

  /* the separator -m and -%c read besides digits, anchored to one occurrence
     with a digit after it: 1.2.3 otherwise reached maxconn as 1.2 */
  assertf(st_expands(&t, "-m,5000", "--max-files=,5000", NULL));
  assertf(st_expands(&t, "-m100,5000", "--max-files=100,5000", NULL));
  assertf(st_expands(&t, "-%c0.5", "--connection-per-second=0.5", NULL));
  assertf(st_expands(&t, "-%c.5", "--connection-per-second=.5", NULL));
  assertf(st_refuses(&t, "--connection-per-second=1.2.3", NULL));
  assertf(st_refuses(&t, "--connection-per-second=0.", NULL));
  assertf(st_refuses(&t, "--max-files=,", NULL));
  assertf(st_refuses(&t, "--max-files=100,", NULL));
  assertf(st_refuses(&t, "--max-files=,,,5", NULL));
  assertf(st_refuses(&t, "--max-files=1,2,3", NULL));
  assertf(st_refuses(&t, "--sockets=8,4", NULL));
  assertf(st_refuses(&t, "--sockets=0.5", NULL));
  assertf(st_refuses(&t, "--advanced-maxlinks=99999999999999999999", NULL));
  /* --sockets=8I0 mirrored without a top index: the tail reached -I0 */
  assertf(st_refuses(&t, "--sockets=8I0", NULL));
  /* an empty value is the bare short form, as it has always been */
  assertf(st_expands(&t, "-c", "--sockets=", NULL));

  /* --structure glues a preset and detaches a template (#1380): the engine
     reads a detached -N value as a user template whatever it holds */
  assertf(st_expands(&t, "-N1", "--structure=1", NULL));
  assertf(st_expands(&t, "-N100", "--structure=100", NULL));
  assertf(st_expands(&t, "-N1", "--structure", "1"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-N %h%p/%n%q.%t", "--structure=%h%p/%n%q.%t", NULL));
  assertf(t.used == 1);
  assertf(st_expands(&t, "-N %h%p/%n%q.%t", "--structure", "%h%p/%n%q.%t"));
  assertf(t.used == 2);
  assertf(
      st_expands(&t, "-N %h%p/%n%q.%t", "--user-structure", "%h%p/%n%q.%t"));
  /* an empty value is -N "", which the engine reads as "back to the default" */
  assertf(st_expands(&t, "-N ", "--structure=", NULL));
  /* a preset trailed by more short options is refused, even with a % */
  assertf(st_refuses(&t, "--structure=1L0", NULL));
  assertf(st_refuses(&t, "--structure", "1L0"));
  assertf(st_refuses(&t, "--structure=1c8", NULL));
  assertf(st_refuses(&t, "--structure=1%c8", NULL));
  assertf(st_refuses(&t, "--structure=8I0", NULL));
  /* on/off are whole values rather than tails, and still map onto the preset */
  assertf(st_expands(&t, "-N0", "--structure=off", NULL));
  /* both name the default preset: a bare -N would take the next word, and
     with a URL there it mirrored nothing (#1434) */
  assertf(st_expands(&t, "-N0", "--structure=on", NULL));
  assertf(st_expands(&t, "-N0", "--structure", "on"));
  assertf(t.used == 2);
  /* a template may open with a digit, so the leading digits do not decide it */
  assertf(st_expands(&t, "-N 2col/%n.%t", "--structure=2col/%n.%t", NULL));
  assertf(st_expands(&t, "-N 2col/%n.%t", "--structure", "2col/%n.%t"));
  /* past 9 digits sscanf("%d") wraps onto -1, and with no % to make it a
     template either the value has nowhere left to go */
  assertf(st_expands(&t, "-N999999999", "--structure=999999999", NULL));
  assertf(st_refuses(&t, "--structure=4294967295", NULL));
  /* leading zeros are not part of the number: this is the preset 1 */
  assertf(st_expands(&t, "-N0000000001", "--structure=0000000001", NULL));
  assertf(st_expands(&t, "-N0000000001", "-N", "0000000001"));
  assertf(t.used == 2);
  /* a padded run glues while "-N" plus it fits the output, else stays apart */
  {
    char run[HTS_CDLMAXSIZE], want[HTS_CDLMAXSIZE + 4];
    size_t len;

    for (len = HTS_CDLMAXSIZE - 3; len <= HTS_CDLMAXSIZE - 2; len++) {
      memset(run, '0', len - 1);
      run[len - 1] = '7';
      run[len] = '\0';
      snprintf(want, sizeof(want), "-N%s%s",
               len < HTS_CDLMAXSIZE - 2 ? "" : " ", run);
      assertf(st_expands(&t, want, "-N", run));
    }
  }
  /* a %-free value would map every URL onto one name, so it is a typo */
  assertf(st_refuses(&t, "--structure=OFF", NULL));
  assertf(st_refuses(&t, "--structure=flat", NULL));
  assertf(st_refuses(&t, "--structure", "none"));
  assertf(st_refuses(&t, "--structure=-1", NULL));
  /* --user-structure is how to ask for such a value on purpose */
  assertf(st_expands(&t, "-N flat", "--user-structure", "flat"));
  /* the short form agrees, rather than reading -N 1 as a template named 1 */
  assertf(st_expands(&t, "-N1", "-N", "1"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-N %h%p/%n%q.%t", "-N", "%h%p/%n%q.%t"));
  assertf(t.used == 2);
  /* there only a bare digit run glues, and anything else stays a template */
  assertf(st_expands(&t, "-N 2col/%n.%t", "-N", "2col/%n.%t"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-N 4294967295", "-N", "4294967295"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-N 1L0", "-N", "1L0"));
  assertf(t.used == 2);
  /* an empty word is still the template, not a URL */
  assertf(st_expands(&t, "-N ", "-N", ""));
  assertf(t.used == 2);
  /* a template may open with '-', but not name an option or be missing */
  assertf(st_expands(&t, "-N -my%n", "-N", "-my%n"));
  assertf(t.used == 2);
  assertf(st_expands(&t, "-N", "-N", "-q"));
  assertf(t.used == 1);
  assertf(st_expands(&t, "-N", "-N", "-r1"));
  assertf(t.used == 1);
  assertf(st_expands(&t, "-N", "-N", NULL));
  assertf(t.used == 1);

  /* each -# row maps to the arm its name describes (#427) */
  assertf(st_expands(&t, "-#E", "--extract-cache", NULL));
  assertf(st_expands(&t, "-#C *.gif", "--debug-cache", "*.gif"));
  assertf(st_expands(&t, "-#t", "--autotest", NULL));
  assertf(st_expands(&t, "-#T", "--debug-xfrstats", NULL));
  assertf(st_refuses(&t, "--debug-testfilters", NULL));
  assertf(st_refuses(&t, "--extract-cache=1", NULL));
  /* and the reverse lookup the generated help prints takes the first row */
  assertf(strcmp(optalias_value(optreal_find("-#E")), "extract-cache") == 0);
  assertf(strcmp(optalias_value(optreal_find("-#C")), "debug-cache") == 0);
  assertf(strcmp(optalias_value(optreal_find("-#t")), "autotest") == 0);
  assertf(strcmp(optalias_value(optreal_find("-#T")), "debug-xfrstats") == 0);

  /* invariant: every name's bare long form still emits its short form, and a
     param name still demands its own value. A duplicate name (test, continue)
     resolves to its first row */
  for (i = 0; optalias_value(i)[0] != '\0'; i++) {
    const int p = optalias_find(optalias_value(i));
    char word[HTS_CDLMAXSIZE];

    assertf(p >= 0);
    /* every row's class is one of the seven */
    assertf(hts_optalias[i].cls != HTS_OPT_UNKNOWN);
    snprintf(word, sizeof(word), "--%s", optalias_value(i));
    if (optclass_takes_param(hts_optalias[p].cls)) {
      assertf(st_refuses(&t, word, NULL));
    } else {
      assertf(st_expands(&t, optreal_value(p), word, NULL));
      assertf(t.used == 1);
    }
  }
  assertf(i > 100); /* the table was walked, not skipped */

  printf("optalias self-test OK\n");
  return 0;
}

/* Runs hts_scan_token() into the first destsize bytes of an arena poisoned to
   its end, and reports whether anything past them moved. */
static hts_boolean st_scantoken_run(char *src, size_t destsize, hts_buf arena,
                                    hts_boolean *fit, size_t *advance) {
  char *p = src;
  size_t i;

  assertf(destsize <= arena.size);
  /* poisoned with '#', not 0, or the stray NUL of an off-by-one would read as
     untouched */
  memset(arena.p, '#', arena.size);
  *fit = hts_scan_token(&p, arena.p, destsize);
  *advance = (size_t) (p - src);
  for (i = destsize; i < arena.size; i++) {
    if (arena.p[i] != '#')
      return HTS_FALSE;
  }
  return HTS_TRUE;
}

/* A token longer than the buffer it is copied into must be refused, never
   written past the end (#1271). */
static int st_scantoken(httrackp *opt, int argc, char **argv) {
  /* the engine's own filter bound, and a small one the same code must honour */
  const size_t caps[] = {8, HTS_URLMAXSIZE * 2 - 1};
  const size_t guard = 64;
  size_t c;

  for (c = 0; c < sizeof(caps) / sizeof(caps[0]); c++) {
    const size_t destsize = caps[c];
    const size_t room = destsize - 1; /* characters, the NUL aside */
    /* empty, short, and the four lengths that straddle the bound */
    const size_t lens[] = {0, 1, room - 1, room, room + 1, room + guard};
    char *arena = malloct(destsize + guard);
    char *src = malloct(room + guard + 8);
    size_t k;

    assertf(arena != NULL && src != NULL);
    for (k = 0; k < sizeof(lens) / sizeof(lens[0]); k++) {
      const size_t len = lens[k];
      const size_t kept = len < room ? len : room;
      hts_boolean fit;
      size_t advance, i;

      /* varied bytes catch a copy landing on the wrong index */
      for (i = 0; i < len; i++)
        src[i] = (char) ('a' + i % 26);
      memcpy(src + len, " \tb", 4);
      assertf(st_scantoken_run(
          src, destsize, hts_buf_at(arena, destsize + guard), &fit, &advance));
      assertf(fit == (len <= room ? HTS_TRUE : HTS_FALSE));
      assertf(strlen(arena) == kept && memcmp(arena, src, kept) == 0);
      assertf(advance == len + 2);

      /* when the token ends the string, the cursor stops on its NUL */
      src[len] = '\0';
      assertf(st_scantoken_run(
          src, destsize, hts_buf_at(arena, destsize + guard), &fit, &advance));
      assertf(fit == (len <= room ? HTS_TRUE : HTS_FALSE));
      assertf(strlen(arena) == kept && memcmp(arena, src, kept) == 0);
      assertf(advance == len);
    }
    freet(arena);
    freet(src);
  }
  printf("scantoken self-test OK\n");
  return 0;
}

/* Runs one http_postfile_body() case into a block before a poisoned guard. */
static int st_postfile_case(const char *path, size_t start, size_t expect,
                            const char *what) {
  enum { capacity = 64, guard = 16 };

  char *arena = malloct(capacity + guard);
  FILE *fp = FOPEN(path, "rb");
  size_t pos;
  size_t i;
  int err = 0;

  if (arena == NULL || fp == NULL) {
    printf("  FAIL %s: cannot open %s\n", what, path);
    freet(arena);
    if (fp != NULL)
      fclose(fp);
    return 1;
  }
  memset(arena, '#', capacity + guard);
  arena[capacity + guard - 1] = '\0'; /* a runaway strlen ends here, not past */
  memset(arena, 'R', start);          /* what the request line already wrote */
  arena[start] = '\0';

  pos = http_postfile_body(hts_buf_at(arena, capacity), start, fp);
  fclose(fp);

  if (pos != expect) {
    printf("  FAIL %s: position %d, expected %d\n", what, (int) pos,
           (int) expect);
    err = 1;
  } else if (arena[pos] != '\0') {
    printf("  FAIL %s: no terminator at %d\n", what, (int) pos);
    err = 1;
  }
  for (i = capacity; i + 1 < capacity + guard; i++) {
    if (arena[i] != '#') {
      printf("  FAIL %s: guard byte %d written\n", what, (int) (i - capacity));
      err = 1;
      break;
    }
  }
  freet(arena);
  return err;
}

/* The argv fixtures are short, long, NUL-holding and empty >postfile bodies. */
static int st_postfile(httrackp *opt, int argc, char **argv) {
  int err = 0;

  if (argc < 4) {
    printf("usage: -#test=postfile <short> <long> <embedded-nul> <empty>\n");
    return 1;
  }
  /* room left is 64 - 8 - 1 = 55 bytes */
  err |= st_postfile_case(argv[0], 8, 8 + 3, "short");
  err |= st_postfile_case(argv[1], 8, 8 + 55, "long");
  err |= st_postfile_case(argv[2], 8, 8 + 2, "embedded-nul");
  err |= st_postfile_case(argv[3], 8, 8, "empty");

  return st_verdict("postfile self-test", err);
}

// -#test=abortlock|stoplock <dir>: hts_take_lock_request() takes a request only
// when it is stamped after this run's hts-in_progress.lock and the engine could
// also delete it. It leaves every other lock file alone.
static hts_boolean st_lockrule_touch(const char *path) {
  FILE *const fp = FOPEN(path, "wb");

  if (fp == NULL)
    return HTS_FALSE;
  fclose(fp);
  return HTS_TRUE;
}

static hts_boolean st_lockrule_stamp(const char *path, time_t when) {
  STRUCT_UTIMBUF times;

  times.actime = times.modtime = when;
  return UTIME(path, &times) == 0 ? HTS_TRUE : HTS_FALSE;
}

/* Does hts_file_mtime() report the seconds and nanoseconds the filesystem
   holds? It is always true on Windows and without a nanosecond field. */
static hts_boolean st_lockrule_time_matches_stat(const char *path, int64_t sec,
                                                 int32_t nsec) {
#if !defined(_WIN32) && (defined(HAVE_STRUCT_STAT_ST_MTIM_TV_NSEC) ||          \
                         defined(HAVE_STRUCT_STAT_ST_MTIMESPEC_TV_NSEC))
  STRUCT_STAT buf;
  long raw;

  if (STAT(path, &buf) != 0)
    return HTS_FALSE;
#if defined(HAVE_STRUCT_STAT_ST_MTIM_TV_NSEC)
  raw = (long) buf.st_mtim.tv_nsec;
#else
  raw = (long) buf.st_mtimespec.tv_nsec;
#endif
  return sec == (int64_t) buf.st_mtime && nsec == (int32_t) raw ? HTS_TRUE
                                                                : HTS_FALSE;
#else
  (void) path;
  (void) sec;
  (void) nsec;
  return HTS_TRUE;
#endif
}

/* Tests a request in the mirror's start second. It reports what covered it,
   because whole-second filesystems hold none of these stamps. */
static int st_lockrule_subsecond(httrackp *opt, const char *tag,
                                 const char *name, const char *lock,
                                 const char *progress) {
  /* Tests 436 and 459 write their request a microsecond after the lock. */
  const int32_t later = 500001000, same = 500000000, earlier = 499999000;
  hts_filetime_t started, probe;
  int err = 0;

  if (!hts_file_mtime(progress, &started)) {
    fprintf(stderr, "%s: %s has no timestamp\n", tag, progress);
    return 1;
  }
  if (!st_lockrule_touch(lock) || !st_stamp_ns(lock, started.sec, later) ||
      !hts_file_mtime(lock, &probe)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    return 1;
  }
  /* Before believing the read back, pin it to what the filesystem holds. */
  if (!st_lockrule_time_matches_stat(lock, probe.sec, probe.nsec)) {
    fprintf(stderr,
            "%s: hts_file_mtime() does not report %s's own seconds and"
            " nanoseconds\n",
            tag, lock);
    (void) UNLINK(lock);
    return 1;
  }
  if (probe.sec != started.sec || probe.nsec != later) {
    /* FAT and exFAT round the stamp to even seconds. */
    printf("%s: same-second request: NOT COVERED (asked for %d ns, read back"
           " %d%s)\n",
           tag, (int) later, (int) probe.nsec,
           probe.sec != started.sec ? ", in another second" : "");
    (void) UNLINK(lock);
    return err;
  }

  if (!st_stamp_ns(progress, started.sec, same)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, progress);
    return 1;
  }
  if (!hts_take_lock_request(opt, name)) {
    fprintf(stderr,
            "%s: a request made in the second the mirror started was"
            " ignored\n",
            tag);
    err = 1;
  }
  if (fexist_utf8(lock)) {
    fprintf(stderr, "%s: the request outlived the action it caused\n", tag);
    err = 1;
  }

  /* Equal to the nanosecond is not later, so this is still an earlier run's. */
  if (!st_lockrule_touch(lock) || !st_stamp_ns(lock, started.sec, same)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    return 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr,
            "%s: a request stamped exactly when the mirror started was"
            " taken\n",
            tag);
    err = 1;
  }

  /* The lock's sub-second part must be read here. The case above deleted the
     lock, so it is re-created. */
  if (!st_lockrule_touch(lock) || !st_stamp_ns(lock, started.sec, earlier)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    return 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr,
            "%s: a request older than the mirror by a fraction was taken\n",
            tag);
    err = 1;
  }
  if (!fexist_utf8(lock)) {
    fprintf(stderr, "%s: a request the engine refused was deleted\n", tag);
    err = 1;
  }

  /* An earlier second is earlier despite the fraction, or a request left
     by the run before would be taken for one aimed at this mirror. */
  if (!st_stamp_ns(lock, started.sec - 1, later)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    return 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr,
            "%s: a request from the second before the mirror started was"
            " taken\n",
            tag);
    err = 1;
  }
  if (!fexist_utf8(lock)) {
    fprintf(stderr, "%s: a request the engine refused was deleted\n", tag);
    err = 1;
  }
  (void) UNLINK(lock);

  /* Backdating keeps the fraction, or the second it buys the engine would be
     short by up to another one. */
  if (!hts_file_backdate(progress, 1) || !hts_file_mtime(progress, &probe)) {
    fprintf(stderr, "%s: cannot backdate %s\n", tag, progress);
    return 1;
  }
  if (probe.sec != started.sec - 1 || probe.nsec != same) {
    fprintf(stderr,
            "%s: backdating %s moved it by something other than one second\n",
            tag, progress);
    err = 1;
  }
  printf("%s: same-second request: covered (stamps a microsecond apart)\n",
         tag);
  return err;
}

/* The other request file, which taking NAME must leave untouched. */
static const char *st_lockrule_other(const char *name) {
  return strcmp(name, HTS_ABORT_LOCKNAME) == 0 ? HTS_PAUSE_LOCKNAME
                                               : HTS_ABORT_LOCKNAME;
}

/* Set up <dir>/, its progress lock and both requests, NAME stamped at WHEN. */
static hts_boolean st_lockrule_setup(const char *dir, const char *name,
                                     hts_buf lock, hts_buf progress,
                                     hts_buf other, time_t when) {
  hts_buf_cpy(lock, dir);
  hts_buf_cat(lock, name);
  hts_buf_cpy(progress, dir);
  hts_buf_cat(progress, "hts-in_progress.lock");
  hts_buf_cpy(other, dir);
  hts_buf_cat(other, st_lockrule_other(name));
  structcheck(lock.p);
  return st_lockrule_touch(progress.p) && st_lockrule_touch(other.p) &&
         st_lockrule_touch(lock.p) && st_lockrule_stamp(lock.p, when);
}

/* A request the engine cannot remove must never be taken. */
static int st_lockrule_undeletable(httrackp *opt, const char *base,
                                   const char *tag, const char *name) {
#ifdef _WIN32
  (void) base;
  (void) name;
  /* That needs a sharing violation, held by a second process. */
  printf("%s: undeletable request: NOT COVERED (no portable way to make"
         " DeleteFile fail here)\n",
         tag);
  return 0;
#else
  char BIGSTK rodir[HTS_URLMAXSIZE];
  char BIGSTK rolock[HTS_URLMAXSIZE * 2];
  char BIGSTK roprogress[HTS_URLMAXSIZE * 2];
  char BIGSTK roother[HTS_URLMAXSIZE * 2];
  const uid_t self = geteuid();
  uid_t drop = self;
  int rofd;
  int poll;
  int err = 0;

  strlcpybuff(rodir, base, sizeof(rodir));
  strlcatbuff(rodir, "readonly/", sizeof(rodir));
  if (!st_lockrule_setup(rodir, name, HTS_BUF(rolock), HTS_BUF(roprogress),
                         HTS_BUF(roother), time(NULL) + 60)) {
    fprintf(stderr, "%s: cannot set up %s\n", tag, rolock);
    return 1;
  }
  /* One descriptor for both mode changes, so the name is resolved once. */
  rofd = open(rodir, O_RDONLY | O_DIRECTORY);
  if (rofd == -1) {
    fprintf(stderr, "%s: cannot open %s\n", tag, rodir);
    return 1;
  }
  /* Keep it readable, or an engine that saw no request would pass. */
  if (fchmod(rofd, 0555) != 0) {
    fprintf(stderr, "%s: cannot make %s read-only\n", tag, rodir);
    close(rofd);
    return 1;
  }
  /* Root may write to a read-only directory, so borrow an unprivileged euid. */
  if (self == 0) {
    const struct passwd *const pw = getpwnam("nobody");

    drop = pw != NULL ? pw->pw_uid : (uid_t) 65534;
    if (seteuid(drop) != 0) {
      printf("%s: undeletable request: NOT COVERED (root, and euid %d "
             "is not reachable)\n",
             tag, (int) drop);
      (void) fchmod(rofd, 0700);
      close(rofd);
      return 0;
    }
  }

  StringCopy(opt->path_log, rodir);
  /* Probing by removal keeps no stat that could go stale before the engine's
     own unlink, and ENOENT means the euid cannot reach the request at all. */
  errno = 0;
  if (UNLINK(rolock) == 0) {
    printf("%s: undeletable request: NOT COVERED (euid %d could still"
           " delete %s)\n",
           tag, (int) drop, rolock);
  } else if (errno == ENOENT) {
    printf("%s: undeletable request: NOT COVERED (%s is out of reach of"
           " euid %d)\n",
           tag, rodir, (int) drop);
  } else {
    for (poll = 0; poll < 2; poll++) {
      if (hts_take_lock_request(opt, name)) {
        fprintf(stderr,
                "%s: a request that cannot be deleted was taken (poll %d)\n",
                tag, poll);
        err = 1;
      }
    }
    errno = 0;
    if (UNLINK(rolock) == 0 || errno == ENOENT) {
      fprintf(stderr, "%s: the undeletable request went away\n", tag);
      err = 1;
    }
    printf("%s: undeletable request: covered (unwritable directory,"
           " euid %d)\n",
           tag, (int) drop);
  }

  if (self == 0 && seteuid(self) != 0) {
    fprintf(stderr, "%s: cannot get euid %d back\n", tag, (int) self);
    err = 1;
  }
#ifdef __linux__
  /* The euid switch clears the dumpable flag, which LeakSanitizer needs. */
  if (self == 0) {
    (void) prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
  }
#endif
  (void) fchmod(rofd, 0700);
  close(rofd);
  return err;
#endif
}

static int st_lockrule(httrackp *opt, int argc, char **argv, const char *tag,
                       const char *name) {
  char BIGSTK base[HTS_URLMAXSIZE];
  char BIGSTK lock[HTS_URLMAXSIZE * 2];
  char BIGSTK progress[HTS_URLMAXSIZE * 2];
  char BIGSTK other[HTS_URLMAXSIZE * 2];
  String saved = STRING_EMPTY;
  time_t started;
  int err = 0;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=%s <writable directory>\n", tag);
    return 1;
  }
  strcpybuff(base, argv[0]);
  if (base[0] != '\0' && hts_lastchar(base) != '/')
    strcatbuff(base, "/");
  /* The engine still has to shut down through its own path_log. */
  StringCopy(saved, StringBuff(opt->path_log));
  StringCopy(opt->path_log, base);

  strlcpybuff(lock, base, sizeof(lock));
  strlcatbuff(lock, name, sizeof(lock));
  structcheck(lock);
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr, "%s: a mirror with no request took one\n", tag);
    err = 1;
  }

  if (!st_lockrule_setup(base, name, HTS_BUF(lock), HTS_BUF(progress),
                         HTS_BUF(other), time(NULL))) {
    fprintf(stderr, "%s: cannot set up %s\n", tag, base);
    err = 1;
  }
  started = get_filetime(progress);
  if (started == (time_t) -1) {
    fprintf(stderr, "%s: %s has no timestamp\n", tag, progress);
    err = 1;
  }

  /* An earlier mirror left this in the run's start second. It pins the
     boundary only on whole-second filesystems. */
  if (!st_lockrule_stamp(lock, started)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    err = 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr,
            "%s: a request no newer than the mirror it found was taken\n", tag);
    err = 1;
  }
  if (!fexist_utf8(lock)) {
    fprintf(stderr, "%s: a request the engine refused was deleted\n", tag);
    err = 1;
  }

  /* The engine backdates its own progress lock by a second, so a request
     written the instant that lock appears is newer than it. */
  if (!hts_file_backdate(progress, 1)) {
    fprintf(stderr, "%s: cannot backdate %s\n", tag, progress);
    err = 1;
  }
  if (!hts_take_lock_request(opt, name)) {
    fprintf(stderr,
            "%s: with the progress lock backdated, a request stamped when the"
            " mirror started was still refused\n",
            tag);
    err = 1;
  }
  /* A minute earlier is an earlier run's, backdating or not. */
  if (!st_lockrule_touch(lock) || !st_lockrule_stamp(lock, started - 60)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    err = 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr, "%s: a request a minute older than the mirror was taken\n",
            tag);
    err = 1;
  }
  if (!fexist_utf8(lock)) {
    fprintf(stderr, "%s: a request the engine refused was deleted\n", tag);
    err = 1;
  }
  if (!st_lockrule_stamp(progress, started)) {
    fprintf(stderr, "%s: cannot put %s back to when the mirror started\n", tag,
            progress);
    err = 1;
  }

  /* Stamped after the mirror started: aimed at this run. */
  if (!st_lockrule_touch(lock) || !st_lockrule_stamp(lock, started + 1)) {
    fprintf(stderr, "%s: cannot stamp %s\n", tag, lock);
    err = 1;
  }
  if (!hts_take_lock_request(opt, name)) {
    fprintf(stderr, "%s: a request the engine can delete was ignored\n", tag);
    err = 1;
  }
  if (fexist_utf8(lock)) {
    fprintf(stderr, "%s: the request outlived the action it caused\n", tag);
    err = 1;
  }
  if (!fexist_utf8(progress) || !fexist_utf8(other)) {
    fprintf(stderr, "%s: taking a request deleted a neighbouring lock\n", tag);
    err = 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr, "%s: one request was taken twice\n", tag);
    err = 1;
  }

  err |= st_lockrule_subsecond(opt, tag, name, lock, progress);

  /* No progress lock means no mirror to reach, whatever the request says. */
  (void) UNLINK(progress);
  if (!st_lockrule_touch(lock) || !st_lockrule_stamp(lock, time(NULL) + 60)) {
    fprintf(stderr, "%s: cannot re-create %s\n", tag, lock);
    err = 1;
  }
  if (hts_take_lock_request(opt, name)) {
    fprintf(stderr, "%s: a request reached a mirror that never ran\n", tag);
    err = 1;
  }

  err |= st_lockrule_undeletable(opt, base, tag, name);

  StringCopy(opt->path_log, StringBuff(saved));
  StringFree(saved);
  printf("%s self-test: %s\n", tag, err ? "FAIL" : "OK");
  return err;
}

static int st_abortlock(httrackp *opt, int argc, char **argv) {
  return st_lockrule(opt, argc, argv, "abortlock", HTS_ABORT_LOCKNAME);
}

static int st_stoplock(httrackp *opt, int argc, char **argv) {
  return st_lockrule(opt, argc, argv, "stoplock", HTS_PAUSE_LOCKNAME);
}

// -#test=lockpoll <dir>: the engine looks for hts-abort.lock at most every
// 250 ms.
static int st_lockpoll(httrackp *opt, int argc, char **argv) {
  char BIGSTK base[HTS_URLMAXSIZE];
  char BIGSTK lock[HTS_URLMAXSIZE * 2];
  char BIGSTK progress[HTS_URLMAXSIZE * 2];
  char BIGSTK other[HTS_URLMAXSIZE * 2];
  FILE *const saved_log = opt->log;
  String saved = STRING_EMPTY;
  const time_t now = time(NULL);
  int err = 0;

  if (argc < 1) {
    fprintf(stderr, "usage: -#test=lockpoll <writable directory>\n");
    return 1;
  }
  strcpybuff(base, argv[0]);
  if (base[0] != '\0' && hts_lastchar(base) != '/')
    strcatbuff(base, "/");
  StringCopy(saved, StringBuff(opt->path_log));
  StringCopy(opt->path_log, base);
  opt->log = NULL; /* each take logs, and this output is exact */
  if (!st_lockrule_setup(base, HTS_ABORT_LOCKNAME, HTS_BUF(lock),
                         HTS_BUF(progress), HTS_BUF(other), now) ||
      !st_lockrule_stamp(progress, now - 10)) {
    fprintf(stderr, "lockpoll: cannot set up %s\n", base);
    err = 1;
  }

  opt->abort_lock_polled_at = mtime_monotonic() + 60000;
  if (!hts_poll_abort_request(opt)) {
    fprintf(stderr, "lockpoll: a clock stepping back stopped the polls\n");
    err = 1;
  }
  /* the take deleted the lock, so put it back */
  if (!st_lockrule_touch(lock) || !st_lockrule_stamp(lock, now)) {
    fprintf(stderr, "lockpoll: cannot stamp %s\n", lock);
    err = 1;
  }
  if (hts_poll_abort_request(opt) || !fexist_utf8(lock)) {
    fprintf(stderr, "lockpoll: a poll right after the last one looked\n");
    err = 1;
  }
  opt->abort_lock_polled_at = mtime_monotonic() - 200;
  if (hts_poll_abort_request(opt)) {
    fprintf(stderr, "lockpoll: a poll 200 ms after the last one looked\n");
    err = 1;
  }
  opt->abort_lock_polled_at = mtime_monotonic() - 300;
  opt->state.exit_xh = -1; /* A fault is already recorded. */
  if (!hts_poll_abort_request(opt)) {
    fprintf(stderr, "lockpoll: a poll 300 ms later missed the request\n");
    err = 1;
  }
  if (opt->state.exit_xh != -1) {
    fprintf(stderr, "lockpoll: the take overwrote a fault's -1\n");
    err = 1;
  }

  (void) UNLINK(progress);
  (void) UNLINK(other);
  opt->log = saved_log;
  opt->abort_lock_polled_at = 0;
  StringCopy(opt->path_log, StringBuff(saved));
  StringFree(saved);
  printf("lockpoll self-test: %s\n", err ? "FAIL" : "OK");
  return err;
}

/* A cancel request whose URL cannot be copied is refused, not stored empty. */
static int st_cancelpushoom(httrackp *opt, int argc, char **argv) {
  static const size_t huge = 64 * 1024 * 1024;
  char *big;
  char *popped;
  int ret = 0;
  int rc = 1;

  big = malloct(huge);
  assertf(big != NULL);
  memset(big, 'x', huge - 1);
  big[huge - 1] = '\0';
#ifndef _WIN32
  {
    struct rlimit saved, tight;

    if (getrlimit(RLIMIT_AS, &saved) != 0) {
      printf("cancelpushoom: cannot cap memory, skipped\n");
      rc = 0;
      goto done;
    }
    tight = saved;
    tight.rlim_cur = 1024 * 1024;
    if (setrlimit(RLIMIT_AS, &tight) != 0) {
      printf("cancelpushoom: cannot cap memory, skipped\n");
      rc = 0;
      goto done;
    }
    ret = hts_cancel_file_push(opt, big);
    (void) setrlimit(RLIMIT_AS, &saved);
  }
#else
  printf("cancelpushoom: cannot cap memory, skipped\n");
  rc = 0;
  goto done;
#endif
  if (opt->state.cancel != NULL && opt->state.cancel->url == NULL) {
    printf("cancelpushoom: FAILED (an entry was stored with no URL)\n");
    goto done;
  }
  if (ret == 0) {
    printf("cancelpushoom: cap did not bite, skipped\n");
    rc = 0;
    goto done;
  }
  if (opt->state.cancel != NULL) {
    printf("cancelpushoom: FAILED (a refused push left an entry)\n");
    goto done;
  }
  if (hts_cancel_file_push(opt, "/a.html") != 0) {
    printf("cancelpushoom: FAILED (no push after the refusal)\n");
    goto done;
  }
  popped = hts_cancel_file_pop(opt);
  if (popped == NULL || strcmp(popped, "/a.html") != 0 ||
      opt->state.cancel != NULL) {
    printf("cancelpushoom: FAILED (pop did not return the one entry)\n");
    freet(popped);
    goto done;
  }
  freet(popped);
  printf("cancelpushoom: oom OK\n");
  rc = 0;

done:
  while ((popped = hts_cancel_file_pop(opt)) != NULL) {
    freet(popped);
  }
  freet(big);
  return rc;
}

/* Two capacities and every offset catch a postprocess-html bound that
   ignores "size" or checks only the base pointer. */
static int st_postprocsize(httrackp *opt, int argc, char **argv) {
  char buf[16] = {0}, own[16] = {0};
  const size_t capa = sizeof(buf);
  size_t size;

  /* the engine's own storage, whatever the reply points at inside it */
  assertf(hts_postprocess_reply_inplace(buf, buf, capa));
  assertf(hts_postprocess_reply_inplace(buf + capa - 1, buf, capa));
  assertf(!hts_postprocess_reply_inplace(buf + capa, buf, capa));
  assertf(!hts_postprocess_reply_inplace(own, buf, capa));
  assertf(!hts_postprocess_reply_inplace(buf, buf, 0));
  for (size = 4; size <= capa; size *= 2) {
    size_t at;

    for (at = 0; at <= size; at++) {
      /* in place, a reply owns what is left of "size" past its own offset */
      assertf(hts_postprocess_reply_ok(buf + at, (int) (size - at), buf, size,
                                       capa));
      /* one past the storage is another object's business, not ours to bound */
      if (at < capa)
        assertf(!hts_postprocess_reply_ok(buf + at, (int) (size - at) + 1, buf,
                                          size, capa));
    }
    /* in the buffer's slack, past every byte the engine handed out */
    if (size < capa)
      assertf(!hts_postprocess_reply_ok(buf + size + 1, 0, buf, size, capa));
    /* a buffer of the callback's own is bounded by the callback */
    assertf(hts_postprocess_reply_ok(own, (int) capa + 1, buf, size, capa));
    /* neither may report a negative count */
    assertf(!hts_postprocess_reply_ok(own, -1, buf, size, capa));
    assertf(!hts_postprocess_reply_ok(buf, -1, buf, size, capa));
  }
  printf("postprocess reply self-test OK\n");
  return 0;
}

/* Print the verdict for a -V template, then one "ARG <index> <value>" line
   per vector entry. A replaying caller must pass the save name as an entry. */
static int st_usercmd(httrackp *opt, int argc, char **argv) {
  char BIGSTK dest[8192];
  /* An optional third argument caps the room, because a -V template stops
     at HTS_CDLMAXSIZE. */
  size_t room = sizeof(dest);
  const char *why = "unnamed";

  if (argc > 2) {
    const int asked = atoi(argv[2]);

    if (asked <= 0 || (size_t) asked > sizeof(dest)) {
      fprintf(stderr, "usercmd: room must be within 1..%d\n",
              (int) sizeof(dest));
      return 1;
    }
    room = (size_t) asked;
  }
  switch (usercommand_expand(hts_buf_at(dest, room), argv[0], argv[1], &why)) {
  case USERCOMMAND_EXPAND_OK:
    break;
  case USERCOMMAND_EXPAND_REFUSED:
    printf("REFUSED %s\n", why);
    return 0;
  default:
    printf("TOOLONG\n");
    return 0;
  }
  printf("OK\n");
#ifndef _WIN32
  {
    char *vector[USERCOMMAND_ARGV_MAX];
    const size_t n = usercommand_argv(vector, dest, argv[1]);
    size_t i;

    for (i = 0; i < n; i++)
      printf("ARG %d %s\n", (int) i, vector[i]);
  }
#else
  /* cmd.exe takes no positional parameters, so the name is inside the text */
  printf("ARG 0 cmd\nARG 1 /c\nARG 2 %s\n", dest);
#endif
  return 0;
}

/* Print the verdict for a -V template rewritten for cmd.exe, then the line a
   Windows engine would hand to "cmd /c", on any platform. */
static int st_usercmdcmd(httrackp *opt, int argc, char **argv) {
  char BIGSTK dest[8192];
  const char *why = "unnamed";

  switch (usercommand_expand_cmd(HTS_BUF(dest), argv[0], argv[1], &why)) {
  case USERCOMMAND_EXPAND_OK:
    printf("OK\nLINE %s\n", dest);
    break;
  case USERCOMMAND_EXPAND_REFUSED:
    printf("REFUSED %s\n", why);
    break;
  default:
    printf("TOOLONG\n");
    break;
  }
  return 0;
}

/* Run a -V template for real, through the engine's own spawn path, and report
   what the shell exited with. The child's output goes to our stdout. */
static int st_usercmdrun(httrackp *opt, int argc, char **argv) {
  fflush(stdout);
  printf("EXIT %d\n", usercommand_exe(opt, argv[0], argv[1]));
  return 0;
}

/* No digit run produces this, so an untouched field shows. */
#define ST_GLUED_UNSET (-7)

/* Read text as the glued digits of an option and print "got=G value=V adv=N".
   N is the number of bytes the option pointer moved. */
static void st_glued_read(hts_boolean wide, LLint min, LLint max,
                          const char *text, hts_buf out) {
  char buf[256];
  char *com = buf;
  LLint value = ST_GLUED_UNSET;
  int narrow = ST_GLUED_UNSET;
  hts_scan_result got;

  buf[0] = 'X';
  buf[1] = '\0';
  strlncatbuff(buf, text, sizeof(buf), sizeof(buf) - 1);
  if (wide) {
    got = cmdl_glued_llint(&com, min, max, &value);
  } else {
    got = cmdl_glued_int(&com, (int) min, (int) max, &narrow);
    value = narrow;
  }
  hts_buf_printf_clip(out, "got=%d value=" LLintP " adv=%d", (int) got, value,
                      (int) (com - buf));
}

/* Parses the text with the legacy sscanf() and digit loop. */
static void st_glued_legacy(hts_boolean wide, const char *text, LLint *value,
                            int *adv) {
  if (wide) {
    *value = ST_GLUED_UNSET;
    (void) sscanf(text, LLintP, value);
  } else {
    int narrow = ST_GLUED_UNSET;

    (void) sscanf(text, "%d", &narrow);
    *value = narrow;
  }
  for (*adv = 0; hts_isdigit((unsigned char) text[*adv]); (*adv)++)
    ;
}

/* <int|llint> <min> <max> <text>: one glued read. With no argument, every
   converted option against its legacy parse over a generated corpus. */
static int st_gluedint(httrackp *opt, int argc, char **argv) {
  /* Each glued option htscoremain.c reads, with the bounds it passes. */
  static const struct {
    const char *name;
    hts_boolean wide;
    LLint max;
  } sites[] = {
      {"-r", HTS_FALSE, INT_MAX - 1}, {"-c", HTS_FALSE, INT_MAX},
      {"-p", HTS_FALSE, INT_MAX},     {"-G", HTS_TRUE, INT64_MAX},
      {"-M", HTS_TRUE, INT64_MAX},    {"-m", HTS_TRUE, INT64_MAX},
      {"-m,", HTS_TRUE, INT64_MAX},   {"-T", HTS_FALSE, INT_MAX},
      {"-J", HTS_FALSE, INT_MAX},     {"-R", HTS_FALSE, INT_MAX},
      {"-E", HTS_FALSE, INT_MAX},     {"-H", HTS_FALSE, INT_MAX},
      {"-A", HTS_FALSE, INT_MAX},     {"-j", HTS_FALSE, INT_MAX},
      {"-%e", HTS_FALSE, INT_MAX},    {"-@i", HTS_FALSE, INT_MAX},
      {"-@m", HTS_FALSE, INT_MAX},    {"-#C", HTS_FALSE, INT_MAX},
      {"-#L", HTS_FALSE, INT_MAX},    {"-#F", HTS_FALSE, HTS_FILTERS_MAX},
      {"-#u", HTS_FALSE, INT_MAX}};

  static const char *const spaces[] = {"", " ", "\t"};
  static const char *const signs[] = {"", "+", "-"};
  static const char *const digits[] = {"",
                                       "0",
                                       "00",
                                       "7",
                                       "42",
                                       "0042",
                                       "65535",
                                       "2147483647",
                                       "2147483648",
                                       "4294967295",
                                       "4294967297",
                                       "9223372036854775807",
                                       "9223372036854775808",
                                       "99999999999999999999"};
  static const char *const suffixes[] = {"", "x", ".5", ",3", "-1"};
  size_t s, w, g, d, x;
  int compared = 0, unsigned_only = 0, too_large = 0, failures = 0;
  char in[128], cur[128], want[128];

  if (argc == 4) {
    st_glued_read(strcmp(argv[0], "llint") == 0, strtoll(argv[1], NULL, 10),
                  strtoll(argv[2], NULL, 10), argv[3], HTS_BUF(cur));
    printf("%s\n", cur);
    return 0;
  }
  for (s = 0; s < sizeof(sites) / sizeof(sites[0]); s++)
    for (w = 0; w < sizeof(spaces) / sizeof(spaces[0]); w++)
      for (g = 0; g < sizeof(signs) / sizeof(signs[0]); g++)
        for (d = 0; d < sizeof(digits) / sizeof(digits[0]); d++)
          for (x = 0; x < sizeof(suffixes) / sizeof(suffixes[0]); x++) {
            LLint old, fits;
            int adv;
            hts_scan_result expect = HTS_SCAN_OK;

            snprintf(in, sizeof(in), "%s%s%s%s", spaces[w], signs[g], digits[d],
                     suffixes[x]);
            st_glued_legacy(sites[s].wide, in, &old, &adv);
            /* Only leading digits are read, unlike the legacy sscanf(). */
            if (adv == 0) {
              expect = HTS_SCAN_NONE;
            } else if (!hts_parse_llint(in, NULL, 0, sites[s].max, &fits)) {
              expect = HTS_SCAN_REFUSED;
            }
            if (expect != HTS_SCAN_OK && old != ST_GLUED_UNSET) {
              old = ST_GLUED_UNSET;
              if (expect == HTS_SCAN_NONE)
                unsigned_only++;
              else
                too_large++;
            }
            snprintf(want, sizeof(want), "got=%d value=" LLintP " adv=%d",
                     (int) expect, old, adv);
            st_glued_read(sites[s].wide, 0, sites[s].max, in, HTS_BUF(cur));
            compared++;
            if (strcmp(cur, want) != 0) {
              printf("FAIL %s \"%s\": want \"%s\" now \"%s\"\n", sites[s].name,
                     in, want, cur);
              failures++;
            }
          }
  printf("glued-int: %d compared, %d signed or spaced now unread, %d too "
         "large now refused, %d failures\n",
         compared, unsigned_only, too_large, failures);
  return failures != 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

/* An hts_words_dangerous() case has up to 6 words. MARKS holds "x" for each
   marked word and "." for the others. */
typedef struct words_case {
  int line;
  int n;
  const char *marks;
  const char *w[6];
} words_case;

#define WD(n, marks, ...)                                                      \
  {                                                                            \
    __LINE__, n, marks, { __VA_ARGS__ }                                        \
  }

static const words_case words_cases[] = {
    /* runs a command or loads code */
    WD(2, "xx", "-V", "echo"),
    WD(3, ".xx", "http://a/", "-qV", "echo"),
    WD(2, "xx", "--userdef-cmd", "echo"),
    WD(1, "x", "--usercommand=echo"),
    WD(2, "xx", "-%W", "x.so"),
    WD(2, "xx", "-&W", "x.so"),
    WD(2, "xx", "--callback", "x.so"),
    /* reads or writes outside the project */
    WD(2, "xx", "-O", "/tmp/x"),
    WD(2, "xx", "--path", "/tmp/x"),
    WD(2, "xx", "-%L", "list.txt"),
    WD(1, "x", "--filelist=list.txt"),
    WD(2, "xx", "-%S", "rules.txt"),
    WD(2, "xx", "-%K", "cookies.txt"),
    WD(1, "x", "--cookies-file=cookies.txt"),
    WD(2, "xx", "-@C", "commands"),
    WD(2, "xx", "-@r", "/"),
    WD(1, "x", "--sandbox-read=/"),
    WD(1, "x", "-@s0"),
    WD(1, "x", "--sandbox"),
    WD(2, "xx", "-%rf", "/tmp/w"),
    WD(2, "xx", "--bundle-dir", "/tmp"),
    WD(1, "x", "-i"),
    WD(1, "x", "-qiC2"),
    WD(1, "x", "--continue"),
    WD(1, "x", "--update"),
    WD(1, "x", "--catchurl"),
    WD(1, "x", "--allow-root"),
    WD(1, "x", "-%!"),
    /* debug and self-test options */
    WD(1, "x", "-#f"),
    WD(1, "x", "-q#f"),
    WD(1, "x", "-#test"),
    WD(1, "x", "--debug-parsing"),
    /* but the link and scan-rule caps are harmless */
    WD(1, ".", "-#L100"),
    WD(2, "..", "--advanced-maxfilters", "5"),
    /* addresses */
    WD(1, "x", "http://a/?>postfile:hts-post0"),
    WD(1, "x", "@list"),
    WD(1, "x", "http://a/%23httrack-bundle=a"),
    /* a login bundle named after another host */
    WD(1, "x", "https://github.com/#httrack-bundle=other.com"),
    WD(1, "x", "http://www.10.0.0.1/#httrack-bundle=10.0.0.1"),
    WD(1, "x", "http://a/x%23y#httrack-bundle=a"),
    WD(1, "x", "http://a/#httrack-bundle=a#httrack-bundle=a"),
    WD(1, "x", "http://a/#HTTRACK-BUNDLE=a#httrack-bundle=a"),
    WD(1, "x", "https://github.com/#HTTrack-Bundle=other.com"),
    WD(1, "x", "http://u@a/#httrack-bundle=a"),
    WD(1, "x", "http:a#httrack-bundle=a"),
    WD(1, "x", "+http://a/#httrack-bundle=a"),
    /* a proxy or an extra header would see the login bundle */
    WD(3, "..x", "-P", "proxy:8080", "http://a/#httrack-bundle=a"),
    WD(2, ".x", "--proxy=proxy:8080", "http://a/#httrack-bundle=a"),
    WD(3, "..x", "-qP", "proxy:8080", "http://a/#httrack-bundle=a"),
    WD(3, "x..", "http://a/#httrack-bundle=a", "-%X", "X-A: b"),
    WD(3, "x..", "http://a/#httrack-bundle=a", "-&X", "X-A: b"),
    WD(3, "x..", "http://a/#httrack-bundle=a", "-q%X", "X-A: b"),
    WD(3, "x..", "http://a/#httrack-bundle=a", "--headers", "X-A: b"),
    WD(3, "..x", "--proxy", "proxy:8080", "http://a/#httrack-bundle=a"),
    WD(2, "x.", "http://a/#httrack-bundle=a", "--headers=X-A: b"),
    WD(4, "..xx", "-P", "p:1", "--add", "http://a/#httrack-bundle=a"),
    WD(4, "x..x", "http://a/#httrack-bundle=a", "-P", "p:1",
       "http://b/#httrack-bundle=b"),
    WD(1, "x", "+a\001b"),
    /* fail closed */
    WD(1, "x", "--bogus"),
    WD(2, ".x", "http://a/", "-%U"),
    WD(1, "x", "-F"),
    WD(1, "x", "-s9"),
    WD(2, ".x", "http://a/", NULL),
    /* every dangerous word, and only those */
    WD(4, "..xx", "http://a/", "-r3", "-V", "x"),
    WD(4, "xxxx", "-V", "x", "-O", "y"),
    WD(4, "...x", "-F", "x", "-r3", "--path=x"),
    WD(4, ".xx.", "http://a/", "-O", "/x", "+*.png"),
    WD(3, "xx.", "-qO", "/x", "http://a/"),
    WD(3, "xxx", "-O", "-qO", "/x"),
    WD(3, "x..", "--path", "-r", "3"),
    /* a taken value is not read again as an option */
    WD(3, "xx.", "-%K", "-qO", "/x"),
    WD(3, "...", "--user-agent", "-qO", "/x"),
    WD(6, "xx.xx.", "-V", "x", "http://a/", "-O", "y", "-r3"),
    WD(4, "x.xx", "--bogus", "http://a/", "-%W", "x"),
    WD(5, ".xx.x", "-c8", "-%mu", "@x", "+*.png", "-%L"),
    WD(2, "xx", "--add", "http://a/#httrack-bundle=b"),
    WD(2, "xx", "-%mu", "http://a/?>postfile:x"),
    WD(2, "xx", "-q%mu", "@x"),
    WD(1, "x", "--add=@x"),
    WD(1, "x", "--sitemap-url=@x"),
    WD(2, "xx", "--deny", "@x"),
    WD(1, "x", "--allow=http://a/#httrack-bundle=a"),
    WD(1, "x", "--deny=http://a/#httrack-bundle=a"),
    WD(1, "x", "+*.png\r"),
    WD(1, "x", "+*.png\n-V"),
    WD(1, "x", "+*.png\t"),
    WD(1, "x", "+*.png\f"),
    WD(1, "x", "+*.png\v"),
    WD(1, "x", "http://a/\t-%W"),
    WD(2, "xx", "--add", "http://a/\n"),
    WD(1, "x", "--sitemap-url=http://a/\n"),
    WD(1, "x", "http://a/?q=a\nb"),
    /* a decoded NUL would hide the rest of the word */
    WD(1, "x", "http://a/%00x"),
    WD(1, "x", "http://a/?q=%2500"),
    WD(1, "x", "-%i"),
    WD(1, "x", "--build-top-index"),
    /* harmless */
    WD(0, "", NULL),
    WD(1, ".", "http://example.com/"),
    WD(2, "..", "example.com/a", "https://a/b?x=1&y=2"),
    WD(2, "..", "+*.png", "-*.gif"),
    WD(3, "...", "-r6", "--depth=3", "-c8"),
    WD(2, "..", "--depth", "3"),
    WD(4, "....", "-qr3%v", "-A100000", "-%c2", "-&P0"),
    WD(2, "..", "-F", "Mozilla/5.0"),
    WD(2, "..", "--user-agent", "Mozilla/5.0"),
    WD(2, "..", "-%X", "X-A: b"),
    WD(2, "..", "-P", "proxy:8080"),
    WD(2, "..", "--proxy", "proxy:8080"),
    WD(2, "..", "-%A", "php=text/html"),
    WD(4, "....", "-a", "-n", "-x", "-N4"),
    WD(2, "..", "-%mu", "http://a/sitemap.xml"),
    WD(2, "..", "--add", "http://a/"),
    WD(1, ".", "--allow=*.png"),
    WD(2, "..", "--deny", "*.gif"),
    WD(2, "..", "-%R", "http://a/"),
    WD(3, "...", "--mime-html", "-@c0", "-%H"),
    /* a local file and a login are start URLs like any other */
    WD(1, ".", "file:///etc/passwd"),
    WD(2, "..", "http://a/", "FILE:/x"),
    WD(2, "..", "--add", "file:/x"),
    WD(2, "..", "-%mu", "file:/x"),
    WD(2, "..", "-q%mu", "file:/x"),
    WD(1, ".", "--sitemap-url=file:/x"),
    WD(1, ".", "--add=file:/x"),
    WD(2, "..", "--sitemap-url", "file:/x"),
    WD(1, ".", "user:pw@host"),
    WD(1, ".", "user:pw@host:8080/x"),
    WD(2, "..", "--add", "user:pw@host"),
    WD(2, "..", "-%mu", "user:pw@host:8080/x"),
    WD(1, ".", "intranet:8000/wiki"),
    WD(1, ".", "localhost:8080"),
    /* a login bundle named after its host or its registrable domain */
    WD(1, ".", "http://a/#httrack-bundle=a"),
    WD(1, ".", "http://a/#HTTRACK-BUNDLE=a"),
    WD(1, ".", "http://a/#HTTrack-Bundle=a"),
    WD(1, ".", "https://github.com/#httrack-bundle=github.com"),
    WD(1, ".", "https://www.github.com/login#httrack-bundle=github.com"),
    WD(2, "..", "--add", "http://a/#httrack-bundle=a"),
    WD(2, "..", "http://a/#httrack-bundle=a", "-r3"),
    WD(3, "...", "http://a/#httrack-bundle=a", "-F", "X-A: b"),
    /* an escaped control byte stays escaped in the request */
    WD(1, "x", "%0A%40list"),
    WD(1, "x", "%09@list"),
    WD(1, ".", "http://a/search?q=a%0Ab"),
    WD(1, ".", "http://a/?q=%0D%0A"),
    WD(1, ".", "http://a/?q=a%09b"),
    WD(1, ".", "http://a/p%0Aq"),
    WD(1, ".", "http://a/x#frag%0A"),
    WD(1, ".", "http://a/?q=%250A"),
    WD(1, ".", "http://a/?q=a&#10;b"),
    WD(2, "..", "--add", "http://a/?q=%0D%0A"),
    WD(1, ".", "--add=http://a/p%0Aq"),
    WD(1, ".", "http://a/?q=a%0Ab#httrack-bundle=a"),
};

/* Returns the class the row of the cluster SHRT must name. It is dangerous if
   any option in it is, and an address or exposes when its one option is. */
static hts_optdanger words_cluster_danger(const char *shrt) {
  hts_optdanger all = HTS_OPTDANGER_HARMLESS;
  char name[8];
  size_t at = 1;
  int count = 0;

  while (optcluster_next(shrt, &at, HTS_BUF(name))) {
    hts_optdanger d;

    /* a glued value (-r999, -c32) */
    if (hts_isdigit((unsigned char) name[1]))
      continue;
    d = optdanger_short(name);
    count++;
    if (d == HTS_OPTDANGER_UNSET || d == HTS_OPTDANGER_DANGEROUS)
      return HTS_OPTDANGER_DANGEROUS;
    if (d == HTS_OPTDANGER_ADDRESS)
      all = count == 1 ? d : HTS_OPTDANGER_DANGEROUS;
    else if (d == HTS_OPTDANGER_EXPOSES && count == 1)
      all = d;
  }
  return all;
}

/* Writes hts_words_dangerous()'s marks on the N words W into OUT, as MARKS. */
static const char *words_marks(int n, const char *const *w, hts_buf out) {
  hts_boolean marks[32];
  hts_boolean any = HTS_FALSE;
  int i;

  assertf(n >= 0 && n <= 32 && (size_t) n < out.size);
  for (i = 0; i < n; i++)
    marks[i] = 7;
  {
    const hts_boolean got = hts_words_dangerous(n, w, marks);

    for (i = 0; i < n; i++) {
      assertf(marks[i] == HTS_TRUE || marks[i] == HTS_FALSE);
      out.p[i] = marks[i] ? 'x' : '.';
      any = any || marks[i];
    }
    out.p[n] = '\0';
    /* the verdict is "some word is marked" */
    assertf(got == any);
    assertf(hts_words_dangerous(n, w, NULL) == got);
  }
  return out.p;
}

/* Random lines from the case words and more: dropping the marked words leaves
   a harmless line. This cannot see a class of option that no case marks.
   Returns the line count. */
static int words_random_lines(const char *big, int *failed) {
  static const char *const extra[] = {
      "-qO",          "/x",      "-qr3%v",  "-O",      "-%L",
      "-N",           "-c",      "8",       "-",       "+",
      "-q",           "--depth", "-%mu",    "file:/x", "-P",
      "--user-agent", "-#f",     "+*.html", "-%W",     "-r",
      "-qV",          "--add",   "@x",      "-%S",     "-F",
      "-qiC2",        "-*",      "--path",  "-%P0",    "--bogus=1"};
  const char *pool[512];
  const char *line[8], *rest[8];
  uint32_t seed = 2865;
  size_t npool = 0, i, k;
  int lines;

  for (i = 0; i < sizeof(words_cases) / sizeof(words_cases[0]); i++)
    for (k = 0; k < (size_t) words_cases[i].n; k++)
      pool[npool++] = words_cases[i].w[k];
  for (i = 0; i < sizeof(extra) / sizeof(extra[0]); i++)
    pool[npool++] = extra[i];
  pool[npool++] = big;
  assertf(npool <= sizeof(pool) / sizeof(pool[0]));
  for (lines = 0; lines < 4000; lines++) {
    const int n = 1 + lines % 8;
    char bits[33];
    int j, left = 0;

    for (j = 0; j < n; j++) {
      seed ^= seed << 13;
      seed ^= seed >> 17;
      seed ^= seed << 5;
      line[j] = pool[seed % npool];
    }
    words_marks(n, line, HTS_BUF(bits));
    for (j = 0; j < n; j++)
      if (bits[j] != 'x')
        rest[left++] = line[j];
    if (hts_words_dangerous(left, rest, NULL)) {
      printf("words-dangerous: random line %d still dangerous:", lines);
      for (j = 0; j < n; j++)
        printf(" [%s]%s",
               line[j] == big ? "<long>"
               : line[j]      ? line[j]
                              : "-",
               bits[j] == 'x' ? "x" : "");
      printf("\n");
      (*failed)++;
    }
  }
  return lines;
}

/* Each row but an address one, spelled long and short with the first value
   the command line takes, and checks that all its words are marked, or none. A
   -# debug row must be dangerous, but the -#L and -#F caps are harmless.
   Returns how many spellings were checked. */
static int words_rows_alone(int *failed) {
  static const char *const values[] = {NULL, "1", "x", "http://a/"};
  int row, checked = 0;

  for (row = 0; hts_optalias[row].name[0] != '\0'; row++) {
    const hts_optdanger d = hts_optalias[row].danger;
    const char *const shrt = hts_optalias[row].opt;
    const hts_boolean cap =
        strcmp(shrt, "-#L") == 0 || strcmp(shrt, "-#F") == 0;
    char spell[2][64];
    int s;

    if (strncmp(shrt, "-#", 2) == 0 &&
        d != (cap ? HTS_OPTDANGER_HARMLESS : HTS_OPTDANGER_DANGEROUS)) {
      printf("words-dangerous: debug row %s has class %d\n",
             hts_optalias[row].name, (int) d);
      (*failed)++;
    }
    if (d == HTS_OPTDANGER_UNSET || d == HTS_OPTDANGER_ADDRESS)
      continue;
    snprintf(spell[0], sizeof(spell[0]), "--%s", hts_optalias[row].name);
    strcpybuff(spell[1], hts_optalias[row].opt);
    for (s = 0; s < 2; s++) {
      size_t v;

      if (spell[s][0] != '-' || spell[s][1] == '\0')
        continue;
      for (v = 0; v < sizeof(values) / sizeof(values[0]); v++) {
        char word[2][64], prog[] = "httrack";
        char *argv[3] = {prog, word[0], word[1]};
        const char *w[2] = {word[0], word[1]};
        const int n = values[v] != NULL ? 2 : 1;
        char got[3];
        const char *want;

        strcpybuff(word[0], spell[s]);
        strcpybuff(word[1], values[v] != NULL ? values[v] : "");
        if (hts_check_argv(n + 1, argv, NULL) != HTS_LIVE_OK)
          continue;
        checked++;
        words_marks(n, w, HTS_BUF(got));
        want = d == HTS_OPTDANGER_DANGEROUS ? "xx" : "..";
        if (strcmp(got, want + (2 - n)) != 0) {
          printf("words-dangerous: row %s, %s %s marks \"%s\"\n",
                 hts_optalias[row].name, word[0], n == 2 ? word[1] : "", got);
          (*failed)++;
        }
        break;
      }
    }
  }
  return checked;
}

/* -#test=words-dangerous <min-spellings>: hts_words_dangerous() on each case,
   and every option spelling the command line takes has a danger class. */
static int st_wordsdangerous(httrackp *opt, int argc, char **argv) {
  static const char prefixes[] = {'\0', '%', '@', '#', '&'};
  int failed = 0, spellings = 0, lines, row, usable;
  size_t i, p;
  int c, s;

  (void) opt;
  if (argc != 1) {
    printf("usage: -#test=words-dangerous <min-spellings>\n");
    return 1;
  }
  for (i = 0; i < sizeof(words_cases) / sizeof(words_cases[0]); i++) {
    const words_case *const t = &words_cases[i];
    char got[33];

    if (strcmp(words_marks(t->n, t->w, HTS_BUF(got)), t->marks) != 0) {
      printf("words-dangerous line %d: marks \"%s\", want \"%s\"\n", t->line,
             got, t->marks);
      failed++;
    }
  }
  {
    hts_boolean marks[3] = {7, 7, 7};
    const char *const w[] = {"http://a/", NULL, "-r3"};
    char *big = malloct(HTS_CDLMAXSIZE + 1);
    const char *lw[3];
    char got[33];

    if (!hts_words_dangerous(-1, w, marks) || marks[0] != 7 ||
        !hts_words_dangerous(2, NULL, marks) || !marks[0] || !marks[1] ||
        hts_words_dangerous(1, w, NULL) || !hts_words_dangerous(2, w, NULL)) {
      printf("words-dangerous: bad arguments\n");
      failed++;
    }
    /* a long word is marked alone */
    assertf(big != NULL);
    memset(big, 'a', HTS_CDLMAXSIZE);
    big[HTS_CDLMAXSIZE] = '\0';
    lw[0] = w[0];
    lw[1] = big;
    lw[2] = w[2];
    if (strcmp(words_marks(3, lw, HTS_BUF(got)), ".x.") != 0) {
      printf("words-dangerous: long word marks \"%s\"\n", got);
      failed++;
    }
    lines = words_random_lines(big, &failed);
    freet(big);
  }
  /* every row names its class, and agrees with its short spelling */
  for (row = 0; hts_optalias[row].name[0] != '\0'; row++) {
    const char *const shrt = hts_optalias[row].opt;
    const hts_optdanger d = hts_optalias[row].danger;

    if (d == HTS_OPTDANGER_UNSET ||
        (shrt[0] == '-' && shrt[1] != '\0' && shrt[1] != '-' &&
         words_cluster_danger(shrt) != d)) {
      printf("words-dangerous: row %s (%s) class %d\n", hts_optalias[row].name,
             shrt, (int) d);
      failed++;
    }
  }
  usable = words_rows_alone(&failed);
  for (i = 0; hts_optdanger_short_only[i].name != NULL; i++) {
    const char *const name = hts_optdanger_short_only[i].name;

    if (optreal_find(name) >= 0 || hts_check_option(name) == HTS_LIVE_UNKNOWN) {
      printf("words-dangerous: stale short-only row %s\n", name);
      failed++;
    }
  }
  /* every spelling the command line takes, sub-letters (-%rf) included */
  for (p = 0; p < sizeof(prefixes); p++) {
    for (c = 0x21; c < 0x7f; c++) {
      /* a sub-letter follows a prefix only */
      for (s = 0; s <= 'z'; s = s == 0 ? 'A' : s == 'Z' ? 'a' : s + 1) {
        char word[8], name[8];
        size_t at = 1, k = 0;

        if (s != 0 && prefixes[p] == '\0')
          break;
        word[k++] = '-';
        if (prefixes[p] != '\0')
          word[k++] = prefixes[p];
        word[k++] = (char) c;
        if (s != 0)
          word[k++] = (char) s;
        word[k] = '\0';
        if (c == '-' || c == ' ' || !hts_rule_would_be_read_as_opt(word) ||
            hts_check_option(word) == HTS_LIVE_UNKNOWN)
          continue;
        spellings++;
        while (optcluster_next(word, &at, HTS_BUF(name))) {
          if (!hts_isdigit((unsigned char) name[1]) &&
              optdanger_short(name) == HTS_OPTDANGER_UNSET) {
            printf("words-dangerous: %s in %s has no danger class\n", name,
                   word);
            failed++;
          }
        }
      }
    }
  }
  if (spellings < atoi(argv[0])) {
    printf("words-dangerous: only %d spellings\n", spellings);
    failed++;
  }
  printf("words-dangerous: %s cases=%d lines=%d rows=%d spellings=%d\n",
         failed == 0 ? "OK" : "FAILED",
         (int) (sizeof(words_cases) / sizeof(words_cases[0])), lines, usable,
         spellings);
  return failed == 0 ? 0 : 1;
}

const struct selftest_entry selftests_opt[] = {
    {"glued-int", "[<int|llint> <min> <max> <text>]",
     "glued numeric options (-c8) read as before, out-of-range refused",
     st_gluedint},
    {"usercmd", "<-V template> <filename> [room]",
     "rewrite a -V template's $0 and print the shell vector it would run",
     st_usercmd},
    {"usercmdcmd", "<-V template> <filename>",
     "show the line a Windows engine hands cmd.exe for a -V template",
     st_usercmdcmd},
    {"usercmdrun", "<-V template> <filename>",
     "run a -V template through the engine's own spawn path", st_usercmdrun},
    {"log-counters", "",
     "error and warning counts survive a run with no log file (#1681)",
     st_logcounters},
    {"scantoken", "",
     "option-string token copy is bounded and reports a refusal (#1271)",
     st_scantoken},
    {"abortlock", "<writable directory>",
     "an abort request stops the mirror only if it is fresh and deletable",
     st_abortlock},
    {"stoplock", "<writable directory>",
     "a pause request pauses the mirror only if it is fresh and deletable",
     st_stoplock},
    {"lockpoll", "<writable directory>",
     "the engine looks for an abort request at most every 250 ms", st_lockpoll},
    {"cancelpushoom", "",
     "a cancel request that cannot be stored is refused, not stored empty",
     st_cancelpushoom},
    {"postprocsize", "",
     "a postprocess-html callback cannot claim bytes it was not handed",
     st_postprocsize},
    {"postfile", "<short> <long> <embedded-nul> <empty>",
     "a >postfile: body is clipped to the request block and terminated",
     st_postfile},
    {"optalias", "[-list | <option> [<value>]]",
     "long-option alias expansion (--index=0 and friends)", st_optalias},
    {"features", "", "which optional features this build has", st_features},
    {"stats-copy", "",
     "hts_get_stats_copy() copies the published stats and zeroes nothing",
     st_statscopy},
    {"has-feature", "",
     "hts_has_feature() agrees with the build and hts_is_available()",
     st_hasfeature},
    {"footerfmt", "<template>", "-%F footer positional/named expansion",
     st_footerfmt},
    {"cmdline-split", "",
     "webhttrack command-line to argv split (bounds, quoting)",
     st_cmdlinesplit},
    {"copyopt", "", "copy_htsopt option-copy self-test", st_copyopt},
    {"liveopt", "<running> <bypass> <arg>...",
     "hts_set_live_option() results and the fields it set", st_liveopt},
    {"liveopt-parity", "<dir> <arg> <option>...",
     "the command line and hts_set_live_option() set the same options",
     st_liveoptparity},
    {"checkopt", "<arg>...", "hts_check_option() verdict for each argument",
     st_checkopt},
    {"checkopt-quoted", "",
     "hts_check_option() on words that keep their quotes", st_checkoptquoted},
    {"checkargv", "", "hts_check_argv() where the command line cannot judge",
     st_checkargv},
    {"words-dangerous", "<min-spellings>",
     "hts_words_dangerous() cases, and a danger class for every option",
     st_wordsdangerous},
    {"checkargv-parity", "<dir>",
     "hts_check_argv() and the command line on argv vectors",
     st_checkargvparity},
    {"prescan-values", "<dir>",
     "an option's value never runs --clean, -#test or -#c", st_prescanvalues},
    {"checkopt-parity", "<dir> <case>...",
     "the command line and hts_check_option() refuse the same words",
     st_checkoptparity},
    {"checkopt-sweep", "<dir> <min-cases>",
     "every option and a few values, through both checks", st_checkoptsweep},
    {"copyopt-caps", "",
     "copy_htsopt lowers -c, -A and -%c to the anti-abuse caps",
     st_copyoptcaps},
    {"upperlinksnote", "",
     "the above-the-start-directory note empties its buffer when silent",
     st_upperlinksnote},
    {"cachedefault", "", "-C default is C1 cache-priority, not C2",
     st_cachedefault},
    {"logcallback", "", "log callback must not consume the log file's va_list",
     st_logcallback},
#ifdef HTS_CRASH_TEST
    {"crashannounce", "[logfile]",
     "a crash-test marker reaches the log callback too", st_crashannounce},
#endif
    {NULL, NULL, NULL, NULL},
};
