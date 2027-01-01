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
/* File: htsbundle.h subroutines:                               */
/*       login bundles named by a start URL                     */
/* ------------------------------------------------------------ */

#ifndef HTSBUNDLE_DEFH
#define HTSBUNDLE_DEFH

#ifdef HTS_INTERNAL_BYTECODE

#include <stddef.h>
#include <stdio.h>

#include "htsglobal.h"
#include "htsopt.h"
#include "htsbauth.h"
#include "htsbuf.h"
#include "htsurlport.h"

/* A start URL ending with this names the bundle file <name>.hts. */
#define HTS_BUNDLE_SUFFIX "#httrack-bundle="

/* A bundle name holds fewer bytes than this. */
#define HTS_BUNDLE_NAME_MAX 128

/* Does the word W name a login bundle as a start URL, not as a +/- rule? The
   suffix is matched in any case. */
HTS_CHECK_RESULT hts_boolean hts_word_names_bundle(const char *w);

/* NULL, or why hts_bundle_take() refuses the bundle name url ends with. */
const char *hts_bundle_refusal(const char *url);

/* Return name past the '_' that escapes a device name, else name. */
const char *hts_bundle_name_unescaped(const char *name);

/* Write into name the bundle name browser login gives url. NULL, or why there
   is none. */
HTS_CHECK_RESULT const char *hts_bundle_default_name(const char *url,
                                                     hts_buf name);

/* Cut the bundle suffix off url in place and record that url names that
   bundle. A name given twice is one bundle. NULL, or why the run must stop. */
const char *hts_bundle_take(httrackp *opt, char *url);

/* Read every named bundle from opt->bundle_dir, or the project folder, and
   refuse two bundles that overlap with different identities or cookie values.
   The cookies go into opt->cookie. A jar_file newer than the bundle keeps its
   records. A NULL one never does. HTS_FALSE after writing why into err, naming
   the file, and then the run must stop. A second call reads the files again. */
hts_boolean hts_bundle_load_all(httrackp *opt, const char *jar_file,
                                hts_buf err);

/* The i-th url line of the loaded bundles, or NULL past the last one. */
HTS_CHECK_RESULT const char *hts_bundle_url(httrackp *opt, size_t i);

struct hts_slot_strings;

/* Give req the UA and the headers of the first bundle whose scope holds adr's
   host, when that bundle has them, as copies kept in slot. Its headers go over
   https alone when any URL of the bundles merged with it is https. */
void hts_bundle_identity(httrackp *opt, const char *adr,
                         struct hts_slot_strings *slot, htsrequest *req);

/* Set *bundle_name and *login to the name and the login line of the first
   bundle whose scope holds adr's host, or to NULL when none does. Both live
   until the bundles are reloaded or freed. Crawl thread only. */
void hts_bundle_login(httrackp *opt, const char *adr, const char **bundle_name,
                      const char **login);

/* Write into url the first start URL naming the bundle whose scope holds
   adr's host, its suffix cut, with "http://" when it has no scheme and
   without its login, or "" when no bundle holds it or that start URL is
   empty. Crawl thread only. */
void hts_bundle_start_url(httrackp *opt, const char *adr, hts_buf url);

/* Forget the bundles named for opt. */
void hts_bundle_free(httrackp *opt);

/* Apply the hts_add_cookie() and hts_reload_bundles() requests queued for
   opt, in their order. Engine thread only. */
void hts_live_login_apply(httrackp *opt);

/* Drop the requests still queued for opt as its mirror ends, a reload counted
   as failed. The caller holds opt->state.lock. */
void hts_live_login_drop_locked(httrackp *opt);

/* Forget the requests queued for opt. */
void hts_live_login_free(httrackp *opt);

/* The bundles share these htsbauth.c internals. */

/* Copy the host of url, with or without a scheme, into dst as cookie_host
   does. */
HTS_CHECK_RESULT hts_boolean cookie_url_host(const char *url, hts_buf dst);

/* Field n (0-based, TAB-separated) of the jar record at line, as cookie_get
   reads it, or an empty view when the record has no such field. */
hts_span cookie_field(const char *line, int n);

/* The record of s named cook_name for exactly domain and path, or NULL. */
HTS_CHECK_RESULT char *cookie_find_exact(char *s, const char *cook_name,
                                         const char *domain, const char *path);

/* cookie_set, but when the jar is full, first evict records whose name, domain
   and path keep lacks from hosts over their share, adding their count to
   *evicted. HTS_FALSE when that frees too little. */
HTS_CHECK_RESULT hts_boolean cookie_set_making_room(
    t_cookie *cookie, const char *cook_name, const char *cook_value,
    const char *domain, const char *path, const cookie_attr *attr,
    t_cookie *keep, size_t *evicted);

/* Copy url's host into host, set attr, and return the domain that cookies
   pasted for url bind to: its registrable domain, or the host. NULL if none. */
HTS_CHECK_RESULT const char *cookie_flat_bind(const char *url, hts_buf host,
                                              cookie_attr *attr);

/* Is a pasted cookie of this name for the host alone? A browser accepts a
   "__Host-" name only on a cookie set with no Domain (RFC 6265bis 4.1.3.2). */
HTS_CHECK_RESULT hts_boolean cookie_flat_host_only(const char *cook_name);

/* Store the pair "name=value" at pair as a cookie of domain, or of host alone
   when cookie_flat_host_only() holds for its name. HTS_FALSE when it is not
   stored, counted in *ignored. */
HTS_CHECK_RESULT hts_boolean cookie_flat_pair(httrackp *opt, t_cookie *cookie,
                                              char *pair, const char *host,
                                              const char *domain,
                                              const cookie_attr *attr,
                                              const char *given, int *ignored);

/* Append the jar's records to out, as a cookies.txt file writes them. */
void cookie_records_text(const t_cookie *cookie, String *out);

/* This filter picks what cookie_load_stream lets into the jar. */
typedef struct cookie_filter {
  /* Should the record go into cookie? repeat says this load had it already.
     Setting why stops the load. */
  hts_boolean (*admit)(struct cookie_filter *filter, t_cookie *cookie,
                       hts_boolean repeat, const char *name, const char *value,
                       const char *domain, const char *path,
                       const cookie_attr *attr);
  void *ctx;
  int line;        /* the number of the last line read */
  const char *why; /* NULL, or why the load stopped at line */
  hts_boolean full_skips; /* Does a record the jar has no room for only warn? */
} cookie_filter;

/* Lines read from fp, or from the len bytes at buf when fp is NULL. */
typedef struct text_src {
  FILE *fp;
  const char *buf;
  size_t len;
  size_t pos;
  hts_boolean eof; /* a read went past the end, as feof() says */
  hts_boolean error;
} text_src;

/* A source reading fp from its position. */
text_src text_src_file(FILE *fp);

/* A source reading the bytes of text, which must outlive it. The last line
   needs no LF. */
text_src text_src_mem(hts_span text);

/* Read a line into s without its LF, and a CR before the LF when the whole
   line fit. *len counts every byte of the line, cut or not. */
void text_src_readline(text_src *src, hts_buf s, size_t *len);

/* Load Netscape jar records from src's position to its end through filter,
   as cookie_load reads a file. given names the file in warnings, which name
   the line and none of its bytes. A line with a control byte other than TAB,
   or one too long, stops the load. */
void cookie_load_stream(httrackp *opt, t_cookie *cookie, text_src *src,
                        const char *given, cookie_filter *filter);

/* Write data to a temporary beside file, owner-only, then move it over file,
   so a symbolic link at file is replaced, never followed. Did it succeed? On
   failure file is unchanged and errno says why. */
HTS_CHECK_RESULT hts_boolean cookie_write_replace(const char *file,
                                                  hts_span data);

/* Why can host, past any ASCII lowercasing, not take an ASCII form? IDNA
   needs strict UTF-8, and it encodes a capital outside ASCII as another host.
   NULL when it can. */
HTS_CHECK_RESULT const char *cookie_host_refusal(hts_span host);

#endif

#endif
