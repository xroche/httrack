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
/* File: htsrun_selftest.c subroutines:                         */
/*       self-tests for the hts-run.json record                 */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htsrun.h"

/* -#test=run-outcome <word>...: print the outcome and the reason of the end
   state the words name: aborted, max_links, warc_lost, stopped, rollback,
   completed, cap=size, cap=time, lost=changes, lost=manifest, lost=events,
   lost=index, lost=cache.
   "nothing" names none. */
static int st_run_outcome(httrackp *opt, int argc, char **argv) {
  hts_run_end e;
  hts_run_reason reason;
  hts_run_outcome outcome;
  int i;

  memset(&e, 0, sizeof(e));
  for (i = 0; i < argc; i++) {
    if (strcmp(argv[i], "aborted") == 0)
      e.aborted = HTS_TRUE;
    else if (strcmp(argv[i], "max_links") == 0)
      e.max_links = HTS_TRUE;
    else if (strcmp(argv[i], "warc_lost") == 0)
      e.warc_lost = HTS_TRUE;
    else if (strcmp(argv[i], "stopped") == 0)
      e.stopped = HTS_TRUE;
    else if (strcmp(argv[i], "rollback") == 0)
      e.rollback = HTS_TRUE;
    else if (strcmp(argv[i], "completed") == 0)
      e.completed = HTS_TRUE;
    else if (strcmp(argv[i], "cap=size") == 0)
      e.cap_reached = HTS_MIRROR_LIMIT_SIZE;
    else if (strcmp(argv[i], "cap=time") == 0)
      e.cap_reached = HTS_MIRROR_LIMIT_TIME;
    else if (strcmp(argv[i], "lost=changes") == 0)
      e.lost = HTS_RUN_REASON_CHANGES_WRITE;
    else if (strcmp(argv[i], "lost=manifest") == 0)
      e.lost = HTS_RUN_REASON_MANIFEST_WRITE;
    else if (strcmp(argv[i], "lost=events") == 0)
      e.lost = HTS_RUN_REASON_EVENTS_WRITE;
    else if (strcmp(argv[i], "lost=index") == 0)
      e.lost = HTS_RUN_REASON_INDEX_WRITE;
    else if (strcmp(argv[i], "lost=cache") == 0)
      e.lost = HTS_RUN_REASON_CACHE_WRITE;
    else if (strcmp(argv[i], "nothing") != 0) {
      fprintf(stderr, "run-outcome: unknown word %s\n", argv[i]);
      return 1;
    }
  }
  outcome = hts_run_classify(&e, &reason);
  printf("%s %s\n", hts_run_outcome_name(outcome), hts_run_reason_name(reason));
  return 0;
}

/* -#test=run-record <outcome> <reason> <refused> <updated>: print the record
   of a run that started at 1000000000 and lasted 61 seconds, with the other
   totals 1 to 4. */
static int st_run_record(httrackp *opt, int argc, char **argv) {
  hts_run_record rec;
  String line = STRING_EMPTY;

  if (argc != 4) {
    fprintf(stderr,
            "run-record: takes <outcome> <reason> <refused> <updated>\n");
    return 1;
  }
  rec.outcome = (hts_run_outcome) atoi(argv[0]);
  rec.reason = (hts_run_reason) atoi(argv[1]);
  rec.refused = atoi(argv[2]);
  rec.updated = atoi(argv[3]);
  rec.start = 1000000000;
  rec.end = rec.start + 61;
  rec.files = 1;
  rec.file_bytes = 2;
  rec.errors = 3;
  rec.bytes_received = 4;
  hts_run_serialize(&rec, &line);
  fputs(StringBuff(line), stdout);
  StringFree(line);
  return 0;
}

const struct selftest_entry selftests_run[] = {
    {"run-outcome", "<word>...", "hts-run.json outcome of an engine end state",
     st_run_outcome},
    {"run-record", "<outcome> <reason> <refused> <updated>",
     "hts-run.json record", st_run_record},
    {NULL, NULL, NULL, NULL},
};
