/* ------------------------------------------------------------ */
/*
HTTrack Website Copier, Offline Browser for Windows and Unix
Copyright (C) 1998 Xavier Roche and other contributors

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
/* File: HTTrack definition file for library usage              */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/**
 * @file httrack-library.h
 * @brief Public C API for embedding the HTTrack mirroring engine.
 *
 * Two ways to drive the engine, both supported and used by real consumers:
 *  - argv path: build an argv vector and call hts_main()/hts_main2(), exactly
 *    as the command-line tool is configured.
 *  - struct/callback path: hts_create_opt(), install callbacks with
 *    CHAIN_FUNCTION(), then hts_main2(), then hts_free_opt().
 *
 * Typical lifecycle: hts_init() once per process, then per mirror
 * hts_create_opt() -> CHAIN_FUNCTION() -> hts_main2() (blocking) ->
 * hts_get_stats()/hts_errmsg() -> hts_free_opt().
 *
 * Threading: hts_main2() blocks the calling thread. hts_request_stop(),
 * hts_has_stopped(), hts_get_transfers() and hts_get_stats_copy() are safe to
 * call for the same opt from another thread while the mirror runs.
 * hts_free_opt() must not run until hts_has_stopped() is true, which
 * hts_wait_stopped() waits for with a timeout. Do not call hts_get_transfers()
 * or hts_get_stats_copy() during or after hts_free_opt().
 *
 * Most of the rest is shared utility code: URL escaping and normalization,
 * MIME typing, directory iteration, locks, worker threads and a UTF-8 file API.
 */

#ifndef HTTRACK_DEFLIB
#define HTTRACK_DEFLIB

/* CHAIN_FUNCTION() below dereferences httrackp and t_hts_callbackarg. */
#include "htsdefines.h"
#include "htsopt.h"
#include "htsbrowserlogin.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "htsglobal.h"

#ifndef _WIN32
#include <inttypes.h>
#endif
#include <stdarg.h>

#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
/** Holds one mirror's options, from hts_create_opt() to hts_free_opt(). */
typedef struct httrackp httrackp;
#endif
#ifndef HTS_DEF_FWSTRUCT_strc_int2bytes2
#define HTS_DEF_FWSTRUCT_strc_int2bytes2
/** The int2* formatters write their result into this caller-owned scratch. */
typedef struct strc_int2bytes2 strc_int2bytes2;
#endif
#ifndef HTS_DEF_DEFSTRUCT_hts_log_type
#define HTS_DEF_DEFSTRUCT_hts_log_type

/** Log severity levels, most to least severe. A message is emitted only if its
    level is <= opt->debug. LOG_ERRNO is a flag OR'd into the level to append
    ": <strerror(errno)>" to the message. */
typedef enum hts_log_type {
  LOG_PANIC,         /**< Fatal condition. */
  LOG_ERROR,         /**< Error. */
  LOG_WARNING,       /**< Warning. */
  LOG_NOTICE,        /**< Notice; the default opt->debug level. */
  LOG_INFO,          /**< Informational. */
  LOG_DEBUG,         /**< Debug detail. */
  LOG_TRACE,         /**< Most verbose tracing. */
  LOG_ERRNO = 1 << 8 /**< Flag: append strerror(errno) to the message. */
} hts_log_type;
#endif
#ifndef HTS_DEF_FWSTRUCT_hts_stat_struct
#define HTS_DEF_FWSTRUCT_hts_stat_struct
/** Holds the running mirror statistics. htsopt.h declares the fields. */
typedef struct hts_stat_struct hts_stat_struct;
#endif

/** Assertion/error handler. Receives the failed expression text, source file,
    and line. The strings are valid only for the duration of the call; do not
    retain them. The process aborts when the handler returns, and leaving it by
    longjmp leaves the engine damaged, so it may only report, not resume. */
#ifndef HTS_DEF_FWSTRUCT_htsErrorCallback
#define HTS_DEF_FWSTRUCT_htsErrorCallback
typedef void (*htsErrorCallback)(const char *msg, const char *file, int line);
#endif

/* Helpers for plugging callbacks */

/**
 * Install callback FUNCTION into OPT->callbacks_fun->MEMBER, ahead of any
 * callback already there (whose function and carg stay reachable through
 * CALLBACKARG_PREV_FUN/CALLBACKARG_PREV_CARG). ARGUMENT is an optional user
 * pointer, read inside the callback with CALLBACKARG_USERDEF(). What this
 * allocates is freed by hts_free_opt(), and an allocation failure crashes.
 */
#define CHAIN_FUNCTION(OPT, MEMBER, FUNCTION, ARGUMENT)                        \
  do {                                                                         \
    t_hts_callbackarg *carg =                                                  \
        (t_hts_callbackarg *) hts_malloc(sizeof(t_hts_callbackarg));           \
    carg->userdef = (ARGUMENT);                                                \
    carg->prev.fun = (void *) (OPT)->callbacks_fun->MEMBER.fun;                \
    carg->prev.carg = (OPT)->callbacks_fun->MEMBER.carg;                       \
    (OPT)->callbacks_fun->MEMBER.fun = (FUNCTION);                             \
    (OPT)->callbacks_fun->MEMBER.carg = carg;                                  \
  } while (0)

/* The helpers below matter only when a callback was already installed before
   CHAIN_FUNCTION(), which a plugin loaded by hts_create_opt() may have done. */

/** Inside a chained callback, return the ARGUMENT pointer originally passed to
    CHAIN_FUNCTION(), or NULL when CARG is NULL. */
#define CALLBACKARG_USERDEF(CARG) (((CARG) != NULL) ? (CARG)->userdef : NULL)

/** Return the callback of type NAME that this one chained over, cast to its
    function-pointer type, or NULL. Call it to forward to the prior handler. */
#define CALLBACKARG_PREV_FUN(CARG, NAME)                                       \
  ((t_hts_htmlcheck_##NAME)(((CARG) != NULL) ? (CARG)->prev.fun : NULL))

/** Return the carg of the callback this one chained over (pass it when
   forwarding to the CALLBACKARG_PREV_FUN result), or NULL. */
#define CALLBACKARG_PREV_CARG(CARG)                                            \
  (((CARG) != NULL) ? (CARG)->prev.carg : NULL)

/* Functions */

/* Initialization */
/** Initialize the engine, once per process, before hts_create_opt() or
    hts_main(). Later calls do nothing until hts_uninit(), and it is not
    thread-safe, so call it from one thread. Reads $HTS_LOG for the debug
    level. Always returns 1. */
HTSEXT_API int hts_init(void);

/** Release what hts_init() set up. Call it only when no other thread uses
    the engine. A later hts_init() sets it up again. Always returns 1. */
HTSEXT_API int hts_uninit(void);

/** Block until every worker spawned by hts_newthread() has finished, including
    the calling thread, if hts_newthread() started it. hts_wait_stopped() waits
    per opt. */
HTSEXT_API void htsthread_wait(void);

/* Main functions */
/** hts_main()/hts_main2() exit code for a mirror that started and then gave up,
    for example on a write it cannot retry or on a link table it cannot grow
    past -#L. A failure before any mirror starts returns -1 or 1 instead, and a
    mirror that met --max-time or --max-size returns 0. The value is 3 to stay
    clear of the 2 hts_is_exiting() reports for a run that saw no connection. */
#define HTS_EXIT_MIRROR_ABORTED 3

/** hts_main()/hts_main2() exit code for a mirror that ran to the end but whose
    WARC archive is incomplete or could not be created. An abort or a refused
    command line wins. */
#define HTS_EXIT_WARC_INCOMPLETE 4

/* The exit codes --exit-outcome adds, one per hts-run.json outcome. Without
   it, each of these mirrors returns 0. */
/** -M or -E stopped the mirror. */
#define HTS_EXIT_CAPPED 5
/** A signal or the caller stopped the mirror. */
#define HTS_EXIT_INTERRUPTED 6
/** Nothing came in, so the previous mirror was restored. */
#define HTS_EXIT_FAILED 7
/** An output file or hts-run.json could not be written. */
#define HTS_EXIT_OUTPUT_LOST 8

/** Run a full mirror from a command-line argv (argv[0] is ignored, as in
   main()). Creates a fresh option set, runs the engine, and frees it. Returns
   the engine exit code. Call hts_init() first. */
HTSEXT_API int hts_main(int argc, char **argv);

/** Run a full mirror using a caller-supplied option set. Use this instead of
    hts_main() to set options or plug callbacks on opt first. Blocks until the
    mirror ends. The caller keeps ownership of opt and must release it with
    hts_free_opt().

    Returns 0 when the mirror ran to the end, HTS_EXIT_MIRROR_ABORTED when the
    engine aborted it, HTS_EXIT_WARC_INCOMPLETE when it ran to the end but
    its WARC archive is incomplete or missing, and -1 or 1 for a command line
    it refused before any mirror started; hts_errmsg() describes any non-zero
    return. A mirror the caller stopped itself (hts_request_stop(), a callback
    returning 0, SIGINT on the command line) still returns 0, because it ended
    as asked, unless its WARC archive is incomplete. --exit-outcome gives it
    one of the codes above instead. */
HTSEXT_API int hts_main2(int argc, char **argv, httrackp *opt);

/* Options handling */
/** Allocate and default-initialize an option set, preloading the bundled parser
    modules. Returns a heap object the caller owns and must release with
    hts_free_opt(). Does not return NULL on allocation failure. */
HTSEXT_API httrackp *hts_create_opt(void);

/** Free an option set created by hts_create_opt() (callback chains, plugged
    modules, DNS cache, owned strings, and the structure). NULL is accepted. The
    pointer is invalid afterward. Do not call while a mirror is running on that
    opt; wait until hts_has_stopped() is true. */
HTSEXT_API void hts_free_opt(httrackp *opt);

/** Return sizeof(httrackp) as the library sees it, which is the size
    hts_create_opt() allocates. */
HTSEXT_API size_t hts_sizeof_opt(void);

/** Compare the struct sizes a front end was compiled with against the
    library's. Returns NULL when they agree, else a message naming the first
    struct that differs and both sizes, valid until this thread's next call.
    httrackp and htsblk reach a front end only through library pointers, so
    they may be smaller there. lien_back is indexed as an array, and HTS_STAT
    is copy-relocated at the front end's size, so those two must match exactly.
    It never aborts, and is safe on any thread, before hts_init() too. Call it
    through HTS_ABI_CHECK(). */
HTS_CHECK_RESULT HTSEXT_API const char *hts_abi_check(size_t opt_size,
                                                      size_t stat_size,
                                                      size_t back_size,
                                                      size_t blk_size);

/** hts_abi_check() with the sizes this compilation unit sees. */
#define HTS_ABI_CHECK()                                                        \
  hts_abi_check(sizeof(httrackp), sizeof(hts_stat_struct), sizeof(lien_back),  \
                sizeof(htsblk))

/** Refresh HTS_STAT's error, warning, info, transport-failure and Multipath TCP
    counters from @p opt and return &HTS_STAT, or NULL if @p opt is NULL. It
    also zeroes HTS_STAT.stat_nsocket, .nbk and .nb, so read those first. */
HTS_CHECK_RESULT HTSEXT_API const hts_stat_struct *hts_get_stats(httrackp *opt);

/** A mirror's statistics, as hts_get_stats_copy() copies them. stat stays the
    last member, because hts_stat_struct grows at its tail. */
typedef struct hts_mirror_stats {
  size_t struct_size;   /**< bytes of this struct the engine filled */
  int lien_n;           /**< links processed so far */
  int lien_tot;         /**< links found so far */
  hts_stat_struct stat; /**< HTS_STAT as the engine last published it */
} hts_mirror_stats;

/** Copy the statistics of the mirror on @p opt into @p out. Unlike
    hts_get_stats(), it zeroes nothing. The engine refreshes the copy at each
    loop tick, so the end callback sees the last tick's. hts_main2() publishes
    the final copy just before hts_has_stopped() turns true, and it stays
    readable until hts_free_opt(). Any thread may call this. stat.nbk, .nb and
    .stat_nsocket come from the shared HTS_STAT, which hts_get_stats() zeroes.
    @param elem_size sizeof(*out), as HTS_GET_STATS_COPY() passes it.
    @return 1 when @p out holds a copy, 0 when no tick or hts_main2() has
    published one yet (@p out is zeroed except struct_size), and -1 for a NULL
    argument or an @p elem_size smaller than the first version of
    hts_mirror_stats. */
HTS_CHECK_RESULT HTSEXT_API int
hts_get_stats_copy(httrackp *opt, hts_mirror_stats *out, size_t elem_size);

/** hts_get_stats_copy() with the element size taken from @p out. */
#define HTS_GET_STATS_COPY(opt, out)                                           \
  hts_get_stats_copy((opt), (out), sizeof(*(out)))

/** How the last mirror on an opt ended, as hts_get_mirror_outcome() reports
    it. A value a later engine adds is above HTS_MIRROR_ERROR. */
typedef enum hts_mirror_outcome {
  HTS_MIRROR_NOT_ENDED = 0, /**< running, never started, or killed */
  HTS_MIRROR_COMPLETE,      /**< ran to the end */
  HTS_MIRROR_CAPPED,        /**< -M or -E stopped it */
  HTS_MIRROR_INTERRUPTED,   /**< a signal or the front end stopped it */
  HTS_MIRROR_ROLLED_BACK,   /**< nothing came in, so the previous mirror is
                                 restored */
  HTS_MIRROR_ERROR          /**< the engine gave up, or an output was lost */
} hts_mirror_outcome;

/** How the last mirror on @p opt ended, as hts-run.json records it. Call it
    after hts_main2() returns or from the end callback. A NULL @p opt reads as
    HTS_MIRROR_NOT_ENDED. When @p reason is not NULL, it receives the
    hts-run.json reason name, such as "max_size", or NULL when there is none. */
HTS_CHECK_RESULT HTSEXT_API hts_mirror_outcome
hts_get_mirror_outcome(const httrackp *opt, const char **reason);

/** What a transfer slot is doing, as hts_get_transfers() reports it. A state
    a later engine adds reads as HTS_TRANSFER_OTHER. */
typedef enum hts_transfer_state {
  HTS_TRANSFER_OTHER = 0,  /**< a state this header does not name */
  HTS_TRANSFER_DNS,        /**< resolving the host name */
  HTS_TRANSFER_CONNECTING, /**< waiting for connect() to finish */
  HTS_TRANSFER_TLS,        /**< running the TLS handshake */
  HTS_TRANSFER_REQUEST,    /**< request sent, headers still coming */
  HTS_TRANSFER_RECEIVE,    /**< reading the body, chunked or not */
  HTS_TRANSFER_FTP,        /**< an FTP worker owns the slot */
  HTS_TRANSFER_KEEPALIVE,  /**< idle keep-alive socket */
  HTS_TRANSFER_DONE        /**< transfer over, result not taken yet */
} hts_transfer_state;

/** One active transfer, as hts_get_transfers() copies it. Every string is
    NUL-terminated. The struct only ever grows by appending fields. */
typedef struct hts_transfer {
  size_t struct_size;  /**< bytes of this struct the engine filled */
  int slot;            /**< slot index, as the loop callback's back[] has it */
  hts_boolean current; /**< Is this the slot the engine is waiting on? */
  hts_transfer_state state; /**< what the slot is doing */
  int statuscode;           /**< HTTP code, or a negative engine error code */
  LLint size_done, size_total; /**< bytes read; total, or -1 if unknown */
  char url_adr[HTS_URLMAXSIZE * 2], url_fil[HTS_URLMAXSIZE * 2];
  char url_sav[HTS_URLMAXSIZE * 2]; /**< for hts_cancel_file_push() */
  char location[HTS_URLMAXSIZE * 2];
  char mime[HTS_MIMETYPE_SIZE], charset[64], msg[80];
  char info[256];        /**< status text, set for FTP */
  hts_boolean http11;    /**< Was the request sent as HTTP/1.1? */
  hts_boolean chunked;   /**< Does the reply use chunked encoding? */
  hts_boolean in_chunk;  /**< the slot is inside a chunk of a chunked reply */
  hts_boolean is_update; /**< Does this transfer update an earlier mirror? */
  hts_boolean not_modified; /**< Was the file unchanged, so not transferred? */
  hts_boolean compressed;   /**< Is the body compressed? */
  hts_boolean is_write;     /**< Does the body go to disk rather than memory? */
  hts_boolean is_file;      /**< Is it read from a file rather than a socket? */
  hts_boolean test_mode;    /**< Is this a link test that sends only a HEAD? */
  hts_boolean head_request; /**< Was the request a HEAD? */
  LLint chunk_size;         /**< size of the chunk being read */
  unsigned int id; /**< the transfer's id, new each time a slot is taken, for
                        hts_cancel_transfer() */
} hts_transfer;

/** Copy the active transfers of the mirror running on @p opt into @p out.
    Free slots are skipped, and rows start at the slot the engine waits on.
    The engine copies its slots at each loop tick, so the rows are at most one
    tick old. The first call on an opt only turns the copy on and returns 0,
    so rows appear from the next tick. After the mirror ends, the call returns
    0. Any thread may call this, the loop callback included. A row is large
    (about 9 KB), so allocate rows rather than putting many on the stack.

    @param opt the running mirror.
    @param out the rows to fill, or NULL with @p n == 0 to ask for the count.
    @param n the number of rows @p out holds.
    @param elem_size sizeof(*out), as HTS_GET_TRANSFERS() passes it.
    @return the number of active transfers, which may exceed @p n. -1 for a
    NULL @p opt, a NULL @p out with n > 0, an @p elem_size below the first
    published hts_transfer, or no memory. */
HTS_CHECK_RESULT HTSEXT_API int
hts_get_transfers(httrackp *opt, hts_transfer *out, size_t n, size_t elem_size);

/** hts_get_transfers() with the element size taken from @p out. */
#define HTS_GET_TRANSFERS(opt, out, n)                                         \
  hts_get_transfers((opt), (out), (n), sizeof(*(out)))

/** Ask the engine to cancel the transfer a hts_get_transfers() row shows, by
    the row's @p slot and @p id. Any thread may call this. The engine acts at
    its next tick. It cancels only if the slot still holds that transfer, so a
    slot reused since the row was read is left alone. A cancelled file is
    given up as an error.
    @return HTS_TRUE means the cancel is queued, not done: the engine still
    skips it if the transfer ends first. It returns HTS_FALSE for a NULL
    @p opt, a slot and id that no row of the last tick shows, or a full queue.
 */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_cancel_transfer(httrackp *opt,
                                                            int slot,
                                                            unsigned int id);

/** Running mirror statistics, one block per process, so two mirrors at once
    overwrite each other's numbers. The engine's threads write it with no lock,
    so a front end reading it during a mirror can see fields that disagree. */
extern HTSEXT_API hts_stat_struct HTS_STAT;

/** Install the process-global assertion/error callback (NULL clears it). Not
    per-opt, and not safe to change while a mirror runs. */
HTSEXT_API void hts_set_error_callback(htsErrorCallback handler);

/** Return the current process-global error callback, or NULL. */
HTSEXT_API htsErrorCallback hts_get_error_callback(void);

/* Logging */
/** Legacy: write prefix then msg to opt->log. Returns 0 if written, 1 if
    opt->log is NULL. Prefer hts_log_print(). */
/* api-lint: check-result hts_log ok: exported, no log file is no error */
HTSEXT_API hts_boolean hts_log(httrackp *opt, const char *prefix,
                               const char *msg);

/** printf-style log at level @p type (an hts_log_type, optionally |LOG_ERRNO).
    Forwards to the registered log callback, and when the level is <= opt->debug
    also to opt->log. @p format must be non-NULL. */
HTSEXT_API void hts_log_print(httrackp *opt, int type,
                              HTS_FORMAT_STRING const char *format, ...)
    HTS_PRINTF_FUN(3, 4);

/** Install the process-global log callback the engine invokes for
   every message, regardless of opt->debug (NULL clears it). Not per-opt:
   chain the log hook for that. */
HTSEXT_API void
hts_set_log_vprint_callback(void (*callback)(httrackp *opt, int type,
                                             const char *format, va_list args));

/* Infos */
/** Static build-features string (TLS, zlib, ipv6, and so on). Process-global
    storage; do not free or modify. */
HTSEXT_API const char *hts_is_available(void);

/** Is the optional feature @p name built in? The names, in any case, are
    "ipv6", "tls", "brotli", "zstd", "mptcp", "bundle-headers", "live-login",
    "challenge-hook", "bundle-login", "challenge-target", "winprofile-dropped"
    and "bundle-cookies". "bundle-headers" names the hts_bundle_write() call,
   "bundle-cookies" its cookies field, "live-login" hts_add_cookie() and
   hts_reload_bundles(), "winprofile-dropped" hts_winprofile_argv_dropped(), and
   "challenge-target" HTS_PASTE_MERGE, hts_bundle_args.name and the target and
   bundle_url of hts_challenge. "mptcp" also asks the running system, so it is
   valid after hts_init(). An unknown name or NULL is HTS_FALSE. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_has_feature(const char *name);

/** HTTrack version id string. Static storage; do not free. */
HTSEXT_API const char *hts_version(void);

/* Wrapper functions */
/** Register callback @p fct under @p name in opt's callback table (for example
    "start", "check-html", "link-detected"). Returns 0 on success, 1 if @p name
    is not a known slot. It overwrites the slot and leaves its carg in place, so
    prefer CHAIN_FUNCTION(), which keeps the previous callback reachable. */
HTSEXT_API int htswrap_add(httrackp *opt, const char *name, void *fct);

/* Internal library allocators, if a different libc is being used by the client
 */
/** free() through the library allocator. NULL is accepted. */
HTSEXT_API void hts_free(void *data);

/** strdup() through the library allocator. Returns a heap copy freed with
    hts_free(), or NULL on failure. */
HTS_OWNED_BY(hts_free) HTSEXT_API char *hts_strdup(const char *string);

/** malloc() through the library allocator. Free with hts_free(). NULL on OOM.
 */
HTS_OWNED_BY(hts_free) HTSEXT_API void *hts_malloc(size_t size);

/** realloc() through the library allocator. NULL on failure, leaving the
   original block unchanged. */
HTSEXT_API void *hts_realloc(void *const data, const size_t size);

/** Split cmdline into an argv for hts_main2(), with argv0 as argv[0] and
    argv[*argc] NULL. Spaces, TABs, CRs and LFs separate arguments. A '"' opens
    or closes a quoted part and is dropped, so "" is an empty argument. Inside
    quotes, \\ and \" stand for \ and ", other backslashes stay, and TAB, CR
    and LF still read as a space. cmdline is not modified. Returns one block
    holding the vector and its strings, freed with hts_free(), or NULL with
    *argc 0 when out of memory or argv0 or cmdline is NULL. */
HTS_CHECK_RESULT HTS_FREED_BY(hts_free) HTSEXT_API
    char **hts_split_command(const char *argv0, const char *cmdline, int *argc);

/** Quote arg as one argument that hts_split_command() reads back: quoted when
    it holds a space, a quote or a backslash, "" when empty, verbatim otherwise.
    Returns a copy freed with hts_free(), or NULL when out of memory or arg is
    NULL. A TAB, CR or LF in an argument left unquoted reads back as a
    separator. */
HTS_OWNED_BY(hts_free) HTSEXT_API char *hts_quote_command_arg(const char *arg);

/* Other functions */
/** Does nothing, kept for ABI compatibility. Always returns 0. */
HTSEXT_API int hts_resetvar(void);

/** (Re)build the top-level index.html aggregating every mirror project found
    under @p path. @p binpath is the data root holding the
    templates/topindex-*.html files, and built-in templates are used when they
    are missing. Writes <path>/index.html. @p path and @p binpath are in the
    system charset, not UTF-8. @return 1 on success, 0 on failure. */
HTSEXT_API int hts_buildtopindex(httrackp *opt, const char *path,
                                 const char *binpath);

/** Scan every mirror project under @p path and return a CRLF-separated list:
    @p type==1 gives the distinct category names, any other value gives the
    project directory names. The caller frees the result with free() or
    hts_free(), and it may be NULL. @p path loses a trailing '/' in place. The
    bytes are UTF-8, except on Windows, where winprofile.ini and the directory
    names are in the local ANSI codepage. */
HTS_OWNED HTS_FREED_BY(hts_free) HTSEXT_API
    char *hts_getcategories(char *path, int type);

/* Catch-URL */
/** Open a loopback capture socket (a mini-proxy), trying the usual proxy ports
    in turn and then any free port. Writes the port it bound to *port_prox and
    the bound address into @p adr_prox of @p adr_size bytes, which is left
    empty if the address does not fit, and returns the listening socket.
    Returns INVALID_SOCKET if nothing bound. @p adr_size may not be 0. */
HTSEXT_API T_SOC catch_url_init_std_sized(int *port_prox, char *adr_prox,
                                          size_t adr_size);

/** @deprecated Use catch_url_init_std_sized(). Assumes @p adr_prox holds 128
    bytes. */
HTS_DEPRECATED("use catch_url_init_std_sized(port_prox, adr_prox, adr_size)")
HTSEXT_API T_SOC catch_url_init_std(int *port_prox, char *adr_prox);

/** Block on capture socket @p soc, accept one browser connection, and capture
    the proxied HTTP request: write the absolute URL to @p url, the upper-cased
    method to @p method, and the rebuilt request (request line, headers, and any
    POST body) to @p data, then send a canned response and close. A URL, method
    or header block too long for its buffer fails the capture, and a POST body
    is cut to the room left. A size of 0 fails without writing anything.
    A browser silent for a fixed timeout fails the capture. @p soc stays open.
    @return 1 on success, 0 on error. On error @p data holds no usable request,
    and @p url holds the peer's "ip:port" unless the request line had already
    parsed into it, or is empty when no connection was accepted. */
HTSEXT_API hts_boolean catch_url_sized(T_SOC soc, char *url, size_t url_size,
                                       char *method, size_t method_size,
                                       char *data, size_t data_size);

/** @deprecated Use catch_url_sized(). Assumes HTS_URLMAXSIZE*2 bytes for
    @p url, 32 for @p method and 32768 for @p data. */
HTS_DEPRECATED("use catch_url_sized(soc, url, url_size, method, method_size, "
               "data, data_size)")
HTSEXT_API hts_boolean catch_url(T_SOC soc, char *url, char *method,
                                 char *data);

/* State */
/** Whether the engine is inside HTML parsing or one of the phases
    hts_is_testing() names. Returns 0 if not, otherwise the percent done (at
    least 1). @p flag >= 0 also asks for a progress refresh, so pass a negative
    value to query without side effects. */
/* api-lint: check-result hts_is_parsing ok: HTTraQt calls it to refresh */
HTSEXT_API int hts_is_parsing(httrackp *opt, int flag);

/** Current background phase: 0 none, 1 testing links, 2 purging or reporting
    deleted files, 3 opening the cache, 4 waiting for the scheduled start time,
    5 waiting for a free connection slot. */
HTSEXT_API int hts_is_testing(httrackp *opt);

/** Nonzero once the engine has begun its exit sequence. */
HTSEXT_API int hts_is_exiting(httrackp *opt);

/*HTSEXT_API int hts_setopt(httrackp* opt); DEPRECATED ; see copy_htsopt() */

/** Append URLs to the list pending for a running mirror. @p url is a
    NULL-terminated array, deep-copied, so the caller may free it at once. A
    NULL or empty @p url adds nothing. @return nonzero if the URLs were queued,
    or, for NULL or empty, if a list is pending. Returns 0 on out-of-memory and
    leaves the list unchanged. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_addurl(httrackp *opt, char **url);

/** Clear any pending add-URL list set by hts_addurl(). Always returns 0. */
/* api-lint: check-result hts_resetaddurl ok: exported, always returns 0 */
HTSEXT_API hts_boolean hts_resetaddurl(httrackp *opt);

/** Queue a scan rule ("+pattern" or "-pattern") for a running mirror. The rule
    is copied decoded (see hts_filter_rule_ok()),
    appended after the user's other rules so it wins over them, and
    applied by the engine thread at its next pass. A "-" rule also drops the
    matching links that are queued, or fetched and not yet saved. A "+" rule
    only affects links found from then on. @return nonzero if the rule was
    queued, zero if hts_filter_rule_ok() refuses it or memory ran out. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_addfilter(httrackp *opt,
                                                      const char *rule);

/** Replace the user's scan rules of a running mirror with @p rules, a
    NULL-terminated list of single rules applied in the order given. Split
    rules typed as text on whitespace first, as the command line does. Each
    rule is stored as hts_addfilter() stores it. The list supersedes any
    hts_addfilter() rule not yet applied. A queued link is
    dropped when the rules now refuse it and did not before, or when the rule
    deciding it was added or is absent from the old list. A removed rule stops
    applying to links found from then on. @return nonzero if the list was
    queued, zero if hts_filter_rule_ok() refuses any rule in it or memory ran
    out, in which case nothing changes. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_setfilters(httrackp *opt, const char *const *rules);

/** Would hts_addfilter() accept @p rule? It must be a + or - sign and a
    pattern, within the filter length cap and free of control characters, so a
    front end can refuse it while the user can still edit it. The cap applies
    to the stored form, decoded before any '?' as a crawled link is: "%41"
    becomes "A" and "%20" a space. @return HTS_TRUE if valid, HTS_FALSE for
    NULL or an invalid rule. */
HTSEXT_API hts_boolean hts_filter_rule_ok(const char *rule);

/** Copy the token at *@p ptr into @p dest (@p destsize bytes, NUL included)
    and advance *@p ptr past the whole token and the whitespace after it.
    Tokens are separated by space, \t, \n, \v, \f and \r. @p dest must not
    overlap the string. Leading whitespace yields an empty token. At the
    end of the string it returns HTS_TRUE with an empty @p dest and does
    not move *@p ptr, so loop while **@p ptr is nonzero. The engine
    splits the scan-rules string with it. A zero @p destsize aborts.
    @return HTS_FALSE when the token did not fit, @p dest then holding a
    truncated copy that a caller reading a filter must refuse. */
HTSEXT_API hts_boolean hts_scan_token(char **ptr, char *dest, size_t destsize);

/** Apply the runtime-tunable options from @p from onto @p to, to adjust a live
    mirror. An option that @p from holds at -1 (HTS_DEFAULT for a tristate), at
    0 for counts such as maxsoc, maxconn and pause_max_ms, or as an empty
    string, is not copied, so @p to keeps its own. max_retry_after is also
    skipped at its default (60), so an edit back to 60 is lost. --changes,
    --single-file, --single-file-max-size, --warc-cdx, --wacz and
    --warc-max-size are never copied, because no front end has a control for
    them and a mid-crawl change would give a partial result. delete_old is
    never copied, because shipped front ends send it inverted. Strings are
    deep-copied, so @p from may be released afterward. Then maxsoc, maxrate
    and maxconn are lowered to the anti-abuse caps (8, 10 MB/s, 5 per second)
    unless @p to has bypass_limits set. @return 0. */
HTSEXT_API int copy_htsopt(const httrackp *from, httrackp *to);

/** What a call changing a running mirror did. */
typedef enum hts_live_result {
  HTS_LIVE_OK = 0,
  HTS_LIVE_UNKNOWN,   /**< not an option at all */
  HTS_LIVE_NOT_LIVE,  /**< nothing that can change now: not a live option,
                           no mirror running, or cookies off */
  HTS_LIVE_BAD_VALUE, /**< a value refused, or out of memory */
  HTS_LIVE_CLAMPED    /**< applied, but an anti-abuse cap lowered it */
} hts_live_result;

/** Change one option of the mirror running on @p opt, as the command line
    would set it. @p arg is the option and its value in one string, long
    (--max-rate=50000) or short (-A50000). The value is written under the
    engine's lock. -A0 and -%c0 clear a limit and take the cap again unless
    bypass_limits is set, and -c0 gives 1 socket. -X keeps its command-line
    meaning. Unlike the command line, a bare -o sets errpage to 1, -mN keeps
    the HTML limit, and -F also takes a glued value (-FMozilla). A NULL @p arg
    is HTS_LIVE_UNKNOWN, and a NULL @p opt or one with no mirror running is
    HTS_LIVE_NOT_LIVE, with @p opt unchanged. */
HTS_CHECK_RESULT HTSEXT_API hts_live_result
hts_set_live_option(httrackp *opt, const char *arg);

/** Would the command line refuse @p arg, one word of its argv? It takes no
    opt, so a front end can ask before it starts a mirror. A word that is not
    an option (a URL, +*.png, -*.gif) is HTS_LIVE_OK, unless it is wrapped in
    double quotes or names a bad login bundle, and a bare - or + is
    HTS_LIVE_BAD_VALUE. A quoted rest after short options (-r"6") is
    HTS_LIVE_BAD_VALUE. An option that takes the
    next word as its value (-O, -F, --path) is HTS_LIVE_OK alone, and that next
    word is not checked. Glued numbers (-r6, --depth=6) are range-checked, and
    so are --host-alias, --pause, --warc-max-size and --single-file-max-size
    given with "=". A file or module the value names is not opened.
    @return HTS_LIVE_OK when the command line takes it, HTS_LIVE_UNKNOWN for
    an option the command line does not know or for NULL, and
    HTS_LIVE_BAD_VALUE for a value the command line refuses. */
HTS_CHECK_RESULT HTSEXT_API hts_live_result hts_check_option(const char *arg);

/** Would the command line refuse @p argv, with @p argv[0] the program name?
    Each word is read as hts_main2() reads it, so a value after -F, -O1, -%X
    or --user-agent is not checked as an option. A missing value, a value the
    parser refuses and a word of HTS_CDLMAXSIZE bytes or more are refused.
    Debug -# options are not judged, so this is no safety check for untrusted
    input. For a profile, hts_winprofile_argv() sends only the options it
    allows.
    @p argv is not changed, and no opt, file or global state is used.
    @p bad_index, unless NULL, gets the index of the word at fault (the option
    when its value is missing or refused), or -1.
    @return the first verdict that is not HTS_LIVE_OK: HTS_LIVE_UNKNOWN also
    for argc < 1 or a NULL word, HTS_LIVE_BAD_VALUE at -1 out of memory. */
HTS_CHECK_RESULT HTSEXT_API hts_live_result hts_check_argv(int argc,
                                                           char **argv,
                                                           int *bad_index);

/** A cookie for hts_add_cookie(). Build it with designated initializers, so
    an attribute left out is off. */
typedef struct hts_cookie {
  size_t size;           /**< sizeof(hts_cookie), set by the caller */
  const char *name;      /**< must not be NULL */
  const char *value;     /**< must not be NULL */
  const char *domain;    /**< host or domain, as a Domain attribute names it */
  const char *path;      /**< starts with '/', and NULL or "" means "/" */
  hts_boolean host_only; /**< Is it sent to its domain alone? */
  hts_boolean secure;    /**< Is it sent over https only? */
  hts_boolean http_only; /**< Is it HttpOnly? */
  int64_t expires;       /**< unix time, 0 for a session cookie */
} hts_cookie;

/** Add @p cookie to the jar of the mirror running on @p opt, replacing the
    record with the same name, domain and path. Threads: any thread may call
    it, paused or not. It queues a copy under the engine's lock, and the engine
    thread stores it at its next pass. An engine waiting in a hts_setpause()
    pause stores it during the wait, so the requests after the resume send it.
    A mirror that ends first drops it.
    @return HTS_LIVE_OK if queued. HTS_LIVE_NOT_LIVE if @p opt is NULL, no
    mirror is running, or cookies are off (-b0). HTS_LIVE_BAD_VALUE if the jar
    would refuse the cookie (a size field below this struct's, a NULL field,
    an empty name, a ';' in the name or value, a control byte, a pair over
    4096 bytes, a path not starting with '/'), or if memory ran out. */
HTS_CHECK_RESULT HTSEXT_API hts_live_result
hts_add_cookie(httrackp *opt, const hts_cookie *cookie);

/** Read the login bundles (--bundle-dir) of the mirror running on @p opt
    again, and use their cookies, user agent and headers from then on. A
    bundle cookie replaces the jar's record with the same name, domain and
    path. Their url lines are not crawled again. If a bundle does not load,
    the engine keeps the previous bundles and jar. Threads: as
    hts_add_cookie(), and reloads and cookies apply in the order of the calls.
    hts_reload_status() tells when a reload is done and whether it loaded. A
    mirror that ends first counts it as failed.
    @return HTS_LIVE_OK if queued, HTS_LIVE_NOT_LIVE if @p opt is NULL or no
    mirror is running, HTS_LIVE_BAD_VALUE if memory ran out. */
HTS_CHECK_RESULT HTSEXT_API hts_live_result hts_reload_bundles(httrackp *opt);

/** Read how the reloads hts_reload_bundles() queued on @p opt went. Any
    thread may call it. @p done, unless NULL, gets the count of reloads the
    engine has finished on @p opt, so a caller reads it before the reload and
    waits for it to grow. @p error, unless NULL or @p error_size is 0, gets
    why the last finished reload failed, cut to fit, or "" when it loaded.
    @return HTS_TRUE when the last finished reload loaded, or none has
    finished, HTS_FALSE when it failed or @p opt is NULL. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_reload_status(httrackp *opt,
                                                          unsigned int *done,
                                                          char *error,
                                                          size_t error_size);

/** Are the @p n @p words safe to pass to hts_main2() when they come from a
    file the user did not write, such as the URL or scan-rules box of a
    downloaded project? Pass the whole box at once, split exactly as it will
    reach hts_main2(), because an option and its value are two words. URLs,
    +/- filters and the options a profile can set, in the spelling a profile
    writes, are safe. Any other option is refused even when harmless, so a
    caller that refuses to start on a dangerous word uses
    hts_words_dangerous() instead. A login bundle beside a proxy or an extra
    header is refused. A value the profile would not build, a NULL word, a
    negative @p n and a NULL @p words with @p n above 0 are refused.
    @p bad_index, unless NULL, gets the index of the first refused word, or -1.
    @return HTS_TRUE when every word is safe. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_profile_words_safe(int n, const char *const *words, int *bad_index);

/** Would any of the @p n @p words, given to hts_main2() after the program
    name, be dangerous? It judges words typed into a URL box, and is stricter
    than hts_profile_words_safe(), which accepts some options a profile may
    set. A dangerous word runs a command, loads code, reads or writes outside
    the project, replays its stored options (-i) or turns on a -# debug
    option other than the -#L and -#F caps. A start URL may be a local file
    or carry a login, but not a post file, an '@' list or a raw control byte.
    An escaped one, as in ?q=a%0Ab, stays escaped and passes. It may name a
    login bundle only as a profile's URL box would, and never beside a proxy
    or an extra header. An option and its value are two words, and a cluster
    (-qV) is read as the engine reads it. A NULL word, a NULL @p words with
    @p n above 0 and a word hts_main2() refuses or does not know are
    dangerous too. @p marks, unless NULL, is an array of @p n. It gets
    HTS_TRUE for each dangerous word and its value, or for every word when
    memory runs out. A negative @p n leaves it alone.
    @return HTS_TRUE when a word is dangerous or @p n is negative. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_words_dangerous(int n, const char *const *words, hts_boolean *marks);

/** Release an array hts_winprofile_argv() returned, or the *dropped array of
    hts_winprofile_argv_dropped(), and every word in it. NULL is a no-op. */
HTSEXT_API void hts_winprofile_argv_free(char **argv);

/** Build the options WinHTTrack passes the engine for the winprofile.ini in
    the @p len bytes at @p text, keys read as WinHTTrack reads them, and the
    options of the keys only HTTraQt writes. A value
    the engine would refuse is dropped. Unlike WinHTTrack, the filter field
    gives only its scan rules and URLs, never an option. URLs, the output
    path and --cookies-file are the caller's: copy the cookies file into the
    project and pass the copy. For "continue, cache priority", replace
    --cache=N with -C1. @p argc, if not NULL, gets the word count. @return a
    NULL-terminated array with no program name, released with
    hts_winprofile_argv_free(), or NULL for a NULL @p text or on failure, such
    as a line over 31999 bytes or a proxy the engine refuses; "" gives the
    defaults. Any thread may call this. */
HTS_CHECK_RESULT HTS_OWNED HTS_FREED_BY(hts_winprofile_argv_free) HTSEXT_API
    char **hts_winprofile_argv(const char *text, size_t len, int *argc);

/** Do what hts_winprofile_argv() does. If @p dropped is not NULL, set
    *@p dropped to a NULL-terminated array of the words of the WildCardFilters
    scan-rule box that were refused, as typed, so a front end can warn: an
    option such as -r6, the word after it, a quoted rule such as "+*.gif", and
    an address the engine would not crawl. It also lists each HostAlias rule
    refused as malformed or as 1024 bytes or longer. The array is empty when
    nothing was refused and is released with hts_winprofile_argv_free().
    *@p dropped is NULL whenever the call returns NULL.
    hts_has_feature("winprofile-dropped") tells whether the engine has this
    call. */
HTS_CHECK_RESULT HTS_OWNED HTS_FREED_BY(hts_winprofile_argv_free) HTSEXT_API
    char **hts_winprofile_argv_dropped(const char *text, size_t len, int *argc,
                                       char ***dropped);

/** Whether @p rule is one well-formed "[scheme://]alias[,...]=[scheme://]host",
    so a front end can refuse it while the user can still edit it. Only the
   alias side may glob; neither side may carry a path or a control byte, and the
    canonical scheme must be one the engine speaks. @return HTS_TRUE if valid.
 */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_host_alias_rule_ok(const char *rule);

/** Whether @p name is a field the -%F footer expands as "{name}", so a front
    end can validate a template against the engine's own list. Matching is
   exact, as the expander's is. @return HTS_TRUE if known. */
HTSEXT_API hts_boolean hts_footer_field_ok(const char *name);

/** Would the engine read @p arg as an option cluster rather than as a scan
   rule? A '-' token is a rule when it holds a '/', a '*', or a '.' with no '%'
    anywhere in it, so a front end can tell which "-..." it is about to emit.
    @return HTS_FALSE for NULL or a token not starting with '-'. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_rule_would_be_read_as_opt(const char *arg);

/** An --accept value, its KIND= prefix aside, must be shorter than this. */
#define HTS_ACCEPT_MAXSIZE 256

/** Return the kinds --accept 'KIND=VALUE' takes (the Sec-Fetch-Dest words) in
    the order a front end lists them. The array is static and NULL-terminated,
    so never free it. */
HTSEXT_API const char *const *hts_accept_kinds(void);

/** Return the static Accept @p browser sends for @p kind. @p browser is
    "chrome", "firefox" or "legacy" (the old httrack value). @p kind is one of
    hts_accept_kinds(), or NULL or empty for the default row. @return NULL
    when that browser has no value for it, or either name is unknown. */
HTS_CHECK_RESULT HTSEXT_API const char *hts_accept_preset(const char *browser,
                                                          const char *kind);

/** What the engine does with a custom header line (-%X). Values are ABI. */
typedef enum hts_header_verdict {
  /** The line goes out as typed. */
  HTS_HEADER_SENT = 0,
  /** The engine drops a folded line with no line above it to continue. */
  HTS_HEADER_DROPPED_ORPHAN_FOLD = 1,
  /** The engine drops a line that is not "Name: value". */
  HTS_HEADER_DROPPED_MALFORMED = 2,
  /** The engine drops it, because it frames the message itself. */
  HTS_HEADER_DROPPED_FRAMING = 3,
  /** The line goes out, and the earlier line of the same field is dropped. */
  HTS_HEADER_SENT_REPLACES_EARLIER = 4,
  /** The line goes out, unless an update or a resume writes that field. */
  HTS_HEADER_SENT_UNLESS_ENGINE_OVERRIDES = 5
} hts_header_verdict;

/** Return what the engine does with @p line. @p headers holds every custom
    line before it, dropped ones included, separated by "\r\n", or is NULL.
    A folded line gets the verdict its parent line would get alone. To learn
    whether @p line replaces one earlier line, pass that line alone as
    @p headers. Safe to call before any crawl. */
HTSEXT_API hts_header_verdict hts_custom_header_verdict(const char *headers,
                                                        const char *line);

/** What a crawl does to its -%K cookies file when it ends. Values are ABI. */
typedef enum hts_cookies_verdict {
  /** The crawl writes its jar back over the file. */
  HTS_COOKIES_REWRITTEN = 0,
  /** The file does not exist, and the crawl creates it once its jar holds a
      cookie. This says nothing about whether its directory is writable. */
  HTS_COOKIES_CREATED = 1,
  /** The file is kept, because a rewrite would lose some of its lines. */
  HTS_COOKIES_KEPT_LINES_LOST = 2,
  /** The file is kept, because it cannot be read or memory ran out. */
  HTS_COOKIES_KEPT_UNREADABLE = 3,
  /** The file is kept, because it is not a regular file. */
  HTS_COOKIES_KEPT_NOT_A_FILE = 4,
  /** The file is kept, because it is a symbolic link to a missing file, or
      another user's link in a shared folder such as /tmp. */
  HTS_COOKIES_KEPT_DANGLING_LINK = 5,
  /** The file is not created, because its .bak exists. */
  HTS_COOKIES_KEPT_MISSING_BESIDE_BAK = 6,
  /** The file is kept, because it is empty and its .bak is not. */
  HTS_COOKIES_KEPT_EMPTY_BESIDE_BAK = 7,
  /** The file is kept, because it is a document.cookie string. */
  HTS_COOKIES_KEPT_DOCUMENT_COOKIE = 8,
  /** The file is kept, because it is a document.cookie string and there is
      no start URL host. */
  HTS_COOKIES_KEPT_NO_START_URL = 9
} hts_cookies_verdict;

/** Return what a crawl with cookies on does to the -%K cookies file @p path,
    when @p start_url is its first start URL. A NULL or empty @p start_url
    means none. A NULL, empty or over-long @p path gives
    HTS_COOKIES_KEPT_UNREADABLE. @p lost, when not NULL, receives how many
    lines a rewrite would lose, or 0 for any other verdict than
    HTS_COOKIES_KEPT_LINES_LOST. The file is only read and nothing is logged,
    so a front end may call this as the user types, but the cost grows with
    the file size. */
HTSEXT_API hts_cookies_verdict hts_cookies_file_verdict(const char *path,
                                                        const char *start_url,
                                                        int *lost);

/** Return the engine's last error message, empty when there was none. The
    string lives inside @p opt, so never free it and read it only while @p opt
    lives. @p opt must not be NULL. */
HTSEXT_API char *hts_errmsg(httrackp *opt);

/** Replace in place each password or token @p opt has seen with ***, so a
    front end can show a URL it built itself. @p s is NUL-terminated in a
    buffer of @p size bytes, and the result is clipped to it. Thread-safe.
    A NULL @p opt does nothing, and out of memory empties @p s. */
HTSEXT_API void hts_hide_secrets(httrackp *opt, char *s, size_t size);

/** Refuse every direct crawl connection to @p port on an address of this
    host, the port a WebHTTrack panel listens on. A proxy is not checked. 0
    lifts it. Any thread may call it. */
HTSEXT_API void hts_set_panel_port(int port);

/** Get or set the pause flag. A second argument >= 0 sets it, where nonzero
    means paused, and a negative one only queries. A paused mirror sends no new
    request, lets running transfers finish, and still ends on a stop.
    @return the flag as it now stands, 0 or 1. */
HTSEXT_API int hts_setpause(httrackp *opt, int);

/** Ask the running mirror to stop. Safe to call from any thread, and every call
    counts as the user's request, whoever makes it. A first call lets running
    transfers finish, and a second one cuts them as a user stop, not a failure.
    A transfer a cap already stopped keeps the cap's reason, and a crashed
    worker fails the mirror anyway. With @p keep_resume, any call ends the
    mirror at once and reports it as interrupted, so that a later --continue
    can resume it. A transfer cut mid-body keeps its own metadata (#1595).
    @return 0; no-op if @p opt is NULL. */
HTSEXT_API int hts_request_stop(httrackp *opt, hts_boolean keep_resume);

/** Queue one in-progress file to be cancelled by the engine.
    @p url must be the file's local save path (lien_back.url_sav, as the loop
    callback's back[] shows it), not its URL. It is matched byte for byte, and
    a path matching no transfer is logged and ignored. Copied internally;
    thread-safe. hts_cancel_transfer() cancels by row instead.
    @return the underlying push result. */
HTSEXT_API int hts_cancel_file_push(httrackp *opt, const char *url);

/** Cancel the in-progress link-testing phase. Effective only while a test runs.
 */
HTSEXT_API void hts_cancel_test(httrackp *opt);

/** Cancel the in-progress HTML parsing. Effective only while parsing is active.
 */
HTSEXT_API void hts_cancel_parsing(httrackp *opt);

/** Nonzero once the mirror has fully ended. Read under the engine state lock,
   so safe to poll from another thread. Wait for this before hts_free_opt(). */
HTSEXT_API hts_boolean hts_has_stopped(httrackp *opt);

/** Wait up to @p timeout_ms milliseconds for the mirror on @p opt to end: 0
   checks once, and a negative value waits forever. HTS_TRUE means hts_main2()
   has finished on @p opt and no engine thread still reads it, so the caller
   may hts_free_opt() it at once. HTS_TRUE for a NULL @p opt. Call it only once
   hts_main2() has started on @p opt, or a negative timeout never returns.
   Never call it from this mirror's own callbacks, which would deadlock. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_wait_stopped(httrackp *opt,
                                                         int timeout_ms);

/** Was a stop asked for the mirror on @p opt? HTS_TRUE once hts_request_stop()
   ran or a callback returned 0. hts_is_exiting() misses a plain
   hts_request_stop(opt, HTS_FALSE), and hts_has_stopped() turns true only after
   the mirror has wound down. HTS_FALSE for a NULL @p opt. Safe to poll from
   another thread. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_stop_requested(httrackp *opt);

/** Mute both log streams of @p opt, for a call made outside a mirror such as
   hts_buildtopindex(). The logs stay off until the next hts_main2() on @p opt,
   which sets them again from its options. Call it only when no mirror is
   running on @p opt. NULL is accepted. */
HTSEXT_API void hts_log_off(httrackp *opt);

/** Did the last mirror on @p opt reach the end of its crawl? HTS_TRUE once it
   has, HTS_FALSE while it is still running or if it gave up or was stopped,
   HTS_DEFAULT if no mirror has started on this opt. The value is final by the
   time the end callback runs, which is where a front end reads it. hts_main2()
   returns 0 for a mirror stopped on purpose, so its code cannot answer this.
   Compare the result against the named constants and never test it as a
   boolean, because HTS_DEFAULT is -1 and therefore true. Read under the engine
   state lock, so safe to poll from another thread. */
HTSEXT_API hts_tristate hts_mirror_completed(httrackp *opt);

/* Tools */
/** Ensure the directory chain leading to @p path exists, creating missing
    directories. @p path ends either with '/' (a directory) or a filename (its
    basename is ignored). A regular file blocking a needed directory is renamed
    to "<name>.txt". @p path is NOT UTF-8, and one longer than HTS_URLMAXSIZE
    bytes is refused. @return 0 on success or if it already exists, -1 on
    error. */
HTSEXT_API int structcheck(const char *path);

/** Like structcheck() but @p path is UTF-8. @return 0 on success, -1 on error.
 */
HTSEXT_API int structcheck_utf8(const char *path);

/** Write the HTTP reason phrase for @p statuscode into @p msg of @p size bytes
    (not 0), clipped to fit. For an unknown code a non-empty @p msg is kept,
    otherwise it is set to "Unknown error". */
HTSEXT_API void infostatuscode_sized(char *msg, size_t size, int statuscode);

/** @deprecated Use infostatuscode_sized(). Assumes @p msg holds 64 bytes. */
HTS_DEPRECATED("use infostatuscode_sized(msg, size, statuscode)")
HTSEXT_API void infostatuscode(char *msg, int statuscode);

/** Current wall-clock time in milliseconds since the Unix epoch. */
HTSEXT_API TStamp mtime_local(void);

/** Format a duration @p t (in seconds) into a compact string in @p st of
    @p size bytes, for example "3d,02h,04min05s", clipped to fit. 32 bytes hold
    the longest form, and a @p size of 0 writes nothing. */
HTSEXT_API void qsec2str_sized(char *st, size_t size, TStamp t);

/** @deprecated Use qsec2str_sized(). Assumes @p st holds 32 bytes. */
HTS_DEPRECATED("use qsec2str_sized(st, size, t)")
HTSEXT_API void qsec2str(char *st, TStamp t);

/* The int2* helpers below write into the caller-supplied strc and return
   pointers into it. No allocation happens; the result is valid only until strc
   is reused, and a given strc is not reentrant. Use one strc per
   concurrently-live result. */
/** Format byte count @p n as "<num><unit>" (B/KiB/MiB/GiB and so on) into
    @p strc and return it. */
HTSEXT_API char *int2bytes(strc_int2bytes2 *strc, LLint n);

/** Format a transfer rate @p n as "<num><unit>/s" into @p strc and return it.
 */
HTSEXT_API char *int2bytessec(strc_int2bytes2 *strc, long int n);

/** Skip any "user[:pass]@" identification prefix in a URL, returning a pointer
    into the argument past it (or past the protocol if none). The result aliases
    the input string. */
HTSEXT_API char *jump_identification(char *);

HTSEXT_API const char *jump_identification_const(const char *);

/** Write into dst the k-th domain scope the wizard can offer for the string
    query3 was handed (an "adr" or an "adr[/fil]"). Scopes widen as k grows: for
    download.example.co.uk/x, "download.example.co.uk", then "example.co.uk",
    then "co.uk". A front end enumerates its menu by looping until this returns
    HTS_FALSE, and answers HTS_WIZARD_SCOPE_INCLUDE+k or
    HTS_WIZARD_SCOPE_EXCLUDE+k.

    A bare TLD is never offered, and an IP literal has no scopes, so an empty
    menu is normal. Protocol and credentials are stripped and the port is kept,
    so a caller must not split the host itself.

    dst is emptied on every failure, and HTS_URLMAXSIZE bytes always suffice. A
    shorter dst also returns HTS_FALSE, which the loop cannot tell from the end
    of the list. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_wizard_host_scope(const char *question, int k, char *dst, size_t dstsize);

/** Like jump_identification() and also strip a leading "www." or "www-4."-style
    host prefix, returning a pointer into the input to the normalized host. */
/** Write the normalized host of @p source (identification and "www." stripped)
    into @p dest, truncated to @p destsize. Returns @p dest. */
HTSEXT_API char *adr_normalized_sized(const char *source, char *dest,
                                      size_t destsize);

/** @deprecated Use adr_normalized_sized(). This form has no destination size
   and assumes @p dest is the engine URL buffer of HTS_URLMAXSIZE*2 bytes; a
   smaller buffer can overflow. */
HTS_DEPRECATED("use adr_normalized_sized(source, dest, destsize)")
HTSEXT_API char *adr_normalized(const char *source, char *dest);

/** Get or set the process executable root directory (with trailing '/'). The
    first call with non-NULL @p file initializes it and returns NULL; later
    initialization calls are ignored. Call with NULL to query: returns the
   stored directory, or "" if never set. The result is a static internal buffer;
   do not free it, and do not set it from multiple threads. */
/* api-lint: check-result hts_rootdir ok: exported, NULL answers the setter */
HTSEXT_API const char *hts_rootdir(char *file);

/* Escaping URLs */
/*
 * Size contract shared by the escape/unescape family below.
 * For the escape_* and inplace_escape_* functions, `size` is the total
 * capacity of `dest` including the terminating NUL. The size_t return is the
 * number of bytes written, NOT counting the NUL; on overflow it returns `size`
 * and `dest` is still NUL-terminated (truncated). Passing sizeof(a pointer) as
 * the size trips a runtime assert. The unescape_http* functions
 * instead return `dest` (the catbuff pointer) and truncate to fit `size`.
 */
/** Decode HTML entities in @p s in place (for example "&amp;" becomes "&"). */
HTSEXT_API void unescape_amp(char *s);

/** Aggressively percent-escape @p src for use as a single URL path segment
    (reserved, delimiter, unwise, special, avoid and mark characters). */
HTSEXT_API size_t escape_in_url(const char *const src, char *const dest,
                                const size_t size);

/** Minimal "make safe" escape for an already-formed URL: percent-escapes '"',
    ' ', the control bytes and every byte >= 127, so UTF-8 does not survive it.
    Everything else is copied as it is. */
HTSEXT_API size_t escape_check_url(const char *const src, char *const dest,
                                   const size_t size);

/** In-place variant of escape_check_url(): escapes the NUL-terminated string
    in @p dest back into @p dest. */
HTSEXT_API size_t inplace_escape_check_url(char *const dest, const size_t size);

/** Percent-decode @p s into @p catbuff (capacity @p size) and return @p
   catbuff. Decodes every "%xx" hex escape. */
HTSEXT_API char *unescape_http(char *const catbuff, const size_t size,
                               const char *const s);

/** Percent-decode @p s into @p catbuff, but only the escapes that keep the URI
    valid: the reserved, delimiter, unwise, control and must-avoid escapes stay
    encoded, so %25 never decodes and %2B is the one reserved escape that does.
    @p no_high & 1 keeps the bytes >= 127 encoded too, and @p no_high & 2
    decodes an escaped space. Returns @p catbuff. */
HTSEXT_API char *unescape_http_unharm(char *const catbuff, const size_t size,
                                      const char *s, const hts_boolean no_high);

/** Determine the MIME type of local file name @p fil into @p s (capacity
    @p ssize): user --assume rules, then ".html", then the built-in extension
    table. @p flag != 0 forces a fallback type. @return 1 if a type was written,
    0 otherwise. */
/* api-lint: check-result get_httptype_sized ok: callers read the buffer */
HTSEXT_API hts_boolean get_httptype_sized(httrackp *opt, char *s, size_t ssize,
                                          const char *fil, hts_boolean flag);

/** @deprecated Use get_httptype_sized(). Assumes @p s has at least
    HTS_MIMETYPE_SIZE capacity. */
HTS_DEPRECATED("use get_httptype_sized(opt, s, ssize, fil, flag)")
HTSEXT_API void get_httptype(httrackp *opt, char *s, const char *fil, int flag);

/** Guess the MIME type of local file @p fil into @p s (capacity @p ssize),
    always producing a type. @return 1 if a type was written. */
HTSEXT_API hts_boolean guess_httptype_sized(httrackp *opt, char *s,
                                            size_t ssize, const char *fil);

/** @deprecated Use guess_httptype_sized(). Assumes @p s has at least
    HTS_MIMETYPE_SIZE capacity. */
HTS_DEPRECATED("use guess_httptype_sized(opt, s, ssize, fil)")
HTSEXT_API void guess_httptype(httrackp *opt, char *s, const char *fil);

/* Ugly string tools */
/* These take a caller scratch buffer catbuff of capacity size and return it.
   They never write past size, but they truncate a whole operand rather than a
   few bytes, so a result that does not fit comes back empty or holding only the
   first operand. size must be a real array sizeof (the macros below check that
   at compile time), not a pointer. */
/** Concatenate @p a and @p b into @p catbuff (NULL or empty operands are
 * skipped). */
HTSEXT_API char *concat(char *catbuff, size_t size, const char *a,
                        const char *b);

/** Like concat(a, b) but convert '/' to the platform path separator (Windows).
 */
HTSEXT_API char *fconcat(char *catbuff, size_t size, const char *a,
                         const char *b);

/** Copy @p a into @p catbuff, converting '/' to the platform path separator
    (Windows). */
HTSEXT_API char *fconv(char *catbuff, size_t size, const char *a);

/* Debugging */
/* Portable directory API */

#ifndef HTS_DEF_FWSTRUCT_find_handle_struct
#define HTS_DEF_FWSTRUCT_find_handle_struct
typedef struct find_handle_struct find_handle_struct;

/** Holds one directory walk, from hts_findfirst() to hts_findclose(). */
typedef find_handle_struct *find_handle;
#endif

#ifndef HTS_DEF_FWSTRUCT_topindex_chain
#define HTS_DEF_FWSTRUCT_topindex_chain
typedef struct topindex_chain topindex_chain;
#endif
/** Holds one mirror project row of the top index listing. */
struct topindex_chain {
  int level;       /**< 0 with a category, 1 without, so those sort last */
  char *category;  /**< category name, or "No categories" (heap string) */
  char name[2048]; /**< mirror project directory name, UTF-8 */
  struct topindex_chain *next; /**< next element */
};

/** Open directory @p path for iteration, positioned on the first entry. Returns
    an opaque handle to free with hts_findclose(), or NULL on empty path or open
    failure. */
HTSEXT_API find_handle hts_findfirst(char *path);

/** Advance to the next directory entry. Returns 1 if an entry is available, 0
   at end of directory. An entry that cannot be stat()ed is still returned, as
   neither file nor directory, with size -1. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_findnext(find_handle find);

/** Close the iteration and free @p find. Always returns 0; NULL is accepted. */
HTSEXT_API int hts_findclose(find_handle find);

/** Name of the current entry, or NULL. Points into the handle's storage; valid
    only until the next hts_findnext()/hts_findclose(). */
HTS_CHECK_RESULT HTSEXT_API char *hts_findgetname(find_handle find);

/** Size in bytes of the current entry, or -1 when there is none or it cannot
    be stat()ed. */
HTS_CHECK_RESULT HTSEXT_API LLint hts_findgetsize64(find_handle find);

/** @deprecated Use hts_findgetsize64(). An int cannot carry a size past 2 GB,
   so this form reports -1 for anything above INT_MAX rather than handing back
   truncated low bits a caller would size a buffer from. */
HTS_DEPRECATED("use hts_findgetsize64(find)")
HTSEXT_API int hts_findgetsize(find_handle find);

/** 1 if the current entry is a directory, else 0 (a system/special entry, see
    hts_findissystem(), reports 0). */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_findisdir(find_handle find);

/** 1 if the current entry is a regular file, else 0 (a system/special entry,
   see hts_findissystem(), reports 0). */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_findisfile(find_handle find);

/** 1 if the current entry is a special/system entry to skip: "." or "..", on
    POSIX also device/fifo/socket nodes, on Windows also system, hidden or
    temporary entries. Else 0. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_findissystem(find_handle find);

/* Worker threads */
#ifndef HTS_DEF_FWTYPE_hts_thread_runner
#define HTS_DEF_FWTYPE_hts_thread_runner
/** Wraps a worker body. See hts_set_thread_runner(). */
typedef void (*hts_thread_runner)(void (*fun)(void *arg), void *arg);
#endif

/** Wraps each worker body in a caller-supplied frame. The runner must call
    'fun(arg)' once, and NULL clears it. Returns the previous runner. Set it
    before spawning, since it is read unlocked.

    A runner that recovers from a fault may return with 'fun(arg)' cut short.
    The engine releases what that worker held, so no other thread waits for it,
    then ends the mirror with HTS_EXIT_MIRROR_ABORTED, because nothing can
    audit what the fault left behind. Recovering keeps the process alive, but it
    does not make the mirror resumable. */
HTSEXT_API hts_thread_runner hts_set_thread_runner(hts_thread_runner runner);

/** Spawn a worker running 'fun(arg)'. Returns 0 on success, or -1 when the
    thread could not be created, and then 'fun' never runs. */
HTS_CHECK_RESULT HTSEXT_API int hts_newthread_checked(void (*fun)(void *arg),
                                                      void *arg);

/** @deprecated Use hts_newthread_checked(). */
HTS_DEPRECATED("use hts_newthread_checked(fun, arg)")
HTSEXT_API int hts_newthread(void (*fun)(void *arg), void *arg);

/** Extends per-thread state to the workers: 'enter' runs at each one's start,
    'leave' at its end with the cookie 'enter' returned. Set before spawning; a
    NULL in either clears the pair, since neither hook is useful alone. */
HTSEXT_API void hts_set_thread_hooks(void *(*enter)(void),
                                     void (*leave)(void *cookie));

/** Block until at most 'n_wait' workers are still running. */
HTSEXT_API void htsthread_wait_n(int n_wait);

/* Locks */
#ifndef HTS_DEF_FWSTRUCT_htsmutex_s
#define HTS_DEF_FWSTRUCT_htsmutex_s
/** htsmutex points to a lock, and such a variable starts at HTSMUTEX_INIT. */
typedef struct htsmutex_s htsmutex_s, *htsmutex;
#endif
/** Marks a lock nobody has built yet. hts_mutexlock() builds it on first use,
    so hts_mutexinit() is for building one early. */
#define HTSMUTEX_INIT NULL

/** Build the lock in *mutex now. Pair it with hts_mutexfree(). */
HTSEXT_API void hts_mutexinit(htsmutex *mutex);

/** Destroy the lock in *mutex, which nobody may hold, and set it back to
    HTSMUTEX_INIT. A NULL pointer and an unbuilt lock are both accepted. */
HTSEXT_API void hts_mutexfree(htsmutex *mutex);

/** Take the lock, building it first if needed, which is safe even when threads
    race on that first use. A thread must not take a lock it already holds. */
HTSEXT_API void hts_mutexlock(htsmutex *mutex);

/** Release a lock this thread took with hts_mutexlock(). */
HTSEXT_API void hts_mutexrelease(htsmutex *mutex);

/* Charset conversion */

/** Convert 's' from 'charset' to UTF-8. Free with free() or hts_free(). NULL
    upon error, an allocation failure included. */
HTS_OWNED HTS_FREED_BY(hts_free) HTSEXT_API
    char *hts_convertStringToUTF8(const char *s, size_t size,
                                  const char *charset);

#ifdef _WIN32
/** Convert the current system codepage to UTF-8. Free with free() or
    hts_free(). NULL upon error. Windows only. */
HTS_OWNED HTS_FREED_BY(hts_free) HTSEXT_API
    char *hts_convertStringSystemToUTF8(const char *s, size_t size);

/** Convert UTF-8 to the current system codepage. Free with free() or
    hts_free(). NULL upon error. Windows only. */
HTS_OWNED HTS_FREED_BY(hts_free) HTSEXT_API
    char *hts_convertStringUTF8ToSystem(const char *s, size_t size);

/** Replace the CRT's ANSI argv by a UTF-8 one decoded from the real UTF-16
    command line. Keeps the CRT's argv on failure, and the new array is
    writable, NULL-terminated and lives for the process. Windows only. */
HTSEXT_API void hts_argv_utf8(int *pargc, char ***pargv);
#endif

/* Files */

/** Is A a plain file stamped strictly later than B? False unless both can be
    read. Both paths are UTF-8, and the resolution is sub-second where the
    platform gives it. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_file_is_newer(const char *a,
                                                          const char *b);

/* Login bundles */

/** Copy into out, of size bytes, the registrable domain of host through the
    engine's public suffix list. HTS_FALSE, with out empty, when host has none
    (a public suffix, a single label or an IP address) or out is too small. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_registrable_domain(const char *host,
                                                               char *out,
                                                               size_t size);

/** NULL when name may follow "#httrack-bundle=" in a start URL, or a short
    English reason why it may not. */
HTSEXT_API const char *hts_bundle_name_refusal(const char *name);

/** Does the login bundle named by the nurls start urls keep a cookie set for
    cookie_domain, the domain field of a cookies.txt line? Pass this bundle's
    URLs alone. This is the default scope, with no scope lines, and url lines
    widen it as start URLs do. HTS_FALSE as well when a URL is NULL, too long,
    has no host or names an invalid bundle. The bundle file is not checked. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_bundle_cookie_in_scope(
    const char *const *urls, size_t nurls, const char *cookie_domain);

/** Set *names to the login bundle names the start addresses use, each once,
    in the order the crawl meets them. urls is split at spaces as a command
    line is, and its + and - filter words are skipped. list_file is a -%L file,
    or NULL. Both strings are UTF-8.
    Returns how many names there are, with *names NULL-terminated and freed by
    hts_bundle_names_free().
    Returns -1 with *names NULL when list_file cannot be read (the crawl only
    logs that), or when the crawl would refuse an address. It refuses an
    option, a quoted or too long word in urls, and an invalid bundle name.
    error, when not NULL, gets the reason in error_size bytes. */
HTS_CHECK_RESULT HTSEXT_API int
hts_bundle_names_in_use_checked(const char *urls, const char *list_file,
                                char ***names, char *error, size_t error_size);

/** @deprecated Use hts_bundle_names_in_use_checked(). */
HTS_DEPRECATED("use hts_bundle_names_in_use_checked(urls, list_file, names, "
               "error, error_size)")
HTSEXT_API int hts_bundle_names_in_use(const char *urls, const char *list_file,
                                       char ***names, char *error,
                                       size_t error_size);

/** Free what hts_bundle_names_in_use() gave. NULL is ignored. */
HTSEXT_API void hts_bundle_names_free(char **names);

/* The array sizes of hts_paste_result, in bytes with the NUL. */
#define HTS_PASTE_NAME_SIZE 128
#define HTS_PASTE_URL_SIZE 1024
#define HTS_PASTE_AGENT_SIZE 1024
#define HTS_PASTE_HOSTS_SIZE 1024
#define HTS_PASTE_ERROR_SIZE 256

/** What hts_bundle_from_paste found. The caller sets size to
    sizeof(hts_paste_result), so later fields can be added; a field past size
    is not written. After a failure, every field but size and error is empty or
    zero. */
typedef struct hts_paste_result {
  /** sizeof(hts_paste_result), set by the caller */
  size_t size;
  /** the bundle name: the file is <folder>/<name>.hts */
  char name[HTS_PASTE_NAME_SIZE];
  /** the start URL to add, ending with the bundle suffix */
  char url[HTS_PASTE_URL_SIZE];
  /** the user agent the bundle sends, or "" */
  char agent[HTS_PASTE_AGENT_SIZE];
  /** the domains of the kept cookies, comma-separated, ending with ",..." when
      they do not all fit */
  char hosts[HTS_PASTE_HOSTS_SIZE];
  /** why the paste was refused, or "" */
  char error[HTS_PASTE_ERROR_SIZE];
  /** the cookies inside the bundle's scope */
  int cookies;
  /** the cookies of hosts that hts_bundle_from_paste_hosts left out, because
      the jar was full or a cookie was too long */
  int dropped;
  /** HTS_PASTE_MERGE only: why the old file was replaced rather than merged,
      or "". An engine without hts_has_feature("challenge-target") lacks it. */
  char note[HTS_PASTE_ERROR_SIZE];
  /** HTS_PASTE_MERGE only: the old file's scope entries left out because the
      merged scope was full */
  int lost;
} hts_paste_result;

/** Turn paste, a DevTools "Copy as cURL (bash)" text or a cookies.txt export,
    into the login bundle <folder>/<name>.hts, owner-only, replacing an older
    one. agent and url are fallbacks, used when the paste carries none; either
    may be NULL. dry_run writes nothing, and folder may then be NULL.
    HTS_FALSE when refused, with the reason in result->error, or with result
    untouched when result->size is smaller than
    offsetof(hts_paste_result, dropped). Call it after hts_init(). */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_bundle_from_paste_checked(
    const char *paste, const char *folder, const char *agent, const char *url,
    hts_boolean dry_run, hts_paste_result *result);

/** @deprecated Use hts_bundle_from_paste_checked(). */
HTS_DEPRECATED("use hts_bundle_from_paste_checked(paste, folder, agent, url, "
               "dry_run, result)")
HTSEXT_API hts_boolean hts_bundle_from_paste(const char *paste,
                                             const char *folder,
                                             const char *agent, const char *url,
                                             hts_boolean dry_run,
                                             hts_paste_result *result);

/* The flags of hts_bundle_from_paste_flags. DRY_RUN writes nothing.
   KEEP_EMPTY keeps a bundle with no cookie, such as a browser login that
   returned none, rather than refuse it, and paste may then be NULL. Check
   result->cookies to tell a mistaken paste from an empty login. MERGE, for
   hts_bundle_write() only, keeps the old file's url, scope and login lines and
   the header lines the new login does not replace. It writes the plain bundle
   instead, and says why in result->note, when the old file cannot be read or
   merging would keep fewer cookies, move a header line to a new host, or
   write a scope that scope lines cannot hold. A missing file sets none. */
#define HTS_PASTE_DRY_RUN 1u
#define HTS_PASTE_KEEP_EMPTY 2u
#define HTS_PASTE_MERGE 4u

/** Do what hts_bundle_from_paste_checked does, with dry_run and the other
    choices as HTS_PASTE_* bits in flags. An unknown bit is refused. A bundle
    with no cookie has no cookies line. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_bundle_from_paste_flags_checked(
    const char *paste, const char *folder, const char *agent, const char *url,
    unsigned int flags, hts_paste_result *result);

/** @deprecated Use hts_bundle_from_paste_flags_checked(). */
HTS_DEPRECATED("use hts_bundle_from_paste_flags_checked(paste, folder, agent, "
               "url, flags, result)")
HTSEXT_API hts_boolean hts_bundle_from_paste_flags(
    const char *paste, const char *folder, const char *agent, const char *url,
    unsigned int flags, hts_paste_result *result);

/** Do what hts_bundle_from_paste_flags_checked does, and keep the cookies.txt
    records of hosts, a comma-separated list such as the hosts a browser login
    went through, or NULL. Each host gets a scope line for its registrable
    domain, and never becomes a start URL. A host that cannot have a scope
    line, such as a public suffix, is skipped, and so is every host past 256
    scope domains. The whole list is ignored when the address's own host cannot
    have a scope line, such as "intranet". The address's own records come
    first, and result->dropped counts the records of hosts left out. A cURL
    paste ignores hosts. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean hts_bundle_from_paste_hosts_checked(
    const char *paste, const char *folder, const char *agent, const char *url,
    const char *hosts, unsigned int flags, hts_paste_result *result);

/** @deprecated Use hts_bundle_from_paste_hosts_checked(). */
HTS_DEPRECATED("use hts_bundle_from_paste_hosts_checked(paste, folder, agent, "
               "url, hosts, flags, result)")
HTSEXT_API hts_boolean hts_bundle_from_paste_hosts(
    const char *paste, const char *folder, const char *agent, const char *url,
    const char *hosts, unsigned int flags, hts_paste_result *result);

/** The arguments of hts_bundle_write(). The caller sets size to
    sizeof(hts_bundle_args), so later fields can be added. */
typedef struct hts_bundle_args {
  /** sizeof(hts_bundle_args), set by the caller */
  size_t size;
  /** paste, folder, agent, url, hosts and flags as
      hts_bundle_from_paste_hosts_checked() takes them */
  const char *paste;
  const char *folder;
  const char *agent;
  const char *url;
  const char *hosts;
  unsigned int flags;
  /** nheaders request header lines, each "Name: value" with no CR or LF, that
      the crawl sends with the bundle's cookies, such as sec-ch-ua or
      Accept-Language. headers may be NULL when nheaders is 0. */
  const char *const *headers;
  size_t nheaders;
  /** is the login page, or NULL. The bundle's login line keeps its scheme,
      host, port and path. An engine without hts_has_feature("bundle-login")
      ignores it. */
  const char *login;
  /** is the bundle name, such as hts_challenge.bundle, or NULL to derive it
      from url. The bundle is then written to <folder>/<name>.hts. An engine
      without hts_has_feature("challenge-target") ignores it. */
  const char *name;
  /** are browser login cookies, used instead of paste, which must stay NULL.
      Each usable one adds its domain to hosts. result->dropped also counts a
      cookie that is malformed or expired, that goes past the paste limit, or
      whose domain gets no scope line. A NULL array or entry, a cookie below
      HTS_BL_COOKIE_SIZE_1, or cookies of url's site that overflow the cookie
      jar refuse the call. Cookies of one name and path on one host keep one
      record. An engine without
      hts_has_feature("bundle-cookies") ignores them. */
  const hts_browser_login_cookie *const *cookies;
  /** is the count of pointers in cookies. */
  size_t ncookies;
} hts_bundle_args;

/** Do what hts_bundle_from_paste_hosts_checked() does, and write args->headers
    into the bundle. One bad header line refuses the whole bundle: a control
    byte, a leading blank, an invalid name, a second Authorization, or a header
    the engine sets itself, such as Host, Cookie, User-Agent (pass agent
    instead), Accept-Encoding, Content-Length or Range. Passing both paste and
    cookies refuses the call. hts_has_feature("bundle-headers") tells
    whether the engine has this call. HTS_FALSE when refused, with the reason
    in result->error, or with result untouched when args is NULL or args->size
    or result->size is too small. */
HTS_CHECK_RESULT HTSEXT_API hts_boolean
hts_bundle_write(const hts_bundle_args *args, hts_paste_result *result);

/* UTF-8 aware FILE API */
/* On non-Windows these macros resolve directly to the POSIX calls. On Windows
   they map to the hts_*_utf8 wrappers below, which convert the UTF-8 path to
   UTF-16 and call the wide CRT, falling back to the narrow CRT if conversion
   fails. Always pass UTF-8 paths through these. */
#ifndef HTS_DEF_FILEAPI
#ifdef _WIN32
#define FOPEN hts_fopen_utf8
/** fopen() taking a UTF-8 @p path. Windows only. */
HTSEXT_API FILE *hts_fopen_utf8(const char *path, const char *mode);

#define STAT hts_stat_utf8
/** STAT() fills this. _stat's st_size is a 32-bit long even in an x64 build. */
typedef struct _stat64 STRUCT_STAT;

/** stat() taking a UTF-8 @p path. Windows only. */
HTSEXT_API int hts_stat_utf8(const char *path, STRUCT_STAT *buf);

#define UNLINK hts_unlink_utf8
/** unlink() taking a UTF-8 path. Windows only. */
HTSEXT_API int hts_unlink_utf8(const char *pathname);

#define RENAME hts_rename_utf8
/** rename() taking UTF-8 paths. Windows only. */
HTSEXT_API int hts_rename_utf8(const char *oldpath, const char *newpath);

#define MKDIR(F) hts_mkdir_utf8(F)

/** mkdir() taking a UTF-8 path. Windows only. */
HTSEXT_API int hts_mkdir_utf8(const char *pathname);

#define RMDIR hts_rmdir_utf8
/** rmdir() taking a UTF-8 path. Windows only. */
HTSEXT_API int hts_rmdir_utf8(const char *pathname);

#define UTIME(A, B) hts_utime_utf8(A, B)

typedef struct _utimbuf STRUCT_UTIMBUF;

/** utime() taking a UTF-8 @p filename. Windows only. */
HTSEXT_API int hts_utime_utf8(const char *filename,
                              const STRUCT_UTIMBUF *times);
#else
#define FOPEN fopen
#define STAT stat
typedef struct stat STRUCT_STAT;

#define UNLINK unlink
#define RENAME rename
#define MKDIR(F) mkdir(F, HTS_ACCESS_FOLDER)
#define RMDIR rmdir

typedef struct utimbuf STRUCT_UTIMBUF;

#define UTIME(A, B) utime(A, B)
#endif
#define HTS_DEF_FILEAPI
#endif

/** Fails to compile unless A is greater than sizeof(char*), which catches a
    pointer passed where an array capacity was meant. **/
#undef COMPILE_TIME_CHECK_SIZE
#define COMPILE_TIME_CHECK_SIZE(A)                                             \
  (void) ((void (*)(char[A - sizeof(char *) - 1])) NULL)

/** Aborts at run time if A is exactly sizeof(void*), for a capacity that is not
    a constant the compiler can check. **/
#undef RUNTIME_TIME_CHECK_SIZE
#define RUNTIME_TIME_CHECK_SIZE(A) assertf((A) != sizeof(void *))

/* The four wrappers below check their capacity at compile time. */
#define fconv(A, B, C) (COMPILE_TIME_CHECK_SIZE(B), fconv(A, B, C))

#define concat(A, B, C, D) (COMPILE_TIME_CHECK_SIZE(B), concat(A, B, C, D))

#define fconcat(A, B, C, D) (COMPILE_TIME_CHECK_SIZE(B), fconcat(A, B, C, D))

#ifdef __cplusplus
}
#endif

#endif
