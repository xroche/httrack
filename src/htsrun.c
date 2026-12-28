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
#include "httrack-library.h"

#include <stdio.h>
#include <string.h>

static const char *const outcome_names[HTS_RUN_OUTCOMES] = {
    "running", "complete", "capped", "interrupted", "failed", "error"};

static const char *const reason_names[HTS_RUN_REASONS] = {
    "none",           "max_size",     "max_time",    "max_links",
    "warc_lost",      "aborted",      "stopped",     "changes_write",
    "manifest_write", "events_write", "index_write", "cache_write",
    "run_write",      "dns",          "connect",     "proxy"};

const char *hts_run_outcome_name(hts_run_outcome outcome) {
  return (unsigned) outcome < HTS_RUN_OUTCOMES ? outcome_names[outcome]
                                               : "unknown";
}

const char *hts_run_reason_name(hts_run_reason reason) {
  return (unsigned) reason < HTS_RUN_REASONS ? reason_names[reason] : "unknown";
}

hts_mirror_outcome hts_get_mirror_outcome(const httrackp *opt,
                                          const char **reason) {
  const hts_run_reason why =
      opt != NULL ? (hts_run_reason) opt->run_reason : HTS_RUN_REASON_NONE;

  if (reason != NULL)
    *reason = why != HTS_RUN_REASON_NONE ? hts_run_reason_name(why) : NULL;
  if (opt == NULL)
    return HTS_MIRROR_NOT_ENDED;
  switch ((hts_run_outcome) opt->run_outcome) {
  case HTS_RUN_RUNNING:
  case HTS_RUN_OUTCOMES:
    break;
  case HTS_RUN_COMPLETE:
    return HTS_MIRROR_COMPLETE;
  case HTS_RUN_CAPPED:
    return HTS_MIRROR_CAPPED;
  case HTS_RUN_INTERRUPTED:
    return HTS_MIRROR_INTERRUPTED;
  case HTS_RUN_FAILED:
    return HTS_MIRROR_ROLLED_BACK;
  case HTS_RUN_ERROR:
    return HTS_MIRROR_ERROR;
  }
  return HTS_MIRROR_NOT_ENDED;
}

/* The outcome of `e`, its outputs aside. */
static hts_run_outcome run_classify(const hts_run_end *e,
                                    hts_run_reason *reason) {
  *reason = HTS_RUN_REASON_NONE;
  if (e->max_links || e->aborted || (e->warc_lost && !e->rollback)) {
    *reason = e->max_links ? HTS_RUN_REASON_MAX_LINKS
              : e->aborted ? HTS_RUN_REASON_ABORTED
                           : HTS_RUN_REASON_WARC_LOST;
    return HTS_RUN_ERROR;
  }
  /* the rollback discards this run's archive, so its loss outranks the stop */
  if (e->rollback && e->warc_lost) {
    *reason = HTS_RUN_REASON_WARC_LOST;
    return HTS_RUN_FAILED;
  }
  if (e->stopped) {
    /* a rollback restored the previous mirror, so the stop is only its cause */
    switch (e->cap_reached) {
    case HTS_MIRROR_LIMIT_SIZE:
      *reason = HTS_RUN_REASON_MAX_SIZE;
      return e->rollback ? HTS_RUN_FAILED : HTS_RUN_CAPPED;
    case HTS_MIRROR_LIMIT_TIME:
      *reason = HTS_RUN_REASON_MAX_TIME;
      return e->rollback ? HTS_RUN_FAILED : HTS_RUN_CAPPED;
    case HTS_MIRROR_LIMIT_NONE:
      if (!e->rollback)
        return HTS_RUN_INTERRUPTED;
      *reason = HTS_RUN_REASON_STOPPED;
      return HTS_RUN_FAILED;
    }
  }
  if (e->rollback) {
    *reason = e->seed;
    return HTS_RUN_FAILED;
  }
  if (e->completed)
    return HTS_RUN_COMPLETE;
  *reason = HTS_RUN_REASON_ABORTED;
  return HTS_RUN_ERROR;
}

hts_run_outcome hts_run_classify(const hts_run_end *e, hts_run_reason *reason) {
  const hts_run_outcome outcome = run_classify(e, reason);

  /* the record vouches for the other files, so a lost one is an error */
  if (e->lost != HTS_RUN_REASON_NONE && outcome != HTS_RUN_ERROR &&
      outcome != HTS_RUN_FAILED) {
    *reason = e->lost;
    return HTS_RUN_ERROR;
  }
  return outcome;
}

hts_run_reason hts_run_seed_reason(const htsblk *r, const hts_fetch_end *end,
                                   hts_boolean proxied) {
  hts_run_reason why = HTS_RUN_REASON_NONE;

  if (r->statuscode == STATUSCODE_NON_FATAL &&
      hts_span_starts_with(hts_span_of(r->msg),
                           hts_span_of(HTS_DNS_FAIL_PREFIX)))
    why = HTS_RUN_REASON_DNS;
  else if (end != NULL && end->connect_failed)
    why = HTS_RUN_REASON_CONNECT;
  /* through a proxy, only the proxy's name is resolved and connected to */
  return proxied && why != HTS_RUN_REASON_NONE ? HTS_RUN_REASON_PROXY : why;
}

static void field_time(String *out, const char *name, time_t t) {
  char stamp[32];

  if (hts_time_iso8601(t, HTS_BUF(stamp)))
    hts_json_field_string(out, name, stamp);
}

/* Does `n` hold a reason the mirror needs a web server? */
static hts_boolean needs_server_any(const hts_needs_server *n) {
  return n->module_scripts > 0 || n->fetch_calls > 0 || n->root_links > 0;
}

hts_boolean hts_needs_server_note(const hts_needs_server *n, hts_buf dst) {
  if (dst.size == 0)
    return HTS_FALSE;
  dst.p[0] = '\0';
  if (!needs_server_any(n))
    return HTS_FALSE;
  hts_buf_printf_clip(dst,
                      "This mirror needs a web server: open it over http, "
                      "because a browser refuses part of it from disk "
                      "(module scripts: %d, fetch calls: %d, root-relative "
                      "links in scripts: %d).",
                      n->module_scripts, n->fetch_calls, n->root_links);
  return HTS_TRUE;
}

void hts_run_serialize(const hts_run_record *rec, String *out) {
  StringSprintf(*out, "{\"v\":%d", HTS_RUN_SCHEMA);
  hts_json_field_string(out, "outcome", hts_run_outcome_name(rec->outcome));
  if (rec->reason != HTS_RUN_REASON_NONE)
    hts_json_field_string(out, "reason", hts_run_reason_name(rec->reason));
  field_time(out, "start", rec->start);
  if (rec->outcome != HTS_RUN_RUNNING) {
    field_time(out, "end", rec->end);
    hts_json_field_number(out, "files", rec->files);
    hts_json_field_number(out, "file_bytes", rec->file_bytes);
    if (rec->updated >= 0)
      hts_json_field_number(out, "updated", rec->updated);
    hts_json_field_number(out, "errors", rec->errors);
    if (rec->refused >= 0)
      hts_json_field_number(out, "refused", rec->refused);
    hts_json_field_number(out, "bytes_received", rec->bytes_received);
    if (needs_server_any(&rec->needs_server))
      StringCatPrintf(*out,
                      ",\"needs_server\":{\"module_scripts\":%d,"
                      "\"fetch_calls\":%d,\"root_links\":%d}",
                      rec->needs_server.module_scripts,
                      rec->needs_server.fetch_calls,
                      rec->needs_server.root_links);
  }
  StringCat(*out, "}\n");
}

/* The record's path, or HTS_FALSE when it does not fit. */
static hts_boolean run_path(httrackp *opt, hts_buf path, const char *name) {
  if (hts_fpath_join(path, StringBuff(opt->path_log), name))
    return HTS_TRUE;
  hts_log_print(opt, LOG_ERROR, "the path of %s is too long", name);
  return HTS_FALSE;
}

void hts_run_remove(httrackp *opt) {
  char BIGSTK path[HTS_URLMAXSIZE * 2];

  if (run_path(opt, HTS_BUF(path), HTS_RUN_FILE) && fexist_utf8(path) &&
      UNLINK(path) != 0)
    hts_log_print(opt, LOG_WARNING | LOG_ERRNO, "could not delete %s",
                  HTS_RUN_FILE);
}

hts_boolean hts_run_write(httrackp *opt, const hts_run_record *rec) {
  char BIGSTK path[HTS_URLMAXSIZE * 2];
  char BIGSTK tmp[HTS_URLMAXSIZE * 2];
  String line = STRING_EMPTY;
  hts_span data;
  hts_boolean written = HTS_TRUE;

  if (!opt->manifest && !opt->events)
    return HTS_TRUE;
  if (!run_path(opt, HTS_BUF(path), HTS_RUN_FILE) ||
      !run_path(opt, HTS_BUF(tmp), HTS_RUN_FILE ".tmp"))
    return HTS_FALSE;
  hts_run_serialize(rec, &line);
  data = hts_span_at(StringBuff(line), StringLength(line));
  if (!hts_write_over(opt, tmp, path, data)) {
    /* a full disk refuses a new file, but the old record's block is free */
    if (!hts_write_file(path, data)) {
      written = HTS_FALSE;
      hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not write %s",
                    HTS_RUN_FILE);
      /* no record is better than a false one */
      if (fexist_utf8(path) && UNLINK(path) != 0)
        hts_log_print(opt, LOG_ERROR | LOG_ERRNO, "could not delete %s",
                      HTS_RUN_FILE);
    }
  }
  StringFree(line);
  return written;
}

int hts_run_exit_status(hts_run_outcome outcome, hts_run_reason reason,
                        hts_boolean exit_outcome) {
  switch (outcome) {
  case HTS_RUN_RUNNING:
  case HTS_RUN_COMPLETE:
  case HTS_RUN_OUTCOMES:
    return 0;
  case HTS_RUN_CAPPED:
    return exit_outcome ? HTS_EXIT_CAPPED : 0;
  case HTS_RUN_INTERRUPTED:
    return exit_outcome ? HTS_EXIT_INTERRUPTED : 0;
  case HTS_RUN_FAILED:
    return exit_outcome ? HTS_EXIT_FAILED : 0;
  case HTS_RUN_ERROR:
    break;
  }
  switch (reason) {
  case HTS_RUN_REASON_WARC_LOST:
    return HTS_EXIT_WARC_INCOMPLETE;
  case HTS_RUN_REASON_CHANGES_WRITE:
  case HTS_RUN_REASON_MANIFEST_WRITE:
  case HTS_RUN_REASON_EVENTS_WRITE:
  case HTS_RUN_REASON_INDEX_WRITE:
  case HTS_RUN_REASON_CACHE_WRITE:
  case HTS_RUN_REASON_RUN_WRITE:
    return exit_outcome ? HTS_EXIT_OUTPUT_LOST : 0;
  case HTS_RUN_REASON_NONE:
  case HTS_RUN_REASON_MAX_SIZE:
  case HTS_RUN_REASON_MAX_TIME:
  case HTS_RUN_REASON_MAX_LINKS:
  case HTS_RUN_REASON_ABORTED:
  case HTS_RUN_REASON_STOPPED:
  case HTS_RUN_REASON_DNS:
  case HTS_RUN_REASON_CONNECT:
  case HTS_RUN_REASON_PROXY:
  case HTS_RUN_REASONS:
    break;
  }
  return HTS_EXIT_MIRROR_ABORTED;
}
