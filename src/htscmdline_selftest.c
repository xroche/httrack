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
/* File: htscmdline_selftest.c subroutines:                     */
/*       self-tests for the argument quoting grammar            */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htscmdline.h"
#include "httrack-library.h"

#include <limits.h>
#include <stdint.h>

/* ------------------------------------------------------------ */
/* Frozen copies of the code the shared helpers replaced. */
/* ------------------------------------------------------------ */

/* The old hts_split_cmdline(). */
static char **legacy_split_cmdline(char *cmd, int *nargs) {
  size_t nsep = 0;
  size_t capacity;
  size_t r;
  size_t w;
  int argc = 0;
  hts_boolean quoted = HTS_FALSE;
  char **argv;

  *nargs = 0;
  for (r = 0; cmd[r] != '\0'; r++) {
    if (cmd[r] == '\t' || cmd[r] == '\r' || cmd[r] == '\n') {
      cmd[r] = ' ';
    }
    if (cmd[r] == ' ') {
      nsep++;
    }
  }
  if (nsep > (size_t) INT_MAX - 1 || nsep > SIZE_MAX / sizeof(char *) - 2) {
    return NULL;
  }
  capacity = nsep + 2;
  argv = (char **) malloct(capacity * sizeof(char *));
  if (argv == NULL) {
    return NULL;
  }
  argv[argc++] = cmd;
  for (r = 0, w = 0; cmd[r] != '\0';) {
    if (quoted && cmd[r] == '\\' &&
        (cmd[r + 1] == '\\' || cmd[r + 1] == '\"')) {
      r++;
      cmd[w++] = cmd[r++];
    } else if (cmd[r] == '\"') {
      quoted = !quoted;
      cmd[w++] = cmd[r++];
    } else if (cmd[r] == ' ' && !quoted) {
      cmd[w++] = '\0';
      assertf((size_t) argc < capacity - 1);
      argv[argc++] = cmd + w;
      r++;
    } else {
      cmd[w++] = cmd[r++];
    }
  }
  cmd[w] = '\0';
  argv[argc] = NULL;
  *nargs = argc;
  return argv;
}

/* htscore.c's next_token(), the doit.log reader's scanner. */
static char *legacy_next_token(char *p, int flag) {
  int detect = 0;
  int quote = 0;

  p--;
  do {
    p++;
    if (flag && (*p == '\\')) {
      if (quote) {
        char c = '\0';

        if (*(p + 1) == '\\')
          c = '\\';
        else if (*(p + 1) == '"')
          c = '"';
        if (c) {
          *p = c;
          memmove(p + 1, p + 2, strlen(p + 2) + 1);
        }
      }
    } else if (*p == 34) {
      memmove(p, p + 1, strlen(p + 1) + 1);
      p--;
      quote = !quote;
    } else if (*p == 32) {
      if (!quote)
        detect = 1;
    } else if (*p == '\0') {
      p = NULL;
      detect = 1;
    }
  } while (!detect);
  return p;
}

/* htscoremain.c's doit.log reader loop, appending each token and a '\n'. */
static void legacy_doit_read(char *buff, String *out, int *ntok) {
  char *p = buff, *lastp;

  *ntok = 0;
  do {
    int quoted;

    lastp = p;
    quoted = (p != NULL && *p == '"');
    if (p) {
      p = legacy_next_token(p, 1);
      if (p) {
        *p = 0;
        p++;
      }
    }
    if (lastp) {
      if (strnotempty(lastp) || quoted) {
        StringCat(*out, lastp);
        StringAddchar(*out, '\n');
        (*ntok)++;
      }
    }
  } while (lastp != NULL);
}

/* htscoremain.c's doit.log writer, for one argument. */
static void legacy_doit_write(String *out, const char *arg) {
  if ((strchr(arg, ' ') != NULL) || (strchr(arg, '"') != NULL) ||
      (strchr(arg, '\\') != NULL)) {
    size_t j;

    StringAddchar(*out, '"');
    for (j = 0; arg[j] != '\0'; j++) {
      if (arg[j] == 34)
        StringCat(*out, "\\\"");
      else if (arg[j] == '\\')
        StringCat(*out, "\\\\");
      else
        StringAddchar(*out, arg[j]);
    }
    StringAddchar(*out, '"');
  } else if (strnotempty(arg) == 0) {
    StringCat(*out, "\"\"");
  } else {
    StringCat(*out, arg);
  }
}

/* htsserver.c's cat_cmdline_argn() without its HTML step, which runs after. */
static void legacy_cmdline_argn(String *out, hts_span value) {
  size_t i;

  for (i = 0; i < value.len; i++) {
    if (value.p[i] == '\\' || value.p[i] == '\"') {
      StringCat(*out, "\\");
    }
    StringMemcat(*out, &value.p[i], 1);
  }
}

/* htscoremain.c's argv quote strip, HTS_FALSE for "Missing quote". */
static hts_boolean legacy_unquote(char *arg) {
  if (arg[0] == '"') {
    char tempo[HTS_CDLMAXSIZE];

    strcpybuff(tempo, arg + 1);
    if (!hts_striplastchar(tempo, '"')) {
      return HTS_FALSE;
    }
    strlcpybuff(arg, tempo, strlen(arg) + 1);
  }
  return HTS_TRUE;
}

/* ------------------------------------------------------------ */
/* Helpers */
/* ------------------------------------------------------------ */

/* Windows stdout is text mode, so control bytes are printed escaped. */
static void cat_shown(String *out, hts_span s) {
  size_t i;

  for (i = 0; i < s.len; i++) {
    const unsigned char c = (unsigned char) s.p[i];

    if (c == '\t') {
      StringCat(*out, "\\t");
    } else if (c == '\r') {
      StringCat(*out, "\\r");
    } else if (c == '\n') {
      StringCat(*out, "\\n");
    } else if (c < 0x20) {
      char hex[8];

      snprintf(hex, sizeof(hex), "\\x%02x", c);
      StringCat(*out, hex);
    } else {
      StringAddchar(*out, (char) c);
    }
  }
}

/* The vector as one string, one argument per '\n'-terminated line. */
static void cat_vector(String *out, char **argv, int argc) {
  int i;

  for (i = 0; i < argc; i++) {
    StringCat(*out, argv[i]);
    StringAddchar(*out, '\n');
  }
}

static uint32_t quote_rand(uint32_t *seed) {
  *seed = *seed * 1103515245u + 12345u;
  return *seed >> 16;
}

/* A random string over the bytes the grammar treats specially. */
static void quote_random(String *out, uint32_t *seed, size_t maxlen) {
  static const char alphabet[] = "ab \"\\\t\r\n,=<&'-\xe9";
  const size_t len = quote_rand(seed) % (maxlen + 1);
  size_t i;

  for (i = 0; i < len; i++) {
    StringAddchar(*out, alphabet[quote_rand(seed) % (sizeof(alphabet) - 1)]);
  }
}

typedef struct {
  unsigned long cases;
  unsigned long failures;
} quote_stats;

static void quote_fail(quote_stats *st, const char *site, const char *in,
                       const char *old, const char *new) {
  st->failures++;
  if (st->failures <= 20) {
    String msg = STRING_EMPTY;

    StringCat(msg, site);
    StringCat(msg, " differs on '");
    cat_shown(&msg, hts_span_of(in));
    StringCat(msg, "': old '");
    cat_shown(&msg, hts_span_of(old));
    StringCat(msg, "' new '");
    cat_shown(&msg, hts_span_of(new));
    StringCat(msg, "'");
    printf("%s\n", StringBuff(msg));
    fflush(stdout); /* a later abort must not swallow it */
    StringFree(msg);
  }
}

/* Every old site against its replacement, on one input. */
static void quotediff_one(quote_stats *st, const char *in) {
  const size_t size = strlen(in) + 1;
  char *a = malloct(size), *b = malloct(size);
  String o = STRING_EMPTY, n = STRING_EMPTY;
  char **va, **vb;
  int na = 0, nb = 0;

  assertf(a != NULL && b != NULL);
  StringClear(o);
  StringClear(n);

  /* the WebHTTrack command line */
  memcpy(a, in, size);
  memcpy(b, in, size);
  va = legacy_split_cmdline(a, &na);
  vb = hts_split_cmdline(b, &nb);
  assertf(va != NULL && vb != NULL);
  cat_vector(&o, va, na);
  cat_vector(&n, vb, nb);
  st->cases++;
  if (na != nb || strcmp(StringBuff(o), StringBuff(n)) != 0)
    quote_fail(st, "hts_split_cmdline", in, StringBuff(o), StringBuff(n));
  freet(va);
  freet(vb);
  StringClear(o);
  StringClear(n);

  /* the doit.log line */
  memcpy(a, in, size);
  memcpy(b, in, size);
  legacy_doit_read(a, &o, &na);
  vb = hts_split_args(b, &nb, HTS_SPLIT_STRIP_QUOTES | HTS_SPLIT_DROP_EMPTY);
  assertf(vb != NULL);
  cat_vector(&n, vb, nb);
  st->cases++;
  if (na != nb || strcmp(StringBuff(o), StringBuff(n)) != 0)
    quote_fail(st, "doit.log reader", in, StringBuff(o), StringBuff(n));
  freet(vb);
  StringClear(o);
  StringClear(n);

  /* the doit.log writer */
  legacy_doit_write(&o, in);
  hts_quote_arg(&n, in);
  st->cases++;
  if (strcmp(StringBuff(o), StringBuff(n)) != 0)
    quote_fail(st, "doit.log writer", in, StringBuff(o), StringBuff(n));
  StringClear(o);
  StringClear(n);

  /* the WebHTTrack argument escape */
  legacy_cmdline_argn(&o, hts_span_of(in));
  hts_escape_arg(&n, hts_span_of(in));
  st->cases++;
  if (StringLength(o) != StringLength(n) ||
      memcmp(StringBuff(o), StringBuff(n), StringLength(o)) != 0)
    quote_fail(st, "argument escape", in, StringBuff(o), StringBuff(n));

  /* the argv quote strip */
  if (size <= HTS_CDLMAXSIZE) {
    hts_boolean ro, rn;

    memcpy(a, in, size);
    memcpy(b, in, size);
    ro = legacy_unquote(a);
    rn = hts_unquote_arg(b);
    st->cases++;
    if (ro != rn || (ro && strcmp(a, b) != 0))
      quote_fail(st, "argv unquote", in, ro ? a : "(missing quote)",
                 rn ? b : "(missing quote)");
  }

  StringFree(o);
  StringFree(n);
  freet(a);
  freet(b);
}

/* ------------------------------------------------------------ */
/* Self-tests */
/* ------------------------------------------------------------ */

/* Any difference is a bug. */
static int st_quotediff(httrackp *opt, int argc, char **argv) {
  static const char *const hand[] = {"",
                                     " ",
                                     "  ",
                                     "a",
                                     "a b",
                                     "a  b",
                                     " a",
                                     "a ",
                                     "\"\"",
                                     "\"\"\"\"",
                                     "a \"\" b",
                                     "\"a b\"",
                                     "a\"b c\"d",
                                     "\"a\\\"b\\\\c\"",
                                     "\"a\\",
                                     "a\\",
                                     "\\",
                                     "\\\"",
                                     "\"\\\"",
                                     "\"ab",
                                     "\"",
                                     "ab\"",
                                     "a\\ b",
                                     "\"a\\ b\"",
                                     "\"a\\nb\"",
                                     "a\tb",
                                     "a\rb\nc",
                                     "\"a\tb\"",
                                     "-F \"Mozilla 5.0\" -c8",
                                     "httrack -*\\** +*.png",
                                     "httrack \"C:\\\\dir\\\\sub\"",
                                     "-O \"/a b\" http://x/ \"\"",
                                     "\"(none)\"",
                                     "\"\"x\"\"",
                                     "a,=b <&'",
                                     "\xe9t\xe9",
                                     NULL};
  quote_stats st = {0, 0};
  uint32_t seed = 548;
  size_t i;
  int r;

  for (i = 0; hand[i] != NULL; i++)
    quotediff_one(&st, hand[i]);
  /* Longer than HTS_CDLMAXSIZE: every site runs it except the argv unquote. */
  {
    String big = STRING_EMPTY;

    StringAddchar(big, '"');
    for (i = 0; i < HTS_CDLMAXSIZE + 8; i++)
      StringAddchar(big, i % 7 == 0 ? ' ' : 'x');
    StringAddchar(big, '"');
    quotediff_one(&st, StringBuff(big));
    StringFree(big);
  }
  /* The span ends before the string: "a"b\ of "a"b\" */
  {
    static const char s[] = "\"a\"b\\\"";
    String e = STRING_EMPTY;

    st.cases += 5;
    if (!hts_is_quoted(hts_span_at(s, 3)) || hts_is_quoted(hts_span_at(s, 2)) ||
        hts_is_quoted(hts_span_at(s, 1)) ||
        hts_is_quoted(hts_span_at(s + 1, 2)))
      quote_fail(&st, "quoted span", s, "", "");
    hts_escape_arg(&e, hts_span_at(s, 5));
    if (strcmp(StringBuff(e), "\\\"a\\\"b\\\\") != 0)
      quote_fail(&st, "escaped span", s, "\\\"a\\\"b\\\\", StringBuff(e));
    StringFree(e);
  }
  for (r = 0; r < 20000; r++) {
    String in = STRING_EMPTY;

    quote_random(&in, &seed, 24);
    quotediff_one(&st, StringLength(in) != 0 ? StringBuff(in) : "");
    StringFree(in);
  }
  printf("quotediff: %lu cases, %lu failures\n", st.cases, st.failures);
  if (st.failures != 0)
    return 1;
  printf("quotediff: OK\n");
  return 0;
}

/* split(quote(argv)) == argv, on both the doit.log and the WebHTTrack path. */
static int st_quoteprop(httrackp *opt, int argc, char **argv) {
  quote_stats st = {0, 0};
  uint32_t seed = 5480;
  int r;

  for (r = 0; r < 20000; r++) {
    const int n = (int) (quote_rand(&seed) % 6);
    String args[6];
    String want_doitlog = STRING_EMPTY, want_cmdline = STRING_EMPTY;
    String doitlog = STRING_EMPTY, cmdline = STRING_EMPTY, got = STRING_EMPTY;
    char *in;
    char **v;
    int i, nv = 0;

    StringClear(want_doitlog);
    StringClear(want_cmdline);
    StringClear(doitlog);
    StringClear(cmdline);
    StringClear(got);

    /* doit.log: hts_quote_arg() joined by spaces */
    for (i = 0; i < n; i++) {
      size_t k;

      StringInit(args[i]);
      StringClear(args[i]);
      quote_random(&args[i], &seed, 10);
      if (i != 0)
        StringAddchar(doitlog, ' ');
      hts_quote_arg(&doitlog, StringBuff(args[i]));
      StringCat(want_doitlog, StringBuff(args[i]));
      StringAddchar(want_doitlog, '\n');
      StringCat(cmdline, " \"");
      hts_escape_arg(&cmdline,
                     hts_span_at(StringBuff(args[i]), StringLength(args[i])));
      StringAddchar(cmdline, '\"');
      /* the command line folds TAB, CR and LF to a space, even quoted */
      for (k = 0; k < StringLength(args[i]); k++) {
        const char c = StringBuff(args[i])[k];

        StringAddchar(want_cmdline,
                      c == '\t' || c == '\r' || c == '\n' ? ' ' : c);
      }
      StringAddchar(want_cmdline, '\n');
    }
    in = strdupt(StringBuff(doitlog));
    assertf(in != NULL);
    v = hts_split_args(StringBuffRW(doitlog), &nv,
                       HTS_SPLIT_STRIP_QUOTES | HTS_SPLIT_DROP_EMPTY);
    assertf(v != NULL);
    cat_vector(&got, v, nv);
    freet(v);
    st.cases++;
    if (nv != n || strcmp(StringBuff(got), StringBuff(want_doitlog)) != 0)
      quote_fail(&st, "doit.log round trip", in, StringBuff(want_doitlog),
                 StringBuff(got));
    freet(in);

    /* WebHTTrack posts "prog" and each argument quoted, for htsweb.c */
    StringClear(got);
    {
      String cmd = STRING_EMPTY;

      StringCat(cmd, "prog");
      StringCat(cmd, StringBuff(cmdline));
      in = strdupt(StringBuff(cmd));
      assertf(in != NULL);
      v = hts_split_webcmd(StringBuffRW(cmd), &nv);
      assertf(v != NULL);
      for (i = 1; i < nv; i++) {
        StringCat(got, v[i]);
        StringAddchar(got, '\n');
      }
      freet(v);
      StringFree(cmd);
    }
    st.cases++;
    if (nv != n + 1 || strcmp(StringBuff(got), StringBuff(want_cmdline)) != 0)
      quote_fail(&st, "command line round trip", in, StringBuff(want_cmdline),
                 StringBuff(got));
    freet(in);

    for (i = 0; i < n; i++)
      StringFree(args[i]);
    StringFree(want_doitlog);
    StringFree(want_cmdline);
    StringFree(doitlog);
    StringFree(cmdline);
    StringFree(got);
  }
  printf("quoteprop: %lu cases, %lu failures\n", st.cases, st.failures);
  if (st.failures != 0)
    return 1;
  printf("quoteprop: OK\n");
  return 0;
}

/* Print hts_split_args(<line>) as [arg] items. FLAGS: f fold, s strip, d drop,
   or - for none. */
static int st_splitargs(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  char *line;
  char **v;
  int flags = 0, nv = 0, i;

  if (argc != 2) {
    fprintf(stderr, "usage: -#test=splitargs <flags> <line>\n");
    return 1;
  }
  flags |= strchr(argv[0], 'f') != NULL ? HTS_SPLIT_FOLD_WS : 0;
  flags |= strchr(argv[0], 's') != NULL ? HTS_SPLIT_STRIP_QUOTES : 0;
  flags |= strchr(argv[0], 'd') != NULL ? HTS_SPLIT_DROP_EMPTY : 0;
  line = strdupt(argv[1]);
  assertf(line != NULL);
  v = hts_split_args(line, &nv, flags);
  assertf(v != NULL && v[nv] == NULL);
  for (i = 0; i < nv; i++) {
    StringAddchar(out, '[');
    cat_shown(&out, hts_span_of(v[i]));
    StringAddchar(out, ']');
  }
  printf("%d:%s\n", nv, StringLength(out) != 0 ? StringBuff(out) : "");
  freet(v);
  freet(line);
  StringFree(out);
  return 0;
}

/* Print hts_split_command(<argv0>, <line>) as [arg] items, and fail when it
   changes line. */
static int st_splitcommand(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  char *line;
  char **v;
  int nv = -1, i;

  if (argc != 2) {
    fprintf(stderr, "usage: -#test=splitcommand <argv0> <line>\n");
    return 1;
  }
  line = strdupt(argv[1]);
  assertf(line != NULL);
  v = hts_split_command(argv[0], line, &nv);
  assertf(v != NULL && nv >= 1 && v[nv] == NULL);
  assertf(strcmp(line, argv[1]) == 0);
  for (i = 0; i < nv; i++) {
    StringAddchar(out, '[');
    cat_shown(&out, hts_span_of(v[i]));
    StringAddchar(out, ']');
  }
  printf("%d:%s\n", nv, StringBuff(out));
  hts_free(v);
  freet(line);
  StringFree(out);
  return 0;
}

/* Does hts_split_command("p", hts_quote_command_arg(arg)) give {"p", arg}? */
static void quotecmd_one(quote_stats *st, const char *arg) {
  char *const q = hts_quote_command_arg(arg);
  char **v;
  int nv = -1;

  assertf(q != NULL);
  v = hts_split_command("p", q, &nv);
  assertf(v != NULL);
  st->cases++;
  if (nv != 2 || strcmp(v[0], "p") != 0 || strcmp(v[1], arg) != 0)
    quote_fail(st, "hts_quote_command_arg() round trip", arg, arg,
               nv == 2 ? v[1] : "(argument count)");
  hts_free(v);
  hts_free(q);
}

/* Print hts_quote_command_arg(<arg>) as [quoted]. */
static int st_quotecommand(httrackp *opt, int argc, char **argv) {
  char *q;

  if (argc != 1) {
    fprintf(stderr, "usage: -#test=quotecommand <arg>\n");
    return 1;
  }
  q = hts_quote_command_arg(argv[0]);
  assertf(q != NULL);
  printf("[%s]\n", q);
  hts_free(q);
  return 0;
}

/* Does hts_split_command() read back the arguments hts_quote_arg() joined with
   spaces? TAB, CR and LF are dropped from the arguments first. */
static int st_splitcmdprop(httrackp *opt, int argc, char **argv) {
  quote_stats st = {0, 0};
  uint32_t seed = 2667;
  int r, nv = -1;

  assertf(hts_split_command(NULL, "a", &nv) == NULL && nv == 0);
  nv = -1;
  assertf(hts_split_command("p", NULL, &nv) == NULL && nv == 0);
  assertf(hts_quote_command_arg(NULL) == NULL);
  quotecmd_one(&st, "");
  quotecmd_one(&st, " ");
  quotecmd_one(&st, "   ");
  for (r = 0; r < 20000; r++) {
    const int n = (int) (quote_rand(&seed) % 6);
    String line = STRING_EMPTY, want = STRING_EMPTY, got = STRING_EMPTY;
    char **v;
    int i;

    StringClear(line);
    StringClear(want);
    StringClear(got);
    StringCat(want, "prog\n");
    for (i = 0; i < n; i++) {
      String arg = STRING_EMPTY, kept = STRING_EMPTY;
      size_t k;

      StringClear(arg);
      StringClear(kept);
      quote_random(&arg, &seed, 10);
      for (k = 0; k < StringLength(arg); k++) {
        const char c = StringBuff(arg)[k];

        if (c != '\t' && c != '\r' && c != '\n')
          StringAddchar(kept, c);
      }
      if (i != 0)
        StringAddchar(line, ' ');
      hts_quote_arg(&line, StringBuff(kept));
      quotecmd_one(&st, StringBuff(kept));
      StringCat(want, StringBuff(kept));
      StringAddchar(want, '\n');
      StringFree(arg);
      StringFree(kept);
    }
    v = hts_split_command("prog", StringBuff(line), &nv);
    assertf(v != NULL && v[nv] == NULL);
    cat_vector(&got, v, nv);
    hts_free(v);
    st.cases++;
    if (nv != n + 1 || strcmp(StringBuff(got), StringBuff(want)) != 0)
      quote_fail(&st, "GUI command line round trip", StringBuff(line),
                 StringBuff(want), StringBuff(got));
    StringFree(line);
    StringFree(want);
    StringFree(got);
  }
  printf("splitcmdprop: %lu cases, %lu failures\n", st.cases, st.failures);
  if (st.failures != 0)
    return 1;
  printf("splitcmdprop: OK\n");
  return 0;
}

/* Print the arguments as hts_quote_arg() writes them, space-separated. */
static int st_quotearg(httrackp *opt, int argc, char **argv) {
  String line = STRING_EMPTY, out = STRING_EMPTY;
  int i;

  for (i = 0; i < argc; i++) {
    if (i != 0)
      StringAddchar(line, ' ');
    hts_quote_arg(&line, argv[i]);
  }
  cat_shown(&out, hts_span_at(StringLength(line) != 0 ? StringBuff(line) : "",
                              StringLength(line)));
  printf("[%s]\n", StringLength(out) != 0 ? StringBuff(out) : "");
  StringFree(line);
  StringFree(out);
  return 0;
}

/* Print hts_unquote_arg(<arg>), or "missing quote". */
static int st_unquotearg(httrackp *opt, int argc, char **argv) {
  char *arg;

  if (argc != 1) {
    fprintf(stderr, "usage: -#test=unquotearg <arg>\n");
    return 1;
  }
  arg = strdupt(argv[0]);
  assertf(arg != NULL);
  if (hts_unquote_arg(arg))
    printf("[%s]\n", arg);
  else
    printf("missing quote\n");
  freet(arg);
  return 0;
}

static int st_ruleopt(httrackp *opt, int argc, char **argv) {
  if (argc != 1) {
    fprintf(stderr, "usage: -#test=ruleopt <arg>\n");
    return 1;
  }
  assertf(!hts_rule_would_be_read_as_opt(NULL));
  printf("%s\n", hts_rule_would_be_read_as_opt(argv[0]) ? "option" : "other");
  return 0;
}

/* Check how check_path() names a project after the start URL. */
static int st_projectpath(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *path, *url, *want, *url_after;
  } rows[] = {
      {"/x/#", "alice:pw@host/", "/x/host/", "alice:pw@host/"},
      {"/x/#", "http://alice:pw@host/p", "/x/http://host/p/",
       "http://alice:pw@host/p"},
      {"/x/#", "u:a#b@c@host/p#f", "/x/host/p/", "u:a#b@c@host/p"},
      {"/x/#", "user@host", "/x/host/", "user@host"},
      {"/x/#", "host/a@b#f", "/x/host/a@b/", "host/a@b"},
      {"/x/#", "u:p@host/a?>post:pw=s#f", "/x/host/a/",
       "u:p@host/a?>post:pw=s"},
      {"/x/#", "host/a?q=1?>postfile:hts-post0", "/x/host/a?q=1/",
       "host/a?q=1?>postfile:hts-post0"},
      {"/x/#", "host/a?q>post:pw", "/x/host/a?q>post:pw/", "host/a?q>post:pw"},
      {"/x/#", "host/a?&GT;post:pw", "/x/host/a/", "host/a?&GT;post:pw"},
      {"/x/#", "host/a&quest;>post:pw", "/x/host/a/", "host/a&quest;>post:pw"},
      {"/x/#", "host/a?x=1&y=2", "/x/host/a?x=1&y=2/", "host/a?x=1&y=2"},
      {"/x/#", "h:1&quest;&gt;post:a@pw=s/p", "/x/h:1/",
       "h:1&quest;&gt;post:a@pw=s/p"},
      {"/x/#", "u&p:x@host/a?>post:s", "/x/host/a/", "u&p:x@host/a?>post:s"},
      {"/x/#", "u:p@h?>post:a@b", "/x/h/", "u:p@h?>post:a@b"},
      {"/x/#", "@host/a", "/x/host/a/", "@host/a"},
      {"/x/#", "u:pw&commat;h/a", "/x/h/a/", "u:pw&commat;h/a"},
      {"/x/#", "host/a&amp;b", "/x/host/a&b/", "host/a&amp;b"},
      {"/x/#", "host/a?>POST:pw", "/x/host/a?>POST:pw/", "host/a?>POST:pw"},
      {"/x/#", "", "", ""},
      {"/x", "u:p@h", "/x/", "u:p@h"},
  };

  size_t i;
  int failures = 0;

  for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
    String s = STRING_EMPTY;
    char url[64];

    StringCopy(s, rows[i].path);
    strcpybuff(url, rows[i].url);
    (void) check_path(&s, url);
    if (strcmp(StringBuff(s) ? StringBuff(s) : "", rows[i].want) != 0 ||
        strcmp(url, rows[i].url_after) != 0) {
      printf("FAIL %s %s: [%s] [%s]\n", rows[i].path, rows[i].url,
             StringBuff(s) ? StringBuff(s) : "", url);
      failures++;
    }
    StringFree(s);
  }
  printf("projectpath: %d failure(s)\n", failures);
  return failures != 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_cmdline[] = {
    {"quotediff", "", "argument quoting against the code it replaced",
     st_quotediff},
    {"quoteprop", "", "split(quote(argv)) == argv over random argv",
     st_quoteprop},
    {"splitargs", "<flags> <line>", "split a line into arguments",
     st_splitargs},
    {"splitcommand", "<argv0> <line>", "split a GUI command line into argv",
     st_splitcommand},
    {"splitcmdprop", "", "split_command(quote(argv)) == argv over random argv",
     st_splitcmdprop},
    {"quotecommand", "<arg>", "quote one argument for hts_split_command",
     st_quotecommand},
    {"quotearg", "[arg...]", "quote arguments for a command line", st_quotearg},
    {"unquotearg", "<arg>", "strip an argument's quote pair", st_unquotearg},
    {"ruleopt", "<arg>", "is a '-' token an option or a scan rule", st_ruleopt},
    {"projectpath", "", "name an output path ending in # without the login",
     st_projectpath},
    {NULL, NULL, NULL, NULL},
};
