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

#ifndef HTS_DEF_FWSTRUCT_hts_fetch_end
#define HTS_DEF_FWSTRUCT_hts_fetch_end
typedef struct hts_fetch_end hts_fetch_end;
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* The manifest is written to this file in the project's log directory. */
#define HTS_MANIFEST_FILE "hts-manifest.jsonl"

/* Every line carries this version. Raise it on an incompatible change. */
#define HTS_MANIFEST_SCHEMA 1

/* One manifest line. Empty strings are left out, and so is `size` without a
   `path`. */
typedef struct hts_manifest_entry {
  const char *url;       /* fetched URL, no login */
  int status;            /* HTTP status, or a negative engine status */
  const char *path;      /* local file, relative to the mirror root */
  LLint size;            /* bytes of the local file */
  const char *mime;      /* MIME type, no parameters */
  const char *sha256;    /* lowercase hex digest of the local file */
  const char *payload_sha256; /* lowercase hex digest of the body received */
  const char *title;     /* HTML title, UTF-8 */
  hts_boolean unchanged; /* the server said the copy was still current */
  hts_boolean cached;    /* the cache gave the copy, with no request sent */
  hts_boolean kept;      /* `path` is the previous run's copy, kept on error */
  hts_boolean partial;   /* `path` is this run's copy, cut short */
  const char *error;     /* why the fetch failed */
  const char *error_code; /* a stable token for the failure */
  const char *location;  /* redirect target */
  const char *referrer;  /* URL of the page that linked here, no login */
  time_t time;           /* when the file was fetched */
} hts_manifest_entry;

/* Append the line for link `index`, fetched as `r` and ended as `end`. A
   `cancelled` fetch gets a failure line. Does nothing without --manifest.
   Crawl thread only. */
void hts_manifest_record(httrackp *opt, int index, const htsblk *r,
                         const hts_fetch_end *end, hts_boolean cancelled);

/* Start this run's manifest, replacing the previous run's file. Does nothing
   without --manifest. */
void hts_manifest_start(httrackp *opt);

/* Note that the fetch of adr/fil answered `status` (`msg`), and that the
   previous copy was kept. Crawl thread only. */
void hts_manifest_kept(httrackp *opt, const char *adr, const char *fil,
                       int status, const char *msg);

/* Note that this run put the file `save` (an absolute path) in the mirror.
   Safe from any thread. */
void hts_manifest_listed(httrackp *opt, const char *save);

/* Append the line for adr/fil, a redirect `r` that a type check followed to
   moved_adr/moved_fil while page `parent` was parsed, and count it for
   --stats-patterns. Crawl thread only. */
void hts_manifest_hop(httrackp *opt, int parent, const char *adr,
                      const char *fil, const htsblk *r, const char *moved_adr,
                      const char *moved_fil);

/* Close the manifest. Safe to call twice, or when none was opened. HTS_FALSE
   when a line or the close failed. */
HTS_CHECK_RESULT hts_boolean hts_manifest_close_opt(httrackp *opt);

/* Return the error_code token of a failed fetch that ended with `status`, or
   was ended by the stop `stop_reason` (an hts_run_reason) or, with
   `cancelled`, by the user. NULL for an HTTP status that nobody stopped. */
HTS_CHECK_RESULT const char *
hts_manifest_error_code(int status, int stop_reason, hts_boolean cancelled);

/* Note that link `index` answered a redirect, so the links it leads to name
   its referrer as theirs. Crawl thread only. */
void hts_manifest_redirected(httrackp *opt, int index);

/* Append the line for adr/fil, a transfer with no link, answered as `r` and
   ended as `end`. It was found on the page referer_adr/referer_fil. Count it
   for --stats-patterns, as queued when the user or a stop cut it. Crawl thread
   only. */
void hts_manifest_orphan(httrackp *opt, const char *adr, const char *fil,
                         const char *referer_adr, const char *referer_fil,
                         const htsblk *r, const hts_fetch_end *end,
                         hts_boolean cancelled);

/* Write `e` into `out` as one JSON line, replacing what `out` held. */
void hts_manifest_line(const hts_manifest_entry *e, String *out);

/* Write the first <title> of `page` into `title` as UTF-8, with entities
   decoded and blanks collapsed. It is empty when there is none. `charset` is
   the declared one, or NULL to read a meta tag or guess. */
void hts_manifest_title(hts_span page, const char *charset, hts_buf title);

#ifdef __cplusplus
}
#endif

#endif
