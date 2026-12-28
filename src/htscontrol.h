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

#include "htsbuf.h"
#include "htsevents.h"
#include "htsmono.h"
#include "htsopt.h"
#include "htsstrings.h"
#include "htsurlport.h"

#include <stdint.h>

#ifndef HTS_DEF_FWSTRUCT_SOCaddr
#define HTS_DEF_FWSTRUCT_SOCaddr
typedef struct SOCaddr SOCaddr;
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef HTS_DEF_FWSTRUCT_struct_back
#define HTS_DEF_FWSTRUCT_struct_back
typedef struct struct_back struct_back;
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
  HTS_CONTROL_BAD_RULE,    /* hts_filter_rule_ok() refuses a rule */
  HTS_CONTROL_LIMIT,       /* too many URLs, rules or breakpoints */
  HTS_CONTROL_NO_MEMORY,
  HTS_CONTROL_ERROR_COUNT
} hts_control_error;

typedef enum hts_control_verb {
  HTS_CONTROL_PAUSE,
  HTS_CONTROL_RESUME,
  HTS_CONTROL_STOP,
  HTS_CONTROL_STATUS,
  HTS_CONTROL_ADD_URL,
  HTS_CONTROL_SETFILTERS,
  HTS_CONTROL_STEP,
  HTS_CONTROL_BREAKPOINT,
  HTS_CONTROL_CLEAR_BREAKPOINT
} hts_control_verb;

#define HTS_CONTROL_VERB_COUNT (HTS_CONTROL_CLEAR_BREAKPOINT + 1)

/* At most this many breakpoints are set at once. */
#define HTS_CONTROL_BREAKPOINTS_MAX 32

/* Events a breakpoint can watch. */
typedef enum hts_break_on {
  HTS_BREAK_FETCHED, /* a fetch of a URL ended */
  HTS_BREAK_QUEUED,  /* a link the crawl takes */
  HTS_BREAK_REFUSED  /* a link refused */
} hts_break_on;

#define HTS_BREAK_ON_COUNT (HTS_BREAK_REFUSED + 1)

/* Kinds of status a fetched breakpoint matches. */
typedef enum hts_break_status {
  HTS_BREAK_STATUS_ANY,
  HTS_BREAK_STATUS_CODE,  /* one HTTP code */
  HTS_BREAK_STATUS_CLASS, /* an HTTP class such as 5xx */
  HTS_BREAK_STATUS_ERROR  /* no HTTP answer, such as a timeout */
} hts_break_status;

/* A --control breakpoint: it pauses the crawl at its count-th match. */
typedef struct hts_breakpoint {
  String name;
  hts_break_on on;
  char *url;  /* the rule "+glob", or NULL for any URL */
  char *mime; /* the rule "+mime:glob", or NULL for any type */
  hts_break_status status_is;
  int status;         /* the code, or N of "Nxx" */
  hts_refusal reason; /* HTS_REFUSAL_NONE for any */
  LLint count;        /* the match that fires it */
  LLint hits;         /* the matches so far */
} hts_breakpoint;

/* One event a breakpoint can match. A link has adr and fil, or only text when
   it is unparsed. */
typedef struct hts_break_event {
  hts_break_on on;
  const char *adr;
  const char *fil;
  const char *text;
  int status;         /* fetched */
  const char *mime;   /* fetched, or NULL */
  hts_refusal reason; /* refused */
} hts_break_event;

/* Count ev against b. Return HTS_TRUE when ev is its count-th match. */
HTS_CHECK_RESULT hts_boolean hts_breakpoint_hit(hts_breakpoint *b,
                                                const hts_break_event *ev);

typedef struct hts_control_request {
  hts_control_error error;
  String message; /* why, for an error */
  String id;      /* the id as JSON text, or empty when none was read */
  String cmd;     /* the cmd as given, or empty when none was read */
  hts_control_verb verb;
  hts_boolean keep_resume; /* stop now and keep the cache for --continue */
  char **list;  /* add_url's URLs, or setfilters' rules as stored, or NULL */
  size_t count; /* in list */
  LLint files, bytes, seconds; /* step's budgets, 0 when not given */
  hts_breakpoint brk;          /* breakpoint's, or clear_breakpoint's name */
  hts_boolean all;             /* clear_breakpoint clears every breakpoint */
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
  uint64_t key[2];       /* the secret key of the hashes */
  hts_boolean keyed;     /* key is drawn */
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

/* Are a and b the same file, or will they be once created? Compares the
   files, not the spellings. HTS_TRUE when either cannot be resolved. */
HTS_CHECK_RESULT hts_boolean hts_same_file(const char *a, const char *b);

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
   hts_control_prepare() did, take the envelope's hosts from starts, the start
   URLs one per line (NULL for none), pause the crawl and write control_ready.
   HTS_TRUE without --control. HTS_FALSE, logged, when the file cannot be read.
   Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_control_start(httrackp *opt,
                                               const char *starts);

/* SipHash-2-4 of s under the 128-bit key k. */
HTS_CHECK_RESULT uint64_t hts_control_siphash24(const uint64_t k[2],
                                                hts_span s);

/* Draw r's secret key once, so the writer of the file cannot choose two lines
   with one key. */
void hts_control_reader_key(hts_control_reader *r);

/* Read and run the new commands, at most every 100 ms. queued and in_flight
   are what the next status reply reports. Crawl thread only. */
void hts_control_tick(httrackp *opt, int queued, int in_flight);

/* What became of one URL of an add_url. */
typedef enum hts_add_result {
  HTS_ADD_ADDED,
  HTS_ADD_EXISTS,         /* already known to the crawl */
  HTS_ADD_ENVELOPE,       /* on a host --control may not reach */
  HTS_ADD_ROBOTS,         /* robots.txt forbids it */
  HTS_ADD_ROBOTS_PENDING, /* its host's robots.txt failed, or never answered */
  HTS_ADD_FILTERED,       /* a rule given at launch refuses it */
  HTS_ADD_BAD_URL,        /* not a URL */
  HTS_ADD_MAX_LINKS,      /* -#L is reached */
  HTS_ADD_MIME,           /* its type is refused */
  HTS_ADD_NO_MEMORY,
  HTS_ADD_NOT_APPLIED,   /* the run ended first */
  HTS_ADD_ROBOTS_QUEUED, /* its host's robots.txt is queued: tried again */
  HTS_ADD_RESULT_COUNT
} hts_add_result;

/* Add url to the crawl, as the front end's add does. */
typedef hts_add_result (*hts_control_add_fn)(void *arg, const char *url);

/* Apply the add_url and setfilters commands queued, in order, dropping the
   queued links after ptr that new rules refuse, and write an applied event for
   each. An add_url with a URL whose robots.txt is queued writes it once that
   robots.txt answers. With add NULL, stop at the first add_url. Nothing is
   applied once the run is stopping: the URLs of an add_url not tried yet are
   not_applied. Crawl thread only. */
void hts_control_apply(httrackp *opt, struct_back *sback, int ptr,
                       hts_control_add_fn add, void *arg);

/* Apply the front end's rules, then the --control commands, as
   hts_apply_live_filters() and hts_control_apply() do. Crawl thread only. */
void hts_apply_user_changes(httrackp *opt, struct_back *sback, int ptr,
                            hts_control_add_fn add, void *arg);

/* Answer each unapplied add_url and setfilters with a not_applied event,
   before the run's last event. Crawl thread only. */
void hts_control_drain(httrackp *opt);

/* Where a link the envelope judges comes from. */
typedef enum hts_link_origin {
  HTS_ORIGIN_START,   /* a start URL given at launch, or one of its redirects */
  HTS_ORIGIN_LINK,    /* found by the crawl */
  HTS_ORIGIN_ADD_URL, /* named by an add_url */
} hts_link_origin;

/* Where a link stands against the --control envelope. */
typedef enum hts_envelope {
  HTS_ENVELOPE_IN,
  HTS_ENVELOPE_HOST,   /* a host commands may not reach */
  HTS_ENVELOPE_RULE,   /* a rule below the control layer refuses it */
  HTS_ENVELOPE_ROBOTS, /* robots.txt forbids it, whatever the command rules */
} hts_envelope;

/* Does the envelope let the crawl take adr fil? A start URL gets the host test
   only. Changes nothing. Always HTS_ENVELOPE_IN without --control. Crawl
   thread only. */
HTS_CHECK_RESULT hts_envelope hts_control_envelope(httrackp *opt,
                                                   hts_link_origin origin,
                                                   const char *adr,
                                                   const char *fil);

/* The origin of a link found on link ptr: a start URL is found on the primary
   page, outside an add. Crawl thread only. */
HTS_CHECK_RESULT hts_link_origin hts_control_origin(const httrackp *opt,
                                                    int ptr);

/* Mark the links judged from now on as found by an added URL, until a call
   with on HTS_FALSE and the same clamp. clamp: the add came from --control.
   Calls nest. Crawl thread only. */
void hts_control_adding(httrackp *opt, hts_boolean on, hts_boolean clamp);

/* How many rules, at the start of the filter list, sit below the --control
   layer? -1 without --control. Crawl thread only. */
HTS_CHECK_RESULT int hts_control_rules_below(const httrackp *opt);

/* The rule of the --control layer that refuses adr fil, or NULL when none
   decides or without --control. It is valid until the next
   hts_control_apply(). Crawl thread only. */
HTS_CHECK_RESULT const char *hts_control_refusing_rule(const httrackp *opt,
                                                       const char *adr,
                                                       const char *fil);

/* Does an add_url wait for a robots.txt? Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_control_awaits_robots(const httrackp *opt);

/* Is an add from --control in progress? Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_control_in_add(const httrackp *opt);

/* Is the robots.txt of adr unread at -s1 or above, inside an add from
   --control? Such an add fetches nothing on adr yet. Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_control_robots_unread(httrackp *opt,
                                                       const char *adr);

/* Count the host of adr, a start URL's redirect the crawl took, in the
   envelope, unless --control-hosts gave the hosts. Crawl thread only. */
void hts_control_start_host(httrackp *opt, const char *adr);

/* May the crawl connect to addr? Under --control, a local address (see
   hts_addr_is_local) is refused unless a start URL resolved to it at the
   start. Without --control, every address may. Read-only, so any thread may
   call it while the crawl runs. */
HTS_CHECK_RESULT hts_boolean hts_control_addr_ok(const httrackp *opt,
                                                 const SOCaddr *addr);

/* Is list a valid --control-hosts value? Empty is. Else HTS_FALSE with why
   in dst. */
HTS_CHECK_RESULT hts_boolean hts_control_hosts_ok(const char *list,
                                                  hts_buf dst);

/* A fetch of adr fil ended with status and mime (NULL when unknown), from the
   network or the cache. Count it once per URL for step, and test the fetched
   breakpoints on every call. Crawl thread only. */
void hts_control_fetched(httrackp *opt, const char *adr, const char *fil,
                         int status, const char *mime);

/* The crawl takes the link adr fil: a probe of it or of a redirect target is
   about to wait for a slot, or it is recorded. Test the queued breakpoints,
   once per URL. Crawl thread only. */
void hts_control_queued(httrackp *opt, const char *adr, const char *fil);

/* The link adr fil, or the page's text when adr is NULL, was refused for why:
   test the refused breakpoints. --events must be on, as --control makes it.
   Crawl thread only. */
void hts_control_refused(httrackp *opt, const char *adr, const char *fil,
                         const char *text, hts_refusal why);

/* A challenge at url, with no login, paused the crawl: say so, after the idle
   event due if any. Crawl thread only. */
void hts_control_challenge(httrackp *opt, const char *url);

/* Close --control, free its state, and undo the --events and the pause it
   turned on. Remove the file if this run made it and never started. Safe to
   call twice. */
void hts_control_end(httrackp *opt);

#ifdef __cplusplus
}
#endif

#endif
