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
/* File: Main file .h                                           */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

/* Core engine declarations. Not an installed header, but part of the de-facto
   API surface: external consumers (e.g. httrack-android) read these structs and
   constants and call functions declared here. */
#ifndef HTS_CORE_DEFH
#define HTS_CORE_DEFH

#include "htsglobal.h"
#include "htsmono.h"

/* specific definitions */
#include "htsbase.h"
/* Includes and definitions */
#include <limits.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <conio.h>
#include <direct.h>
#else
#ifndef _WIN32
#include <unistd.h>
#endif
#endif
/* END specific definitions */

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_lien_url
#define HTS_DEF_FWSTRUCT_lien_url
typedef struct lien_url lien_url;
#endif
#ifndef HTS_DEF_FWSTRUCT_lien_back
#define HTS_DEF_FWSTRUCT_lien_back
typedef struct lien_back lien_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_struct_back
#define HTS_DEF_FWSTRUCT_struct_back
typedef struct struct_back struct_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_cache_back
#define HTS_DEF_FWSTRUCT_cache_back
typedef struct cache_back cache_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_hash_struct
#define HTS_DEF_FWSTRUCT_hash_struct
typedef struct hash_struct hash_struct;
#endif
#ifndef HTS_DEF_FWSTRUCT_filecreate_params
#define HTS_DEF_FWSTRUCT_filecreate_params
typedef struct filecreate_params filecreate_params;
#endif

// Include htslib.h for all types
#include "htslib.h"

// options
#include "htsopt.h"
#include "htsthread.h"

#include "htsbuf.h"

// HTTrack engine sub-headers

// main entry point
#include "htscoremain.h"

// misc tools for httrack.c
#include "htstools.h"

// command-line help
#include "htshelp.h"

// build the on-disk save filename
#include "htsname.h"

// FTP support
#include "htsftp.h"

// URL interception
#include "htscatchurl.h"

// robots.txt handling
#include "htsrobots.h"

// link-acceptance rules
#include "htswizard.h"

// regexp/filter routines
#include "htsfilters.h"

// download backing (the back[] slot ring)
#include "htsback.h"

// cache handling
#include "htscache.h"

// hashing
#include "htshash.h"
#include "coucal.h"

#include "htsdefines.h"

#include "hts-indextmpl.h"

/** A remote URL split into host and path, each a fixed inline buffer
    (HTS_URLMAXSIZE*2 bytes, NUL-terminated). */
#ifndef HTS_DEF_FWSTRUCT_lien_adrfil
#define HTS_DEF_FWSTRUCT_lien_adrfil
typedef struct lien_adrfil lien_adrfil;
#endif
struct lien_adrfil {
  char adr[HTS_URLMAXSIZE * 2]; /**< host (address) */
  char fil[HTS_URLMAXSIZE * 2]; /**< remote file path */
};

/** A remote URL plus the local on-disk path it is saved to. */
#ifndef HTS_DEF_FWSTRUCT_lien_adrfilsave
#define HTS_DEF_FWSTRUCT_lien_adrfilsave
typedef struct lien_adrfilsave lien_adrfilsave;
#endif
struct lien_adrfilsave {
  lien_adrfil af;
  char save[HTS_URLMAXSIZE * 2]; /**< local save path (with directory) */
};

/** hts_wait_delayed() stores here the last reply it read, which may be an
    unfollowed 3xx. */
typedef struct hts_delayed_reply {
  int statuscode;                      /**< 0 when no reply was read */
  char contenttype[HTS_MIMETYPE_SIZE]; /**< its MIME type, or empty */
} hts_delayed_reply;

/** A script string guess whose fetch proved it wrong, and where it landed. */
typedef struct hts_guess_miss {
  lien_adrfil guess;       /**< the URL as guessed, before any redirect */
  lien_adrfilsave afs;     /**< the URL fetched last, and its save name */
  hts_delayed_reply reply; /**< the reply that proved it wrong */
} hts_guess_miss;

/** Per-slot connect-fallback bookkeeping (parallel to struct_back.lnk).
    Tracks which resolved address the slot is currently connecting to so a
    stuck connect can be retried against the next one. */
typedef struct hts_connect_fallback {
  int addr_index;       /**< connects tried before this one */
  int addr_count;       /**< resolved addresses; -1 = not yet probed */
  int addr_first;       /**< list index of the first attempt */
  struct dns_resolve_job *dns_job; /**< resolve under STATUS_WAIT_DNS */
  hts_mono dns_deadline;  /**< past which the resolve fails, or never */
  hts_mono timeout_since; /**< the slot timeout counts from it */
  hts_boolean reused;     /**< the socket was kept alive, and no response byte
                               has come back on it yet */
} hts_connect_fallback;

/** A slot's own copies of the request strings copy_htsopt() may rewrite. */
typedef struct hts_slot_strings {
  String user_agent;
  String accept;
  String lang_iso;
  String headers; /* a login bundle's, see hts_bundle_identity() */
} hts_slot_strings;

/* Point req's user agent, accept and language at copies kept in dst, and set
   user_agent_send, under state.lock because a front end may change them. */
void hts_slot_strings_take(httrackp *opt, hts_slot_strings *dst,
                           htsrequest *req);

/* Release the copies hts_slot_strings_take() kept in s. */
void hts_slot_strings_free(hts_slot_strings *s);

/** The download-slot ring: the set of concurrent transfers in flight.
    Allocated/owned by the engine; consumers (status callbacks, the loop)
    read it but do not resize or free it. */
struct struct_back {
  lien_back *lnk;         /**< slot array, valid indices [0..count-1]
                               (count+1 entries allocated); a slot is
                               active iff lnk[i].status != STATUS_FREE.
                               See struct lien_back in htsopt.h and the
                               STATUS_* codes in htsbasenet.h. */
  int count;              /**< number of usable slots (back_max) */
  coucal ready;           /**< completed slots by save name, each a record in
                               memory or in ~hts-tmp */
  LLint ready_size_bytes; /**< total bytes buffered in completed slots */
  size_t ready_mem_bytes; /**< bytes of the ready entries held in memory */
  LLint ready_mem_max;    /**< memory budget override; -1 uses opt->maxcache */
  hts_boolean debug_greedy_recv; /**< HTTRACK_DEBUG_GREEDY_RECV test hook */
  int ready_files;        /**< ready entries held in ~hts-tmp files */
  hts_connect_fallback *connect_fallback; /**< per-slot, count+1 entries */
  hts_fetch_meta *fetch; /**< per-slot Sec-Fetch-* values, count+1 entries */
  hts_slot_strings *strings; /**< per-slot request strings, count+1 entries */
  hts_boolean bot_challenge_noted; /**< the bot-protection note is already in
                                        this mirror's log (#1732) */
  int cancel_refused;       /**< links back_add() refused after a stop; only the
                                 first is logged by name */
  TStamp retry_after_until; /**< Retry-After: no new launch before this local
                                 ms timestamp; 0 holds nothing */
  uint64_t *busy; /**< one bit per slot, set for every slot not STATUS_FREE
                       (may also hold free ones); see back_busy_mark() */
  unsigned int *ids; /**< per-slot transfer id, count+1 entries */
  hts_boolean *cancelled; /**< per-slot: did the user cancel the transfer? */
  hts_boolean *uncached;  /**< per-slot: no cache or ref record for the URL */
  hts_fetch_end *end;     /**< per-slot: how did the transfer end? */
};

/** Open handle to the mirror cache (the read-from-old / write-to-new state
    used to resume and to avoid re-fetching unchanged files). Engine-owned. */
struct cache_back {
  int version; /**< cache-file format version being read */
  /* */
  int type;
  int ro;                   /**< read-only: no new cache is written */

  FILE *lst;                /**< file list, used for purge */
  FILE *txt;                /**< human-readable file list (info) */
  char lastmodified[256];
  // HASH
  coucal hashtable;
  // HASH for tests (naming subsystem)
  coucal cached_tests;
  /** URLs whose previous entry this run already carried forward (#1421), so a
      retry of the same link does not store it again. */
  coucal kept;
  /** Save names the previous cache gives to any URL, lowercased; built by
      htsback.c. */
  coucal prev_saves;
  /** The part of prev_saves that hts-cache/ref gives. */
  coucal prev_refs;
  /** Has prev_saves taken the previous zip's claims yet? */
  hts_boolean prev_saves_zip;
  /* optional log files */
  FILE *log;
  FILE *errlog;
  /* read-ahead cursors into the old cache */
  int ptr_ant;
  int ptr_last;
  /* ZIP-backed cache backend (newer format) */
  void *zipInput;
  void *zipOutput;
  hts_boolean
      zipWriteFailed; /**< a cache write failed; stop touching the stream */
  int zipWriteFailures; /**< consecutive entry write failures; reset on store */
  hts_boolean indexLost; /**< hts-cache/new.lst could not be written */
  hts_boolean cacheLost; /**< hts-cache/new.zip or new.txt was not written */
};

/** Lookup indexes over the link heap: map save-name / URL back to a link, so a
    URL seen twice resolves to one entry. The coucal tables index into liens;
    they do not own the links. */
struct hash_struct {
  /* points at the engine's link array (opt->liens); not owned */
  const lien_url *const*const*liens;
  /* save-name -> link index (case-insensitive: keys lowercased) */
  coucal sav;
  /* address+path -> link index */
  coucal adrfil;
  /* former address+path -> link index (renamed/moved entries) */
  coucal former_adrfil;
  /* address+path -> link index of a -t probe, which saves nothing */
  coucal probes;
  /* taken save-name -> the suffix its collision walk reached (htsname.c) */
  coucal savename_next;
  /* guessed and final address+path -> its hts_guess_miss (owned copy) */
  coucal guess_misses;
  /* save names of failed guesses, which the collision walk treats as taken */
  coucal guess_miss_saves;
  /* hash_savename_fold() of every name in sav and guess_miss_saves, and of
     each of their folders with its trailing '/' */
  coucal sav_folded;
  /* save-names the collision walk probed; a self-test reads it */
  size_t savename_probes;
  /* effective urlhack sub-flags: www.==host / // collapse / query-arg sort */
  hts_boolean norm_host;
  hts_boolean norm_slash;
  hts_boolean norm_query;
  /* --check-cert: keep https links apart from their http twins */
  hts_boolean split_tls;
  /* query-strip keys (owned); copied from opt->strip_query at hash_init */
  char *strip_query;
  /* host-alias rules (owned); copied from opt->host_alias at hash_init */
  char *host_alias;
  /* host_ban inserts these filter rules */
  coucal ban_rules;
  /* scratch: the hash key is a host plus a path, the compare one a path */
  char normfil[HTS_URLMAXSIZE * 4];
  char normfil2[HTS_URLMAXSIZE * 2];
  char catbuff[CATBUFF_SIZE];
};

/** Parameters threaded through file-creation callbacks (filenote). */
struct filecreate_params {
  FILE *lst; /**< open file list to append created paths to */
  char path[HTS_URLMAXSIZE * 2];
};

/* Accessors over the link heap: link N, the last link, and the address,
   path and save name of link PTR, of its parent, or of either. */
static inline HTS_UNUSED lien_url *heap_at(const httrackp *opt, int n) {
  return opt->liens[n];
}

static inline HTS_UNUSED int heap_top_index(const httrackp *opt) {
  return opt->lien_tot - 1;
}

static inline HTS_UNUSED lien_url *heap_top(const httrackp *opt) {
  return heap_at(opt, heap_top_index(opt));
}

static inline HTS_UNUSED char *heap_adr(const httrackp *opt, int ptr) {
  return heap_at(opt, ptr)->adr;
}

static inline HTS_UNUSED char *heap_fil(const httrackp *opt, int ptr) {
  return heap_at(opt, ptr)->fil;
}

static inline HTS_UNUSED char *heap_sav(const httrackp *opt, int ptr) {
  return heap_at(opt, ptr)->sav;
}

static inline HTS_UNUSED char *heap_parent_adr(const httrackp *opt, int ptr) {
  return heap_adr(opt, heap_at(opt, ptr)->precedent);
}

static inline HTS_UNUSED char *heap_parent_fil(const httrackp *opt, int ptr) {
  return heap_fil(opt, heap_at(opt, ptr)->precedent);
}

static inline HTS_UNUSED char *heap_parent_sav(const httrackp *opt, int ptr) {
  return heap_sav(opt, heap_at(opt, ptr)->precedent);
}

static inline HTS_UNUSED char *heap_relative_adr(const httrackp *opt, int ptr,
                                                 hts_boolean from_parent) {
  return from_parent ? heap_parent_adr(opt, ptr) : heap_adr(opt, ptr);
}

static inline HTS_UNUSED char *heap_relative_fil(const httrackp *opt, int ptr,
                                                 hts_boolean from_parent) {
  return from_parent ? heap_parent_fil(opt, ptr) : heap_fil(opt, ptr);
}

static inline HTS_UNUSED char *heap_relative_sav(const httrackp *opt, int ptr,
                                                 hts_boolean from_parent) {
  return from_parent ? heap_parent_sav(opt, ptr) : heap_sav(opt, ptr);
}

/* Library-internal helpers (engine-only, HTS_INTERNAL_BYTECODE). */
#ifdef HTS_INTERNAL_BYTECODE

/* True if a new cache is being written (plain or zip backend). */
static inline HTS_UNUSED int cache_writable(cache_back *cache) {
  return (cache != NULL && cache->zipOutput != NULL);
}

/* True if an old cache is available to read (plain or zip backend). */
static inline HTS_UNUSED int cache_readable(cache_back *cache) {
  return (cache != NULL && cache->zipInput != NULL);
}

#endif

// Functions

/* Library-internal only (engine TUs). */
#ifdef HTS_INTERNAL_BYTECODE

HTS_OWNED char *hts_cancel_file_pop(httrackp *opt);

/* Native path DIR/NAME in the rotating concat buffer. DIR is our own
   configured path, so a path too long for the buffer aborts. */
static inline HTS_UNUSED HTS_RING char *
hts_optpath(httrackp *opt, const char *dir, const char *name) {
  const hts_buf b = OPT_GET_HTS_BUF(opt);

  if (!hts_fpath_join(b, dir, name))
    abortLog("path too long for the concat buffer");
  return b.p;
}

/* Path of NAME inside the mirror log dir, in the rotating concat buffer. */
static inline HTS_UNUSED HTS_RING char *hts_logpath(httrackp *opt,
                                                    const char *name) {
  return hts_optpath(opt, StringBuff(opt->path_log), name);
}

/* Detach the pending hts_addurl() list and give the caller ownership; NULL
   when none is pending. Free it with hts_addurl_free(). */
char **hts_addurl_take(httrackp *opt);

/* Free a list taken with hts_addurl_take(), strings included. */
void hts_addurl_free(char **url);

/* Detach the queued rules. Returns NULL if none. The caller frees the list
   with hts_addurl_free(). */
char **hts_addfilter_take(httrackp *opt);

/* Takes the list hts_setfilters() queued, like hts_addfilter_take(). */
char **hts_setfilters_take(httrackp *opt);

#endif

/* Has the -#L cap left fewer than two free slots? One parser step records
   robots.txt and then the link itself, so both must still fit. */
hts_boolean hts_maxlinks_no_room(const httrackp *opt);

/* Will the end-of-update purge delete the files this run dropped? */
hts_boolean hts_purge_deletes(const httrackp *opt);

/* Record a link on the heap. All strings are copied (caller keeps ownership).
   HTS_FALSE when the link limit (opt->maxlink) is reached or memory ran out. */
hts_boolean hts_record_link(httrackp *opt, const char *address,
                            const char *file, const char *save,
                            const char *ref_address, const char *ref_file,
                            const char *codebase);

/* Record a -t probe of address/file, which is fetched but never saved and
   which the mirror's own lookups never see. HTS_FALSE when the table is full.
   Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_record_probe(httrackp *opt,
                                              const char *address,
                                              const char *file);

/* Queue the robots.txt of host adr once per host, as a link of ptr in pass
   numero_passe. typed_adr/typed_fil is the start URL as the user typed it,
   or NULL for any other link. robots.txt carries its login only when it is
   on the host of adr and its folder is the root. HTS_FALSE when
   hts_record_link() failed. Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_record_robots_txt(
    httrackp *opt, const char *adr, const char *fil, int ptr, int numero_passe,
    const char *typed_adr, const char *typed_fil);

/* Make the most recently recorded link its own parent: a normal fetch (no
   test, no import) at the given depth and pass, with the full retry budget. */
void hts_link_set_self_parented(httrackp *opt, int depth, int pass2);

/* Mark link at index lpos as not to be processed (sets pass2 = -1). */
void hts_invalidate_link(httrackp * opt, int lpos);

/* Allocates the link heap if absent, and returns HTS_FALSE without memory. */
hts_boolean hts_record_init(httrackp *opt);

void hts_record_free(httrackp *opt);

/* Load the -%L file at path into *buff, NUL-terminated after its *size bytes,
   to be freed with freet(). Returns NULL, or why it could not be read, and then
   *buff is NULL. The reason may be written in errbuf. */
const char *hts_urllist_load(const char *path, char **buff, size_t *size,
                             hts_buf errbuf);

/* The size of the line buffer hts_urllist_next() fills. */
#define HTS_URLLIST_LINE_SIZE (HTS_URLMAXSIZE * 2)

typedef enum hts_urllist_status {
  HTS_URLLIST_END,  /* no line is left */
  HTS_URLLIST_LINE, /* line holds the next line */
  HTS_URLLIST_LONG, /* the line is longer than HTS_URLMAXSIZE bytes */
  HTS_URLLIST_NUL   /* the line holds a NUL byte */
} hts_urllist_status;

/* Read the next -%L line of buff at *pos, and move *pos past it. Returns how
   the line ended. line holds the head of a LONG or NUL line, which the crawl
   drops. */
hts_urllist_status hts_urllist_next(hts_span buff, size_t *pos,
                                    char line[HTS_URLLIST_LINE_SIZE]);

/* Levels of opt->state.stop, which only rises. A cap or a crashed worker stops
   the engine, a user's first stop lets running transfers finish, and only the
   user's second stop cuts them. */
#define HTS_STOP_ENGINE 1
#define HTS_STOP_FINISH 2
#define HTS_STOP_CUT 3

/* Run the mirror for the given start URL(s) under opt. Top-level engine entry.
   Returns 1 once the crawl loop ran, 0 or -1 for a bailout. *completed says
   whether it reached the end: false for a bailout, and for any stop that cut it
   short, however it arrived (state.stop or exit_xh). */
int httpmirror(char *url1, httrackp *opt, hts_boolean *completed);

/* Start the stats clock HTS_STAT.stat_timestart (seconds) and the --max-time
   clock hts_mirror_elapsed_ms(). */
void hts_mirror_clock_start(void);

/* Return the time since hts_mirror_clock_start(), in monotonic ms. */
TStamp hts_mirror_elapsed_ms(void);

/* Write body to local path s. url_adr/url_fil (may be NULL) name the source
   URL for logging/notification. */
HTS_CHECK_RESULT int filesave(httrackp *opt, hts_span body, const char *s,
                              const char *url_adr /* = NULL */,
                              const char *url_fil /* = NULL */);

HTS_CHECK_RESULT int check_fatal_io_errno(void);

/* Anti-abuse caps, lifted only by --disable-security-limits. */
#define HTS_SECURITY_MAXSOC 8
#define HTS_SECURITY_MAXRATE 10000000
#define HTS_SECURITY_MAXCONN 5.0f

/* Which caps hts_security_caps_apply() lowered. */
typedef struct hts_security_capped {
  hts_boolean maxsoc, maxrate, maxconn;
} hts_security_capped;

/* Lower -c, -A and -%c to their caps unless bypass_limits is set. A value of 0
   or less means "no limit", so it takes the cap too. The caller holds
   state.lock when another thread may read opt. */
HTS_CHECK_RESULT hts_security_capped hts_security_caps_apply(httrackp *opt);

/* Log one warning for each cap that capped names. Only the engine thread may
   call it, without state.lock, because the log may close at mirror end. */
void hts_security_caps_log(httrackp *opt, hts_security_capped capped);

/* Queue capped for hts_security_caps_flush(). The caller holds state.lock. */
void hts_security_caps_defer(httrackp *opt, hts_security_capped capped);

/* Log the caps hts_security_caps_defer() queued, from the engine thread.
   A cap queued after the mirror ends is never logged. */
void hts_security_caps_flush(httrackp *opt);

/* Log a disk-full abort and stop the mirror. */
void hts_io_fatal_abort(httrackp *opt);

/* Calls between two full engine_stats() refreshes in engine_stats_tick(). */
#define HTS_STATS_TICK 256

/* Throttled engine_stats() for a hot loop, which counts its calls in *calls.
   Calls 0, HTS_STATS_TICK, 2*HTS_STATS_TICK... run engine_stats() and return
   its result. The others only reset the counters it resets, and return
   HTS_FALSE. */
HTS_CHECK_RESULT hts_boolean engine_stats_tick(unsigned int *calls);

/* Ban host (-H): cancel its queued links and refuse the later ones. When the
   previous mirror may hold files of host, the update purge is held back. */
void host_ban(httrackp *opt, cache_back *cache, int ptr, struct_back *sback,
              const char *host);

/* Is `rule` a filter rule host_ban inserted? */
hts_boolean hts_is_ban_rule(const httrackp *opt, const char *rule);

/* Open local file s for writing (filecreate, truncate) or appending
   (fileappend), creating parent directories as needed. Return an open FILE*
   the caller must fclose(), or NULL on failure. */
FILE *filecreate(filenote_strc * strct, const char *s);

FILE *fileappend(filenote_strc * strct, const char *s);

/* Create an empty file, return 1 on success, 0 on failure. */
HTS_CHECK_RESULT int filecreateempty(filenote_strc *strct,
                                     const char *filename);

void filenote(filenote_strc *strct, const char *s, filecreate_params *params);

/* Copy into dest the form under which the local path s is listed in new.lst:
   forward slashes, with the mirror `root` stripped when s sits under it. Also
   the change report's key, so the two must not drift. */
void hts_savename_listed(const char *root, const char *s, hts_buf dest);

void file_notify(httrackp * opt, const char *adr, const char *fil,
                 const char *save, int create, int modify, int wasupdated);

/* The files a mirror vouches for. A save name may hold a file the crawl never
   wrote, such as one of the user's under the name of a link that failed, so a
   pass reading saved files back asks hts_owned_existing() first. Any thread. */
typedef enum hts_owned_claim {
  HTS_OWNED_THIS_RUN = 1, /* this run wrote the file */
  HTS_OWNED_EARLIER = 2   /* an earlier run did, and its records name it */
} hts_owned_claim;

/* Drop the record. */
void hts_owned_end(httrackp *opt);

/* Record a claim on the file save. No-op outside a mirror. */
void hts_owned_note(httrackp *opt, const char *save, hts_owned_claim claim);

/* Withdraw this run's claim on save: its write failed or was rolled back, so
   the name holds what it held before. */
void hts_owned_withdraw(httrackp *opt, const char *save);

/* Does save exist, and does the running mirror vouch for it? Outside a mirror
   the caller vouches for its own tree, so only existence counts. */
HTS_CHECK_RESULT hts_boolean hts_owned_existing(httrackp *opt,
                                                const char *save);

void usercommand(httrackp * opt, int exe, const char *cmd, const char *file,
                 const char *adr, const char *fil);

/* Append the saved file to index.mht when --mime-html is on; a NULL save closes
 * the archive. */
void mimehtml_add_file(httrackp *opt, const char *save, const char *adr,
                       const char *fil);

/* usercommand_expand() verdicts; only OK may be run. */
#define USERCOMMAND_EXPAND_OK 1
#define USERCOMMAND_EXPAND_TOOLONG 0
#define USERCOMMAND_EXPAND_REFUSED (-1)
/* Rewrite a -V template's $0. On POSIX "file" is ignored: usercommand_exe()
   passes it to the shell as $1, so the rewrite does not depend on it. */
HTS_CHECK_RESULT int usercommand_expand(hts_buf dest, const char *cmd,
                                        const char *file, const char **why);
/* The Windows rewrite, which usercommand_expand() uses there: "file" is
   quoted by cmd.exe rules and the line wrapped in the pair "cmd /c" strips.
   Built everywhere so the self-test can check it. */
HTS_CHECK_RESULT int usercommand_expand_cmd(hts_buf dest, const char *cmd,
                                            const char *file, const char **why);
/* Run a -V template against a save name; returns the shell's exit status, or
   -1 when the command was not run at all. */
HTS_CHECK_RESULT int usercommand_exe(httrackp *opt, const char *cmd,
                                     const char *file);
#ifndef _WIN32
/* Room for "sh", "-c", the command, the shell's $0, its $1 and the NULL. */
#define USERCOMMAND_ARGV_MAX 6
size_t usercommand_argv(char *argv[USERCOMMAND_ARGV_MAX], const char *command,
                        const char *file);
#endif

// Finish the makeindex index.html (footer + refresh meta), run usercommand.
// Updates *makeindex_done/*makeindex_fp in place; adr/fil are the mode strings.
void hts_finish_makeindex(httrackp *opt, int *makeindex_done,
                          FILE **makeindex_fp, int makeindex_links,
                          const char *makeindex_firstlink,
                          const char *template_footer, const char *adr,
                          const char *fil);

/* Re-encode the UTF-16 src as UTF-8, a surrogate outside a pair or a
   dangling last byte as U+FFFD. 'swap' selects little-endian input. Returns a
   NUL-terminated buffer to release with freet(), its length (NUL excluded) in
   *outsize, or NULL when the result does not fit memory. */
HTS_OWNED char *hts_ucs2_to_utf8(hts_span src, hts_boolean swap,
                                 size_t *outsize);

/* Does the UTF-16 src read as text: some ASCII, and next to no lone
   surrogates, private-use, noncharacters or C0 controls? */
hts_boolean hts_utf16_looks_like_text(hts_span src, hts_boolean swap);

/* Is src UTF-16 text with a byte order mark? map counts its bytes. */
hts_boolean hts_utf16_bom_converts(hts_span src, const unsigned int *map,
                                   hts_boolean *swap);

/* Does charset (a Content-Type label, or NULL) make BOM-less src UTF-16, as
   browsers read it? On a yes only, *swap is set, true for little-endian. */
HTS_CHECK_RESULT hts_boolean hts_utf16_declared(hts_span src,
                                                const char *charset,
                                                hts_boolean *swap);

/* Would the crawl retype r, a received body for fil saved as sav, to
   application/octet-stream because its MIME type lies? */
HTS_CHECK_RESULT hts_boolean hts_body_mime_is_bogus(httrackp *opt,
                                                    const htsblk *r,
                                                    const char *fil,
                                                    const char *sav);

/* Would normalize_body_chars() skip a hypertext body typed contenttype as
   binary, when no byte order mark or UTF-16 label decoded it? map counts its
   bytes. */
HTS_CHECK_RESULT hts_boolean hts_body_guessed_binary(hts_span body,
                                                     const unsigned int *map,
                                                     const char *contenttype);

/* Replace each NUL of r's body in place: with DEL, which like a browser's
   U+FFFD ends no tag or unquoted value, or with a space in a .ram, .m3u
   or .aam list, where a DEL would become part of a link. */
void hts_blk_replace_nuls(htsblk *r, hts_boolean media_list);

// Flush html to save on disk; *fp closed+NULLed on write.
// Precondition: html.len>0.
void hts_finish_html_file(httrackp *opt, cache_back *cache, htsblk *r,
                          FILE **fp, hts_span html, const char *adr,
                          const char *fil, const char *save);

/* Longest suffix a rule builder appends after the path (the wizard's
   "*[file]"), NUL included; asserted against in htswizard.c. */
#define HTS_FILTER_SUFFIX_MAX 8

/* Per-slot capacity of the filters array; filters_init() strides the slots by
   it. Holds the longest rule any builder emits, because truncating one changes
   what it matches. */
#define HTS_FILTER_SLOT_SIZE                                                   \
  (1 + (HTS_URLMAXSIZE * 2 - 1) + 1 + (HTS_URLMAXSIZE * 2 - 1) +               \
   HTS_FILTER_SUFFIX_MAX)

/* Largest -#F, and the largest filter list that may still grow by
   HTS_FILTERSINC, because the list's byte size must fit an int. */
#define HTS_FILTERS_MAX (INT_MAX / HTS_FILTER_SLOT_SIZE - HTS_FILTERSINC - 2)

/* Allocate or grow the list to maxfilter rules (at least 128), clearing the
   last filterinc. Returns the size, or 0 when out of memory, and the list as it
   was then stays valid. */
int filters_init(char ***ptrfilters, int maxfilter, int filterinc);

/* Binds this crawl's filter array to `opt`, and empties the wizard block with
   it: opt->wizard_filters indexes into that array and outlives no crawl. */
void filters_bind(httrackp *opt, char ***ptrfilters, int *filptr);

/* Longest rule a slot holds and the matcher still looks at. */
#define HTS_FILTER_MAXLEN                                                      \
  (HTS_FILTER_SLOT_SIZE - 1 < STRJOKER_MAXLEN ? HTS_FILTER_SLOT_SIZE - 1       \
                                              : STRJOKER_MAXLEN)

/* Insert pattern at pos. Warn and return HTS_FALSE when it is too long or the
   array is full (#1270). */
HTS_CHECK_RESULT hts_boolean filters_insert(httrackp *opt, int pos,
                                            const char *pattern);

/* Remove the n rules starting at pos, shifting the rest down. */
void filters_remove(httrackp *opt, int pos, int n);

/* Can a filter array of maxfilter rules grow by HTS_FILTERSINC? */
hts_boolean filters_may_grow(int maxfilter);

/* Makes room for n more rules. Returns HTS_FALSE, having logged it, only when
   memory runs out. At the HTS_FILTERS_MAX cap it returns HTS_TRUE and
   filters_insert() drops what does not fit. */
HTS_CHECK_RESULT hts_boolean filters_grow(httrackp *opt, int n);

/* Same as filters_grow(), but aborts when memory runs out. */
void filters_make_room(httrackp *opt, int n);

/* Writes adr+fil to nologin without credentials, and to full with them and a
   default "http://". Aborts if either does not fit. */
void hts_url_forms(hts_buf nologin, hts_buf full, const char *adr,
                   const char *fil);

/* Returns the fa_strjoker_dual() verdict of the nfil filters on adr+fil, in
   both forms the wizard tests, and sets *depth when depth is not NULL. */
int filters_match_url(char **filters, int nfil, const char *adr,
                      const char *fil, int *depth);

/* What a change of scan rules did: rules set, rules added, and queued links
   dropped. */
typedef struct hts_live_counts {
  int set;
  int added;
  int dropped;
} hts_live_counts;

/* Apply the queued list and rules to the user's rules, then drop the queued
   links after ptr that the change makes them refuse. Crawl thread only, as it
   alone reads the filters. */
hts_live_counts hts_apply_live_filters(httrackp *opt, struct_back *sback,
                                       int ptr);

/* Replace the *count rules that follow the user's rules with rules, which it
   takes, and drop the queued links after ptr the change refuses, as
   hts_apply_live_filters() does. Crawl thread only. */
hts_live_counts hts_set_control_filters(httrackp *opt, struct_back *sback,
                                        int ptr, int *count, char **rules);

/* The rule decoded as hts_addfilter() stores it, or NULL when
   hts_filter_rule_ok() refuses it or memory runs out. */
HTS_OWNED char *hts_filter_rule_copy(const char *rule);

/* Write the time and TYPE (capitalized) that start a log line to FP. */
void fspc(FILE *fp, const char *type);
/* The count of TYPE ("error", "warning" or "info") events, or 0. */
HTS_CHECK_RESULT int fspc_get(httrackp *opt, const char *type);
/* Count one log event into opt's counters that hts_get_stats() publishes,
   whether or not a log file is open. "panic" counts as an error. */
void fspc_count(httrackp *opt, const char *type);

/* Backing (download-slot) scheduler. Operate on the back[] ring (struct_back).
   Not thread-safe; call from the single crawl loop. */

/* How many new sockets may be opened now within maxsoc and the maxconn rate,
   ignoring the headroom reserved for naming tests. */
int back_pluggable_sockets_strict(struct_back * sback, httrackp * opt);

/* Is the crawl paused? Safe against a hts_setpause() from another thread. */
static inline HTS_UNUSED hts_boolean hts_is_paused(const httrackp *opt) {
  return hts_load_acquire_int(&opt->state._hts_setpause) != 0;
}

/* How many of n connects hts_setpause(), the -%c limiter and --pause allow
   now. may_wait false skips the user pause and --pause, as a stop does. */
int hts_connect_pace(httrackp *opt, int n, hts_boolean may_wait);

/* One engine-loop tick: refresh the transfer stats and run the loop callback
   for slot b (-1 = none). HTS_FALSE = the callback requested an abort. */
hts_boolean hts_loop_tick(struct_back *sback, httrackp *opt, int b, int ptr);

/* Wait until a test socket can be plugged, pumping transfers, stats and the
   loop callback; gives up past the -E deadline. HTS_FALSE = callback abort. */
HTS_CHECK_RESULT hts_boolean hts_wait_available_socket(struct_back *sback,
                                                       httrackp *opt,
                                                       cache_back *cache,
                                                       int ptr);

/* Does robots.txt forbid `adr` `fil`, a link page `ptr` found while the
   host's rules were unknown? It fetches that robots.txt first, but reports
   nothing. Only the crawl thread may call it. */
HTS_CHECK_RESULT hts_boolean hts_robots_unread_forbids(
    httrackp *opt, struct_back *sback, cache_back *cache, int ptr,
    int numero_passe, const char *adr, const char *fil);

/* hts_robots_unread_forbids(), which also reports the refusal. */
HTS_CHECK_RESULT hts_boolean hts_robots_refuse_unread(
    httrackp *opt, struct_back *sback, cache_back *cache, int ptr,
    int numero_passe, const char *adr, const char *fil);

/* Is this run stopping (^C, a cap, hts_request_stop) or exiting (a signal)? */
hts_boolean hts_run_is_ending(httrackp *opt);

/* Should this wait stop for a Skip? Outside a page parse it also clears the
   Skip, so only this wait is cancelled. Inside one, the Skip stays for the
   parse. */
HTS_CHECK_RESULT hts_boolean hts_take_skip(httrackp *opt);

/* This drops a Skip pressed before the test began. A parse keeps its own. */
void hts_skip_begin(httrackp *opt);

/* Randomized inter-file pause target in [min_ms,max_ms] (#185), derived from a
   timestamp seed so it is stable within one gap and rerolls per launch. */
int hts_pause_target_ms(TStamp seed, int min_ms, int max_ms);

/* Withhold every new launch for `seconds`, clipped to opt->max_retry_after.
   A hold already running further out is kept. */
void back_set_retry_after(struct_back *sback, httrackp *opt, int seconds);

/* Fill free slots from the heap, unless the run is stopping or in-memory
   buffered data already exceeds opt->maxcache. */
void back_fillmax(struct_back *sback, httrackp *opt, cache_back *cache, int ptr,
                  int numero_passe);

/* Interactive prompt: continue an interrupted mirror? Returns nonzero to go on.
 */
int ask_continue(httrackp * opt);

/* Number of decimal digits in n. */
int nombre_digit(int n);

// Polling
#if HTS_POLL

HTS_CHECK_RESULT int check_stdin(void);
#endif
/* Nonzero if the socket has a pending error. */
int check_sockerror(T_SOC s);

/* external modules: register a link discovered by a parser plugin. */
HTS_CHECK_RESULT int htsAddLink(htsmoduleStruct *str, char *link);

/* Worst-case byte expansion sink_add_htmlescaped* must reserve per escaper. */
#define HTS_HTMLESCAPE_MAXEXP 5      /* escape_for_html_print: '&'->"&amp;" */
#define HTS_HTMLESCAPE_FULL_MAXEXP 6 /* _full: high byte->"&#xHH;" */

#endif
