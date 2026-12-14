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

/* A command line longer than this is answered too_long. */
#define HTS_CONTROL_LINE_MAX 65536

/* A larger command file is not read, and gets one control_error too_big. */
#define HTS_CONTROL_FILE_MAX (1024 * 1024)

/* The default --control-idle, in seconds. */
#define HTS_CONTROL_IDLE_DEFAULT 600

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

/* Parse and check line into req, which the caller frees. req->error says
   whether it is a valid command. */
void hts_control_parse(hts_span line, hts_control_request *req);

void hts_control_request_free(hts_control_request *req);

/* Append the fields of req's error reply to fields: ,"id":...,"ok":false,... */
void hts_control_reply_error(const hts_control_request *req, String *fields);

/* What a stat of the command file says. */
typedef struct hts_control_meta {
  LLint size;
  LLint mtime; /* seconds since 1970 */
  long mtime_ns;
  uint64_t device;
  uint64_t node;
  unsigned long links;
  hts_boolean created; /* the open made the file */
} hts_control_meta;

/* Reads the whole command file when it may have changed, and at least every
   second whatever its stat says, and runs each line once: a line by its id, a
   line with no usable id by its bytes. */
typedef struct hts_control_reader {
  hts_boolean known;   /* meta, hash and next_read describe the last read */
  hts_boolean settled; /* a later write changes mtime, so a same stat may mean
                          the same bytes until next_read */
  hts_boolean too_big; /* the file is over HTS_CONTROL_FILE_MAX */
  hts_control_meta meta;
  hts_mono next_read;
  uint64_t hash1, hash2; /* of the bytes last read */
  unsigned reads;        /* for the self-test: whole reads, */
  unsigned feeds;        /* reads of new bytes, */
  unsigned parses;       /* and lines parsed */
  uint64_t *seen; /* open addressing, 0 free: the hashes of each line and id */
  size_t seen_cap, seen_count;
} hts_control_reader;

/* Called once per new line, without its line end, with what it parses to. A
   line over HTS_CONTROL_LINE_MAX is not parsed: req says too_long. */
typedef void (*hts_control_line_fn)(void *arg, hts_span line,
                                    hts_control_request *req);

/* Call fn on each complete line of text, the whole command file, that r has
   not seen yet. A last line with no '\n' is still being written, so it waits.
   Empty lines are skipped. */
void hts_control_reader_feed(hts_control_reader *r, hts_span text,
                             hts_control_line_fn fn, void *arg);

typedef enum hts_control_file_status {
  HTS_CONTROL_FILE_OK,
  HTS_CONTROL_FILE_UNUSABLE,  /* cannot be created, opened or read */
  HTS_CONTROL_FILE_NOT_PLAIN, /* a link, a FIFO, a folder, or several names */
  HTS_CONTROL_FILE_FOREIGN,   /* holds something else than commands */
  HTS_CONTROL_FILE_IN_OUTPUT, /* in a folder the crawl writes */
  /* the cookie jar, a debug file, or a link target in an -O folder */
  HTS_CONTROL_FILE_CRAWL_FILE,
  HTS_CONTROL_FILE_STATUS_COUNT
} hts_control_file_status;

/* Check that path can be the command file: missing in a folder that exists,
   or a plain file with one name whose lines that are not blank are all valid
   commands. With start, create it when missing and empty it, through the same
   open file. *made, if not NULL, describes the file opened, and made->created
   says whether this call made it. */
HTS_CHECK_RESULT hts_control_file_status hts_control_file_prepare(
    const char *path, hts_boolean start, hts_control_meta *made);

/* hts_control_file_prepare() on the command file of opt, which must first be
   neither the --cookies-file jar nor a debug file, and be outside every folder
   the crawl writes: the -O folders and the folders the links right inside them
   lead to, the folder above the mirror with the top index, and the folder of a
   WARC path. */
HTS_CHECK_RESULT hts_control_file_status hts_control_file_check(
    const httrackp *opt, hts_boolean start, hts_control_meta *made);

/* Why status refuses a file, as the end of a sentence naming it. */
const char *hts_control_file_why(hts_control_file_status status);

typedef enum hts_control_poll_result {
  HTS_CONTROL_POLL_OK,      /* ran the new lines, maybe none */
  HTS_CONTROL_POLL_TOO_BIG, /* the file just went over HTS_CONTROL_FILE_MAX */
  HTS_CONTROL_POLL_FAILED   /* the file could not be read */
} hts_control_poll_result;

/* Read path again if it may have changed or now is past r's next_read, and
   feed it. A missing file holds no line. */
HTS_CHECK_RESULT hts_control_poll_result
hts_control_reader_poll(hts_control_reader *r, const char *path, hts_mono now,
                        hts_control_line_fn fn, void *arg);

/* Forget what r has seen. */
void hts_control_reader_free(hts_control_reader *r);

/* The --control-idle clock. It runs from the later of the last command and the
   start of the current pause. */
typedef struct hts_control_idle {
  hts_mono since;
  hts_boolean paused;
} hts_control_idle;

/* A command line came at now. */
void hts_control_idle_command(hts_control_idle *c, hts_mono now);

/* Record whether the crawl is paused at now, then say whether it should stop,
   having been paused with no command for seconds. 0 seconds never stops it. */
HTS_CHECK_RESULT hts_boolean hts_control_idle_tick(hts_control_idle *c,
                                                   hts_boolean paused,
                                                   hts_mono now, int seconds);

/* Create or empty the command file of opt before a sandbox applies, so that
   the sandbox grants it for reading only, and hts_control_start() reads it as
   it is. A file made here is removed if the crawl never starts. */
HTS_CHECK_RESULT hts_control_file_status hts_control_prepare(httrackp *opt);

/* Open --control at the start of a mirror: empty the file unless
   hts_control_prepare() did, pause the crawl and write control_ready.
   HTS_TRUE without --control. HTS_FALSE, logged, when the file cannot be read.
   Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_control_start(httrackp *opt);

/* Read and run the new commands, at most every 100 ms. queued and in_flight
   are what the next status reply reports. Crawl thread only. */
void hts_control_tick(httrackp *opt, int queued, int in_flight);

/* Close --control, free its state, and undo the --events and the pause it
   turned on. Remove the file if this run made it and never started. Safe to
   call twice. */
void hts_control_end(httrackp *opt);

#ifdef __cplusplus
}
#endif

#endif
