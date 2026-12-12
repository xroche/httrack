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
  HTS_RUN_CAPPED,      /* a cap stopped it; the record names the cap */
  HTS_RUN_INTERRUPTED, /* a signal, the shell or the front end stopped it */
  HTS_RUN_FAILED,      /* nothing came in, so the previous mirror is restored */
  HTS_RUN_ERROR,       /* the engine gave up, for example on a full disk */
  HTS_RUN_OUTCOMES
} hts_run_outcome;

/* Which cap stopped a capped run. */
typedef enum hts_run_cap {
  HTS_RUN_CAP_NONE = 0,
  HTS_RUN_CAP_MAX_SIZE,  /* -M */
  HTS_RUN_CAP_MAX_TIME,  /* -E */
  HTS_RUN_CAP_MAX_LINKS, /* -#L */
  HTS_RUN_CAPS
} hts_run_cap;

/* What the engine knows about the end of the run. */
typedef struct hts_run_end {
  hts_boolean bailout;    /* the engine left the crawl loop on an error */
  hts_boolean faulted;    /* a worker thread faulted */
  int exit_xh;            /* state.exit_xh, as the crawl loop left it */
  int stop;               /* state.stop */
  hts_run_cap cap;        /* -M or -E is reached, or HTS_RUN_CAP_NONE */
  hts_boolean links_full; /* the -#L link table has no room left */
  hts_boolean rollback;   /* nothing came in, so the run was rolled back */
  hts_boolean completed;  /* the crawl loop ran to its end */
} hts_run_end;

/* The outcome of `e`. Sets *cap to the cap of a capped run, else to none. */
hts_run_outcome hts_run_classify(const hts_run_end *e, hts_run_cap *cap);

/* The JSON names of an outcome and a cap, such as "capped" and "max_size". */
const char *hts_run_outcome_name(hts_run_outcome outcome);
const char *hts_run_cap_name(hts_run_cap cap);

/* The record. A running one has no end and no totals. */
typedef struct hts_run_record {
  hts_run_outcome outcome;
  hts_run_cap cap;
  time_t start;
  time_t end;
  LLint saved;          /* files written */
  LLint updated;        /* files written over a previous copy */
  LLint errors;         /* errors logged */
  LLint refused;        /* refused links, or -1 when not counted */
  LLint bytes_received; /* bytes read from the network */
  LLint bytes_written;  /* bytes written to disk */
} hts_run_record;

/* Write `rec` as one JSON line into `out`, replacing what it held. */
void hts_run_serialize(const hts_run_record *rec, String *out);

/* Write `rec` to HTS_RUN_FILE, replacing the previous record at once. Does
   nothing without --manifest or --events. Crawl thread only. */
void hts_run_write(httrackp *opt, const hts_run_record *rec);

#ifdef __cplusplus
}
#endif

#endif
