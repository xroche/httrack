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
/* File: htstools_selftest.c subroutines:                       */
/*       self-tests for the attribute scanner, winprofile.ini   */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

/* endtoken TAIL: what rech_endtoken() reads as the value at TAIL, which is a
   tag's bytes from just after `attr=`. An empty TAIL arrives as no argument. */
static int st_endtoken(httrackp *opt, int argc, char **argv) {
  const char *const tail = argc >= 1 ? argv[0] : "";
  const char *value = NULL;
  const int len = rech_endtoken(tail, &value);

  printf("len=%d value=[%.*s]\n", len, len, value);
  return 0;
}

/* tageqall ATTR TAG: the offset rech_tageq_all() returns for ATTR in TAG. */
static int st_tageqall(httrackp *opt, int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: -#test=tageqall ATTR TAG\n");
    return 1;
  }
  printf("pos=%d\n", rech_tageq_all(argv[1], argv[0]));
  return 0;
}

/* profilecharset DIR: which winprofile.ini files declare UTF-8. */
static int st_profilecharset(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *content;
    const char *tail; /* without content: an over-long line ending in tail */
    hts_boolean utf8;
  } cases[] = {
      {"Category=x\r\n", NULL, HTS_FALSE},
      {"Category=x\r\nCharset=UTF-8\r\n", NULL, HTS_TRUE},
      {"charset=utf8\n", NULL, HTS_TRUE},
      {"CHARSET=Utf-8\r\n", NULL, HTS_TRUE},
      {"Charset=windows-1252\r\n", NULL, HTS_FALSE},
      {"Charset=\r\n", NULL, HTS_FALSE},
      {"Charset=UTF-8X\r\n", NULL, HTS_FALSE},
      {"Charset=UTF-16\r\n", NULL, HTS_FALSE},
      {"XCharset=UTF-8\r\n", NULL, HTS_FALSE},
      {"Charset=latin1\r\nCharset=UTF-8\r\n", NULL, HTS_FALSE},
      {"Charset:UTF-8\r\n", NULL, HTS_FALSE},
      {NULL, "Charset=UTF-8\r\nCategory=gr\xFCn\r\n", HTS_FALSE},
      {NULL, "x\nCharset=UTF-8\r\n", HTS_TRUE},
  };

  char path[HTS_URLMAXSIZE];
  size_t i;

  assertf(!hts_profile_declares_utf8(argv[0])); /* a directory, not a file */
  snprintf(path, sizeof(path), "%s/winprofile.ini", argv[0]);
  assertf(!hts_profile_declares_utf8(path)); /* missing file */
  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    FILE *const fp = fopen(path, "wb");

    assertf(fp != NULL);
    if (cases[i].content != NULL) {
      assertf(fputs(cases[i].content, fp) >= 0);
    } else {
      int k;

      assertf(fputs("Footer=", fp) >= 0);
      for (k = 0; k < 1014; k++)
        assertf(fputc('a', fp) != EOF);
      assertf(fputs(cases[i].tail, fp) >= 0);
    }
    assertf(fclose(fp) == 0);
    if (hts_profile_declares_utf8(path) != cases[i].utf8) {
      fprintf(stderr, "profilecharset: case %u read as %s\n", (unsigned) i,
              cases[i].utf8 ? "legacy" : "UTF-8");
      return 1;
    }
  }
  {
    /* the longest line the reader keeps whole, 1021 bytes */
    FILE *const fp = fopen(path, "wb");
    char *categ;

    assertf(fp != NULL);
    assertf(fprintf(fp, "category=%01012d\n", 0) == 1022);
    assertf(fclose(fp) == 0);
    categ = hts_getcategory(path);
    assertf(categ != NULL && strlen(categ) == 1012);
    freet(categ);
  }
  (void) unlink(path);
  printf("profilecharset self-test OK\n");
  return 0;
}

/* getcategory FILE: print the category hts_getcategory() reads. */
static int st_getcategory(httrackp *opt, int argc, char **argv) {
  char *categ;

  categ = hts_getcategory(argv[0]);
  printf("category=[%s]\n", categ != NULL ? categ : "(none)");
  freet(categ);
  return 0;
}

/* ------------------------------------------------------------ */
/* Registry: this module's tests, in the order -#test lists them. */
/* ------------------------------------------------------------ */

/* samehost: hts_adr_same_host() over a fixed table; prints "samehost OK". */
static int st_samehost(httrackp *opt, int argc, char **argv) {
  static const struct {
    const char *a, *b;
    hts_boolean same;
  } cases[] = {
      {"127.0.0.1:8081", "127.0.0.1:8081", HTS_TRUE},
      {"127.0.0.1:8081", "127.0.0.1:8082", HTS_FALSE},
      {"127.0.0.1:8081", "127.0.0.1", HTS_FALSE},
      {"WWW.Example.COM", "www.example.com", HTS_TRUE},
      {"https://u:p@www.example.com", "www.example.com", HTS_TRUE},
      {"www.example.com", "http://www.example.com", HTS_TRUE},
      {"www.example.com", "www.example.org", HTS_FALSE},
      {"www.example.com", "example.com", HTS_FALSE},
      {"", "", HTS_FALSE},
      {"u:p@", "", HTS_FALSE},
      {"file://", "file://", HTS_TRUE},
  };

  size_t i;
  int bad = 0;

  for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    if (hts_adr_same_host(cases[i].a, cases[i].b) != cases[i].same) {
      printf("FAIL [%s] [%s]\n", cases[i].a, cases[i].b);
      bad = 1;
    }
  }
  if (!bad)
    printf("samehost OK\n");
  return bad;
}

static hts_boolean st_isdir(const char *path) {
  STRUCT_STAT st;

  return STAT(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* A call that must fail: TRUE if it did and errno stayed poisoned. */
static hts_boolean st_rmdir_refused(const char *path) {
  errno = EXDEV;
  return !hts_rmdir_empty(path) && errno == EXDEV;
}

/* rmdirempty DIR: hts_rmdir_empty() removes only an empty directory. */
static int st_rmdirempty(httrackp *opt, int argc, char **argv) {
  char empty[HTS_URLMAXSIZE], full[HTS_URLMAXSIZE], file[HTS_URLMAXSIZE],
      slash[HTS_URLMAXSIZE];
  FILE *fp;

  assertf(argc >= 1);
  assertf(hts_path_join(HTS_BUF(empty), argv[0], "empty"));
  assertf(hts_path_join(HTS_BUF(full), argv[0], "full"));
  assertf(hts_path_join(HTS_BUF(file), full, "user.txt"));
  assertf(MKDIR(empty) == 0 && MKDIR(full) == 0);
  fp = fopen(file, "wb");
  assertf(fp != NULL && fputs("keep", fp) >= 0 && fclose(fp) == 0);

  assertf(st_rmdir_refused(full));
  assertf(st_isdir(full) && fexist(file));
  assertf(st_rmdir_refused(file));
  assertf(fexist(file));
  assertf(hts_buf_try_cpy(HTS_BUF(slash), empty) &&
          hts_buf_try_cat(HTS_BUF(slash), "/"));
  assertf(st_rmdir_refused(slash));
  assertf(st_isdir(empty));
  assertf(hts_rmdir_empty(empty));
  assertf(!st_isdir(empty));
  printf("rmdirempty OK\n");
  return 0;
}

const struct selftest_entry selftests_tools[] = {
    {"endtoken", "[tag bytes after attr=]", "value rech_endtoken() reads",
     st_endtoken},
    {"tageqall", "<attr> <tag bytes>",
     "offset rech_tageq_all() returns past attr=", st_tageqall},
    {"profilecharset", "<dir>",
     "which winprofile.ini files declare Charset=UTF-8", st_profilecharset},
    {"getcategory", "<file>", "the category hts_getcategory() reads",
     st_getcategory},
    {"samehost", "", "hts_adr_same_host() over its table", st_samehost},
    {"rmdirempty", "<dir>", "hts_rmdir_empty() removes only an empty directory",
     st_rmdirempty},
    {NULL, NULL, NULL, NULL},
};
