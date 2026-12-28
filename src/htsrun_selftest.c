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

/* Set *e to the end state the words name: aborted, max_links, warc_lost,
   stopped, rollback, completed, cap=size, cap=time, lost=changes,
   lost=manifest, lost=events, lost=index, lost=cache. "nothing" names none.
   Did every word name one? */
static hts_boolean run_end_of_words(int argc, char **argv, hts_run_end *e) {
  int i;

  memset(e, 0, sizeof(*e));
  for (i = 0; i < argc; i++) {
    if (strcmp(argv[i], "aborted") == 0)
      e->aborted = HTS_TRUE;
    else if (strcmp(argv[i], "max_links") == 0)
      e->max_links = HTS_TRUE;
    else if (strcmp(argv[i], "warc_lost") == 0)
      e->warc_lost = HTS_TRUE;
    else if (strcmp(argv[i], "stopped") == 0)
      e->stopped = HTS_TRUE;
    else if (strcmp(argv[i], "rollback") == 0)
      e->rollback = HTS_TRUE;
    else if (strcmp(argv[i], "completed") == 0)
      e->completed = HTS_TRUE;
    else if (strcmp(argv[i], "cap=size") == 0)
      e->cap_reached = HTS_MIRROR_LIMIT_SIZE;
    else if (strcmp(argv[i], "cap=time") == 0)
      e->cap_reached = HTS_MIRROR_LIMIT_TIME;
    else if (strcmp(argv[i], "lost=changes") == 0)
      e->lost = HTS_RUN_REASON_CHANGES_WRITE;
    else if (strcmp(argv[i], "lost=manifest") == 0)
      e->lost = HTS_RUN_REASON_MANIFEST_WRITE;
    else if (strcmp(argv[i], "lost=events") == 0)
      e->lost = HTS_RUN_REASON_EVENTS_WRITE;
    else if (strcmp(argv[i], "lost=index") == 0)
      e->lost = HTS_RUN_REASON_INDEX_WRITE;
    else if (strcmp(argv[i], "lost=cache") == 0)
      e->lost = HTS_RUN_REASON_CACHE_WRITE;
    else if (strcmp(argv[i], "seed=dns") == 0)
      e->seed = HTS_RUN_REASON_DNS;
    else if (strcmp(argv[i], "seed=connect") == 0)
      e->seed = HTS_RUN_REASON_CONNECT;
    else if (strcmp(argv[i], "seed=proxy") == 0)
      e->seed = HTS_RUN_REASON_PROXY;
    else if (strcmp(argv[i], "nothing") != 0) {
      fprintf(stderr, "run: unknown word %s\n", argv[i]);
      return HTS_FALSE;
    }
  }
  return HTS_TRUE;
}

/* -#test=run-outcome <word>...: print the outcome and the reason of the end
   state the words name, as run_end_of_words() reads them. */
static int st_run_outcome(httrackp *opt, int argc, char **argv) {
  hts_run_end e;
  hts_run_reason reason;
  hts_run_outcome outcome;

  if (!run_end_of_words(argc, argv, &e))
    return 1;
  outcome = hts_run_classify(&e, &reason);
  printf("%s %s\n", hts_run_outcome_name(outcome), hts_run_reason_name(reason));
  return 0;
}

/* -#test=run-exit <word>...: print the exit status of that end state without
   --exit-outcome, then with it. A lone "record" word prints those of a run
   whose final hts-run.json could not be written. */
static int st_run_exit(httrackp *opt, int argc, char **argv) {
  hts_run_end e;
  hts_run_reason reason;
  hts_run_outcome outcome;

  if (argc == 1 && strcmp(argv[0], "record") == 0) {
    outcome = HTS_RUN_ERROR;
    reason = HTS_RUN_REASON_RUN_WRITE;
  } else if (run_end_of_words(argc, argv, &e)) {
    outcome = hts_run_classify(&e, &reason);
  } else {
    return 1;
  }
  printf("%d %d\n", hts_run_exit_status(outcome, reason, HTS_FALSE),
         hts_run_exit_status(outcome, reason, HTS_TRUE));
  return 0;
}

/* --exit-outcome travels through copy_htsopt(), and the last run's outcome,
   which is live state, does not. */
static int st_run_copy(httrackp *opt, int argc, char **argv) {
  httrackp *from = hts_create_opt();
  httrackp *to = hts_create_opt();
  int err = 0;

  ST_FAIL_IF(err, to->exit_outcome || to->run_outcome != HTS_RUN_RUNNING ||
                      to->run_reason != HTS_RUN_REASON_NONE);
  from->exit_outcome = HTS_TRUE;
  from->run_outcome = HTS_RUN_CAPPED;
  from->run_reason = HTS_RUN_REASON_MAX_SIZE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, !to->exit_outcome);
  ST_FAIL_IF(err, to->run_outcome != HTS_RUN_RUNNING ||
                      to->run_reason != HTS_RUN_REASON_NONE);
  /* an opt that leaves it unset does not clear it */
  from->exit_outcome = HTS_FALSE;
  copy_htsopt(from, to);
  ST_FAIL_IF(err, !to->exit_outcome);

  hts_free_opt(from);
  hts_free_opt(to);
  return st_verdict("run-copy", err);
}

/* -#test=run-record <outcome> <reason> <refused> <updated>: print the record
   of a run that started at 1000000000 and lasted 61 seconds, with the other
   totals 1 to 4. */
static int st_run_record(httrackp *opt, int argc, char **argv) {
  hts_run_record rec;
  String line = STRING_EMPTY;

  memset(&rec, 0, sizeof(rec));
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

/* Prints hts_get_mirror_outcome() after a run that ended in the state the
   words name. */
static int st_run_getter(httrackp *opt, int argc, char **argv) {
  hts_run_end e;
  hts_run_reason reason;
  const char *why = "unset";
  hts_mirror_outcome outcome;

  if (!run_end_of_words(argc, argv, &e))
    return 1;
  opt->run_outcome = hts_run_classify(&e, &reason);
  opt->run_reason = reason;
  outcome = hts_get_mirror_outcome(opt, &why);
  printf("%d %s\n", (int) outcome, why != NULL ? why : "(null)");
  return 0;
}

/* Checks hts_get_mirror_outcome() on a NULL opt, a fresh opt, a NULL reason
   and a value no engine writes. */
static int st_run_getter_edges(httrackp *opt, int argc, char **argv) {
  httrackp *fresh = hts_create_opt();
  const char *why = "unset";
  int err = 0;

  ST_FAIL_IF(err, hts_get_mirror_outcome(NULL, &why) != HTS_MIRROR_NOT_ENDED ||
                      why != NULL);
  why = "unset";
  ST_FAIL_IF(err, hts_get_mirror_outcome(fresh, &why) != HTS_MIRROR_NOT_ENDED ||
                      why != NULL);
  fresh->run_outcome = HTS_RUN_CAPPED;
  fresh->run_reason = HTS_RUN_REASON_MAX_TIME;
  ST_FAIL_IF(err, hts_get_mirror_outcome(fresh, NULL) != HTS_MIRROR_CAPPED);
  fresh->run_outcome = HTS_RUN_OUTCOMES;
  ST_FAIL_IF(err, hts_get_mirror_outcome(fresh, NULL) != HTS_MIRROR_NOT_ENDED);
  hts_free_opt(fresh);
  return st_verdict("run-getter-edges", err);
}

/* -#test=run-seed <status> dns|other [connect] [proxied]: print the reason a
   start URL that failed so gives, "dns" meaning a resolver message. */
static int st_run_seed(httrackp *opt, int argc, char **argv) {
  htsblk r;
  hts_fetch_end end;
  hts_boolean proxied = HTS_FALSE;
  int i;

  if (argc < 2) {
    fprintf(stderr, "run-seed: takes <status> dns|other [connect] [proxied]\n");
    return 1;
  }
  memset(&r, 0, sizeof(r));
  memset(&end, 0, sizeof(end));
  r.statuscode = atoi(argv[0]);
  strcpybuff(r.msg, strcmp(argv[1], "dns") == 0
                        ? HTS_DNS_FAIL_PREFIX "host name does not exist"
                        : "Connect error: Network is unreachable");
  for (i = 2; i < argc; i++) {
    if (strcmp(argv[i], "connect") == 0)
      end.connect_failed = HTS_TRUE;
    else if (strcmp(argv[i], "proxied") == 0)
      proxied = HTS_TRUE;
  }
  printf("%s\n", hts_run_reason_name(hts_run_seed_reason(&r, &end, proxied)));
  return 0;
}

const struct selftest_entry selftests_run[] = {
    {"run-outcome", "<word>...", "hts-run.json outcome of an engine end state",
     st_run_outcome},
    {"run-record", "<outcome> <reason> <refused> <updated>",
     "hts-run.json record", st_run_record},
    {"run-exit", "<word>...",
     "exit status of an engine end state, without and with --exit-outcome",
     st_run_exit},
    {"run-copy", "", "copy_htsopt carries --exit-outcome, not the outcome",
     st_run_copy},
    {"run-getter", "<word>...",
     "hts_get_mirror_outcome() after an engine end state", st_run_getter},
    {"run-getter-edges", "", "hts_get_mirror_outcome() edge cases",
     st_run_getter_edges},
    {"run-seed", "<status> dns|other [connect] [proxied]",
     "hts-run.json reason of a failed start URL", st_run_seed},
    {NULL, NULL, NULL, NULL},
};
