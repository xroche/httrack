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
/* File: htsmirror.h mirror loop                                */
/*       redirects, user interaction, queue wait                */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#ifndef HTSMIRROR_DEFH
#define HTSMIRROR_DEFH

#include "htsglobal.h"
#include "htsparse.h"

/*
  Check for 301,302.. errors ("moved") and handle them; re-isuue requests, make
  rediretc file, handle filters considerations..
  Parameters: The public module structure, and the private module variables
  Returns 0 upon success
*/
int hts_mirror_check_moved(htsmoduleStruct *str, htsmoduleStructExtended *stre);

/* Does the link adr+fil, saved as save, have a mirrored subtree the update
   purge could take? True when the previous run had a page or a redirect there.
   Crawl thread only. */
HTS_CHECK_RESULT hts_boolean hts_link_may_carry_links(httrackp *opt,
                                                      cache_back *cache,
                                                      const char *adr,
                                                      const char *fil,
                                                      const char *save);

/* Returns a moved-page HTML for url, an unescaped URL, allocated with malloct.
   Returns NULL when out of memory. */
HTS_OWNED char *hts_moved_page_to(const char *url);

/*
  Take the pending request NAME (HTS_ABORT_LOCKNAME or HTS_PAUSE_LOCKNAME) in
  the output directory and delete it. Return true only for a deletable request
  newer than this run's hts-in_progress.lock.
*/
HTS_CHECK_RESULT hts_boolean hts_take_lock_request(httrackp *opt,
                                                   const char *name);

/* Take a pending abort request, log it and set exit_xh. Was there one? */
HTS_CHECK_RESULT hts_boolean hts_poll_abort_request(httrackp *opt);

/*
  Process user intercations: pause, add link, delete link..
*/
void hts_mirror_process_user_interaction(htsmoduleStruct *str,
                                         htsmoduleStructExtended *stre);

/* Apply the front end's rules and the --control commands, as a user
   interaction does, with nothing else of it. Crawl thread only. */
void hts_mirror_apply_control(htsmoduleStruct *str,
                              htsmoduleStructExtended *stre);

/* What hts_mirror_wait_for_next_file() tells its caller to do with the link. */
typedef enum hts_next_file {
  HTS_NEXT_FILE_CONTINUE, /**< go on with it (also when an exit is asked) */
  HTS_NEXT_FILE_DONE      /**< already done: skip it */
} hts_next_file;

/* back_index() found no slot for (adr, fil, sav). A link still stored waits
   while transfers may free one, then returns its slot. Otherwise it returns
   -1, and a stored link left unread holds the update purge unless a probe.
   ptr is the heap index the wait reports to the loop callback. */
HTS_CHECK_RESULT int
hts_mirror_link_off_stack(httrackp *opt, struct_back *sback, cache_back *cache,
                          int ptr, const char *adr, const char *fil,
                          const char *sav, hts_boolean probe);

/*
  Get the next file on the queue, waiting for it, handling other files in
  background.. Parameters: The public module structure, and the private module
  variables.
*/
hts_next_file hts_mirror_wait_for_next_file(htsmoduleStruct *str,
                                            htsmoduleStructExtended *stre);

/*
  Wait for (adr, fil, save) to be started, that is,
  to be ready for naming, having its header MIME type
  If the final URL is to be forbidden, sets 'forbidden_url' to the corresponding
  value
*/
/* When fetch is not NULL, each redirect hop followed is merged into it. When
   reply is not NULL, it gets the last reply read. */
HTS_CHECK_RESULT int hts_wait_delayed(htsmoduleStruct *str,
                                      lien_adrfilsave *afs, char *parent_adr,
                                      char *parent_fil, lien_adrfil *former,
                                      int *forbidden_url, hts_fetch_meta *fetch,
                                      hts_delayed_reply *reply);

#endif
