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
/* File: htscontrol_selftest.c subroutines:                     */
/*       self-tests for the --control reader and requests       */
/* ------------------------------------------------------------ */

#include "htsselftest_int.h"

#include "htscontrol.h"
#include "htsevents.h"
#include "htsrobots.h"

/* Print req as its error reply fields, or as "ok <verb> ...". */
static void print_request(const hts_control_request *req) {
  static const char *const verbs[] = {
      "pause",      "resume", "stop",       "status",          "add_url",
      "setfilters", "step",   "breakpoint", "clear_breakpoint"};
  static const char *const ons[] = {"fetched", "queued", "refused"};
  static const char *const statuses[] = {"any", "code", "class", "error"};
  const hts_breakpoint *const b = &req->brk;
  String fields = STRING_EMPTY;
  size_t i;

  if (req->error != HTS_CONTROL_OK) {
    hts_control_reply_error(req, &fields);
    printf("%s\n", StringBuff(fields));
  } else {
    printf("ok %s keep_resume=%d id=%s", verbs[req->verb],
           req->keep_resume ? 1 : 0, StringBuff(req->id));
    for (i = 0; i < req->count; i++)
      printf(" [%s]", req->list[i]);
    if (req->verb == HTS_CONTROL_STEP)
      printf(" files=" LLintP " bytes=" LLintP " seconds=" LLintP, req->files,
             req->bytes, req->seconds);
    if (req->verb == HTS_CONTROL_BREAKPOINT)
      printf(" name=%s on=%s url=%s mime=%s status=%s%d reason=%s "
             "count=" LLintP,
             StringBuff(b->name), ons[b->on], b->url != NULL ? b->url : "-",
             b->mime != NULL ? b->mime : "-", statuses[b->status_is], b->status,
             b->reason != HTS_REFUSAL_NONE ? hts_refusal_name(b->reason) : "-",
             b->count);
    if (req->verb == HTS_CONTROL_CLEAR_BREAKPOINT)
      printf(" name=%s all=%d",
             StringNotEmpty(b->name) ? StringBuff(b->name) : "-",
             req->all ? 1 : 0);
    printf("\n");
  }
  StringFree(fields);
}

/* Read the event text, "fetched STATUS MIME URL", "queued URL", "refused
   REASON URL" or "text REASON TEXT", into ev, whose strings point into
   copy. A MIME of "-" is none, and REASON names a refusal. */
static hts_boolean st_break_event(const char *text, String *copy,
                                  hts_break_event *ev, lien_adrfil *af) {
  char *word[4];
  int n = 0;
  char *p;
  const char *url;

  StringCopy(*copy, text);
  memset(ev, 0, sizeof(*ev));
  /* the last word keeps its spaces */
  for (p = StringBuffRW(*copy); n < 4 && p != NULL; n++) {
    word[n] = p;
    if ((p = strchr(p, ' ')) != NULL && n < 3)
      *p++ = '\0';
  }
  if (n >= 4 && strcmp(word[0], "fetched") == 0) {
    ev->on = HTS_BREAK_FETCHED;
    ev->status = atoi(word[1]);
    ev->mime = strcmp(word[2], "-") != 0 ? word[2] : NULL;
    url = word[3];
  } else if (n >= 2 && strcmp(word[0], "queued") == 0) {
    ev->on = HTS_BREAK_QUEUED;
    url = word[1];
  } else if (n >= 3 && (strcmp(word[0], "refused") == 0 ||
                        strcmp(word[0], "text") == 0)) {
    int i;

    ev->on = HTS_BREAK_REFUSED;
    for (i = 0; i < HTS_REFUSAL_COUNT &&
                strcmp(hts_refusal_name((hts_refusal) i), word[1]) != 0;
         i++)
      ;
    if (i == HTS_REFUSAL_COUNT)
      return HTS_FALSE;
    ev->reason = (hts_refusal) i;
    url = word[2];
    if (word[0][0] == 't') {
      ev->text = url;
      return HTS_TRUE;
    }
  } else {
    return HTS_FALSE;
  }
  if (ident_url_absolute(url, af) < 0)
    return HTS_FALSE;
  ev->adr = af->adr;
  ev->fil = af->fil;
  return HTS_TRUE;
}

/* -#test=control-break <breakpoint command> <event>...: print "miss",
   "match" or "fire" for each event, as st_break_event reads it. */
static int st_control_break(httrackp *opt, int argc, char **argv) {
  hts_control_request req;
  int ret = 0;
  int i;

  (void) opt;
  if (argc < 1) {
    fprintf(stderr, "control-break: takes <command> <event>...\n");
    return 1;
  }
  hts_control_parse(hts_span_of(argv[0]), &req);
  if (req.error != HTS_CONTROL_OK || req.verb != HTS_CONTROL_BREAKPOINT) {
    print_request(&req);
    hts_control_request_free(&req);
    return 1;
  }
  for (i = 1; i < argc && ret == 0; i++) {
    String copy = STRING_EMPTY;
    hts_break_event ev;
    lien_adrfil af;

    if (st_break_event(argv[i], &copy, &ev, &af)) {
      const LLint hits = req.brk.hits;

      printf("%s\n", hts_breakpoint_hit(&req.brk, &ev) ? "fire"
                     : req.brk.hits != hits            ? "match"
                                                       : "miss");
    } else {
      fprintf(stderr, "control-break: bad event %s\n", argv[i]);
      ret = 1;
    }
    StringFree(copy);
  }
  hts_control_request_free(&req);
  return ret;
}

/* -#test=control-json <line>...: parse each line as a command. */
static int st_control_json(httrackp *opt, int argc, char **argv) {
  int i;

  for (i = 0; i < argc; i++) {
    hts_control_request req;

    hts_control_parse(hts_span_of(argv[i]), &req);
    print_request(&req);
    hts_control_request_free(&req);
  }
  return 0;
}

/* hts_control_line_fn: print the line's length and what it parses to. */
static void st_control_line(void *arg, hts_span line,
                            hts_control_request *req) {
  (void) arg;
  printf("line %d: ", (int) line.len);
  print_request(req);
}

/* Append n bytes at p to the file. */
static hts_boolean st_append(const char *file, const char *p, size_t n) {
  FILE *const fp = FOPEN(file, "ab");
  hts_boolean ok;

  if (fp == NULL)
    return HTS_FALSE;
  ok = fwrite(p, 1, n, fp) == n ? HTS_TRUE : HTS_FALSE;
  return fclose(fp) == 0 && ok;
}

/* Cut the file to its first n bytes. */
static hts_boolean st_truncate(const char *file, size_t n) {
  LLint size = 0;
  char *all = readfile2_utf8(file, &size);
  FILE *fp;
  hts_boolean ok;

  if (all == NULL || (LLint) n > size) {
    freet(all);
    return HTS_FALSE;
  }
  fp = FOPEN(file, "wb");
  ok = fp != NULL && fwrite(all, 1, n, fp) == n ? HTS_TRUE : HTS_FALSE;
  if (fp != NULL && fclose(fp) != 0)
    ok = HTS_FALSE;
  freet(all);
  return ok;
}

/* Replace file by one holding text, written through a new name, so it is
   another file. */
static hts_boolean st_replace(const char *file, const char *text) {
  String tmp = STRING_EMPTY;
  hts_boolean ok;

  StringCopy(tmp, file);
  StringCat(tmp, ".new");
  (void) !UNLINK(StringBuff(tmp)); /* a leftover from an earlier run */
  ok = st_append(StringBuff(tmp), text, strlen(text));
  /* Windows' rename does not replace */
  (void) !UNLINK(file);
  ok = ok && RENAME(StringBuff(tmp), file) == 0;
  StringFree(tmp);
  return ok;
}

/* -#test=control-file <file> <op>...: drive a reader over file. Ops: line:TEXT
   (append TEXT and \n), crlf:TEXT (TEXT and \r\n), part:TEXT (no line end),
   write:TEXT (the file now holds TEXT and \n, as printf > file writes it),
   fill:N (N x bytes), nul (a NUL byte), trunc:N (keep N bytes), replace:TEXT
   (another file holding TEXT), unlink, mtime:T (set it to T seconds after
   1970), stamp:T.N (T seconds and N ns, in hts_file_mtime() units), age:S
   (S seconds before the self-test started), fifo (a FIFO in its place, POSIX
   only), reset (create or empty the file, and forget every id), wait:MS
   (move the reader's clock), poll, stats (print the reader's counts). */
static int st_control_file(httrackp *opt, int argc, char **argv) {
  hts_control_reader r;
  const char *file;
  TStamp now_ms = 0;
  /* one clock for every age:, so two ages that are equal give one mtime */
  const time_t started = time(NULL);
  int i;

  (void) opt;
  if (argc < 1) {
    fprintf(stderr, "control-file: takes <file> <op>...\n");
    return 1;
  }
  file = argv[0];
  memset(&r, 0, sizeof(r));
  (void) !UNLINK(file); /* a leftover from an earlier run */
  for (i = 1; i < argc; i++) {
    const char *const op = argv[i];
    const char *const arg = strchr(op, ':') != NULL ? strchr(op, ':') + 1 : "";
    hts_boolean ok = HTS_TRUE;

    if (strncmp(op, "line:", 5) == 0) {
      ok = st_append(file, arg, strlen(arg)) && st_append(file, "\n", 1);
    } else if (strncmp(op, "crlf:", 5) == 0) {
      ok = st_append(file, arg, strlen(arg)) && st_append(file, "\r\n", 2);
    } else if (strncmp(op, "part:", 5) == 0) {
      ok = st_append(file, arg, strlen(arg));
    } else if (strncmp(op, "write:", 6) == 0) {
      FILE *const fp = FOPEN(file, "wb");

      ok = fp != NULL && fclose(fp) == 0 && st_append(file, arg, strlen(arg)) &&
           st_append(file, "\n", 1);
    } else if (strncmp(op, "fill:", 5) == 0) {
      const size_t n = (size_t) strtoul(arg, NULL, 10);
      char *x = malloct(n + 1);

      memset(x, 'x', n);
      ok = st_append(file, x, n);
      freet(x);
    } else if (strcmp(op, "nul") == 0) {
      ok = st_append(file, "", 1);
    } else if (strncmp(op, "trunc:", 6) == 0) {
      ok = st_truncate(file, (size_t) strtoul(arg, NULL, 10));
    } else if (strncmp(op, "replace:", 8) == 0) {
      ok = st_replace(file, arg);
    } else if (strcmp(op, "unlink") == 0) {
      ok = UNLINK(file) == 0;
    } else if (strncmp(op, "mtime:", 6) == 0) {
      STRUCT_UTIMBUF times;

      times.actime = times.modtime = (time_t) atol(arg);
      ok = UTIME(file, &times) == 0;
    } else if (strncmp(op, "stamp:", 6) == 0) {
      const char *const dot = strchr(arg, '.');

      ok = st_stamp_ns(file, (int64_t) atol(arg),
                       dot != NULL ? (int32_t) atol(dot + 1) : 0);
    } else if (strncmp(op, "age:", 4) == 0) {
      STRUCT_UTIMBUF times;

      times.actime = times.modtime = started - (time_t) atol(arg);
      ok = UTIME(file, &times) == 0;
    } else if (strncmp(op, "wait:", 5) == 0) {
      now_ms += (TStamp) atol(arg);
    } else if (strcmp(op, "stats") == 0) {
      printf("reads=%u feeds=%u parses=%u\n", r.reads, r.feeds, r.parses);
    } else if (strcmp(op, "fifo") == 0) {
#ifdef _WIN32
      ok = HTS_FALSE;
#else
      (void) !UNLINK(file); /* any file there */
      ok = mkfifo(file, 0600) == 0;
#endif
    } else if (strcmp(op, "reset") == 0) {
      const hts_control_file_status status =
          hts_control_file_prepare(file, HTS_TRUE, NULL);

      hts_control_reader_free(&r);
      if (status != HTS_CONTROL_FILE_OK)
        printf("reset: %s\n", hts_control_file_why(status));
    } else if (strcmp(op, "poll") == 0) {
      switch (hts_control_reader_poll(&r, file, hts_mono_from_ms(now_ms),
                                      st_control_line, NULL)) {
      case HTS_CONTROL_POLL_OK:
        break;
      case HTS_CONTROL_POLL_TOO_BIG:
        printf("too_big\n");
        break;
      case HTS_CONTROL_POLL_FAILED:
        printf("failed\n");
        break;
      }
    } else {
      fprintf(stderr, "control-file: unknown op %s\n", op);
      ok = HTS_FALSE;
    }
    if (!ok) {
      hts_control_reader_free(&r);
      return 1;
    }
  }
  hts_control_reader_free(&r);
  (void) !UNLINK(file);
  return 0;
}

/* -#test=control-idle <seconds> <op>...: drive the --control-idle clock. Ops,
   each at a time in ms: cmd@T (a command), run@T and pause@T (a tick while
   running or paused), which print "T stop" when the crawl would stop. */
static int st_control_idle(httrackp *opt, int argc, char **argv) {
  hts_control_idle c;
  int seconds;
  int i;

  (void) opt;
  if (argc < 1) {
    fprintf(stderr, "control-idle: takes <seconds> <op>...\n");
    return 1;
  }
  seconds = atoi(argv[0]);
  memset(&c, 0, sizeof(c));
  for (i = 1; i < argc; i++) {
    const char *const at = strchr(argv[i], '@');
    const hts_mono t =
        hts_mono_from_ms(at != NULL ? (TStamp) strtoll(at + 1, NULL, 10) : 0);
    const size_t n = at != NULL ? (size_t) (at - argv[i]) : 0;

    if (at != NULL && n == 3 && strncmp(argv[i], "cmd", 3) == 0) {
      hts_control_idle_command(&c, t);
    } else if (at != NULL && (n == 3 || n == 5) &&
               (strncmp(argv[i], "run", n) == 0 ||
                strncmp(argv[i], "pause", n) == 0)) {
      if (hts_control_idle_tick(&c, n == 5, t, seconds))
        printf("%s stop\n", at + 1);
    } else {
      fprintf(stderr, "control-idle: unknown op %s\n", argv[i]);
      return 1;
    }
  }
  return 0;
}

/* Past the 100 ms between two reads of the channel. */
#define ST_TICK_WAIT_MS 110

/* -#test=control-channel <dir> <op>...: drive --control on a fresh opt, its
   file dir/ctl.jsonl and its events in dir/out. Ops: idle:N (--control-idle),
   out:SUB (-O dir/SUB), fifo (a FIFO as the file, POSIX only), prepare (as
   the CLI does before its sandbox), readonly (chmod 0400), exists (print
   whether the file exists), start, send:LINE (append LINE), replace:LINE
   (another file holding LINE), tick:Q:F (the next tick, with Q queued links
   and F in flight), unlink, sleep:MS, end, mime:TYPE and size:KB:URL (is it
   refused?). */
/* The crawl state an envelope self-test needs. */
typedef struct st_envelope {
  char **filters;
  int filptr;
  robots_wizard robots;
} st_envelope;

/* Bind a filter array and a robots list to o. */
static void st_envelope_bind(httrackp *o, st_envelope *e) {
  memset(e, 0, sizeof(*e));
  assertf(filters_init(&e->filters, o->maxfilter, 0) != 0);
  filters_bind(o, &e->filters, &e->filptr);
  o->robotsptr = &e->robots;
}

static void st_envelope_free(httrackp *o, st_envelope *e) {
  checkrobots_free(&e->robots);
  o->robotsptr = NULL;
  freet(e->filters[0]);
  freet(e->filters);
}

/* Print the verdict on url. A start URL taken joins the envelope. */
static int st_envelope_test(httrackp *o, hts_link_origin origin,
                            const char *url) {
  hts_envelope env;
  static const char *const names[] = {"in", "host", "rule", "robots"};
  lien_adrfil af;

  if (ident_url_absolute(url, &af) < 0) {
    fprintf(stderr, "control-envelope: bad URL %s\n", url);
    return 1;
  }
  env = hts_control_envelope(o, origin, af.adr, af.fil);
  if (origin == HTS_ORIGIN_START && env == HTS_ENVELOPE_IN)
    hts_control_start_host(o, af.adr);
  printf("%s %s\n", url, names[env]);
  return 0;
}

/* Print whether the crawl may connect to text, an IP address or "unspec". */
static int st_addr_ok(const httrackp *o, const char *text) {
  SOCaddr a;

  SOCaddr_clear(a);
  if (inet_pton(AF_INET, text, &a.m_addr.in.sin_addr) == 1) {
    a.m_addr.in.sin_family = AF_INET;
#if HTS_INET6 != 0
  } else if (inet_pton(AF_INET6, text, &a.m_addr.in6.sin6_addr) == 1) {
    a.m_addr.in6.sin6_family = AF_INET6;
#endif
  } else if (strcmp(text, "unspec") != 0) {
    fprintf(stderr, "control-channel: bad address %s\n", text);
    return 1;
  }
  printf("addr %s %s\n", text, hts_control_addr_ok(o, &a) ? "ok" : "refused");
  return 0;
}

/* Print the URL and add nothing. A URL holding "stop" stops the run. */
static hts_add_result st_add(void *arg, const char *url) {
  httrackp *const o = (httrackp *) arg;

  printf("add %s\n", url);
  if (strstr(url, "stop") != NULL)
    hts_store_release_int(&o->state.stop, 1);
  return strstr(url, "exists") != NULL ? HTS_ADD_EXISTS : HTS_ADD_ADDED;
}

static int st_control_channel(httrackp *opt, int argc, char **argv) {
  httrackp *const o = hts_create_opt();
  st_envelope env;
  String starts = STRING_EMPTY;
  int ret = 0;
  int i;

  (void) opt;
  if (argc < 1 || o == NULL) {
    fprintf(stderr, "control-channel: takes <dir> <op>...\n");
    hts_free_opt(o);
    return 1;
  }
  st_envelope_bind(o, &env);
  hts_log_off(o);
  StringCopy(o->path_log, argv[0]);
  StringCat(o->path_log, "/out");
  StringCopy(o->path_html, StringBuff(o->path_log));
  StringCopy(o->control_file, argv[0]);
  StringCat(o->control_file, "/ctl.jsonl");
  for (i = 1; i < argc && ret == 0; i++) {
    const char *const op = argv[i];
    const char *const arg = strchr(op, ':') != NULL ? strchr(op, ':') + 1 : "";
    const char *const file = StringBuff(o->control_file);
    /* tick and paused print "LABEL: " first when written op@LABEL */
    const char *const at = strchr(op, '@');
    const int label_len = at != NULL ? (int) strlen(at + 1) : 0;
    const char *const label_sep = at != NULL ? ": " : "";

    if (strncmp(op, "idle:", 5) == 0) {
      o->control_idle = atoi(arg);
    } else if (strncmp(op, "out:", 4) == 0) {
      StringCopy(o->path_html, argv[0]);
      StringCat(o->path_html, "/");
      StringCat(o->path_html, arg);
      StringCopy(o->path_log, StringBuff(o->path_html));
    } else if (strcmp(op, "fifo") == 0) {
#ifdef _WIN32
      ret = 1;
#else
      ret = mkfifo(file, 0600) == 0 ? 0 : 1;
#endif
    } else if (strcmp(op, "prepare") == 0) {
      const hts_control_file_status status = hts_control_prepare(o);

      printf("prepare: %s\n", hts_control_file_why(status));
    } else if (strcmp(op, "readonly") == 0) {
#ifdef _WIN32
      ret = 1;
#else
      ret = chmod(file, 0400) == 0 ? 0 : 1;
#endif
    } else if (strcmp(op, "exists") == 0) {
      printf("exists=%d\n", fexist_utf8(file) ? 1 : 0);
    } else if (strcmp(op, "start") == 0) {
      if (hts_control_start(o, StringBuff(starts)))
        printf("started events=%d paused=%d idle=%d\n", o->events ? 1 : 0,
               o->state._hts_setpause, o->control_idle);
      else
        printf("start failed\n");
    } else if (strncmp(op, "send:", 5) == 0) {
      ret =
          st_append(file, arg, strlen(arg)) && st_append(file, "\n", 1) ? 0 : 1;
    } else if (strncmp(op, "replace:", 8) == 0) {
      ret = st_replace(file, arg) ? 0 : 1;
    } else if (strncmp(op, "tick:", 5) == 0) {
      const char *const f = strchr(arg, ':');

      Sleep(ST_TICK_WAIT_MS);
      hts_control_tick(o, atoi(arg), f != NULL ? atoi(f + 1) : 0);
      printf("%.*s%sstop=%d\n", label_len, at != NULL ? at + 1 : "", label_sep,
             hts_load_acquire_int(&o->state.stop));
    } else if (strcmp(op, "unlink") == 0) {
      ret = UNLINK(file) == 0 ? 0 : 1;
    } else if (strncmp(op, "sleep:", 6) == 0) {
      Sleep(atoi(arg));
    } else if (strcmp(op, "end") == 0) {
      hts_control_end(o);
      printf("ended events=%d paused=%d\n", o->events ? 1 : 0,
             o->state._hts_setpause);
    } else if (strncmp(op, "hosts:", 6) == 0) {
      StringCopy(o->control_hosts, arg);
    } else if (strncmp(op, "travel:", 7) == 0) {
      o->travel = *arg == 'e'   ? HTS_TRAVEL_EVERYWHERE
                  : *arg == 'd' ? HTS_TRAVEL_SAME_DOMAIN
                  : *arg == 'l' ? HTS_TRAVEL_SAME_TLD
                                : HTS_TRAVEL_SAME_ADDRESS;
    } else if (strncmp(op, "alias:", 6) == 0) {
      StringCopy(o->host_alias, arg);
    } else if (strncmp(op, "robots:", 7) == 0) {
      o->robots = atoi(arg);
    } else if (strncmp(op, "rule:", 5) == 0) {
      /* a rule given at launch */
      ret = filters_insert(o, o->wizard_filters + o->user_filters, arg) ? 0 : 1;
      o->user_filters++;
    } else if (strncmp(op, "crule:", 6) == 0) {
      /* a rule after the launch ones, as setfilters puts it */
      ret = filters_insert(o, env.filptr, arg) ? 0 : 1;
    } else if (strncmp(op, "deny:", 5) == 0) {
      /* deny:host:/path writes host's robots.txt */
      const char *const path = strchr(arg, '/');
      String host = STRING_EMPTY, body = STRING_EMPTY;

      StringMemcat(host, arg, path != NULL ? (size_t) (path - arg - 1) : 0);
      StringCat(body, "User-agent: *\nDisallow: ");
      StringCat(body, path != NULL ? path : "/");
      StringCat(body, "\n");
      robots_parse(NULL, &env.robots, StringBuff(host),
                   hts_span_at(StringBuff(body), StringLength(body)),
                   hts_buf_at(NULL, 0), HTS_TRUE, hts_buf_at(NULL, 0));
      StringFree(host);
      StringFree(body);
    } else if (strncmp(op, "read:", 5) == 0) {
      robots_mark_loaded(o, &env.robots, arg);
    } else if (strncmp(op, "unread:", 7) == 0) {
      /* Print unread with no add, a front-end add, then a --control add. */
      int unread[3];

      unread[0] = hts_control_robots_unread(o, arg);
      hts_control_adding(o, HTS_TRUE, HTS_FALSE);
      unread[1] = hts_control_robots_unread(o, arg);
      hts_control_adding(o, HTS_FALSE, HTS_FALSE);
      hts_control_adding(o, HTS_TRUE, HTS_TRUE);
      unread[2] = hts_control_robots_unread(o, arg);
      hts_control_adding(o, HTS_FALSE, HTS_TRUE);
      printf("%s unread=%d%d%d\n", arg, unread[0], unread[1], unread[2]);
    } else if (strncmp(op, "starts:", 7) == 0) {
      /* the start URLs, before start */
      StringCat(starts, arg);
      StringCat(starts, "\n");
    } else if (strncmp(op, "seed:", 5) == 0) {
      ret = st_envelope_test(o, HTS_ORIGIN_START, arg);
    } else if (strncmp(op, "link:", 5) == 0) {
      ret = st_envelope_test(o, HTS_ORIGIN_LINK, arg);
    } else if (strncmp(op, "add:", 4) == 0) {
      ret = st_envelope_test(o, HTS_ORIGIN_ADD_URL, arg);
    } else if (strncmp(op, "origin:", 7) == 0) {
      /* the origin of a link on link 0, inside an add with origin:add */
      if (strcmp(arg, "add") == 0)
        hts_control_adding(o, HTS_TRUE, HTS_TRUE);
      printf("origin=%s\n",
             hts_control_origin(o, 0) == HTS_ORIGIN_START ? "start" : "link");
      if (strcmp(arg, "add") == 0)
        hts_control_adding(o, HTS_FALSE, HTS_TRUE);
    } else if (strncmp(op, "mime:", 5) == 0) {
      const hts_boolean events = o->events;

      o->events = HTS_FALSE; /* no crawl exists to report the refusal on */
      printf("mime %s refused=%d\n", arg,
             hts_acceptmime(o, -1, "example.com", "/x", arg) == 1);
      o->events = events;
    } else if (strncmp(op, "size:", 5) == 0) {
      const char *const url =
          strchr(arg, ':') != NULL ? strchr(arg, ':') + 1 : "";
      lien_adrfil af;

      ret = ident_url_absolute(url, &af) < 0 ? 1 : 0;
      if (ret == 0)
        printf("size %ld %s refused=%d\n", atol(arg), url,
               hts_testlinksize(o, af.adr, af.fil, atol(arg)) == -1);
    } else if (strncmp(op, "event:", 6) == 0) {
      /* an event of the crawl, as control-break reads it */
      String copy = STRING_EMPTY;
      hts_break_event ev;
      lien_adrfil af;

      ret = st_break_event(arg, &copy, &ev, &af) ? 0 : 1;
      if (ret == 0 && ev.on == HTS_BREAK_FETCHED)
        hts_control_fetched(o, ev.adr, ev.fil, ev.status, ev.mime);
      else if (ret == 0 && ev.on == HTS_BREAK_QUEUED)
        hts_control_queued(o, ev.adr, ev.fil);
      else if (ret == 0)
        hts_control_refused(o, ev.adr, ev.fil, ev.text, ev.reason);
      StringFree(copy);
    } else if (strncmp(op, "challenge:", 10) == 0) {
      hts_control_challenge(o, arg);
    } else if (strncmp(op, "paused", 6) == 0 &&
               (op[6] == '\0' || op[6] == '@')) {
      printf("%.*s%spaused=%d\n", label_len, at != NULL ? at + 1 : "",
             label_sep, o->state._hts_setpause);
    } else if (strncmp(op, "refused-text:", 13) == 0) {
      /* refused-text:REASON TEXT: a link the parser cannot read */
      hts_span rest = hts_span_of(arg);
      const hts_span reason = hts_span_take_until(&rest, " ");
      int why;

      for (why = 0;
           why < HTS_REFUSAL_COUNT &&
           !hts_span_eq(hts_span_of(hts_refusal_name((hts_refusal) why)),
                        reason);
           why++)
        ;
      ret = why < HTS_REFUSAL_COUNT && rest.len != 0 ? 0 : 1;
      if (ret == 0)
        hts_events_refused_text(o, 0, hts_span_skip(rest, 1),
                                (hts_refusal) why);
    } else if (strncmp(op, "refusing:", 9) == 0) {
      lien_adrfil af;
      const char *rule;

      ret = ident_url_absolute(arg, &af) < 0 ? 1 : 0;
      if (ret == 0) {
        rule = hts_control_refusing_rule(o, af.adr, af.fil);
        printf("refusing %s %s\n", arg, rule != NULL ? rule : "-");
      }
    } else if (strcmp(op, "unpause") == 0) {
      hts_setpause(o, 0); /* as a front end does */
    } else if (strcmp(op, "stop") == 0) {
      hts_store_release_int(&o->state.stop, 1);
    } else if (strcmp(op, "apply") == 0) {
      /* no link is queued past ptr, so no backing pool is needed */
      hts_control_apply(o, NULL, o->lien_tot - 1, st_add, o);
      printf("rules=%d\n", env.filptr);
    } else if (strcmp(op, "apply-rules") == 0) {
      hts_control_apply(o, NULL, o->lien_tot - 1, NULL, NULL);
      printf("rules=%d\n", env.filptr);
    } else if (strcmp(op, "drain") == 0) {
      hts_control_drain(o);
    } else if (strncmp(op, "addr:", 5) == 0) {
      ret = st_addr_ok(o, arg);
    } else {
      fprintf(stderr, "control-channel: unknown op %s\n", op);
      ret = 1;
    }
  }
  hts_control_end(o);
  StringFree(starts);
  st_envelope_free(o, &env);
  hts_free_opt(o);
  return ret;
}

/* -#test=control-siphash: the SipHash-2-4 reference vectors of 0, 8 and 15
   bytes, then whether two readers draw two keys. */
static int st_control_siphash(httrackp *opt, int argc, char **argv) {
  /* key 00 01 .. 0f, read little-endian */
  const uint64_t k[2] = {0x0706050403020100ULL, 0x0f0e0d0c0b0a0908ULL};
  const char msg[15] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
  static const size_t lens[] = {0, 8, 15};
  hts_control_reader a, b;
  size_t i;

  (void) opt;
  (void) argc;
  (void) argv;
  for (i = 0; i < sizeof(lens) / sizeof(lens[0]); i++)
    printf("%016llx\n", (unsigned long long) hts_control_siphash24(
                            k, hts_span_at(msg, lens[i])));
  memset(&a, 0, sizeof(a));
  memset(&b, 0, sizeof(b));
  hts_control_reader_key(&a);
  hts_control_reader_key(&b);
  printf("keys differ=%d\n", memcmp(a.key, b.key, sizeof(a.key)) != 0 ? 1 : 0);
  return 0;
}

/* -#test=control-hosts <list>...: check each --control-hosts value. */
static int st_control_hosts(httrackp *opt, int argc, char **argv) {
  int i;

  (void) opt;
  for (i = 0; i < argc; i++) {
    char why[256];

    if (hts_control_hosts_ok(argv[i], HTS_BUF(why)))
      printf("ok\n");
    else
      printf("bad: %s\n", why);
  }
  return 0;
}

const struct selftest_entry selftests_control[] = {
    {"control-json", "<line>...",
     "parse each line as a --control command and print the outcome",
     st_control_json},
    {"control-file", "<file> <op>...",
     "drive the --control file reader over a file the ops write",
     st_control_file},
    {"control-idle", "<seconds> <op>...",
     "drive the --control-idle clock over timed commands and ticks",
     st_control_idle},
    {"control-channel", "<dir> <op>...",
     "drive --control on a fresh opt: start, commands, ticks, the envelope, "
     "apply and end",
     st_control_channel},
    {"control-hosts", "<list>...", "check each --control-hosts value",
     st_control_hosts},
    {"control-break", "<command> <event>...",
     "test events against one --control breakpoint", st_control_break},
    {"control-siphash", "",
     "print SipHash-2-4 reference vectors and whether two readers draw two "
     "keys",
     st_control_siphash},
    {NULL, NULL, NULL, NULL}};
