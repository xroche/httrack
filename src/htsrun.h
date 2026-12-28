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
/* How a run ended (hts-run.json), for --manifest and --events. */
/* ------------------------------------------------------------ */

#ifndef HTS_RUN_DEFH
#define HTS_RUN_DEFH

#include "htsopt.h"
#include "htsback.h"
#include "htsengine.h"
#include "htsstrings.h"

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The record is written to this file in the project's log directory. */
#define HTS_RUN_FILE "hts-run.json"

/* The record carries this version. Raise it on an incompatible change. */
#define HTS_RUN_SCHEMA 1

/* How the run ended. Each value has a name in the record. */
typedef enum hts_run_outcome {
  HTS_RUN_RUNNING = 0, /* not ended yet, or killed */
  HTS_RUN_COMPLETE,    /* ran to the end */
  HTS_RUN_CAPPED,      /* -M or -E stopped it */
  HTS_RUN_INTERRUPTED, /* a signal, the shell or the front end stopped it */
  HTS_RUN_FAILED,      /* nothing came in, so the previous mirror is restored */
  HTS_RUN_ERROR,       /* the engine gave up, or an output was lost */
  HTS_RUN_OUTCOMES
} hts_run_outcome;

/* The reason of a capped, a failed or an error outcome. */
typedef enum hts_run_reason {
  HTS_RUN_REASON_NONE = 0,
  HTS_RUN_REASON_MAX_SIZE,  /* -M */
  HTS_RUN_REASON_MAX_TIME,  /* -E */
  HTS_RUN_REASON_MAX_LINKS, /* -#L */
  HTS_RUN_REASON_WARC_LOST, /* the WARC archive is incomplete or missing */
  HTS_RUN_REASON_ABORTED,   /* any other engine abort, such as a full disk */
  HTS_RUN_REASON_STOPPED,   /* a user stop, the cause of a failed run */
  HTS_RUN_REASON_CHANGES_WRITE,  /* hts-changes.json could not be written */
  HTS_RUN_REASON_MANIFEST_WRITE, /* hts-manifest.jsonl could not be written */
  HTS_RUN_REASON_EVENTS_WRITE,   /* hts-events.jsonl could not be written */
  HTS_RUN_REASON_INDEX_WRITE,    /* hts-cache/new.lst could not be written */
  HTS_RUN_REASON_CACHE_WRITE,    /* new.zip or new.txt could not be written */
  HTS_RUN_REASON_RUN_WRITE,      /* hts-run.json could not be written */
  HTS_RUN_REASON_DNS,     /* a failed run's first start URL did not resolve */
  HTS_RUN_REASON_CONNECT, /* its connect failed or timed out */
  HTS_RUN_REASON_PROXY,   /* the proxy it goes through did either */
  HTS_RUN_REASONS
} hts_run_reason;

/* What the engine knows about the end of the run. */
typedef struct hts_run_end {
  hts_boolean aborted;          /* a bailout, a worker fault, or exit_xh -1 */
  hts_boolean max_links;        /* -#L gave up */
  hts_boolean warc_lost;        /* warc_lost_opt(), or warc_abort_opt() */
  hts_boolean stopped;          /* a stop or an exit request */
  hts_mirror_limit cap_reached; /* back_stop_cap() */
  hts_boolean rollback;  /* nothing came in, so the run was rolled back */
  hts_boolean completed; /* the crawl loop ran to its end */
  hts_run_reason lost;   /* an output that failed, as a *_WRITE reason */
  hts_run_reason seed;   /* the first failed start URL's DNS or CONNECT */
} hts_run_end;

/* The outcome of `e`, and its reason in *reason. */
hts_run_outcome hts_run_classify(const hts_run_end *e, hts_run_reason *reason);

/* The reason a start URL that failed as `r` and `end` gives a failed run:
   DNS, CONNECT, PROXY when `proxied` and it was one of those, or NONE. */
hts_run_reason hts_run_seed_reason(const htsblk *r, const hts_fetch_end *end,
                                   hts_boolean proxied);

/* The JSON names of an outcome and a reason, such as "capped" and
   "max_size". */
const char *hts_run_outcome_name(hts_run_outcome outcome);
const char *hts_run_reason_name(hts_run_reason reason);

/* The record. A running one has no end and no totals. */
typedef struct hts_run_record {
  hts_run_outcome outcome;
  hts_run_reason reason;
  time_t start;
  time_t end;
  LLint files;          /* files finished with a 200, before their write */
  LLint file_bytes;     /* the size of those files */
  LLint updated;        /* files an update replaced, or -1 outside an update */
  LLint errors;         /* errors logged */
  LLint refused;        /* refused links, or -1 when not counted */
  LLint bytes_received; /* bytes read from the network */
  hts_needs_server needs_server; /* why the mirror needs a web server */
} hts_run_record;

/* The final log's note that the mirror must be served over http, with its
   reasons, into dst. Was there such a note? */
HTS_CHECK_RESULT hts_boolean hts_needs_server_note(const hts_needs_server *n,
                                                   hts_buf dst);

/* Write `rec` as one JSON line into `out`, replacing what it held. */
void hts_run_serialize(const hts_run_record *rec, String *out);

/* Write `rec` to HTS_RUN_FILE, replacing the previous record at once. Does
   nothing without --manifest or --events. Was the record written, or not
   asked for? */
HTS_CHECK_RESULT hts_boolean hts_run_write(httrackp *opt,
                                           const hts_run_record *rec);

/* The exit status of `outcome` for `reason`: 3 for an abort or max_links, 4 for
   warc_lost; with `exit_outcome`, capped 5, interrupted 6, failed 7, lost 8. */
int hts_run_exit_status(hts_run_outcome outcome, hts_run_reason reason,
                        hts_boolean exit_outcome);

/* Delete the previous run's HTS_RUN_FILE. */
void hts_run_remove(httrackp *opt);

#ifdef __cplusplus
}
#endif

#endif
