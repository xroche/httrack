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
/* File: httrack.c subroutines:                                 */
/*       backing system (multiple socket download)              */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSBACK_DEFH
#define HTSBACK_DEFH

#include "htsglobal.h"
#include "htsmono.h"

#include "htsopt.h"
#include "htsthread.h"
#include "htsbuf.h"
#include "httrack-library.h"

/* Subdirectory for temporaries, beside a mirrored file or at the mirror root.
   url_savename() renames a component of that name, so no URL lands inside it
   (#774). */
#define HTS_TMPDIR "~hts-tmp"

/* Forward definitions */
#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
typedef struct httrackp httrackp;
#endif
#ifndef HTS_DEF_FWSTRUCT_struct_back
#define HTS_DEF_FWSTRUCT_struct_back
typedef struct struct_back struct_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_cache_back
#define HTS_DEF_FWSTRUCT_cache_back
typedef struct cache_back cache_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_lien_back
#define HTS_DEF_FWSTRUCT_lien_back
typedef struct lien_back lien_back;
#endif
#ifndef HTS_DEF_FWSTRUCT_htsblk
#define HTS_DEF_FWSTRUCT_htsblk
typedef struct htsblk htsblk;
#endif
#ifndef HTS_DEF_FWSTRUCT_hts_fetch_end
#define HTS_DEF_FWSTRUCT_hts_fetch_end
typedef struct hts_fetch_end hts_fetch_end;
#endif

/* How a transfer started and ended, kept beside its slot because htsblk and
   lien_back are installed and must not grow. */
struct hts_fetch_end {
  hts_boolean wrote;     /* Do its own bytes stand at its save name? */
  int stop_reason;       /* Which hts_run_reason stop ended it? 0 if none. */
  hts_boolean cut_short; /* Did its FTP data connection close early? */
  hts_boolean spilled;   /* Was a page too large for memory saved to disk? */
  hts_boolean connect_failed; /* Did the TCP connect fail or time out? */
  hts_boolean foreign_copy;   /* May its save name hold another URL's file? */
  hts_boolean copy_judged;    /* Was foreign_copy judged at its final name? */
  hts_boolean disk_copy_foreign; /* Did back_add() say save is another URL's? */
  char payload_sha256[65]; /* hex SHA-256 of the body as received, or "" */
};

/* An FTP worker publishes a slot's status, so read it with an acquire load. */
static inline HTS_UNUSED int back_status(const lien_back *b) {
  return hts_load_acquire_int(&b->status);
}

/* Is a transfer still running on this slot, FTP included? */
static inline HTS_UNUSED hts_boolean back_in_flight(const lien_back *b) {
  return back_status(b) > STATUS_READY;
}

/* Does the slot hold a transfer, running or done but not yet taken? */
static inline HTS_UNUSED hts_boolean back_holds_transfer(const lien_back *b) {
  return back_status(b) >= STATUS_READY;
}

/* Is the slot still connecting, or waiting for its reply headers? */
static inline HTS_UNUSED hts_boolean back_awaits_headers(const lien_back *b) {
  const int status = back_status(b);
  return status >= STATUS_WAIT_HEADERS && status <= STATUS_SSL_WAIT_HANDSHAKE;
}

/* Slot carrying a transfer of ours. An FTP one is its worker thread's, which
   owns socket and slot, so no sweep may touch it. */
static inline HTS_UNUSED hts_boolean back_is_live(const int status) {
  return status > STATUS_READY && status < STATUS_FTP_TRANSFER;
}

/* A cap of the mirror: -M bytes received, or -E seconds spent. */
typedef enum {
  HTS_MIRROR_LIMIT_NONE = 0,
  HTS_MIRROR_LIMIT_SIZE,
  HTS_MIRROR_LIMIT_TIME,
} hts_mirror_limit;

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE

// create/destroy
/* Slots for maxsoc connections, clamped to what back_new() can size. */
int back_max_slots(int maxsoc);
HTS_CHECK_RESULT struct_back *back_new(httrackp *opt, int back_max);
void back_free(struct_back ** sback);

// backing
#define BACK_ADD_TEST "(dummy)"
#define BACK_ADD_TEST2 "(dummy2)"
int back_index(httrackp * opt, struct_back * sback, const char *adr, const char *fil,
               const char *sav);
int back_available(const struct_back * sback);
LLint back_incache(const struct_back * sback);
int back_done_incache(const struct_back * sback);
/* Like back_index(), but never loads a stored result into a slot. Returns
   sback->count for one. */
int back_index_peek(httrackp *opt, struct_back *sback, const char *adr,
                    const char *fil, const char *sav);
HTS_INLINE int back_exist(struct_back * sback, httrackp * opt, const char *adr,
                          const char *fil, const char *sav);
int back_nsoc(const struct_back *sback);
/* Record which URLs the previous cache and hts-cache/ref give each save name
   to, before this run writes any. Call once, after cache_init(); the index
   lives in cache->prev_saves until the cache closes. */
void back_claims_snapshot(httrackp *opt, cache_back *cache);
/* refetch_whole forces a whole-file GET and spends the free restart (#581).
   disk_copy_foreign: the file at save may be another URL's, so never resume it
   from disk, and keep it only if the previous cache gives it to this URL. */
HTS_CHECK_RESULT int
back_add(struct_back *sback, httrackp *opt, cache_back *cache, const char *adr,
         const char *fil, const char *save, const char *referer_adr,
         const char *referer_fil, int test, hts_boolean refetch_whole,
         hts_boolean disk_copy_foreign, const hts_fetch_meta *fetch);
HTS_CHECK_RESULT int back_add_if_not_exists(struct_back *sback, httrackp *opt,
                                            cache_back *cache, const char *adr,
                                            const char *fil, const char *save,
                                            const char *referer_adr,
                                            const char *referer_fil, int test,
                                            const hts_fetch_meta *fetch);
HTS_CHECK_RESULT int back_search_quick(struct_back *sback);
/* Take a free slot, or else close a keep-alive one; -1 if none. */
HTS_CHECK_RESULT int back_search(httrackp *opt, struct_back *sback);
/* Does the busy bitmap cover every slot not STATUS_FREE? With exact, does it
   also hold no free slot (true right after back_clean())? */
HTS_CHECK_RESULT hts_boolean back_busy_consistent(const struct_back *sback,
                                                  hts_boolean exact);
/* Finds a live keep-alive slot for search_addr, or returns -1. */
HTS_CHECK_RESULT int back_searchlive(httrackp *opt, struct_back *sback,
                                     const char *search_addr);
void back_clean(httrackp *opt, cache_back *cache, struct_back *sback);
/* lien_back.finalized of a slot back_finalize() has run on */
#define BACK_FINALIZED 1
/* lien_back.finalized of a slot back_finalize() also counted in the totals */
#define BACK_FINALIZED_COUNTED 2
/* Call back_finish_stopped() on each slot and set-aside transfer that the
   last back_clean() left, such as a transfer a cap cut short. Subtract from
   the totals each page still in memory, which was never saved, and return how
   many. Only the crawl thread calls it, and it frees no slot. */
int back_finish_leftovers(httrackp *opt, cache_back *cache, struct_back *sback);
/* Finish slot i when a stop ends its transfer. The function puts back the copy
   that the transfer replaced, keeps a cut file out of --changes, and then
   writes the --manifest line. Crawl thread only. */
void back_finish_stopped(httrackp *opt, cache_back *cache, struct_back *sback,
                         int i);
/* Mark r failed because the run is stopping, with the cap or the user as its
   message and, when end is not NULL, its stop_reason. The status is fatal, so
   no retry follows. */
void back_mark_stopped(const httrackp *opt, htsblk *r, hts_fetch_end *end);
void back_wait(struct_back *sback, httrackp *opt, cache_back *cache,
               TStamp stat_timestart);
void back_copy_static(const lien_back * src, lien_back * dst);
/* The .ref record's framing, shared with the self-test that pins it. */
#define HTS_REF_MAGIC "HTSREF1\n"
#define HTS_REF_MAGIC_SIZE 8
#define HTS_REF_VERSION 1
/* Caps a declared length must clear: one response's header block, and a body
   only an in-memory transfer ever carries. */
#define HTS_REF_MAX_STR (1024 * 1024)
#define HTS_REF_MAX_BLOB ((uint64_t) 1024 * 1024 * 1024)

/* The slot spool is host-native and valid only in the run that wrote it. */
hts_boolean back_serialize(FILE *fp, const lien_back *src);
hts_boolean back_unserialize(FILE *fp, lien_back **dst);
/* The resume state outlives the run, so its format is portable. */
int back_serialize_ref(httrackp * opt, const lien_back * src);
HTS_CHECK_RESULT int back_unserialize_ref(httrackp *opt, const char *adr,
                                          const char *fil, lien_back **dst);
void back_set_finished(httrackp *opt, struct_back *sback, const int p);
/* Make slot p a live slot in state status, reading r's open socket as if
   back_add() had connected it, with no timeout. For back_wait() drivers with no
   network. The slot takes ownership of r's socket and buffers. */
void back_slot_attach(struct_back *sback, const int p, const int status,
                      const htsblk *r, const char *adr, const char *fil);
/* Fail slot p as statuscode and finish it. msg is clipped into r.msg, and NULL
   keeps the reason already there. The caller closes the connection. */
void back_slot_fail(httrackp *opt, struct_back *sback, const int p,
                    const int statuscode, const char *msg);
/* Close slot p as non-fatal, keeping a reason already set over fallback. */
void back_slot_fail_nonfatal(httrackp *opt, struct_back *sback, const int p,
                             const char *fallback);
/* lien_back.locked: 1 keeps a slot in the table with its body in memory, and
   BACK_PINNED keeps it in the table but lets it write to disk.
   back_set_unlocked() releases both. */
#define BACK_PINNED 2
void back_set_locked(struct_back * sback, const int p);
void back_set_pinned(struct_back *sback, const int p);
void back_set_unlocked(struct_back * sback, const int p);
/* Finalize slot p if it still needs it, then clear it. */
void back_delete(httrackp *opt, cache_back *cache, struct_back *sback,
                 const int p);
/* Discard back's on-disk .delayed placeholder and its refname. */
void back_delayed_discard(httrackp *opt, lien_back *back);
/* Did back_add() settle this slot without a reply or a body, as a cache hit
   whose .delayed file is missing does? A reused socket still waiting is not. */
hts_boolean back_delayed_settled_empty(const lien_back *back);
/* Remove a .delayed placeholder an earlier run left under back's name, before
   back is renamed to newname. A placeholder being written is kept. */
void back_delayed_drop_stale(httrackp *opt, const lien_back *back,
                             const char *newname);
/* Move the copy a -%D0 placeholder kept after a 304 or an error to newname.
   It refuses when a link took the old name this run, and replaces a stale
   file at newname. */
void back_delayed_move_previous(httrackp *opt, cache_back *cache,
                                const lien_back *back, const char *newname);
/* Release back's socket, buffers and temporary file, and mark it free. NULL
   does nothing. */
void back_clear_entry(lien_back *back);
void back_delete_all(httrackp * opt, cache_back * cache, struct_back * sback);
/* Keep slot p alive for keep-alive when allowed, else delete it. */
void back_maydelete(httrackp *opt, cache_back *cache, struct_back *sback,
                    const int p);
/* Close slot p's transfer and store it; a refusal is logged here. */
void back_finalize(httrackp *opt, cache_back *cache, struct_back *sback,
                   const int p);
/* Did the fetch fail to produce a response, as opposed to the engine
   deliberately passing the resource over? */
HTS_CHECK_RESULT hts_boolean back_transfer_failed(const int statuscode);
/* Should an update keep the copy at save of adr/fil after answer r (#746)? A
   failed fetch does. A size refusal does if that copy passes the size limits,
   so the page grew. */
HTS_CHECK_RESULT hts_boolean
back_keeps_previous_copy(httrackp *opt, cache_back *cache, const htsblk *r,
                         const char *adr, const char *fil, const char *save);
/* Is r a server's error answer carrying a cf-mitigated header? A response
   the engine already refused is not one. */
HTS_CHECK_RESULT hts_boolean back_is_bot_challenge(const htsblk *r);
/* Does the path of the redirect target location hold a segment from
   login_page_names, in any case and with any extension? A query or fragment
   never counts. */
HTS_CHECK_RESULT hts_boolean back_location_is_login(hts_span location);
/* Ask the challenge hook about slot i. HTS_TRUE when it answers PAUSE, which
   closes the slot for a retry. A hts_setpause() made during the hook wins. */
HTS_CHECK_RESULT hts_boolean back_wait_challenge(httrackp *opt,
                                                 struct_back *sback, int i,
                                                 hts_boolean bot);
/* Is location, resolved against adr and fil, the login page? See
   hts_challenge.hits_login. */
HTS_CHECK_RESULT hts_boolean back_location_hits_login(const char *login,
                                                      const char *adr,
                                                      const char *fil,
                                                      const char *location);
/* Write into out the page a browser opens for the challenge of adr and fil.
   See hts_challenge.target. */
void back_challenge_target(const char *adr, const char *fil,
                           const char *location, hts_boolean bot, hts_buf out);
/* Commit a decoded body size onto r, refusing in memory what http_xfread1()
   refuses. A refusal drops the coded body and returns HTS_FALSE. */
HTS_CHECK_RESULT hts_boolean back_set_decoded_size(htsblk *r, LLint size);
/* Back up url_sav to tmpfile for back_finalize() to restore on failure. Call
   right before truncating url_sav. A foreign copy is not backed up. */
void back_refetch_backup(httrackp *opt, lien_back *const back,
                         hts_boolean foreign);
/* Put back the copy that the failed transfer of slot i replaced, and note the
   copy that stands. Unlike back_finalize(), keep no cache entry. Crawl thread
   only. */
void back_restore_failed(httrackp *opt, cache_back *cache, struct_back *sback,
                         int i);
/* Commit or restore the re-fetch backup in back->tmpfile, clearing end->wrote
   when a restore put the old copy back (end may be NULL). HTS_FALSE means a
   commit had to restore, so the caller must not cache these validators. */
hts_boolean back_finalize_backup(httrackp *opt, lien_back *const back,
                                 hts_boolean commit, hts_fetch_end *end);
/* Remove the reserved directory a temporary sat in, once the last slot sharing
   it is done; a non-empty one just refuses. No-op outside that directory. */
void back_tmpdir_drop(const char *tmp);
/* Name the spool file of a frozen backlog slot. Consumes an
   opt->state.tmpnameid. Returns HTS_FALSE (dest emptied) if the name does not
   fit. Note: utf-8. */
HTS_CHECK_RESULT hts_boolean back_spoolname(httrackp *opt, hts_buf dest);
/* Returns this process's id, as back_spoolname() writes it. */
unsigned long back_self_pid(void);
/* Write a slot to its spool file. Returns HTS_FALSE, leaving no file, on
   failure. */
hts_boolean back_spool_write(httrackp *opt, const char *filename,
                             const lien_back *back);
/* The spool file holding a ready-table entry, or NULL when it is in memory. */
const char *back_spooled_file(const void *spooled);
/* Moves every finished, unlocked slot to the spool and returns how many. */
int back_cleanup_background(httrackp *opt, cache_back *cache,
                            struct_back *sback);
/* Remove spool files whose process is gone or is this one. Call before this
   run spools anything. */
void back_spool_sweep(httrackp *opt);
/* Can this slot be swapped out to disk? Hidden, shared with the self-test. */
HTS_CHECK_RESULT hts_boolean slot_can_be_cached_on_disk(const lien_back *back);
void back_info(struct_back * sback, int i, int j, FILE * fp);
void back_infostr(struct_back *sback, int i, int j, hts_buf s);
LLint back_transferred(LLint add, struct_back * sback);

/* Enforce -M/-E quotas: smooth-stops when reached; returns 0 once the -M cap
   or -E deadline overruns its grace period (callers must stop waiting). */
int back_checkmirror(httrackp *opt);

/* Which cap stops the mirror? NONE when no cap is reached, or when the user
   stopped it first. */
HTS_CHECK_RESULT hts_mirror_limit back_stop_cap(const httrackp *opt);
/* Give up the mirror after a worker thread faulted. Call it from the crawl
   thread. Idempotent. */
void back_check_worker_fault(httrackp *opt);

/* Copy the active slots of back[0..back_max) into out[0..n) in
   hts_get_transfers() order, starting from back_index (-1: none, so slot 0).
   Returns the number of active slots, which may exceed n. Takes no lock. */
int back_transfers_collect(const lien_back *back, int back_max, int back_index,
                           hts_transfer *out, size_t n);
/* Refresh the copy hts_get_transfers() reads, once a caller has turned it on.
   A NULL sback empties it. Crawl thread only. */
void back_transfers_publish(httrackp *opt, const struct_back *sback,
                            int back_index);
/* Free the copy. hts_free_opt() only. */
void back_transfers_free(httrackp *opt);
/* Apply the hts_cancel_transfer() requests queued since the last call.
   Crawl thread only. */
void back_transfers_cancel(httrackp *opt, struct_back *sback);
/* Apply every queued cancel, by save path and by hts_cancel_transfer().
   Crawl thread only. */
void back_apply_cancels(httrackp *opt, struct_back *sback);

/* When does -E maxtime stop work that starts at from_ms on the mirror clock?
   That is the later of from_ms and maxtime, plus the grace the crawl gives
   open transfers, in ms. 0 without -E. */
HTS_CHECK_RESULT TStamp back_maxtime_deadline_ms(int maxtime, TStamp from_ms);

#endif

/* True if a connecting slot should give up on the current address and try the
   next one: a fallback address remains (addr_index+1 < addr_count) and the
   candidate has been connecting for at least its deadline, min(timeout, an
   internal cap) between since and now. timeout is in seconds. Exposed for
   the -#D self-test. */
int back_connect_fallback_due(int addr_index, int addr_count, hts_mono since,
                              hts_mono now, int timeout);

#endif
