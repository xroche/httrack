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
/* HTTrack WARC/1.1 output writer (ISO 28500). Internal, not installed.
   All WARC record serialization, gzip-member framing, digests, UUID and
   revisit dedup live here; the engine only stashes the request, frees it,
   and calls one entry point per finished transaction. */
/* ------------------------------------------------------------ */

#ifndef HTS_WARC_DEFH
#define HTS_WARC_DEFH

#include "htsopt.h"
#include "htsbuf.h"
#include "htsurlport.h"

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* opt->warc_file sentinel: --warc with no argument => auto-name the archive
   under the project's output directory at open time. */
#define WARC_AUTONAME "\001auto"

/* htsblk.warc_truncated / WARC-Truncated reason tokens (ISO 28500 sec 5.13).
   A cap-truncated body is still archived, tagged with why it was cut short. */
#define WARC_TRUNC_NONE 0
#define WARC_TRUNC_LENGTH 1     /* hit a size cap (-M mirror / -m per-file) */
#define WARC_TRUNC_TIME 2       /* hit the mirror time cap (-E/--max-time) */
#define WARC_TRUNC_DISCONNECT 3 /* connection dropped mid-body */

/* WARC-Truncated token for a warc_truncated code, or NULL for none. */
HTS_CHECK_RESULT const char *warc_truncated_reason(int code);

/* Copy the media type of header NAME, up to a ';' or a space, from the raw
   block HDR into OUT, which is "" when the header is absent. OUT is clipped to
   its size and left alone when its size is 0. Exposed for the
   -#test=warcspandiff test. */
void warc_http_header_value(const char *hdr, const char *name, hts_buf out);

/* Return the header block a response record stores for RESP_HDR, as a string
   the caller frees with freet. A SET_CL of 0 or more replaces Content-Length
   with that value, and -1 keeps it. Return NULL when RESP_HDR is NULL or memory
   runs out. Exposed for the -#test=warcspandiff test. */
HTS_OWNED char *warc_normalized_headers(const char *resp_hdr, long long set_cl);

typedef struct warc_writer warc_writer;

/* Stash the raw request header block (bstr.buffer) on r for the later WARC
   request record; frees any prior stash. No-op when reqhdr is NULL. */
void warc_stash_request(htsblk *r, const char *reqhdr);

/* Stash the raw response header block: deletehttp frees r.headers when the
   socket closes, before back_finalize, so keep a WARC-owned copy. */
void warc_stash_response(htsblk *r, const char *resphdr);

/* Free both stashed header blocks (idempotent, NULL-safe). */
void warc_free_request(htsblk *r);

/* Move both stashed header blocks from src to dst, freeing dst's own. For the
   304 path, which replaces the whole htsblk with the cache entry. */
void warc_move_request(htsblk *src, htsblk *dst);

/* Adopt the de-chunked compressed spool at tmpfile_path onto
   r->warc_rawpath/warc_rawsize (strdupt; frees any prior) so the WARC record
   stores the body verbatim. No-op leaving warc_rawpath NULL when tmpfile_path
   is empty or the spool is missing/empty (the record then stores the decoded
   in-memory/on-disk body instead). */
void warc_adopt_rawspool(htsblk *r, const char *tmpfile_path);

/* Emit the request + response (or revisit) records for one finished
   transaction. Lazily opens the writer into opt->state.warc; a no-op if the
   archive cannot be created (logged once), and a silent one once the session
   has closed or abandoned it. */
void warc_write_backtransaction(httrackp *opt, lien_back *back);

/* Write the lowercase hex SHA-256 of the file at `path` into `out`. HTS_FALSE
   without OpenSSL, or when the file cannot be read. */
HTS_CHECK_RESULT hts_boolean hts_sha256_hex_file(const char *path, hts_buf out);

/* Write the lowercase hex SHA-256 of `s` into `out`. Returns HTS_FALSE, with
   `out` emptied, without OpenSSL or when `out` holds fewer than 65 bytes. */
HTS_CHECK_RESULT hts_boolean hts_sha256_hex_mem(hts_span s, hts_buf out);

/* Close and free the writer held in opt->state.warc, if any. Both this and
   warc_abort_opt() are final: a later transaction reopens nothing. */
void warc_close_opt(httrackp *opt);

/* Did the archive lose a record, or fail to be created? */
hts_boolean warc_lost_opt(const httrackp *opt);

/* Same as warc_close_opt(), but discards this run's archive: keeps the previous
   one and drops the temporaries. For a rolled-back session that transferred
   nothing. Did the archive lose a record, or fail to be created? */
HTS_CHECK_RESULT hts_boolean warc_abort_opt(httrackp *opt);

/* --- Direct writer API (used by the hooks above and the self-test). --- */

/* Create the archive at path (auto-named when path is WARC_AUTONAME), writing
   the warcinfo record. .warc.gz => one gzip member per record; .warc => raw.
   Returns NULL on failure. */
HTS_CHECK_RESULT warc_writer *warc_open(httrackp *opt, const char *path);

/* Flush, close and free the writer (NULL-safe). */
void warc_close(warc_writer *w);

/* SURT-canonicalize url into out (the CDXJ sort key). Returns HTS_FALSE on
   error or truncation. Exposed for the -#test=warc-surt test. */
hts_boolean warc_surt(const char *url, hts_buf out);

/* Byte offset of f, or `current` if the tell failed. Exposed for the
   -#test=warc-offset test, which pins it wide past the 2GB `long` ceiling. */
uint64_t warc_stream_offset(FILE *f, uint64_t current);

/* Longest ", "length": "<u64>", "offset": "<u64>"" plus its NUL. */
#define WARC_CDX_EXTENT_SIZE 80

/* Render the CDXJ length/offset pair into out. HTS_FALSE if it did not fit.
   Exposed for the -#test=warc-offset test, which pins the text past 4GB. */
HTS_CHECK_RESULT hts_boolean warc_cdx_extent(hts_buf out, uint64_t length,
                                             uint64_t offset);

/* LEN bytes at P, or in file PATH when P is NULL. */
typedef struct {
  const char *p;
  size_t len;
  const char *path;
} warc_body;

/* Return the in-memory body over S. */
warc_body warc_body_mem(hts_span s);

/* unchanged_kind for warc_write_transaction. */
#define WARC_UNCHANGED_NONE 0       /* a fresh exchange: a full response */
#define WARC_UNCHANGED_SERVER_304 1 /* the server itself answered 304 */
#define WARC_UNCHANGED_ENGINE_FORCED                                           \
  2 /* the engine, not the server, decided nothing changed (#839) */

/* Write one transaction's request + response (or revisit) records.
   target_uri:  absolute URL fetched.
   ip:          numeric peer IP, or NULL/"" to omit.
   req_hdr:     exact request header block sent, or NULL to skip the request.
   resp_hdr:    raw received response header block (status line + headers).
   body:        the as-received body, in memory or on disk.
   content_type: CDXJ mime when resp_hdr declares none, as a 304 does; NULL
                to leave the index line without one.
   unchanged_kind: WARC_UNCHANGED_*; SERVER_304 writes a server-not-modified
                revisit, ENGINE_FORCED a self-referencing identical-payload-
                digest one (no 304 to claim), both unbacked (#839).
   truncated: a WARC_TRUNC_* reason to tag a cap-truncated body, else 0.
   The body is stored verbatim: Content-Encoding is kept and Content-Length set
   to body.len, so body must be the as-received (coded) bytes.
   Returns 0 on success, -1 on error, which marks the archive incomplete. */
HTS_CHECK_RESULT int
warc_write_transaction(warc_writer *w, const char *target_uri, const char *ip,
                       const char *req_hdr, const char *resp_hdr,
                       warc_body body, const char *content_type, int statuscode,
                       int unchanged_kind, int truncated);

/* Write one non-HTTP capture as a single WARC 'resource' record: the block is
   the raw payload (no HTTP envelope), Content-Type is the payload's own MIME.
   Used for ftp:// transfers. truncated is a WARC_TRUNC_* reason or 0.
   Returns 0 on success, -1 on error, which marks the archive incomplete. */
HTS_CHECK_RESULT int warc_write_resource(warc_writer *w, const char *target_uri,
                                         const char *ip,
                                         const char *content_type,
                                         warc_body body, int truncated);

#ifdef __cplusplus
}
#endif

#endif
