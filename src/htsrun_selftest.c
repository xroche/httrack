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

/* -#test=run-outcome <bailout> <faulted> <exit_xh> <stop> <cap> <links_full>
   <rollback> <completed>: print the outcome and the cap. */
static int st_run_outcome(httrackp *opt, int argc, char **argv) {
  hts_run_end e;
  hts_run_cap cap;
  hts_run_outcome outcome;

  if (argc != 8) {
    fprintf(stderr, "run-outcome: takes 8 numbers\n");
    return 1;
  }
  e.bailout = atoi(argv[0]) != 0;
  e.faulted = atoi(argv[1]) != 0;
  e.exit_xh = atoi(argv[2]);
  e.stop = atoi(argv[3]);
  e.cap = (hts_run_cap) atoi(argv[4]);
  e.links_full = atoi(argv[5]) != 0;
  e.rollback = atoi(argv[6]) != 0;
  e.completed = atoi(argv[7]) != 0;
  outcome = hts_run_classify(&e, &cap);
  printf("%s %s\n", hts_run_outcome_name(outcome), hts_run_cap_name(cap));
  return 0;
}

/* -#test=run-record <outcome> <cap> <refused>: print the record of a run that
   started at 1000000000 and lasted 61 seconds, with totals 1 to 5. */
static int st_run_record(httrackp *opt, int argc, char **argv) {
  hts_run_record rec;
  String line = STRING_EMPTY;

  if (argc != 3) {
    fprintf(stderr, "run-record: takes <outcome> <cap> <refused>\n");
    return 1;
  }
  rec.outcome = (hts_run_outcome) atoi(argv[0]);
  rec.cap = (hts_run_cap) atoi(argv[1]);
  rec.refused = atoi(argv[2]);
  rec.start = 1000000000;
  rec.end = rec.start + 61;
  rec.saved = 1;
  rec.updated = 2;
  rec.errors = 3;
  rec.bytes_received = 4;
  rec.bytes_written = 5;
  hts_run_serialize(&rec, &line);
  fputs(StringBuff(line), stdout);
  StringFree(line);
  return 0;
}

const struct selftest_entry selftests_run[] = {
    {"run-outcome",
     "<bailout> <faulted> <exit_xh> <stop> <cap> <links_full> <rollback> "
     "<completed>",
     "hts-run.json outcome of an engine end state", st_run_outcome},
    {"run-record", "<outcome> <cap> <refused>", "hts-run.json record",
     st_run_record},
    {NULL, NULL, NULL, NULL},
};
