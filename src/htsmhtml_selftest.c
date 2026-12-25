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
/* File: htsmhtml_selftest.c subroutines:                       */
/*       self-tests for the -%M index.mht writer                */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

/* -#test=mhtboundary <dir>: archives begun in the same second must not share a
   boundary, since a page that can guess it can forge the parts after it. */
static int st_mhtboundary(httrackp *opt, int argc, char **argv) {
  enum { ARCHIVES = 8, BOUNDARY_MAX = 70 /* RFC 2046 */ };

  static const char body[] = "<html><body>page</body></html>\n";
  char BIGSTK root[HTS_URLMAXSIZE];
  char BIGSTK page[HTS_URLMAXSIZE * 2];
  char BIGSTK mht[HTS_URLMAXSIZE * 2];
  char seen[ARCHIVES][BOUNDARY_MAX + 1];
  int err = 0;
  int i, j;

  (void) opt;
  (void) argc;
  assertf(hts_fpath_join(HTS_BUF(root), argv[0], "mht/"));
  assertf(st_mkdir_at(root, strlen(root), "mhtboundary"));
  assertf(hts_fpath_join(HTS_BUF(page), root, "page.html"));
  assertf(hts_fpath_join(HTS_BUF(mht), root, "index.mht"));
  st_put_file(page, hts_span_at(body, sizeof(body) - 1));
  for (i = 0; i < ARCHIVES; i++) {
    httrackp *const crawl = hts_create_opt();
    char *text;
    const char *b = NULL;
    size_t len = 0;

    seen[i][0] = '\0';
    crawl->mimehtml = HTS_TRUE;
    StringCopy(crawl->path_html, root);
    StringCopy(crawl->path_html_utf8, root);
    mimehtml_add_file(crawl, page, "example.com", "/page.html");
    mimehtml_add_file(crawl, NULL, NULL, NULL);
    hts_free_opt(crawl);

    text = readfile_utf8(mht);
    if (text != NULL && (b = strstr(text, "boundary=\"")) != NULL) {
      b += sizeof("boundary=\"") - 1;
      len = strcspn(b, "\"\r\n");
    }
    ST_CHECK(err, len >= 1 && len <= BOUNDARY_MAX);
    /* the token is 16 random bytes in hex */
    ST_CHECK(err, len == strlen("----=_MIMEPart_") + 32 + strlen("_=----"));
    if (len >= 1 && len <= BOUNDARY_MAX) {
      char last[BOUNDARY_MAX + sizeof("----\r\n")];

      assertf(hts_buf_put_span(HTS_BUF(seen[i]), hts_span_at(b, len)));
      /* control: the archive is complete and closed by this boundary */
      assertf(hts_buf_printf(HTS_BUF(last), "--%s--\r\n", seen[i]));
      ST_CHECK(err, strstr(text, last) != NULL);
    }
    freet(text);
    for (j = 0; j < i; j++)
      ST_FAIL_IF(err, seen[i][0] != '\0' && strcmp(seen[i], seen[j]) == 0);
  }
  return st_verdict("mhtboundary", err);
}

/* -#test=owned-existing <dir>: a reader of saved files skips a missing one. */
static int st_owned_existing(httrackp *opt, int argc, char **argv) {
  char BIGSTK file[HTS_URLMAXSIZE * 2];
  int err = 0;

  (void) argc;
  assertf(hts_fpath_join(HTS_BUF(file), argv[0], "owned-existing.html"));
  ST_CHECK(err, !hts_owned_existing(opt, file));
  st_put_file(file, hts_span_at("x", 1));
  /* control: outside a mirror an existing file is vouched for */
  ST_CHECK(err, hts_owned_existing(opt, file));
  return st_verdict("owned-existing", err);
}

const struct selftest_entry selftests_mhtml[] = {
    {"mhtboundary", "<dir>",
     "-%M: archives begun in the same second get different boundaries",
     st_mhtboundary},
    {"owned-existing", "<dir>", "a saved-file reader skips a missing file",
     st_owned_existing},
    {NULL, NULL, NULL, NULL},
};
