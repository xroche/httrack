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
/* HTTrack command channel (--control): an agent appends JSON   */
/* commands to a file, and the replies go to hts-events.jsonl.  */
/* ------------------------------------------------------------ */

#ifndef HTS_CONTROL_DEFH
#define HTS_CONTROL_DEFH

#include "htsmono.h"
#include "htsopt.h"
#include "htsstrings.h"
#include "htsurlport.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A command line longer than this is skipped and answered too_long. */
#define HTS_CONTROL_LINE_MAX 65536

/* The default --control-idle, in seconds. */
#define HTS_CONTROL_IDLE_DEFAULT 600

/* Where the reader stands inside a line. */
typedef enum hts_control_skip {
  HTS_CONTROL_READING,   /* pending holds the line read so far */
  HTS_CONTROL_SKIP_LONG, /* inside a line over HTS_CONTROL_LINE_MAX */
  HTS_CONTROL_SKIP_LOST  /* inside a line whose start was lost to a reset */
} hts_control_skip;

/* Reads the complete lines appended to a file since the last read. */
typedef struct hts_control_reader {
  LLint offset;   /* bytes of the file consumed so far */
  String pending; /* the start of a line whose '\n' has not come yet */
  hts_control_skip skip;
  hts_boolean after_newline; /* a '\n' of the file comes right before pending */
  hts_boolean known;         /* device and node hold the file's identity */
  uint64_t device;
  uint64_t node;
} hts_control_reader;

/* Called with each line, without its line end ('\n' or '\r\n'). Empty lines
   are skipped. too_long says the line was over HTS_CONTROL_LINE_MAX, and then
   the line is empty. */
typedef void (*hts_control_line_fn)(void *arg, hts_span line,
                                    hts_boolean too_long);

/* Feed data, the next bytes of the file, calling fn on each complete line. */
void hts_control_reader_feed(hts_control_reader *r, hts_span data,
                             hts_control_line_fn fn, void *arg);

/* Create path, empty, when it is missing. HTS_FALSE when it cannot be created
   or is not a regular file, such as a FIFO, which would block a read. */
HTS_CHECK_RESULT hts_boolean hts_control_file_ready(const char *path);

/* Start r at the end of path, so what the file holds now is never read.
   HTS_FALSE when path is not a regular file that can be read. */
HTS_CHECK_RESULT hts_boolean hts_control_reader_open(hts_control_reader *r,
                                                     const char *path);

/* What a hts_control_reader_poll() found. A shrunk or replaced file is read on
   from its new end, and a line cut there is skipped up to its '\n'. */
typedef enum hts_control_poll_result {
  HTS_CONTROL_POLL_OK,       /* read what was new, maybe nothing */
  HTS_CONTROL_POLL_SHRUNK,   /* the file is shorter than what was read */
  HTS_CONTROL_POLL_REPLACED, /* another file, or other bytes before offset */
  HTS_CONTROL_POLL_FAILED    /* the file could not be read */
} hts_control_poll_result;

/* Read the bytes appended to path since the last call and feed them. */
HTS_CHECK_RESULT hts_control_poll_result hts_control_reader_poll(
    hts_control_reader *r, const char *path, hts_control_line_fn fn, void *arg);

/* Release the pending bytes of r. */
void hts_control_reader_free(hts_control_reader *r);

typedef enum hts_control_error {
  HTS_CONTROL_OK = 0,
  HTS_CONTROL_BAD_JSON,    /* not JSON, or outside the strict grammar */
  HTS_CONTROL_TOO_LONG,    /* the line is over HTS_CONTROL_LINE_MAX */
  HTS_CONTROL_BAD_REQUEST, /* v, id or cmd missing or wrong, an unknown field */
  HTS_CONTROL_UNKNOWN_CMD, /* no such command */
  HTS_CONTROL_BAD_ARG,     /* a field of the wrong type */
  HTS_CONTROL_ENDING,      /* the run is stopping */
  HTS_CONTROL_ERROR_COUNT
} hts_control_error;

typedef enum hts_control_verb {
  HTS_CONTROL_PAUSE,
  HTS_CONTROL_RESUME,
  HTS_CONTROL_STOP,
  HTS_CONTROL_STATUS
} hts_control_verb;

typedef struct hts_control_request {
  hts_control_error error;
  String message; /* why, for an error */
  String id;      /* the id as JSON text, or empty when none was read */
  String cmd;     /* the cmd as given, or empty when none was read */
  hts_control_verb verb;
  hts_boolean keep_resume; /* stop now and keep the cache for --continue */
} hts_control_request;

/* Parse and check line into req, which the caller frees. Returns req->error. */
HTS_CHECK_RESULT hts_control_error hts_control_parse(hts_span line,
                                                     hts_control_request *req);

void hts_control_request_free(hts_control_request *req);

/* Append the fields of req's error reply to fields: ,"id":...,"ok":false,... */
void hts_control_reply_error(const hts_control_request *req, String *fields);

/* The --control-idle clock. It runs from the later of the last command and the
   start of the current pause. */
typedef struct hts_control_idle {
  hts_mono since;
  hts_boolean paused;
} hts_control_idle;

/* A command line came at now. */
void hts_control_idle_command(hts_control_idle *c, hts_mono now);

/* Should a crawl, paused or not at now, stop after seconds with no command?
   0 seconds never stops it. */
HTS_CHECK_RESULT hts_boolean hts_control_idle_due(hts_control_idle *c,
                                                  hts_boolean paused,
                                                  hts_mono now, int seconds);

/* Open --control at the start of a mirror: skip what the file holds, pause the
   crawl and write control_ready. HTS_TRUE without --control. HTS_FALSE, logged,
   when the file cannot be read. Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_control_start(httrackp *opt);

/* Read and run the new commands, at most every 100 ms. queued and in_flight
   are what the next status reply reports. Crawl thread only. */
void hts_control_tick(httrackp *opt, int queued, int in_flight);

/* Close --control, free its state, and undo the --events and the pause it
   turned on. Safe to call twice. */
void hts_control_end(httrackp *opt);

#ifdef __cplusplus
}
#endif

#endif
