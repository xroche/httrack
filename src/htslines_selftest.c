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
/* File: htslines_selftest.c subroutines:                       */
/*       self-tests for the config-file line readers            */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"
#include "htslines.h"
#include "htsshared.h"

/* The legacy readers write a byte past max at max == 1, hence the slack.
   ST_LINE_BIG holds any line of the corpus, joined or not. */
enum {
  ST_LINE_SLACK = 16,
  ST_LINE_MAXCAP = 64,
  ST_LINE_BIG = 128,
  ST_LINE_MAXREADS = 128
};

/* "\n", "\r", "\t", "\f", "\v", "\0" and "\\" in arg, into buf. */
static size_t st_lines_decode(const char *arg, hts_buf buf) {
  static const char from[] = "nrtfv0";
  static const char to[] = "\n\r\t\f\v\0";
  size_t n = 0;

  while (*arg != '\0' && n + 1 < buf.size) {
    char c = *arg++;

    if (c == '\\' && *arg != '\0') {
      const char *const e = strchr(from, *arg);

      c = e != NULL ? to[e - from] : *arg;
      arg++;
    }
    buf.p[n++] = c;
  }
  buf.p[n] = '\0';
  return n;
}

/* "t" for HTS_LINE_DROP_TAB, "f" for HTS_LINE_DROP_FF, "n" for
   HTS_LINE_DROP_NUL, "-" for none. */
static int st_lines_flags(const char *arg) {
  return (strchr(arg, 't') != NULL ? HTS_LINE_DROP_TAB : 0) |
         (strchr(arg, 'f') != NULL ? HTS_LINE_DROP_FF : 0) |
         (strchr(arg, 'n') != NULL ? HTS_LINE_DROP_NUL : 0);
}

static FILE *st_lines_file(hts_span data) {
  FILE *const fp = tmpfile();

  assertf(fp != NULL);
  assertf(fwrite(data.p, 1, data.len, fp) == data.len);
  rewind(fp);
  return fp;
}

/* readline CAP FLAGS TEXT [cpp|alloc|linput|shared]: every line a caller's
   feof() loop gets, as [line], or "!" for a cut one. alloc keeps CAP bytes and
   shows them. linput ignores FLAGS, shared reads "n" as HTS_LINPUT_SKIP_NUL and
   "d" as HTS_LINPUT_DROP_TAIL, and both check their length return. */
static int st_readline(httrackp *opt, int argc, char **argv) {
  char data[4096];
  char line[ST_LINE_MAXCAP + ST_LINE_SLACK];
  const int cap = argc >= 2 ? atoi(argv[0]) : 0;
  /* an empty TEXT reaches us as no argument at all */
  const char *const text = argc >= 3 ? argv[2] : "";
  const hts_boolean cpp = argc >= 4 && strcmp(argv[3], "cpp") == 0;
  const hts_boolean alloc = argc >= 4 && strcmp(argv[3], "alloc") == 0;
  const hts_boolean lin = argc >= 4 && strcmp(argv[3], "linput") == 0;
  const hts_boolean shared = argc >= 4 && strcmp(argv[3], "shared") == 0;
  int reads = 0;
  FILE *fp;

  if (cap < 1 || cap > ST_LINE_MAXCAP) {
    fprintf(stderr, "readline: needs CAP (1..%d) FLAGS TEXT [cpp|alloc]\n",
            ST_LINE_MAXCAP);
    return 1;
  }
  fp = st_lines_file(hts_span_at(data, st_lines_decode(text, HTS_BUF(data))));
  while (!feof(fp)) {
    const int flags = st_lines_flags(argv[1]);
    hts_boolean cut;
    size_t n = (size_t) cap;

    /* a reader that never advances would loop here forever */
    assertf(++reads <= ST_LINE_MAXREADS);

    if (alloc) {
      String sline = STRING_EMPTY;

      cut = hts_readline_alloc(fp, &sline, (size_t) cap, flags);
      printf("%s[", cut ? "!" : "");
      st_print_escaped(hts_span_at(StringBuff(sline), StringLength(sline)));
      printf("]");
      StringFree(sline);
      continue;
    }
    memset(line, '#', sizeof(line));
    if (cpp) {
      cut = hts_readline_cpp(fp, hts_buf_at(line, (size_t) cap), flags);
      n = strlen(line);
    } else if (lin || shared) {
      const int sflags =
          (strchr(argv[1], 'n') != NULL ? HTS_LINPUT_SKIP_NUL : 0) |
          (strchr(argv[1], 'd') != NULL ? HTS_LINPUT_DROP_TAIL : 0);
      const int len =
          lin ? linput(fp, hts_buf_at(line, (size_t) cap))
              : hts_shared_linput(fp, hts_buf_at(line, (size_t) cap), sflags);

      assertf(len >= 0 && len < cap && line[len] == '\0');
      cut = HTS_FALSE;
      n = (size_t) len;
    } else {
      cut = hts_readline(fp, hts_buf_at(line, (size_t) cap), flags);
      /* the terminator is the last NUL, as a kept NUL is data */
      while (n > 0 && line[n - 1] != '\0')
        n--;
      assertf(n > 0);
      n--;
    }
    /* nothing written past the capacity */
    assertf(line[cap] == '#');
    if (cut) {
      printf("!");
    } else {
      printf("[");
      st_print_escaped(hts_span_at(line, n));
      printf("]");
    }
  }
  printf("\n");
  fclose(fp);
  return 0;
}

/* ------------------------------------------------------------ */
/* Frozen copies of the old readers, for the differential.      */
/* ------------------------------------------------------------ */

/* Set when a legacy read stopped for want of room, not at the line's end. */
static hts_boolean st_legacy_full;

/* Copies the removed readers: the old htslib.c linput() (TAB and FF),
   rawlinput() (none) and htsserver.h linput() (both). */
static int legacy_linput(FILE *fp, hts_buf b, int flags) {
  char *const s = b.p;
  const int max = (int) b.size;
  int c;
  int j = 0;

  do {
    c = fgetc(fp);
    if (c != EOF) {
      switch (c) {
      case 13:
        break;
      case 10:
        c = -1;
        break;
      default:
        if (!(((flags & HTS_LINE_DROP_TAB) != 0 && c == 9) ||
              ((flags & HTS_LINE_DROP_FF) != 0 && c == 12) ||
              ((flags & HTS_LINE_DROP_NUL) != 0 && c == 0)))
          s[j++] = (char) c;
        break;
      }
    }
  } while ((c != -1) && (c != EOF) && (j < (max - 1)));
  if (c != -1 && c != EOF)
    st_legacy_full = HTS_TRUE;
  s[j] = '\0';
  return j;
}

/* htsserver.h's linput_trim(). */
static int legacy_srv_linput_trim(FILE *fp, hts_buf b) {
  char *const s = b.p;
  const int max = (int) b.size;
  int rlen = 0;
  char *ls = (char *) malloct(max + 1);

  s[0] = '\0';
  if (ls) {
    char *a;

    rlen =
        legacy_linput(fp, hts_buf_at(ls, (size_t) max),
                      HTS_LINE_DROP_TAB | HTS_LINE_DROP_FF | HTS_LINE_DROP_NUL);
    if (rlen) {
      while ((rlen > 0) && is_realspace(ls[hts_max_int(rlen - 1, 0)]))
        ls[--rlen] = '\0';
      a = ls;
      while ((rlen > 0) && ((*a == ' ') || (*a == '\t'))) {
        a++;
        rlen--;
      }
      if (rlen > 0) {
        memcpy(s, a, rlen);
        s[rlen] = '\0';
      }
    }
    freet(ls);
  }
  return rlen;
}

/* htsserver.h's linput_cpp(), the lang catalog reader. */
static int legacy_srv_linput_cpp(FILE *fp, hts_buf b) {
  char *const s = b.p;
  const int max = (int) b.size;
  int rlen = 0;

  s[0] = '\0';
  do {
    int ret;

    if (rlen > 0)
      if (s[rlen - 1] == '\\')
        s[--rlen] = '\0';
    ret = legacy_srv_linput_trim(fp, hts_buf_skip(b, (size_t) rlen));
    if (ret > 0)
      rlen += ret;
  } while ((s[hts_max_int(rlen - 1, 0)] == '\\') && (rlen < max));
  return rlen;
}

/* ------------------------------------------------------------ */
/* Differential and cap independence.                           */
/* ------------------------------------------------------------ */

enum { ST_NREADERS = 4, ST_CPP = 3 };

static const char *const st_reader_names[ST_NREADERS] = {
    "linput", "rawlinput", "srv-linput", "srv-cpp"};

static const int st_reader_flags[ST_NREADERS] = {
    HTS_LINE_DROP_TAB | HTS_LINE_DROP_FF, 0,
    HTS_LINE_DROP_TAB | HTS_LINE_DROP_FF | HTS_LINE_DROP_NUL,
    HTS_LINE_DROP_TAB | HTS_LINE_DROP_FF | HTS_LINE_DROP_NUL};

/* One read by reader r, old or new, into s. Returns the offset after. */
static long st_read(FILE *fp, int r, hts_buf s, hts_boolean legacy,
                    hts_boolean *cut) {
  *cut = HTS_FALSE;
  if (legacy && r == ST_CPP)
    (void) legacy_srv_linput_cpp(fp, s);
  else if (legacy)
    (void) legacy_linput(fp, s, st_reader_flags[r]);
  else if (r == ST_CPP)
    *cut = hts_readline_cpp(fp, s, st_reader_flags[r]);
  else
    *cut = hts_readline(fp, s, st_reader_flags[r]);
  return ftell(fp);
}

struct st_diff_counts {
  unsigned cases, fit, other, failures;
};

static void st_diff_fail(struct st_diff_counts *k, const char *why, int r,
                         size_t cap, hts_span data) {
  if (++k->failures <= 5) {
    printf("linediff: %s, %s cap %d input [", why, st_reader_names[r],
           (int) cap);
    st_print_escaped(data);
    printf("]\n");
  }
}

/* Walk data with reader r at cap, as a feof() loop does, into ends[]. Each
   line the old reader read without running out of room must come back
   identical. Returns the number of reads. */
static size_t st_walk(FILE *fp, int r, size_t cap, long *ends,
                      struct st_diff_counts *k, hts_span data) {
  char s[ST_LINE_BIG + ST_LINE_SLACK];
  char old[ST_LINE_BIG + ST_LINE_SLACK];
  size_t n = 0;
  hts_boolean eof = HTS_FALSE;

  rewind(fp);
  while (!eof && n < ST_LINE_MAXREADS) {
    const long start = ftell(fp);
    hts_boolean cut, unused;
    long old_end;

    memset(s, '#', sizeof(s));
    ends[n++] = st_read(fp, r, hts_buf_at(s, cap), HTS_FALSE, &cut);
    assertf(s[cap] == '#');
    eof = feof(fp) ? HTS_TRUE : HTS_FALSE;
    fseek(fp, start, SEEK_SET);
    st_legacy_full = HTS_FALSE;
    old_end = st_read(fp, r, hts_buf_at(old, cap), HTS_TRUE, &unused);
    if (st_legacy_full) {
      k->other++;
    } else {
      k->fit++;
      if (cut || old_end != ends[n - 1] || strcmp(s, old) != 0)
        st_diff_fail(k, "differs from legacy on a line that fits", r, cap,
                     data);
    }
    fseek(fp, ends[n - 1], SEEK_SET);
  }
  return n;
}

/* Against the old readers line by line, and the same line boundaries at every
   cap: only a line's content and its cut flag may depend on the cap. */
static void st_diff_one(hts_span data, struct st_diff_counts *k) {
  FILE *const fp = st_lines_file(data);
  int r;

  for (r = 0; r < ST_NREADERS; r++) {
    long big[ST_LINE_MAXREADS];
    const size_t nbig = st_walk(fp, r, ST_LINE_BIG, big, k, data);
    size_t cap;

    for (cap = 1; cap <= 24; cap++) {
      long ends[ST_LINE_MAXREADS];
      const size_t n = st_walk(fp, r, cap, ends, k, data);

      k->cases++;
      if (n != nbig || memcmp(ends, big, n * sizeof(ends[0])) != 0)
        st_diff_fail(k, "line boundaries depend on the cap", r, cap, data);
    }
  }
  fclose(fp);
}

/* The new readers against the old ones, on a hand corpus and a seeded random
   one. */
static int st_linediff(httrackp *opt, int argc, char **argv) {
  static const char *const corpus[] = {
      "",
      "\n",
      "a",
      "ab\r\ncd\r\n",
      "a\n\nb",
      "a\tb\fc",
      "a\\\nb\n",
      "a\\\\\n\nb",
      "abcdef\\\\\n\nghi\njk",
      "  a  \\\n  b \n",
      "\\",
      "a \\ \nb",
      "abcd   \n",
      "abcdefghijklmnopqrstuvwxyz\nnext",
      "\t\t\tab\n",
      "\va\\\v\nb\f\n",
      "a\\\nb\\\nc\\\nd\\\ne\\\nf\nz",
  };
  static const char alphabet[] = "ab \t\r\n\\\f\v";
  struct st_diff_counts k = {0, 0, 0, 0};
  uint32_t seed = 1551;
  size_t i;
  int n;

  for (i = 0; i < sizeof(corpus) / sizeof(corpus[0]); i++)
    st_diff_one(hts_span_of(corpus[i]), &k);
  /* NUL is data too, and the one byte only some readers drop */
  st_diff_one(hts_span_at("a\0b\nc", 5), &k);
  for (n = 0; n < 400; n++) {
    char data[96];
    size_t len;

    seed = seed * 1103515245u + 12345u;
    len = (seed >> 16) % sizeof(data);
    for (i = 0; i < len; i++) {
      seed = seed * 1103515245u + 12345u;
      /* one byte in ten a NUL, the rest from the alphabet */
      data[i] = (seed >> 16) % 10 == 0
                    ? '\0'
                    : alphabet[(seed >> 20) % (sizeof(alphabet) - 1)];
    }
    st_diff_one(hts_span_at(data, len), &k);
  }
  printf("linediff: %u cases, %u lines fit, %u do not, %u failures\n", k.cases,
         k.fit, k.other, k.failures);
  printf("linediff: %s\n", k.failures == 0 ? "OK" : "FAIL");
  return k.failures == 0 ? 0 : 1;
}

#ifndef _WIN32
/* Write text into dir/name, hard-linked as name.old to keep the inode. */
static hts_boolean st_linked_file(const char *dir, const char *name,
                                  const char *text, char *path, size_t size) {
  char old[HTS_URLMAXSIZE * 2 + 8];
  FILE *fp;

  snprintf(path, size, "%s/%s", dir, name);
  snprintf(old, sizeof(old), "%s.old", path);
  (void) unlink(path);
  (void) unlink(old);
  fp = FOPEN(path, "wb");
  return fp != NULL && fputs(text, fp) != EOF && fclose(fp) == 0 &&
         link(path, old) == 0;
}

/* Does path hold exactly text? */
static hts_boolean st_holds(const char *path, const char *text) {
  char data[64];
  FILE *const fp = FOPEN(path, "rb");
  const size_t n = fp != NULL ? fread(data, 1, sizeof(data), fp) : 0;

  if (fp != NULL)
    fclose(fp);
  return n == strlen(text) && memcmp(data, text, n) == 0;
}

/* Open dir/name, holding "old" at mode perm, as if owner were us: it must be
   replaced by a new file, or refused, with dir read-only, and left intact. */
static int st_fopen_case(const char *dir, const char *name, mode_t perm,
                         uid_t owner, hts_boolean refused) {
  char path[HTS_URLMAXSIZE * 2];
  struct stat st, before;
  hts_boolean ok;
  FILE *fp;

  if (!st_linked_file(dir, name, "old", path, sizeof(path)) ||
      chmod(path, perm) != 0 || stat(path, &before) != 0 ||
      (refused && chmod(dir, 0500) != 0)) {
    printf("fopen-private: cannot write %s\n", path);
    return 1;
  }
  errno = 0;
  fp = hts_fopen_private_as(path, "wb", HTS_FALSE, owner);
  if (refused) {
    ok = fp == NULL && errno == EACCES && st_holds(path, "old");
    (void) chmod(dir, 0700);
  } else {
    ok = fp != NULL && fstat(fileno(fp), &st) == 0 && st.st_size == 0 &&
         (st.st_mode & 0777) == 0600 && st.st_ino != before.st_ino;
    strcatbuff(path, ".old");
    ok = ok && st_holds(path, "old");
  }
  if (fp != NULL)
    fclose(fp);
  if (!ok)
    printf("fopen-private: %s was not %s\n", name,
           refused ? "refused" : "replaced");
  return ok ? 0 : 1;
}

/* What hts_fopen_private_as() does with each kind of existing name. */
static int st_fopen_foreign(const char *dir) {
  const uid_t me = geteuid();
  char sub[HTS_URLMAXSIZE * 2];
  struct stat before, st;
  int failures = 0;
  FILE *fp;

  /* a reader that opened it earlier would see the secret */
  failures += st_fopen_case(dir, "mine", 0600, me, HTS_FALSE);
  failures += st_fopen_case(dir, "loose", 0644, me, HTS_FALSE);
  failures += st_fopen_case(dir, "readonly", 0400, me, HTS_FALSE);

  /* root may unlink in a read-only folder */
  snprintf(sub, sizeof(sub), "%s/locked", dir);
  (void) mkdir(sub, 0700);
  if (me == 0) {
    printf("fopen-private: locked-folder case skipped as root\n");
  } else {
    failures += st_fopen_case(sub, "mine", 0600, me, HTS_TRUE);
  }

  /* a pipe with a reader: used if ours and owner-only, else refused */
  {
    static const struct {
      mode_t perm;
      hts_boolean foreign, used;
    } pipes[] = {{0600, HTS_FALSE, HTS_TRUE},
                 {0644, HTS_FALSE, HTS_FALSE},
                 {0600, HTS_TRUE, HTS_FALSE}};

    size_t i;

    snprintf(sub, sizeof(sub), "%s/fifo", dir);
    for (i = 0; i < sizeof(pipes) / sizeof(pipes[0]); i++) {
      int rd;
      hts_boolean ok;

      (void) unlink(sub);
      if (mkfifo(sub, 0600) != 0 || chmod(sub, pipes[i].perm) != 0 ||
          (rd = open(sub, O_RDONLY | O_NONBLOCK)) == -1) {
        printf("fopen-private: pipe case skipped\n");
        break;
      }
      /* root owns its own pipes, so as root give the pipe away instead */
      if (pipes[i].foreign && me == 0 && chown(sub, 1, (gid_t) -1) != 0) {
        printf("fopen-private: foreign pipe case skipped\n");
        close(rd);
        continue;
      }
      errno = 0;
      fp = hts_fopen_private_as(sub, "wb", HTS_FALSE,
                                pipes[i].foreign && me != 0 ? me + 1 : me);
      ok = pipes[i].used
               ? fp != NULL && (fcntl(fileno(fp), F_GETFL) & O_NONBLOCK) == 0
               : fp == NULL && errno == EPERM && lstat(sub, &st) == 0 &&
                     S_ISFIFO(st.st_mode);
      if (!ok) {
        printf("fopen-private: pipe %zu was wrongly %s\n", i,
               fp != NULL ? "used" : "refused");
        failures++;
      }
      if (fp != NULL)
        fclose(fp);
      close(rd);
    }
  }

  /* a pipe with no reader fails at once */
  snprintf(sub, sizeof(sub), "%s/fifo", dir);
  (void) unlink(sub);
  if (mkfifo(sub, 0600) != 0) {
    printf("fopen-private: lone pipe case skipped\n");
  } else {
    errno = 0;
    fp = hts_fopen_private_as(sub, "wb", HTS_FALSE, me);
    if (fp != NULL || errno != ENXIO) {
      printf("fopen-private: a pipe with no reader was not refused\n");
      failures++;
      if (fp != NULL)
        fclose(fp);
    }
  }

  /* a link is refused, and left alone with its target */
  snprintf(sub, sizeof(sub), "%s/link", dir);
  (void) unlink(sub);
  if (symlink("mine.old", sub) != 0) {
    printf("fopen-private: link case skipped\n");
  } else {
    fp = hts_fopen_private_as(sub, "wb", HTS_FALSE, me);
    if (fp != NULL || lstat(sub, &st) != 0 || !S_ISLNK(st.st_mode) ||
        !st_holds(sub, "old")) {
      printf("fopen-private: a link was not refused\n");
      failures++;
    }
    if (fp != NULL)
      fclose(fp);
  }

  /* a device that is not a terminal is a sink, whoever owns it. As root, a
     bug would turn /dev/null into a file. */
  if (me == 0 || stat("/dev/null", &before) != 0) {
    printf("fopen-private: device case skipped\n");
  } else {
    fp = hts_fopen_private_as("/dev/null", "wb", HTS_FALSE, me + 1);
    if (fp == NULL || stat("/dev/null", &st) != 0 ||
        st.st_mode != before.st_mode) {
      printf("fopen-private: /dev/null was refused or changed\n");
      failures++;
    }
    if (fp != NULL)
      fclose(fp);
  }
  return failures;
}
#endif

/* hts_fopen_private() under umask 022: fstat() right after the open, before any
   write, so a file made private only once written fails too. Arg: a directory.
 */
static int st_fopen_private(httrackp *opt, int argc, char **argv) {
  char path[HTS_URLMAXSIZE * 2];
  char data[8];
  int failures = 0;
  FILE *fp;
  size_t i;
  static const char *const refused[] = {"a", "ab", "r", "r+", "w+", "wb+"};

  if (argc < 1) {
    printf("usage: -#test=fopen-private <dir>\n");
    return 1;
  }
  snprintf(path, sizeof(path), "%s/kept", argv[0]);
  fp = FOPEN(path, "wb");
  if (fp == NULL || fputs("kept", fp) == EOF || fclose(fp) != 0) {
    printf("fopen-private: cannot write %s\n", path);
    return 1;
  }
  for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
    errno = 0;
    fp = hts_fopen_private(path, refused[i]);
    if (fp != NULL || errno != EINVAL) {
      printf("fopen-private: mode \"%s\" was not refused\n", refused[i]);
      failures++;
      if (fp != NULL)
        fclose(fp);
    }
  }
  fp = FOPEN(path, "rb");
  if (fp == NULL || fread(data, 1, sizeof(data), fp) != 4 ||
      memcmp(data, "kept", 4) != 0) {
    printf("fopen-private: a refused mode changed the file\n");
    failures++;
  }
  if (fp != NULL)
    fclose(fp);
#ifndef _WIN32
  {
    const mode_t old = umask(022);
    static const char *const names[] = {"fresh", "kept"};

    /* "kept" is 0644 from older runs and must come back 0600 and empty */
    snprintf(path, sizeof(path), "%s/kept", argv[0]);
    (void) chmod(path, 0644);
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
      struct stat st;

      snprintf(path, sizeof(path), "%s/%s", argv[0], names[i]);
      fp = hts_fopen_private(path, i == 0 ? "w" : "wb");
      if (fp == NULL || fstat(fileno(fp), &st) != 0) {
        printf("fopen-private: cannot open %s\n", names[i]);
        failures++;
      } else if ((st.st_mode & 0777) != 0600 || st.st_size != 0) {
        printf("fopen-private: %s is mode %03o size %d before any write\n",
               names[i], (unsigned) (st.st_mode & 0777), (int) st.st_size);
        failures++;
      }
      if (fp != NULL)
        fclose(fp);
    }
    /* _new: a fresh file is 0600, an existing file or a link is refused
     * (O_EXCL) */
    {
      char lnk[HTS_URLMAXSIZE * 2];
      struct stat st;

      snprintf(path, sizeof(path), "%s/newfile", argv[0]);
      snprintf(lnk, sizeof(lnk), "%s/newlink", argv[0]);
      (void) unlink(path);
      (void) unlink(lnk);
      fp = hts_fopen_private_new(path, "wb");
      if (fp == NULL || fstat(fileno(fp), &st) != 0 ||
          (st.st_mode & 0777) != 0600) {
        printf("fopen-private: _new did not make a 0600 file\n");
        failures++;
      }
      if (fp != NULL)
        fclose(fp);
      fp = hts_fopen_private_new(path, "wb");
      if (fp != NULL) {
        printf("fopen-private: _new reopened an existing file\n");
        failures++;
        fclose(fp);
      }
      if (symlink("kept", lnk) != 0 ||
          (fp = hts_fopen_private_new(lnk, "wb")) != NULL) {
        printf("fopen-private: _new did not refuse a link\n");
        failures++;
        if (fp != NULL)
          fclose(fp);
      }
      (void) unlink(path);
      (void) unlink(lnk);
    }
    failures += st_fopen_foreign(argv[0]);
    (void) umask(old);
  }
#endif
  printf("fopen-private: %s\n", failures == 0 ? "OK" : "FAIL");
  return failures == 0 ? 0 : 1;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

const struct selftest_entry selftests_lines[] = {
    {"readline", "<cap> <t|n|tn|-> [text] [cpp|alloc|linput|shared]",
     "config-file line reader: [line] per read, ! when cut", st_readline},
    {"linediff", "", "line readers against the legacy ones they replaced",
     st_linediff},
    {"fopen-private", "<dir>",
     "owner-only opener: 0600 before the first write, append refused",
     st_fopen_private},
    {NULL, NULL, NULL, NULL},
};
