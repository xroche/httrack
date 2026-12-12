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
/* File: htsmanifest_selftest.c subroutines:                    */
/*       self-tests for the --manifest lines                    */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htsmanifest.h"

/* -#test=manifest-line: print the lines of a page, an error, a redirect and a
   copy kept after an error. */
static int st_manifest_line(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  hts_manifest_entry e;

  memset(&e, 0, sizeof(e));
  e.url = "https://example.com/a \"b\".html";
  e.status = 200;
  e.path = "example.com/a \"b\".html";
  e.size = 1234;
  e.mime = "text/html";
  e.sha256 = "00ff";
  e.title = "T\xc3\xa9st\t\x01";
  e.unchanged = HTS_TRUE;
  e.referrer = "https://example.com/";
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  memset(&e, 0, sizeof(e));
  e.url = "http://example.com/missing";
  e.status = 404;
  e.mime = "text/html";
  e.error = "Not Found";
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  memset(&e, 0, sizeof(e));
  e.url = "http://example.com/old";
  e.status = 301;
  e.size = 99; /* no path: left out */
  e.error = "Moved Permanently";
  e.location = "http://example.com/new";
  e.time = 86400;
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  memset(&e, 0, sizeof(e));
  e.url = "http://example.com/gone";
  e.status = 404;
  e.path = "example.com/gone";
  e.size = 7;
  e.kept = HTS_TRUE;
  e.error = "Not Found";
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  StringFree(out);
  return 0;
}

/* -#test=manifest-left: print the lines of a file cut short, a copy kept after
   a dropped connection, and a page taken from the cache. */
static int st_manifest_left(httrackp *opt, int argc, char **argv) {
  String out = STRING_EMPTY;
  hts_manifest_entry e;

  memset(&e, 0, sizeof(e));
  e.url = "http://example.com/big.bin";
  e.status = -1;
  e.path = "example.com/big.bin";
  e.size = 100;
  e.partial = HTS_TRUE;
  e.error = "Mirror Size Limit";
  e.error_code = hts_manifest_error_code(e.status, e.error, HTS_FALSE);
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  memset(&e, 0, sizeof(e));
  e.url = "http://example.com/data.bin";
  e.status = -4;
  e.path = "example.com/data.bin";
  e.size = 7;
  e.kept = HTS_TRUE;
  e.error = "Interrupted transfer";
  e.error_code = hts_manifest_error_code(e.status, e.error, HTS_FALSE);
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  memset(&e, 0, sizeof(e));
  e.url = "http://example.com/page.html";
  e.status = 200;
  e.path = "example.com/page.html";
  e.size = 3;
  e.cached = HTS_TRUE;
  hts_manifest_line(&e, &out);
  fputs(StringBuff(out), stdout);

  StringFree(out);
  return 0;
}

/* -#test=manifest-error-code <status> <message> [cancelled]: print the
   error_code token, or (none). */
static int st_manifest_error_code(httrackp *opt, int argc, char **argv) {
  const char *code;

  if (argc < 2 || argc > 3) {
    fprintf(stderr,
            "manifest-error-code: takes <status> <message> [cancelled]\n");
    return 1;
  }
  code = hts_manifest_error_code(atoi(argv[0]), argv[1],
                                 argc == 3 ? HTS_TRUE : HTS_FALSE);
  printf("%s\n", code != NULL ? code : "(none)");
  return 0;
}

/* -#test=manifest-title <file> [charset]: print the title of an HTML file. */
static int st_manifest_title(httrackp *opt, int argc, char **argv) {
  char title[2048];
  char *page;
  size_t n = 0;
  FILE *fp;

  if (argc < 1 || argc > 2) {
    fprintf(stderr, "manifest-title: takes <file> [charset]\n");
    return 1;
  }
  fp = fopen(argv[0], "rb");
  if (fp == NULL) {
    fprintf(stderr, "manifest-title: cannot read %s\n", argv[0]);
    return 1;
  }
  page = malloct(1 << 20);
  n = fread(page, 1, 1 << 20, fp);
  fclose(fp);
  hts_manifest_title(hts_span_at(page, n), argc == 2 ? argv[1] : NULL,
                     HTS_BUF(title));
  printf("[%s]\n", title);
  freet(page);
  return 0;
}

const struct selftest_entry selftests_manifest[] = {
    {"manifest-line", "", "--manifest JSON lines for fixed entries",
     st_manifest_line},
    {"manifest-title", "<file> [charset]", "title of an HTML file, as UTF-8",
     st_manifest_title},
    {"manifest-left", "", "--manifest lines for files a failure left",
     st_manifest_left},
    {"manifest-error-code", "<status> <message> [cancelled]",
     "--manifest error_code of a failure", st_manifest_error_code},
    {NULL, NULL, NULL, NULL},
};
