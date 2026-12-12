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
/* File: htsrun.c subroutines:                                  */
/*       how a run ended, written as hts-run.json               */
/* ------------------------------------------------------------ */

#include "htsrun.h"

#include "htscharset.h"
#include "htscore.h"
#include "htsio.h"
#include "htslib.h"
#include "htssafe.h"
#include "htstools.h"

#include <stdio.h>
#include <string.h>

static const char *const outcome_names[HTS_RUN_OUTCOMES] = {
    "running", "complete", "capped", "interrupted", "failed", "error"};

static const char *const cap_names[HTS_RUN_CAPS] = {"none", "max_size",
                                                    "max_time", "max_links"};

const char *hts_run_outcome_name(hts_run_outcome outcome) {
  return (unsigned) outcome < HTS_RUN_OUTCOMES ? outcome_names[outcome]
                                               : "unknown";
}

const char *hts_run_cap_name(hts_run_cap cap) {
  return (unsigned) cap < HTS_RUN_CAPS ? cap_names[cap] : "unknown";
}

hts_run_outcome hts_run_classify(const hts_run_end *e, hts_run_cap *cap) {
  *cap = HTS_RUN_CAP_NONE;
  if (e->bailout || e->faulted)
    return HTS_RUN_ERROR;
  /* -#L aborts like a full disk, so only the full table tells them apart */
  if (e->exit_xh == -1) {
    if (!e->links_full)
      return HTS_RUN_ERROR;
    *cap = HTS_RUN_CAP_MAX_LINKS;
    return HTS_RUN_CAPPED;
  }
  /* A cut is the user's. Any other stop under a reached cap is the cap's,
     as back_user_stopped() reads it, and a cap's hard stop sets exit_xh 1. */
  if (e->stop >= HTS_STOP_CUT)
    return HTS_RUN_INTERRUPTED;
  if (e->stop != 0 && e->cap != HTS_RUN_CAP_NONE) {
    *cap = e->cap;
    return HTS_RUN_CAPPED;
  }
  if (e->stop != 0 || e->exit_xh == 1)
    return HTS_RUN_INTERRUPTED;
  if (e->rollback)
    return HTS_RUN_FAILED;
  return e->completed ? HTS_RUN_COMPLETE : HTS_RUN_ERROR;
}

static void field_time(String *out, const char *name, time_t t) {
  struct tm tmv;
  char stamp[32];

  if (!hts_gmtime(t, &tmv))
    return;
  strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &tmv);
  hts_json_field_string(out, name, stamp);
}

void hts_run_serialize(const hts_run_record *rec, String *out) {
  char num[16];

  StringClear(*out);
  snprintf(num, sizeof(num), "%d", HTS_RUN_SCHEMA);
  StringCat(*out, "{\"v\":");
  StringCat(*out, num);
  hts_json_field_string(out, "outcome", hts_run_outcome_name(rec->outcome));
  if (rec->outcome == HTS_RUN_CAPPED)
    hts_json_field_string(out, "cap", hts_run_cap_name(rec->cap));
  field_time(out, "start", rec->start);
  if (rec->outcome != HTS_RUN_RUNNING) {
    field_time(out, "end", rec->end);
    hts_json_field_number(out, "saved", rec->saved);
    hts_json_field_number(out, "updated", rec->updated);
    hts_json_field_number(out, "errors", rec->errors);
    if (rec->refused >= 0)
      hts_json_field_number(out, "refused", rec->refused);
    hts_json_field_number(out, "bytes_received", rec->bytes_received);
    hts_json_field_number(out, "bytes_written", rec->bytes_written);
  }
  StringCat(*out, "}\n");
}

void hts_run_write(httrackp *opt, const hts_run_record *rec) {
  char BIGSTK path[HTS_URLMAXSIZE * 2];
  char BIGSTK tmp[HTS_URLMAXSIZE * 2];
  String line = STRING_EMPTY;
  FILE *fp;
  hts_boolean written;

  if (!opt->manifest && !opt->events)
    return;
  if (!hts_fpath_join(HTS_BUF(path), StringBuff(opt->path_log), HTS_RUN_FILE) ||
      !hts_fpath_join(HTS_BUF(tmp), StringBuff(opt->path_log),
                      HTS_RUN_FILE ".tmp")) {
    hts_log_print(opt, LOG_ERROR, "could not write %s: path too long",
                  HTS_RUN_FILE);
    return;
  }
  hts_run_serialize(rec, &line);
  /* a reader sees the previous record or this one, never half of one */
  fp = FOPEN(tmp, "wb");
  written =
      fp != NULL && hts_fwrite_exact(StringBuff(line), StringLength(line), fp);
  if (fp != NULL && fclose(fp) != 0)
    written = HTS_FALSE;
  if (!written || !hts_rename_over(opt, tmp, path)) {
    hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                  HTS_RUN_FILE);
    (void) UNLINK(tmp);
  }
  StringFree(line);
}
