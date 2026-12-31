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
/*       robots.txt (website robot file)                        */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSROBOTS_DEFH
#define HTSROBOTS_DEFH

// robots wizard
#ifndef HTS_DEF_FWSTRUCT_robots_wizard
#define HTS_DEF_FWSTRUCT_robots_wizard
typedef struct robots_wizard robots_wizard;
#endif

#ifndef HTS_DEF_FWSTRUCT_httrackp
#define HTS_DEF_FWSTRUCT_httrackp
typedef struct httrackp httrackp;
#endif

/* Rule blob ceiling. RFC 9309 §2.5 asks crawlers to honour at least the first
   500 KiB of a robots.txt, and the blob only ever holds part of that file. */
#define HTS_ROBOTS_MAX_TOKEN_SIZE (500 * 1024)

/* Longest robots.txt line read; a stored rule is marker + pattern + LF. */
#define HTS_ROBOTS_LINE_SIZE 1024

struct robots_wizard {
  char *adr;   /* host, no login; NULL on the list head, which holds no rules */
  char *token; /* per-host blob, one rule per line: 'A'/'D' then the pattern */
  char *probe; /* the address its robots.txt is requested under */
  hts_boolean loaded; /* robots.txt was read, or it answered 4xx */
  struct robots_wizard *next;
  hts_boolean pending;    /* is robots.txt queued but not read yet? */
  hts_boolean waited_out; /* did a parse stop waiting for it? */
  int wait_page;  /* the list head keeps the page whose links waited last */
  TStamp wait_ms; /* it also keeps how long they waited for robots.txt */
};

/* Library internal definictions */
#ifdef HTS_INTERNAL_BYTECODE
#include "htsbuf.h"

/* -1 if `fil` disallowed for `adr` (RFC 9309); empty: -1 if rules exist. */
HTS_CHECK_RESULT int checkrobots(const robots_wizard *robots, const char *adr,
                                 const char *fil);
/* Free every node's strings, plus every node below `robots` but not `robots`.
 */
void checkrobots_free(robots_wizard * robots);
/* Store `data` as the rule blob of `adr`, adding the host if new. HTS_FALSE if
   the allocation failed. */
HTS_CHECK_RESULT hts_boolean checkrobots_set(robots_wizard *robots,
                                             const char *adr, const char *data);
/* Queue robots.txt once for the host of `probe`, pending until
   robots_answered(); a failure is logged through `opt`. */
void robots_claim(httrackp *opt, robots_wizard *robots, const char *probe);
/* Returns the address the robots.txt of the host of `adr` is requested under,
   or NULL when none was claimed. */
const char *robots_probe(const robots_wizard *robots, const char *adr);
/* Should robots.txt be asked again under `probe`, because it has a login and
   the host was asked without one and holds no rules? If so, `probe` becomes
   the host's probe and it is pending. Happens at most once per host. */
HTS_CHECK_RESULT hts_boolean robots_upgrade_probe(robots_wizard *robots,
                                                  const char *probe);
/* Mark the robots.txt of `adr` as answered, whether it was read or failed,
   unless `adr` is no longer the address the host's robots.txt is asked at. */
void robots_answered(robots_wizard *robots, const char *adr);
/* Should a parse still wait for the unread robots.txt of `adr`? */
HTS_CHECK_RESULT hts_boolean robots_awaitable(const robots_wizard *robots,
                                              const char *adr);
/* Record that a parse stopped waiting for the robots.txt of `adr`. */
void robots_waited_out(robots_wizard *robots, const char *adr);
/* Note that the rules of `adr` are known, adding the host if new. A failure
   is logged through `opt`. */
void robots_mark_loaded(httrackp *opt, robots_wizard *robots, const char *adr);
/* Are the rules of `adr` known? HTS_FALSE until robots_mark_loaded(). */
HTS_CHECK_RESULT hts_boolean robots_loaded(const robots_wizard *robots,
                                           const char *adr);
/* Did the robots.txt of `adr` answer without its rules becoming known? */
HTS_CHECK_RESULT hts_boolean robots_unreadable(const robots_wizard *robots,
                                               const char *adr);
/* How many hosts have their robots.txt answered or read? */
HTS_CHECK_RESULT size_t robots_settled(const robots_wizard *robots);
/* Parse robots.txt `body` for `adr`, storing the HTTrack group's rules; `info`
   (size 0: none) gets a summary of the disallows actually kept,
   `keep_root_disallow` FALSE drops "Disallow: /", and `sitemaps` (size 0:
   none) collects the Sitemap: URLs, one per line. Anything the parser has to
   leave out is logged through `opt`, which may be NULL. */
void robots_parse(httrackp *opt, robots_wizard *robots, const char *adr,
                  hts_span body, hts_buf info, hts_boolean keep_root_disallow,
                  hts_buf sitemaps);
#endif

#endif
