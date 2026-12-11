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
/* HTTrack file manifest (--manifest), written as hts-manifest.jsonl. */
/* ------------------------------------------------------------ */

#ifndef HTS_MANIFEST_DEFH
#define HTS_MANIFEST_DEFH

#include "htsopt.h"
#include "htsstrings.h"
#include "htsbuf.h"
#include "htsurlport.h"

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Manifest file name, written under the project's log directory. */
#define HTS_MANIFEST_FILE "hts-manifest.jsonl"

/* Schema version carried by every line; bump on an incompatible change. */
#define HTS_MANIFEST_SCHEMA 1

/* One manifest line. NULL or empty strings are left out, and so is `size`
   when `path` is. */
typedef struct hts_manifest_entry {
  const char *url;       /* fetched URL, no login */
  int status;            /* HTTP status, or a negative engine status */
  const char *path;      /* local file, relative to the mirror root */
  LLint size;            /* bytes of the local file */
  const char *mime;      /* MIME type, no parameters */
  const char *sha256;    /* lowercase hex digest of the local file */
  const char *title;     /* HTML title, UTF-8 */
  hts_boolean unchanged; /* the server said the copy was still current */
  const char *error;     /* why the fetch failed */
  const char *location;  /* redirect target */
  const char *referrer;  /* URL of the page that linked here, no login */
  time_t time;           /* when the line was recorded */
} hts_manifest_entry;

/* Append the line for link `index`, fetched as `r`. No-op unless --manifest.
   Crawl thread only. */
void hts_manifest_record(httrackp *opt, int index, const htsblk *r);

/* Close the manifest. Null-safe and idempotent. */
void hts_manifest_close_opt(httrackp *opt);

/* Serialize `e` as one JSON line ending in a newline into `out` (replaced). */
void hts_manifest_line(const hts_manifest_entry *e, String *out);

/* The first <title> of `page`, as UTF-8 with entities decoded and blanks
   collapsed, into `title`; empty when there is none. `charset` is the
   declared one, or NULL to read a meta tag or guess. */
void hts_manifest_title(hts_span page, const char *charset, hts_buf title);

#ifdef __cplusplus
}
#endif

#endif
