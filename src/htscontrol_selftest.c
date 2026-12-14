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
/* File: htscontrol_selftest.c subroutines:                     */
/*       self-tests for the --control reader and requests       */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htscontrol.h"

/* Print req as its error reply fields, or as "ok <verb> ...". */
static void print_request(const hts_control_request *req) {
  static const char *const verbs[] = {"pause", "resume", "stop", "status"};
  String fields = STRING_EMPTY;

  if (req->error != HTS_CONTROL_OK) {
    hts_control_reply_error(req, &fields);
    printf("%s\n", StringBuff(fields));
  } else {
    printf("ok %s keep_resume=%d id=%s\n", verbs[req->verb],
           req->keep_resume ? 1 : 0, StringBuff(req->id));
  }
  StringFree(fields);
}

/* -#test=control-json <line>...: parse each line as a command. */
static int st_control_json(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++) {
    hts_control_request req;

    hts_control_parse(hts_span_of(argv[i]), &req);
    print_request(&req);
    hts_control_request_free(&req);
  }
  return 0;
}

/* hts_control_line_fn: print the line's length and what it parses to. */
static void st_control_line(void *arg, hts_span line, hts_boolean too_long) {
  hts_control_request req;

  (void) arg;
  if (too_long) {
    printf("too_long\n");
    return;
  }
  printf("line %d: ", (int) line.len);
  hts_control_parse(line, &req);
  print_request(&req);
  hts_control_request_free(&req);
}

/* Append n bytes at p to the file. */
static hts_boolean st_append(const char *file, const char *p, size_t n) {
  FILE *const fp = FOPEN(file, "ab");
  hts_boolean ok;

  if (fp == NULL)
    return HTS_FALSE;
  ok = fwrite(p, 1, n, fp) == n ? HTS_TRUE : HTS_FALSE;
  return fclose(fp) == 0 && ok;
}

/* Cut the file to its first n bytes. */
static hts_boolean st_truncate(const char *file, size_t n) {
  LLint size = 0;
  char *all = readfile2_utf8(file, &size);
  FILE *fp;
  hts_boolean ok;

  if (all == NULL || (LLint) n > size) {
    freet(all);
    return HTS_FALSE;
  }
  fp = FOPEN(file, "wb");
  ok = fp != NULL && fwrite(all, 1, n, fp) == n ? HTS_TRUE : HTS_FALSE;
  if (fp != NULL && fclose(fp) != 0)
    ok = HTS_FALSE;
  freet(all);
  return ok;
}

/* -#test=control-file <file> <op>...: drive a reader over file, which starts
   empty. Ops: line:TEXT (TEXT and \n), crlf:TEXT (TEXT and \r\n), part:TEXT
   (no line end), fill:N (N x bytes), nul (a NUL byte), trunc:N (keep N bytes),
   skip (start reading at the current end), poll. */
static int st_control_file(httrackp *opt, int argc, char **argv) {
  hts_control_reader r;
  const char *file;
  int i;

  if (argc < 1) {
    fprintf(stderr, "control-file: takes <file> <op>...\n");
    return 1;
  }
  file = argv[0];
  memset(&r, 0, sizeof(r));
  (void) !UNLINK(file); /* a leftover from an earlier run */
  for (i = 1; i < argc; i++) {
    const char *const op = argv[i];
    const char *const arg = strchr(op, ':') != NULL ? strchr(op, ':') + 1 : "";
    hts_boolean ok = HTS_TRUE;

    if (strncmp(op, "line:", 5) == 0) {
      ok = st_append(file, arg, strlen(arg)) && st_append(file, "\n", 1);
    } else if (strncmp(op, "crlf:", 5) == 0) {
      ok = st_append(file, arg, strlen(arg)) && st_append(file, "\r\n", 2);
    } else if (strncmp(op, "part:", 5) == 0) {
      ok = st_append(file, arg, strlen(arg));
    } else if (strncmp(op, "fill:", 5) == 0) {
      const size_t n = (size_t) strtoul(arg, NULL, 10);
      char *x = malloct(n + 1);

      memset(x, 'x', n);
      ok = st_append(file, x, n);
      freet(x);
    } else if (strcmp(op, "nul") == 0) {
      ok = st_append(file, "", 1);
    } else if (strncmp(op, "trunc:", 6) == 0) {
      ok = st_truncate(file, (size_t) strtoul(arg, NULL, 10));
    } else if (strcmp(op, "skip") == 0) {
      r.offset = hts_max_i64(0, fsize_utf8(file));
    } else if (strcmp(op, "poll") == 0) {
      switch (hts_control_reader_poll(&r, file, st_control_line, NULL)) {
      case HTS_CONTROL_POLL_OK:
        break;
      case HTS_CONTROL_POLL_SHRUNK:
        printf("shrunk to " LLintP "\n", r.offset);
        break;
      case HTS_CONTROL_POLL_FAILED:
        printf("failed\n");
        break;
      }
    } else {
      fprintf(stderr, "control-file: unknown op %s\n", op);
      ok = HTS_FALSE;
    }
    if (!ok) {
      hts_control_reader_free(&r);
      return 1;
    }
  }
  printf("offset " LLintP "\n", r.offset);
  hts_control_reader_free(&r);
  (void) !UNLINK(file);
  return 0;
}

const struct selftest_entry selftests_control[] = {
    {"control-json", "<line>...",
     "parse each line as a --control command and print the outcome",
     st_control_json},
    {"control-file", "<file> <op>...",
     "drive the --control line reader over a file the ops write",
     st_control_file},
    {NULL, NULL, NULL, NULL}};
