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
/* File: htsmirror.c mirror loop                                */
/*       redirect handling, user interaction, queue wait        */
/*       and delayed-type resolution                            */
/* Author: Xavier Roche                                         */
/* ------------------------------------------------------------ */

#include <fcntl.h>

/* File defs */
#include "htscore.h"

/* specific definitions */
#include "htsbase.h"
#include "htsio.h"
#include "htsnet.h"
#include "htsshared.h"
#include "htsbauth.h"
#include "htsmd5.h"
#include "htsindex.h"
#include "htslines.h"
#include "htscharset.h"
#include "htsencoding.h"
#include "htssniff.h"
#include "htsname.h"
#include "htsthread.h"

/* external modules */
#include "htsmodules.h"

// htswrap_add
#include "htswrap.h"

// parser
#include "htsparse.h"
#include "htscontrol.h"
#include "htsevents.h"
#include "htsmirror.h"
#include "htsbundle.h"
#include "htssinglefile.h"
#include "htsback.h"
#include "htsfetch.h"
#include "htsmanifest.h"
#include "htsrun.h"

// arrays
#include "htsarrays.h"

/* Queue adr/fil again under the save name of link ptr, as a probe if ptr
   is one. */
static hts_boolean record_again(httrackp *opt, int ptr, const char *adr,
                                const char *fil, const char *codebase) {
  if (heap_at(opt, ptr)->testmode)
    return hts_record_probe(opt, adr, fil);
  return hts_record_link(opt, adr, fil, heap_sav(opt, ptr), "", "", codebase);
}

/* Copy src into dst, clipped, with the secrets of opt masked. */
static void mask_into(httrackp *opt, hts_buf dst, const char *src) {
  (void) !hts_buf_cpy_clip(dst, src); /* a clipped value is still masked */
  hts_hide_secrets(opt, dst.p, dst.size);
}

/* Fire the linkfailed hook with the secrets masked, as a log line has them. */
static void linkfailed_fire(httrackp *opt, const char *adr, const char *fil,
                            int statuscode, const char *msg) {
  char nologin[HTS_URLMAXSIZE * 2];
  char host[HTS_URLMAXSIZE * 2];
  char path[HTS_URLMAXSIZE * 2];
  char why[sizeof(((htsblk *) NULL)->msg)];

  mask_into(opt, HTS_BUF(host), adr_nologin_r(HTS_BUF(nologin), adr));
  mask_into(opt, HTS_BUF(path), fil);
  mask_into(opt, HTS_BUF(why), msg);
  RUN_CALLBACK4(opt, linkfailed, host, path, statuscode, why);
}

/* The parse path blanks NULs on the way to disk, so a NUL in the copy proves
   no run read links out of it, whatever its type and name claim (#1415). */
static hts_boolean hts_mirrored_copy_is_binary(const char *save) {
  char head[HTS_SNIFF_LEN];
  const size_t n = hts_read_file_head(save, head, sizeof(head));

  /* nothing readable reads as not-binary, so the guard still holds */
  return memchr(head, '\0', n) != NULL ? HTS_TRUE : HTS_FALSE;
}

/* Did the previous run retype adr+fil, saved as sav, or guess it binary, and
   so skip its parse? The cache holds the body as received, so the same tests
   give the same answer. */
static hts_boolean hts_cached_body_was_binary(httrackp *opt, cache_back *cache,
                                              const char *adr, const char *fil,
                                              const char *sav) {
  hts_boolean binary = HTS_FALSE;
  htsblk prev = cache_read_ro(opt, cache, adr, fil, "", hts_buf_none());

  if (hts_body_mime_is_bogus(opt, &prev, fil, sav)) {
    binary = HTS_TRUE;
  } else if (HTTP_IS_OK(prev.statuscode) && prev.adr != NULL && prev.size > 0) {
    unsigned int map[256];
    hts_boolean swap;

    map_characters(hts_blk_body(&prev), map);
    /* the crawl converted a UTF-16 label's body rather than guess it */
    binary = hts_utf16_declared(hts_blk_body(&prev), prev.charset, &swap)
                 ? HTS_FALSE
                 : hts_body_guessed_binary(hts_blk_body(&prev), map,
                                           prev.contenttype);
  }
  freet(prev.adr);
  return binary;
}

/* A redirect's target and everything below it reached the mirror through it
   alone (#1395). */
hts_boolean hts_link_may_carry_links(httrackp *opt, cache_back *cache,
                                     const char *adr, const char *fil,
                                     const char *save) {
  char BIGSTK prev_save[HTS_URLMAXSIZE * 2];
  char BIGSTK prev_location[HTS_LOCATION_SIZE];
  char guessed[256];
  htsblk prev;

  prev = cache_read_including_broken(opt, cache, adr, fil, HTS_BUF(prev_save),
                                     HTS_BUF(prev_location));

  if (HTTP_IS_REDIRECT(prev.statuscode))
    return HTS_TRUE;
  if (statuscode_is_http(prev.statuscode)) /* an error mirrored nothing */
    return HTTP_IS_OK(prev.statuscode) && strnotempty(prev_save) &&
           is_hypertext_mime(opt, prev.contenttype, prev_save) &&
           !hts_mirrored_copy_is_binary(prev_save) &&
           !hts_cached_body_was_binary(opt, cache, adr, fil, prev_save);

  /* With no usable status, a stored redirect still keeps its Location. Test it
     only here, or a stray Location on an answered blob would count too. */
  if (strnotempty(prev_location))
    return HTS_TRUE;

  /* A run that failed the same way stored no entry, so the kept copy (#746) is
     the only record. Check its bytes too, as its name may be the sentinel's. */
  guessed[0] = '\0';
  return save != NULL && strnotempty(save) && fexist_utf8(save) &&
         guess_httptype_sized(opt, guessed, sizeof(guessed), save) &&
         is_hypertext_mime__(guessed) && !hts_mirrored_copy_is_binary(save);
}

/* The moved page for url, which the caller has already escaped for HTML. */
static HTS_OWNED char *hts_moved_page(const char *url) {
  const size_t size = 8192;
  char *const page = malloct(size);

  if (page != NULL)
    snprintf(page, size,
             "<HTML>" CRLF
             "<!-- Created by HTTrack Website Copier/" HTTRACK_VERSION
             " " HTTRACK_AFF_AUTHORS " -->" CRLF "<HEAD>" CRLF
             "<META HTTP-EQUIV=\"Content-Type\" "
             "CONTENT=\"text/html;charset=UTF-8\">"
             "<META HTTP-EQUIV=\"Refresh\" CONTENT=\"0; URL=%s\">"
             "<TITLE>Page has moved</TITLE>" CRLF "</HEAD>" CRLF "<BODY>" CRLF
             "<A HREF=\"%s\"><h3>Click here...</h3></A>" CRLF "</BODY>" CRLF
             "<!-- Created by HTTrack Website Copier/" HTTRACK_VERSION
             " " HTTRACK_AFF_AUTHORS " -->" CRLF "</HTML>" CRLF,
             url, url);
  return page;
}

char *hts_moved_page_to(const char *url) {
  char BIGSTK esc[HTS_URLMAXSIZE * 3];
  char BIGSTK html[HTS_URLMAXSIZE * 3];

  /* keeps a query's '&', which escape_uri() would turn into %26 */
  escape_check_url(url, esc, sizeof(esc));
  escape_for_html_print(esc, html, sizeof(html));
  return hts_moved_page(html);
}

/* A link follows at most this many redirects that keep its save name, because
   no taken name ends such a chain. */
#define HTS_ALIAS_HOPS_MAX 7

/* Copy link ptr's crawl fields onto the link just recorded in its place. */
static void inherit_link(httrackp *opt, int ptr, int numero_passe, int depth,
                         int retry) {
  heap_top(opt)->link_import = 0; // normal mode
  heap_top(opt)->depth = depth;
  heap_top(opt)->pass2 = hts_max_int(heap_at(opt, ptr)->pass2, numero_passe);
  heap_top(opt)->retry = retry;
  heap_top(opt)->alias_hops = heap_at(opt, ptr)->alias_hops;
  heap_top(opt)->disk_copy_foreign = heap_at(opt, ptr)->disk_copy_foreign;
  heap_top(opt)->unnamed_move = heap_at(opt, ptr)->unnamed_move;
  // same transfer under another name: carry the restart latch
  // too, else a 206/alias alternation restarts for free
  heap_top(opt)->refetch_whole = heap_at(opt, ptr)->refetch_whole;
  heap_top(opt)->fetch = heap_at(opt, ptr)->fetch;
  heap_top(opt)->premier = heap_at(opt, ptr)->premier;
  heap_top(opt)->precedent = heap_at(opt, ptr)->precedent;
}

/* Copy the fields of link ptr onto the link just recorded for its redirect,
   one level deeper when it is a link of ptr's moved page. */
static void inherit_moved_link(httrackp *opt, int ptr, int numero_passe,
                               int set_prio_to, hts_boolean same_savefile,
                               hts_boolean deeper) {
  const int below = heap_at(opt, ptr)->depth - (deeper ? 1 : 0);
  /* zero priority (catch page) */
  const int depth =
      set_prio_to ? hts_max_int(0, hts_min_int(set_prio_to - 1, below)) : below;

  inherit_link(opt, ptr, numero_passe, depth, heap_at(opt, ptr)->retry);
  if (same_savefile)
    heap_top(opt)->alias_hops++;
  // Sec-Fetch-Site takes the worst hop of the chain
  hts_fetch_through(opt, &heap_top(opt)->fetch, heap_at(opt, ptr)->adr);
}

/* Write the absolute URL of link ptr, without its login, into out, as the
   parser writes a refused link, and return out. */
static const char *moved_live_url(httrackp *opt, int ptr, hts_buf out) {
  char BIGSTK bare[HTS_URLMAXSIZE * 2];
  const char *const adr = heap_adr(opt, ptr);

  /* A long URL is clipped, as the parser clips it. */
  (void) !hts_url_absolute(
      out, hts_url_drop_login(HTS_BUF(bare), adr, HTS_URL_STORED),
      heap_fil(opt, ptr));
  return out.p;
}

/* Name the target of the current link's redirect as a link from the source.
   Returns HTS_FALSE when the target gets no name. */
static hts_boolean name_moved_target(htsmoduleStruct *str,
                                     htsmoduleStructExtended *stre,
                                     const lien_adrfil *moved,
                                     lien_adrfilsave *afs) {
  httrackp *const opt = (httrackp *) str->opt;
  const int ptr = *str->ptr_;
  lien_adrfil former;
  int forbidden = 0;
  int named;

  memset(afs, 0, sizeof(*afs));
  afs->af = *moved;
  strcpybuff(former.adr, heap_adr(opt, ptr));
  strcpybuff(former.fil, heap_fil(opt, ptr));
  hts_skip_begin(opt);
  named =
      url_savename(afs, &former, heap_adr(opt, ptr), heap_fil(opt, ptr), opt,
                   (struct_back *) str->sback, (cache_back *) str->cache,
                   stre->hash_, ptr, str->numero_passe, NULL);
  if (named != -1 && IS_DELAYED_EXT(afs->save))
    named = hts_wait_delayed(str, afs, heap_adr(opt, ptr), heap_fil(opt, ptr),
                             &former, &forbidden, NULL, NULL);
  return named != -1 && forbidden != 1 && !IS_DELAYED_EXT(afs->save);
}

/* Record target for the moved page left at link ptr's name to link to. */
static void record_moved_page_target(httrackp *opt, hash_struct *hash, int ptr,
                                     int numero_passe, int set_prio_to,
                                     hts_boolean same_savefile,
                                     const lien_adrfilsave *target) {
  if (hash_read(hash, target->save, NULL, HASH_STRUCT_FILENAME) < 0 &&
      hts_record_link(opt, target->af.adr, target->af.fil, target->save, "", "",
                      NULL))
    inherit_moved_link(opt, ptr, numero_passe, set_prio_to, same_savefile,
                       HTS_TRUE);
}

/* Can a browser run script in a file saved under this name? A name of no known
   type may be sniffed as a page, and a placeholder takes its reply's type. */
static hts_boolean savename_is_active(httrackp *opt, const char *save) {
  char mime[HTS_MIMETYPE_SIZE];

  if (IS_DELAYED_EXT(save))
    return HTS_FALSE;
  if (!get_httptype_sized(opt, mime, sizeof(mime), save, HTS_FALSE))
    return HTS_TRUE;
  return is_html_mime_type(mime) || hts_streq_ci(mime, "application/xml") ||
         hts_streq_ci(mime, "text/xml") ||
         hts_streq_ci(mime, "image/svg+xml") ||
         hts_streq_ci(mime, "image/svg-xml");
}

/* May the redirect target at path fil be saved under link ptr's name? Only
   when that gives it no more active a type than its own extension, or when an
   image, style or script link keeps a target of the type it loads. The target
   is not fetched yet, so HTML served at a CSS, JS or image URL keeps the link's
   name. */
static hts_boolean moved_target_fits_name(httrackp *opt, int ptr,
                                          const char *fil) {
  char BIGSTK path[HTS_URLMAXSIZE * 2];
  char want[HTS_MIMETYPE_SIZE];
  char got[HTS_MIMETYPE_SIZE];
  char *query;

  /* an unsaved link (a sitemap) leaves no page to stand in for the target */
  if (!strnotempty(heap_sav(opt, ptr)) ||
      !savename_is_active(opt, heap_sav(opt, ptr)))
    return HTS_TRUE;
  (void) !hts_buf_cpy_clip(HTS_BUF(path), fil); /* only the extension counts */
  if ((query = strchr(path, '?')) != NULL)
    *query = '\0';
  (void) !guess_httptype_sized(opt, want, sizeof(want), heap_sav(opt, ptr));
  (void) !guess_httptype_sized(opt, got, sizeof(got), path);
  if (hts_streq_ci(want, got))
    return HTS_TRUE;
  if (savename_is_active(opt, path))
    return HTS_FALSE;
  switch (heap_at(opt, ptr)->fetch.dest) {
  case HTS_FETCH_DEST_IMAGE:
    return hts_starts_with_ci(got, "image/");
  case HTS_FETCH_DEST_STYLE:
    return hts_streq_ci(got, "text/css");
  case HTS_FETCH_DEST_SCRIPT:
    return is_javascript_mime_type(got);
  default:
    return HTS_FALSE;
  }
}

/*
Check 301, 302, .. statuscodes (moved)
*/
int hts_mirror_check_moved(htsmoduleStruct *str,
                           htsmoduleStructExtended *stre) {
  httrackp *const opt = (httrackp *) str->opt;
  struct_back *const sback = (struct_back *) str->sback;
  cache_back *const cache = (cache_back *) str->cache;
  const int numero_passe = str->numero_passe;
  const int ptr = *str->ptr_;
  htsblk *const r = stre->r_;
  hash_struct *const hash = stre->hash_;
  char *const codebase = stre->codebase;

  if (!*stre->error_) {

    // redirects, then 412 and 416 (the backing handles 304)
    if (HTTP_IS_REDIRECT(r->statuscode)) {

      hts_log_print(opt, LOG_WARNING, "%s for %s%s", r->msg,
                    adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      hts_manifest_redirected(opt, ptr);

      {
        /* room for the -%M cid: form, which escaping makes longer */
        char BIGSTK mov_url[HTS_URLMAXSIZE * 3 + sizeof("cid:")];
        lien_adrfilsave savedmoved;
        lien_adrfil *const moved = &savedmoved.af;
        int get_it = 0; // by default, do not fetch the file at the new URL
        int reponse = 0;
        hts_boolean moved_to_live = HTS_FALSE;

        mov_url[0] = '\0';
        moved->adr[0] = '\0';
        moved->fil[0] = '\0';
        savedmoved.save[0] = '\0';
        //

        strcpybuff(mov_url, r->location);
        url_drop_fragment(mov_url);

        // any url -> address+file
        if ((reponse = ident_url_relatif(mov_url, heap_adr(opt, ptr),
                                         heap_fil(opt, ptr), moved)) >= 0) {
          int set_prio_to = 0; // no priority set by the wizard
          // A same-file alias redirect must be followed, not stubbed (#159).
          const hts_boolean same_savefile = hts_redirect_same_file(
              opt, hash, heap_adr(opt, ptr), heap_fil(opt, ptr),
              heap_at(opt, ptr)->sav, moved->adr, moved->fil);
          // this is (roughly) the same URL..
          // a case problem in the host means the server is buggy
          // ("RFC says.." : host name IS case insensitive)
          // identical up to case, so we are going in circles
          if (hts_streq_ci(moved->adr, heap_adr(opt, ptr)) &&
              hts_streq_ci(moved->fil, heap_fil(opt, ptr))) {
            if (strcmp(moved->fil, heap_fil(opt, ptr)) == 0) {
              *stre->error_ = 1;
              get_it = -1; // do nothing
              hts_log_print(opt, LOG_WARNING,
                            "Can not bear crazy server (%s) for %s%s", r->msg,
                            adr_nologin(opt, heap_adr(opt, ptr)),
                            heap_fil(opt, ptr));
            } else { // wrong case: erase the entry in the stack and replay once
              get_it = 1;
            }
          } else { // different address
            // not the same address BUT a non-html file (no moved page possible)
            if (ishtml(opt, mov_url) == 0) {
              // -> take it at this address, the link is recorded with
              // lien_record() (hash)
              hts_log_print(opt, LOG_DEBUG,
                            "wizard link test for moved file at %s%s..",
                            adr_nologin(opt, moved->adr), moved->fil);
              // accepted? (new address not refused)
              if (hts_acceptlink(opt, ptr, moved->adr, moved->fil, NULL, NULL,
                                 HTS_FALSE, &set_prio_to, NULL) != 1) {
                get_it = 1;
                hts_log_print(opt, LOG_DEBUG, "moved link accepted: %s%s",
                              adr_nologin(opt, moved->adr), moved->fil);
                // else the target keeps its own name, behind a moved page
                if (!same_savefile && !heap_at(opt, ptr)->testmode &&
                    !moved_target_fits_name(opt, ptr, moved->fil)) {
                  lien_adrfilsave BIGSTK target;

                  get_it = 0;
                  if (name_moved_target(str, stre, moved, &target))
                    record_moved_page_target(opt, hash, ptr, numero_passe,
                                             set_prio_to, same_savefile,
                                             &target);
                }
              }
            } else if (same_savefile) {
              // A stub would point at itself; follow the redirect instead.
              if (hts_acceptlink(opt, ptr, moved->adr, moved->fil, NULL, NULL,
                                 HTS_FALSE, &set_prio_to, NULL) != 1) {
                get_it = 1;
                if (opt->clean_urls && !heap_at(opt, ptr)->testmode) {
                  lien_adrfilsave BIGSTK target;
                  const hts_boolean named =
                      name_moved_target(str, stre, moved, &target);

                  if (named && strcmp(target.save, heap_sav(opt, ptr)) == 0) {
                    *moved = target.af; // a page at the source's name
                  } else {
                    // anything else gets a "moved" page at the source's name
                    get_it = 0;
                    // recorded now, so the moved page's link finds the target
                    if (named)
                      record_moved_page_target(opt, hash, ptr, numero_passe,
                                               set_prio_to, same_savefile,
                                               &target);
                  }
                }
              }
              if (get_it == 1) {
                hts_log_print(opt, LOG_WARNING,
                              "Redirect to a same-file alias, fetching real "
                              "content: %s%s -> %s%s",
                              adr_nologin(opt, heap_adr(opt, ptr)),
                              heap_fil(opt, ptr), adr_nologin(opt, moved->adr),
                              moved->fil);
              }
            } /* else handled as usual */
          }

          /* a probe reports the redirect and stops there */
          if (get_it == 1 && heap_at(opt, ptr)->testmode)
            get_it = 0;

          // two aliases pointing at each other would never stop being followed
          if (get_it == 1 && same_savefile &&
              heap_at(opt, ptr)->alias_hops >= HTS_ALIAS_HOPS_MAX) {
            // --clean-urls links already name this file, so leave a moved page
            if (opt->clean_urls) {
              get_it = 0;
              moved_to_live = HTS_TRUE;
            } else {
              *stre->error_ = 1;
              get_it = -1; // do nothing
            }
            hts_log_print(opt, LOG_WARNING,
                          "Too many redirects between same-file aliases, "
                          "giving up: %s%s -> %s%s",
                          adr_nologin(opt, heap_adr(opt, ptr)),
                          heap_fil(opt, ptr), adr_nologin(opt, moved->adr),
                          moved->fil);
          }

          if (get_it == 1) {
            // skip the rest of the processing, and queue the new URL
            hts_log_print(opt, LOG_WARNING,
                          "Warning moved treated for %s%s (real one is %s%s)",
                          adr_nologin(opt, heap_adr(opt, ptr)),
                          heap_fil(opt, ptr), adr_nologin(opt, moved->adr),
                          moved->fil);
            *stre->error_ = 1;
            hts_invalidate_link(opt, ptr); // invalidate hashtable entry
            // record the new link
            {
              if (url_savename(&savedmoved, NULL,
                               heap_at(opt, heap_at(opt, ptr)->precedent)->adr,
                               heap_at(opt, heap_at(opt, ptr)->precedent)->fil,
                               opt, sback, cache, hash, ptr, numero_passe,
                               NULL) != -1) {
                // Same-file alias: the reserved name is the invalidated source,
                // so record anyway.
                if (same_savefile ||
                    !hash_savename_taken(hash, savedmoved.save)) {
                  // record the link under the same save name
                  if (record_again(opt, ptr, moved->adr, moved->fil, NULL)) {
                    inherit_moved_link(opt, ptr, numero_passe, set_prio_to,
                                       same_savefile, HTS_FALSE);
                    // the source's bytes under this name are not the target's
                    if (!same_savefile)
                      heap_top(opt)->disk_copy_foreign = HTS_TRUE;
                    // so a page linking the target still names and saves it
                    if (!strnotempty(heap_sav(opt, ptr)))
                      heap_top(opt)->unnamed_move = HTS_TRUE;
                  } else { // link table full (-#L) or out of memory
                    return 0;
                  }
                } else {
                  hts_log_print(opt, LOG_INFO,
                                "moving %s to an existing file %s",
                                heap_at(opt, ptr)->fil, heap_fil(opt, ptr));
                }
              }
            }
          }
        } else if (!hts_starts_with_ci(mov_url, "mailto:")) {
          // a refused Location such as javascript: is never linked
          moved_to_live = HTS_TRUE;
        }

        // an HTML page cannot move as is, because of its relative links
        if (get_it == 0) {
          hts_log_print(opt, LOG_WARNING, "File has moved from %s%s to %s",
                        adr_nologin(opt, heap_adr(opt, ptr)),
                        heap_fil(opt, ptr), url_nologin(opt, mov_url));
          char *rn;
          // The scanner rewrites this URL afterwards, to mirror it.
          if (moved_to_live) {
            // saved unscanned, so the scanner cannot turn it into "./"
            *stre->store_errpage_ = HTS_ERRPAGE_MOVED;
            rn = hts_moved_page_to(moved_live_url(opt, ptr, HTS_BUF(mov_url)));
          } else if (!opt->mimehtml) {
            rn = hts_moved_page_to(mov_url);
          } else {
            char BIGSTK cid[HTS_URLMAXSIZE * 3];
            make_content_id(moved->adr, moved->fil, HTS_BUF(cid));
            strcpybuff(mov_url, "cid:");
            strcatbuff(mov_url, cid);
            rn = hts_moved_page(mov_url);
          }
          if (rn != NULL) {
            if (r->adr) {
              freet(r->adr);
              r->adr = NULL;
            }
            r->adr = rn;
            r->size = strlen(r->adr);
            strcpybuff(r->contenttype, "text/html");
          }
        } // get_it==0
      }
    } else if ((r->statuscode == HTTP_PRECONDITION_FAILED) ||
               (r->statuscode == HTTP_REQUESTED_RANGE_NOT_SATISFIABLE)) {
      // 412/416: the resume partial is stale; re-get the whole file (#206)
      lien_back *itemback = NULL;
      int had_partial = 0;
      hts_boolean ref_gone;

      // Drop the temp-ref, its partial, and heap->sav so the re-get carries no
      // Range; else back_add rebuilds the same Range and loops.
      if (back_unserialize_ref(opt, heap_at(opt, ptr)->adr,
                               heap_at(opt, ptr)->fil, &itemback) == 0) {
        had_partial = 1;
        // best-effort: an orphaned partial cannot re-Range once the ref is gone
        if (fexist_utf8(itemback->url_sav))
          (void) UNLINK(fconv(OPT_GET_BUFF(opt), OPT_GET_BUFF_SIZE(opt),
                              itemback->url_sav));
        back_clear_entry(itemback);
        freet(itemback);
      }
      // don't re-record if the ref survived (it would re-Range and loop)
      ref_gone = url_savename_refname_remove(opt, heap_at(opt, ptr)->adr,
                                             heap_at(opt, ptr)->fil);
      if (fexist_utf8(heap_at(opt, ptr)->sav)) {
        had_partial = 1;
        UNLINK(heap_at(opt, ptr)->sav);
      }

      // Re-get once, only if a partial existed and both Range triggers are
      // gone; a failed removal gives up rather than looping.
      if (had_partial && ref_gone && !fexist_utf8(heap_at(opt, ptr)->sav)) {
        hts_log_print(opt, LOG_DEBUG, "Partial file reget (%s) for %s%s",
                      r->msg, adr_nologin(opt, heap_adr(opt, ptr)),
                      heap_fil(opt, ptr));
        if (record_again(opt, ptr, heap_at(opt, ptr)->adr,
                         heap_at(opt, ptr)->fil, NULL)) {
          inherit_link(opt, ptr, numero_passe, heap_at(opt, ptr)->depth,
                       heap_at(opt, ptr)->retry);
          *stre->error_ = 1;
          hts_invalidate_link(opt, ptr); // invalidate hashtable entry
        } else {                         // out of memory
          return 0;
        }
      } else {
        hts_log_print(opt, LOG_WARNING,
                      "Giving up on partial reget (%s) for %s%s", r->msg,
                      adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
        *stre->error_ = 1;
      }

      // Error ?
      if (*stre->error_) {
        if (!opt->errpage) {
          if (r->adr) { // désalloc
            freet(r->adr);
            r->adr = NULL;
          }
        }
      }
    } else if (r->statuscode != HTTP_OK) {
      int can_retry = 0;

      // cas où l'on peut reessayer
      switch (r->statuscode) {
      case STATUSCODE_TIMEOUT:
        if (opt->hostcontrol) { // timeout et retry épuisés
          if ((opt->hostcontrol & HTS_HOSTCONTROL_BAN_TIMEOUT) &&
              (heap_at(opt, ptr)->retry <= 0)) {
            hts_log_print(opt, LOG_DEBUG, "Link banned: %s%s",
                          adr_nologin(opt, heap_adr(opt, ptr)),
                          heap_fil(opt, ptr));
            host_ban(opt, cache, ptr, sback,
                     jump_identification_const(heap_adr(opt, ptr)));
            hts_log_print(
                opt, LOG_DEBUG, "Info: previous log - link banned: %s%s",
                adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
          } else
            can_retry = 1;
        } else
          can_retry = 1;
        break;
      case STATUSCODE_SLOW:
        if ((opt->hostcontrol) && (heap_at(opt, ptr)->retry <= 0)) { // too slow
          if (opt->hostcontrol & HTS_HOSTCONTROL_BAN_SLOW) {
            hts_log_print(opt, LOG_DEBUG, "Link banned: %s%s",
                          adr_nologin(opt, heap_adr(opt, ptr)),
                          heap_fil(opt, ptr));
            host_ban(opt, cache, ptr, sback,
                     jump_identification_const(heap_adr(opt, ptr)));
            hts_log_print(
                opt, LOG_DEBUG, "Info: previous log - link banned: %s%s",
                adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
          } else
            can_retry = 1;
        } else
          can_retry = 1;
        break;
      case STATUSCODE_CONNERROR: // connect closed
        can_retry = 1;
        break;
      case STATUSCODE_NON_FATAL: // other (non fatal) error
        can_retry = 1;
        break;
      case STATUSCODE_SSL_HANDSHAKE: // bad SSL handskake
        can_retry = 1;
        break;
      case 408:
      case 409:
      case 500:
      case 502:
      case 504:
        can_retry = 1;
        break;
      case 429: // rate limited, so retry once the wait below is up
        can_retry = 1;
        break;
      case 503:
        /* A 503 naming no delay is as likely a host that is down for good */
        can_retry = r->retry_after >= 0;
        break;
      }
      /* a probe is a check, so its first answer is its result */
      if (heap_at(opt, ptr)->testmode)
        can_retry = 0;

      /* Restarting a resume the server refused is not a retry of a failed
         transfer: free, but latched to one per link so an always-unusable
         server cannot loop (#1052). */
      const hts_boolean restart_whole =
          r->refetch_wholefile && !heap_at(opt, ptr)->refetch_whole;
      /* The challenge hook paused the crawl, so the fetch on resume is free. */
      const hts_boolean hook_paused = r->statuscode == STATUSCODE_CHALLENGE;

      if (strcmp(heap_at(opt, ptr)->fil, "/primary") !=
          0) { // no primary (internal page 0)
        /* sending the typed login the server asked for is free too */
        const hts_boolean login_retry = hts_file_login_for_401(
            opt, r, heap_adr(opt, ptr), heap_fil(opt, ptr));

        // give up: not free, and no budget (or nothing to retry)
        if (!restart_whole && !hook_paused && !login_retry &&
            ((heap_at(opt, ptr)->retry <= 0) || (!can_retry))) {
          if ((opt->retry > 0) && (can_retry)) {
            hts_log_print(
                opt, LOG_ERROR,
                "\"%s\" (%d) after %d retries at link %s%s (from %s%s)", r->msg,
                r->statuscode, opt->retry, adr_nologin(opt, heap_adr(opt, ptr)),
                heap_fil(opt, ptr),
                adr_nologin(opt,
                            heap_at(opt, heap_at(opt, ptr)->precedent)->adr),
                heap_at(opt, heap_at(opt, ptr)->precedent)->fil);
          } else {
            if (r->statuscode == STATUSCODE_TEST_OK) { // test OK
              hts_log_print(
                  opt, LOG_INFO, "Test OK at link %s%s (from %s%s)",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr),
                  adr_nologin(opt,
                              heap_at(opt, heap_at(opt, ptr)->precedent)->adr),
                  heap_at(opt, heap_at(opt, ptr)->precedent)->fil);
            } else {
              if (strcmp(heap_fil(opt, ptr),
                         "/robots.txt")) { // ne pas afficher d'infos sur
                                           // robots.txt par défaut
                hts_log_print(
                    opt, LOG_ERROR, "\"%s\" (%d) at link %s%s (from %s%s)",
                    r->msg, r->statuscode, adr_nologin(opt, heap_adr(opt, ptr)),
                    heap_fil(opt, ptr),
                    adr_nologin(
                        opt, heap_at(opt, heap_at(opt, ptr)->precedent)->adr),
                    heap_at(opt, heap_at(opt, ptr)->precedent)->fil);
              } else {
                hts_log_print(opt, LOG_DEBUG, "No robots.txt rules at %s",
                              adr_nologin(opt, heap_adr(opt, ptr)));
              }
            }
          }

          // NO error in trop level
          // due to the "no connection -> previous restored" hack
          // This prevent the engine from wiping all data if the website has
          // been deleted (or moved) since last time (which is quite annoying)
          if (heap_at(opt, ptr)->precedent != 0) {
            // save the error page itself when asked to
            if (opt->errpage) {
              *stre->store_errpage_ = HTS_ERRPAGE_ERROR;
            }
          } else {
            if (strcmp(heap_fil(opt, ptr), "/robots.txt") != 0) {
              /*
                 This is an error caused by a link entered by the user
                 That is, link(s) entered by user are invalid (404, 500, connect
                 error, proxy error->.) If all links entered are invalid, the
                 session failed and we will attempt to restore the previous one
                 Example: Try to update a website which has been deleted
                 remotely: this may delete the website locally, which is really
                 not desired (especially if the website disappeared!) With this
                 hack, the engine won't wipe local files (how clever)
               */
              HTS_STAT.stat_errors_front++;
              /* the first start URL that failed with a reason names it */
              if (*stre->seed_failure_ == HTS_RUN_REASON_NONE)
                *stre->seed_failure_ = hts_run_seed_reason(
                    r, stre->end_,
                    !hts_connects_direct(opt, heap_adr(opt, ptr)));
            }
          }

          /* A failed transfer leaves a hole in the mirror where an answered
             error does not, a body cut off after its headers included, and
             robots.txt carries no content to lose. */
          if (back_transfer_failed(r->statuscode) &&
              !heap_at(opt, ptr)->testmode &&
              strcmp(heap_fil(opt, ptr), "/robots.txt") != 0 &&
              (stre->cancelled_ == NULL || !*stre->cancelled_)) {
            opt->transport_failures++;
            linkfailed_fire(opt, heap_adr(opt, ptr), heap_fil(opt, ptr),
                            r->statuscode, r->msg);
          }

          /* The previous copy stands, so the links it holds are not gone. */
          if (back_keeps_previous_copy(opt, cache, r, heap_adr(opt, ptr),
                                       heap_fil(opt, ptr),
                                       heap_sav(opt, ptr)) &&
              !heap_at(opt, ptr)->testmode &&
              hts_link_may_carry_links(opt, cache, heap_adr(opt, ptr),
                                       heap_fil(opt, ptr),
                                       heap_sav(opt, ptr))) {
            opt->links_unqueued = HTS_TRUE;
          }

        } else { // retry, refused-resume restart, or hook pause
          /* The gate is global, so the links already queued wait too rather
             than each earning its own 429 */
          if (r->retry_after >= 0) {
            back_set_retry_after(sback, opt, r->retry_after);
          }
          if (restart_whole) {
            hts_log_print(
                opt, LOG_NOTICE,
                "Restarting whole file after error %d (%s) at link "
                "%s%s (from %s%s)",
                r->statuscode, r->msg, adr_nologin(opt, heap_adr(opt, ptr)),
                heap_fil(opt, ptr),
                adr_nologin(opt,
                            heap_at(opt, heap_at(opt, ptr)->precedent)->adr),
                heap_at(opt, heap_at(opt, ptr)->precedent)->fil);
          } else if (login_retry) {
            hts_log_print(opt, LOG_NOTICE,
                          "Retrying with the login typed for this site after "
                          "error %d (%s) at link %s%s",
                          r->statuscode, r->msg,
                          adr_nologin(opt, heap_adr(opt, ptr)),
                          heap_fil(opt, ptr));
          } else if (!hook_paused) { // the hook pause logged already
            hts_log_print(
                opt, LOG_NOTICE,
                "Retry after error %d (%s) at link %s%s (from %s%s)",
                r->statuscode, r->msg, adr_nologin(opt, heap_adr(opt, ptr)),
                heap_fil(opt, ptr),
                adr_nologin(opt,
                            heap_at(opt, heap_at(opt, ptr)->precedent)->adr),
                heap_at(opt, heap_at(opt, ptr)->precedent)->fil);
          }
          // re-request the file
          if (record_again(opt, ptr, heap_adr(opt, ptr), heap_fil(opt, ptr),
                           codebase)) {
            inherit_link(opt, ptr, numero_passe, heap_at(opt, ptr)->depth,
                         restart_whole || hook_paused || login_retry
                             ? heap_at(opt, ptr)->retry
                             : heap_at(opt, ptr)->retry - 1);
            // refetch whole with no Range, and latch out a second free restart
            heap_top(opt)->refetch_whole = r->refetch_wholefile;
          } else { // oups erreur, plus de mémoire!!
            return 0;
          }
        }
      } else {
        hts_log_print(opt, LOG_DEBUG, "Info: no robots.txt at %s%s",
                      adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      }
      if (!*stre->store_errpage_) {
        if (r->adr) { // désalloc
          freet(r->adr);
          r->adr = NULL;
        }
        *stre->error_ = 1;
      }
      // otherwise, consider this is not an error
    }
    // FIN rattrapage des 301,302,307..
    // ------------------------------------------------------------

  } // if !error

  return 0;
}

hts_boolean hts_take_lock_request(httrackp *opt, const char *name) {
  /* OPT_GET_BUFF rotates, so both paths stay valid at once. */
  const char *const request = hts_logpath(opt, name);
  const char *const progress = hts_logpath(opt, "hts-in_progress.lock");

  if (!fexist_utf8(request))
    return HTS_FALSE;
  /* A request no newer than this run's progress lock was aimed at an earlier
     mirror, and is neither ours to act on nor to delete. A clock stepping back
     still makes the file inert meanwhile. */
  if (!hts_file_is_newer(request, progress))
    return HTS_FALSE;
  UNLINK(request);
  /* A lock still there is one we may never be able to remove, and acting on it
     would fire on this poll and on every one after it. */
  if (fexist_utf8(request))
    return HTS_FALSE;
  return HTS_TRUE;
}

/* The engine looks for each lock file at most this often. */
#define HTS_LOCK_POLL_MS 250

/* Is it time to look for the lock file again? */
static hts_boolean lock_poll_due(TStamp *polled_at) {
  const TStamp now = mtime_monotonic();

  /* a clock stepping back, on the wall-clock fallback, makes it due */
  if (now >= *polled_at && now - *polled_at < HTS_LOCK_POLL_MS)
    return HTS_FALSE;
  *polled_at = now;
  return HTS_TRUE;
}

hts_boolean hts_poll_abort_request(httrackp *opt) {
  if (!lock_poll_due(&opt->abort_lock_polled_at) ||
      !hts_take_lock_request(opt, HTS_ABORT_LOCKNAME))
    return HTS_FALSE;
  hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
  hts_note_stop(&opt->state.exit_xh);
  return HTS_TRUE;
}

/* Must the parser wait, for a user pause or for a free socket? */
static hts_boolean hts_must_wait_socket(httrackp *opt, struct_back *sback) {
  return back_pluggable_sockets_strict(sback, opt) <= 0;
}

/* What add_url_one() needs of hts_mirror_process_user_interaction(). */
typedef struct add_url_ctx {
  htsmoduleStruct *str;
  htsmoduleStructExtended *stre;
  hts_boolean clamp; /* from --control: the envelope applies */
} add_url_ctx;

/* Where an added URL stands against the --control envelope. */
static hts_add_result add_url_envelope(add_url_ctx *ctx,
                                       const lien_adrfil *af) {
  httrackp *const opt = (httrackp *) ctx->str->opt;

  /* http leaves adr without a scheme. Any other scheme, such as ftp, is
     refused. */
  if (strstr(af->adr, "://") != NULL &&
      !hts_starts_with_ci(af->adr, "https://"))
    return HTS_ADD_BAD_URL;
  switch (hts_control_envelope(opt, HTS_ORIGIN_ADD_URL, af->adr, af->fil)) {
  case HTS_ENVELOPE_IN:
    break;
  case HTS_ENVELOPE_HOST:
    return HTS_ADD_ENVELOPE;
  case HTS_ENVELOPE_RULE:
    return HTS_ADD_FILTERED;
  case HTS_ENVELOPE_ROBOTS:
    return HTS_ADD_ROBOTS;
  }
  /* a host's unread robots.txt forbids nothing, so judge once it is read */
  if (!hts_control_robots_unread(opt, af->adr))
    return HTS_ADD_ADDED;
  if (robots_unreadable((const robots_wizard *) opt->robotsptr, af->adr))
    return HTS_ADD_ROBOTS_PENDING;
  if (!hts_record_robots_txt(opt, af->adr, af->fil, *ctx->str->ptr_,
                             ctx->str->numero_passe, NULL, NULL))
    return hts_maxlinks_no_room(opt) ? HTS_ADD_MAX_LINKS : HTS_ADD_NO_MEMORY;
  return HTS_ADD_ROBOTS_QUEUED;
}

/* Add url as a new root with the full depth, as a user's add does. With
   ctx->clamp, refuse it outside the --control envelope, before any probe. */
static hts_add_result add_url_one_(add_url_ctx *ctx, const char *url) {
  htsmoduleStruct *const str = ctx->str;
  httrackp *const opt = (httrackp *) str->opt;
  struct_back *const sback = (struct_back *) str->sback;
  cache_back *const cache = (cache_back *) str->cache;
  hash_struct *const hash = ctx->stre->hash_;
  const int numero_passe = str->numero_passe;
  const int ptr = *str->ptr_;
  char BIGSTK add_url[HTS_URLMAXSIZE * 2];
  char BIGSTK typed[HTS_URLMAXSIZE * 2];
  lien_adrfilsave add;
  lien_adrfil former;
  int forbidden_url = 0;
  int r_sv;
  hts_add_result verdict;

  add.af.adr[0] = add.af.fil[0] = '\0';
  if (!hts_url_absolute(HTS_BUF(add_url), url, "")) {
    hts_log_print(opt, LOG_WARNING, "URL too long, ignored: %.64s...",
                  url_nologin(opt, url));
    return HTS_ADD_BAD_URL;
  }
  // a typed login reads up to the last '@' before the first '/'
  if (!hts_escape_typed_login(add_url, HTS_BUF(typed))) {
    hts_log_print(opt, LOG_WARNING,
                  "URL too long once its login is escaped, ignored: %.64s...",
                  url_nologin(opt, add_url));
    return HTS_ADD_BAD_URL;
  }
  if (ident_url_absolute(typed, &add.af) < 0) {
    hts_log_print(opt, LOG_ERROR, "Error during URL decoding for %s",
                  url_nologin(opt, add_url));
    return HTS_ADD_BAD_URL;
  }
  if (ctx->clamp && (verdict = add_url_envelope(ctx, &add.af)) != HTS_ADD_ADDED)
    return verdict;
  former.adr[0] = former.fil[0] = '\0';
  /* the user typed this login, so keep it for its folder */
  hts_keep_typed_login(opt, add.af.adr, add.af.fil);
  hts_skip_begin(opt);
  r_sv = url_savename(&add, NULL, NULL, NULL, opt, sback, cache, hash, ptr,
                      numero_passe, NULL);
  /* No headers were passed, so the name may still be a placeholder: the
     parser resolves it before recording, and so must we (#1253). */
  if (r_sv != -1 && IS_DELAYED_EXT(add.save)) {
    r_sv = hts_wait_delayed(str, &add, NULL, NULL, &former, &forbidden_url,
                            NULL, NULL);
  }
  /* nothing is recorded once the run is stopping, a cancelled probe included */
  if (hts_run_is_ending(opt))
    return HTS_ADD_NOT_APPLIED;
  if (r_sv == -1)
    return HTS_ADD_BAD_URL;
  /* the name resolution may have moved it */
  if (ctx->clamp && (verdict = add_url_envelope(ctx, &add.af)) != HTS_ADD_ADDED)
    return verdict;
  /* a --control rule set while the probe waited */
  if (hts_control_refusing_rule(opt, add.af.adr, add.af.fil) != NULL)
    return HTS_ADD_FILTERED;
  /* a refused type, or a name the probe left unresolved, is not recorded */
  if (forbidden_url == 1 || IS_DELAYED_EXT(add.save)) {
    hts_log_print(opt, LOG_NOTICE, "Link %s%s not added after user request",
                  adr_nologin(opt, add.af.adr), add.af.fil);
    return HTS_ADD_MIME;
  }
  if (hash_read(hash, add.save, NULL, HASH_STRUCT_FILENAME) >= 0) {
    hts_log_print(opt, LOG_NOTICE,
                  "Existing link %s%s not added after user request",
                  adr_nologin(opt, add.af.adr), add.af.fil);
    return HTS_ADD_EXISTS;
  }
  if (!hts_record_link(opt, add.af.adr, add.af.fil, add.save, former.adr,
                       former.fil, NULL))
    return hts_maxlinks_no_room(opt) ? HTS_ADD_MAX_LINKS : HTS_ADD_NO_MEMORY;
  hts_link_set_self_parented(opt, opt->depth, hts_max_int(0, numero_passe));
  hts_log_print(opt, LOG_INFO, "Link added by user: %s%s",
                adr_nologin(opt, add.af.adr), add.af.fil);
  return HTS_ADD_ADDED;
}

/* Add one URL for --control's add_url, or for the front end. */
static hts_add_result add_url_one(add_url_ctx *ctx, const char *url) {
  httrackp *const opt = (httrackp *) ctx->str->opt;
  hts_add_result r;

  /* its probe's redirects are links, never start URLs */
  hts_control_adding(opt, HTS_TRUE, ctx->clamp);
  r = add_url_one_(ctx, url);
  hts_control_adding(opt, HTS_FALSE, ctx->clamp);
  return r;
}

/* hts_control_add_fn for --control's add_url. */
static hts_add_result add_url_control(void *arg, const char *url) {
  return add_url_one((add_url_ctx *) arg, url);
}

void hts_mirror_apply_control(htsmoduleStruct *str,
                              htsmoduleStructExtended *stre) {
  add_url_ctx control = {.str = str, .stre = stre, .clamp = HTS_TRUE};

  hts_apply_user_changes((httrackp *) str->opt, (struct_back *) str->sback,
                         *str->ptr_, add_url_control, &control);
}

/*
  Process pause, link adding..
*/
void hts_mirror_process_user_interaction(htsmoduleStruct *str,
                                         htsmoduleStructExtended *stre) {
  int b;

  httrackp *const opt = (httrackp *) str->opt;
  struct_back *const sback = (struct_back *) str->sback;
  cache_back *const cache = (cache_back *) str->cache;
  const int ptr = *str->ptr_;
  add_url_ctx control = {.str = str, .stre = stre, .clamp = HTS_TRUE};

  /* Windows has no cross-process SIGTERM: a stop request arrives as a file. */
  if (hts_poll_abort_request(opt))
    return;

  // pause/lock files
  {
    int do_pause = 0;

    if (lock_poll_due(&opt->pause_lock_polled_at) &&
        hts_take_lock_request(opt, HTS_PAUSE_LOCKNAME)) {
      do_pause = 1;
    }
    // after receving N bytes, pause
    if (opt->fragment > 0) {
      if ((HTS_STAT.stat_bytes - *stre->stat_fragment_) > opt->fragment) {
        do_pause = 1;
      }
    }
    /* A run already winding down would pause with nothing left to wake it. */
    if (do_pause && !hts_run_is_ending(opt)) {
      hts_log_print(opt, LOG_INFO, "engine: pause requested..");
      /* Drain the transfers, unless the run is ending meanwhile. */
      while (back_nsoc(sback) > 0 && !hts_run_is_ending(opt)) {
        back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
        Sleep(200);
        {
          back_wait(sback, opt, cache, HTS_STAT.stat_timestart);

          b = 0;
          if (!hts_loop_tick(sback, opt, b, ptr) || !back_checkmirror(opt)) {
            hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
            hts_note_stop(stre->exit_xh_);
            return;
          }
        }
      }
      /* A stop during the drain must not pause either. */
      if (!hts_run_is_ending(opt)) {
        FILE *fp = FOPEN(hts_logpath(opt, "hts-paused.lock"), "wb");
        if (fp) {
          fspc(fp, "info"); // timestamp
          fprintf(fp,
                  "Pause" LF "HTTrack is paused after retreiving " LLintP
                  " bytes" LF "Delete this file to continue the mirror->.." LF
                  "" LF "",
                  (LLint) HTS_STAT.stat_bytes);
          fclose(fp);
        }
        *stre->stat_fragment_ = HTS_STAT.stat_bytes;
        /* Info for wrappers */
        hts_log_print(opt, LOG_INFO, "engine: pause: %s",
                      hts_logpath(opt, "hts-paused.lock"));
        RUN_CALLBACK1(opt, pause, hts_logpath(opt, "hts-paused.lock"));
      }
    }
    //
  }
  // end of pause/lock files

  /* URLs added by the front end, then by --control */
  {
    char **const addurl = hts_addurl_take(opt);
    char **next;
    add_url_ctx front = {.str = str, .stre = stre, .clamp = HTS_FALSE};

    for (next = addurl; next != NULL && *next != NULL; next++) {
      const hts_add_result r = add_url_one(&front, *next);

      if (r == HTS_ADD_MAX_LINKS) {
        /* say why the rest of the user's URLs are dropped */
        maxlinks_give_up(opt, stre->exit_xh_);
        break;
      } else if (r == HTS_ADD_NO_MEMORY) {
        hts_addurl_free(addurl);
        return;
      }
    }
    hts_addurl_free(addurl);
  }
  hts_apply_user_changes(opt, sback, ptr, add_url_control, &control);
  hts_live_login_apply(opt);
  if (hts_must_wait_socket(opt, sback)) {
    // slot of the current link
    int b = back_index(opt, sback, heap_adr(opt, ptr), heap_fil(opt, ptr),
                       heap_sav(opt, ptr));
    int prev = opt->state._hts_in_html_parsing;

    if (b < 0)
      b = 0; // forcer pour les stats
    while (hts_must_wait_socket(opt, sback)) {
      opt->state._hts_in_html_parsing = 6;
      /* a rule sent during a pause applies now, not on resume */
      hts_apply_user_changes(opt, sback, ptr, add_url_control, &control);
      hts_live_login_apply(opt);
      back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
      /* time limit (-E) exceeded: stop waiting for a socket (#481) */
      if (!back_checkmirror(opt))
        break;

      if (!hts_loop_tick(sback, opt, b, ptr)) {
        hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
        hts_note_stop(stre->exit_xh_);
        return;
      }
      /* Read here as well, or a mirror down to its last socket sees no stop
         request until the transfer it waits on has ended. */
      /* Same omission as the wait for the current link: with every slot busy
         the mirror parks here instead, and the exit never lands (#1096). */
      if (hts_poll_abort_request(opt) || hts_load_acquire_int(stre->exit_xh_)) {
        return;
      }
      /* skip the pause once back_wait() has freed a socket */
      if (hts_must_wait_socket(opt, sback))
        Sleep(100);
    }
    /* a cookie queued just before the resume goes with the held requests */
    hts_live_login_apply(opt);
    opt->state._hts_in_html_parsing = prev;
  }
  return;
}

/* Teardown ends a live FTP worker as "Cancelled by User", so an exit while
   waiting on one is the user's cut, not a transport failure. */
static void mark_ftp_stopped(htsmoduleStructExtended *stre,
                             const lien_back *back) {
  if (stre->cancelled_ != NULL && hts_load_acquire_int(stre->exit_xh_) > 0 &&
      back_status(back) == STATUS_FTP_TRANSFER)
    *stre->cancelled_ = HTS_TRUE;
}

/* Mark r, the answer the main loop waited for on slot b, stopped, once the
   slot is finished and its own line written. */
static void mark_waited_stopped(httrackp *opt, cache_back *cache,
                                struct_back *sback, int b,
                                htsmoduleStructExtended *stre, htsblk *r) {
  back_finish_stopped(opt, cache, sback, b);
  back_mark_stopped(opt, r, stre->end_);
}

int hts_mirror_link_off_stack(httrackp *opt, struct_back *sback,
                              cache_back *cache, int ptr, const char *adr,
                              const char *fil, const char *sav,
                              hts_boolean probe) {
  /* another turn only while a live transfer may still end and free a slot */
  for (;;) {
    const hts_boolean live = back_nsoc(sback) > 0;
    int b;

    if (back_index_peek(opt, sback, adr, fil, sav) < 0)
      return -1; /* done in background */
    back_wait(sback, opt, cache, HTS_STAT.stat_timestart);
    if ((b = back_index(opt, sback, adr, fil, sav)) >= 0)
      return b;
    /* a stop from the loop callback or hts-abort.lock must land here too */
    if (!hts_loop_tick(sback, opt, -1, ptr)) {
      hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
      hts_note_stop(&opt->state.exit_xh);
    }
    (void) !hts_poll_abort_request(opt); /* it records the stop itself */
    if (!live || !back_checkmirror(opt) || hts_run_is_ending(opt))
      break;
  }
  if (!probe && back_index_peek(opt, sback, adr, fil, sav) >= 0) {
    hts_log_print(opt, LOG_WARNING,
                  "No free slot to read back %s%s, which is skipped",
                  adr_nologin(opt, adr), fil);
    opt->links_unqueued = HTS_TRUE;
  }
  return -1;
}

/*
Wait for next file and
check 301, 302, .. statuscodes (moved)
*/
hts_next_file hts_mirror_wait_for_next_file(htsmoduleStruct *str,
                                            htsmoduleStructExtended *stre) {
  httrackp *const opt = (httrackp *) str->opt;
  struct_back *const sback = (struct_back *) str->sback;
  lien_back *const back = sback->lnk;
  const int back_max = sback->count;
  cache_back *const cache = (cache_back *) str->cache;
  const int numero_passe = str->numero_passe;
  const int ptr = *str->ptr_;
  htsblk *const r = stre->r_;
  FILE *const makestat_fp = stre->makestat_fp;
  int b;
  int n;

  /* This is not supposed to hapen. */
  if (heap_at(opt, ptr)->pass2 == -1) {
    hts_log_print(opt, LOG_WARNING, "Link is already ready %s%s",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
  }

  /* User interaction */
  hts_mirror_process_user_interaction(str, stre);

  /* Done while processing user interactions ? */
  if (heap_at(opt, ptr)->pass2 == -1) {
    hts_log_print(opt, LOG_DEBUG, "Link is now ready %s%s",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
    // We are ready
    return HTS_NEXT_FILE_DONE;
  }

  /* Skip a probe of a URL the crawl queued since, or it is fetched twice. */
  if (heap_at(opt, ptr)->testmode &&
      hash_read(opt->hash, heap_adr(opt, ptr), heap_fil(opt, ptr),
                HASH_STRUCT_ADR_PATH) >= 0) {
    hts_log_print(opt, LOG_DEBUG, "No probe of %s%s, which the crawl fetches",
                  adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
    return HTS_NEXT_FILE_DONE;
  }
  // si le fichier n'est pas en backing, le mettre..
  if (!back_exist(str->sback, str->opt, heap_adr(opt, ptr), heap_fil(opt, ptr),
                  heap_sav(opt, ptr))) {
    if (back_add(sback, opt, cache, heap_adr(opt, ptr), heap_fil(opt, ptr),
                 heap_sav(opt, ptr),
                 heap_at(opt, heap_at(opt, ptr)->precedent)->adr,
                 heap_at(opt, heap_at(opt, ptr)->precedent)->fil,
                 heap_at(opt, ptr)->testmode, heap_at(opt, ptr)->refetch_whole,
                 heap_at(opt, ptr)->disk_copy_foreign,
                 &heap_at(opt, ptr)->fetch) == -1) {
      printf("PANIC! : Crash adding error, unexpected error found.. [%d]\n",
             __LINE__);
      hts_log_print(opt, LOG_ERROR, "Unexpected backing error for %s%s",
                    adr_nologin(opt, heap_adr(opt, ptr)), heap_fil(opt, ptr));
      /* never fetched, so its links are missing from new.lst */
      if (!heap_at(opt, ptr)->testmode)
        opt->links_unqueued = HTS_TRUE;
    }
  }

  // queue as many links as there are free sockets
  n = opt->maxsoc - back_nsoc(sback);

  if (n > 0) {
    back_fillmax(sback, opt, cache, ptr, numero_passe);
  }
  // index du lien actuel
  {
    // ------------------------------------------------------------
    // attendre que le fichier actuel soit prêt - BOUCLE D'ATTENTE
    do {
      /* User interaction */
      hts_mirror_process_user_interaction(str, stre);

      // index du lien actuel
      b = back_index(opt, sback, heap_adr(opt, ptr), heap_fil(opt, ptr),
                     heap_sav(opt, ptr));
      // Continue to the loop if link still present
      if (b < 0)
        break;

      // Receive data
      if (back_in_flight(&back[b]))
        back_wait(sback, opt, cache, HTS_STAT.stat_timestart);

      // Continue to the loop if link still present
      b = back_index(opt, sback, heap_adr(opt, ptr), heap_fil(opt, ptr),
                     heap_sav(opt, ptr));
      if (b < 0)
        break;

      // Stop the mirror
      if (!back_checkmirror(opt)) {
        hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
        hts_note_stop(stre->exit_xh_);
        mark_waited_stopped(opt, cache, sback, b, stre, r);
        return HTS_NEXT_FILE_CONTINUE;
      }
      /* An exit asked of the engine must leave this wait too: only teardown
         stops a live FTP worker, so waiting on its slot never ends (#1096). */
      if (hts_load_acquire_int(stre->exit_xh_)) {
        mark_ftp_stopped(stre, &back[b]);
        mark_waited_stopped(opt, cache, sback, b, stre, r);
        return HTS_NEXT_FILE_CONTINUE;
      }
      // And fill the backing stack
      if (hts_load_acquire_int(&back[b].status) > 0)
        back_fillmax(sback, opt, cache, ptr, numero_passe);

      // Continue to the loop if link still present
      b = back_index(opt, sback, heap_adr(opt, ptr), heap_fil(opt, ptr),
                     heap_sav(opt, ptr));
      if (b < 0)
        break;

      // autres occupations de HTTrack: statistiques, boucle d'attente, etc.
      if ((opt->makestat) || (opt->maketrack)) {
        TStamp l = time_local();

        if ((int) (l - *stre->makestat_time_) >= 60) {
          if (makestat_fp != NULL) {
            const LLint recv = hts_stat_recv_get();

            fspc(makestat_fp, "info");
            fprintf(makestat_fp,
                    "Rate= %d (/" LLintP ") \11NewLinks= %d (/%d)" LF,
                    (int) ((recv - *stre->makestat_total_) /
                           (l - *stre->makestat_time_)),
                    (LLint) recv, (int) opt->lien_tot - *stre->makestat_lnk_,
                    (int) opt->lien_tot);
            fflush(makestat_fp);
            *stre->makestat_total_ = recv;
            *stre->makestat_lnk_ = heap_top_index(opt);
          }
          if (stre->maketrack_fp != NULL) {
            int i;

            fspc(stre->maketrack_fp, "info");
            fprintf(stre->maketrack_fp, LF);
            for (i = 0; i < back_max; i++) {
              back_info(sback, i, 3, stre->maketrack_fp);
            }
            fprintf(stre->maketrack_fp, LF);
            fflush(stre->maketrack_fp);
          }
          *stre->makestat_time_ = l;
        }
      }

      if (!hts_loop_tick(sback, opt, b, ptr)) {
        hts_log_print(opt, LOG_ERROR, "Exit requested by shell or user");
        hts_note_stop(stre->exit_xh_);
        mark_ftp_stopped(stre, &back[b]);
        mark_waited_stopped(opt, cache, sback, b, stre, r);
        return HTS_NEXT_FILE_CONTINUE;
      }

#if HTS_POLL
      if ((opt->shell) || (opt->keyboard) || (opt->verbosedisplay) ||
          (!opt->quiet)) {
        TStamp tl;

        *stre->info_shell_ = 1;

        /* Toggle with ENTER */
        if (!opt->quiet) {
          if (check_stdin()) {
            char com[256];

            linput(stdin, HTS_BUF_N(com, 200));
            if (opt->verbosedisplay == HTS_VERBOSE_FULL)
              opt->verbosedisplay = HTS_VERBOSE_SIMPLE;
            else
              opt->verbosedisplay = HTS_VERBOSE_FULL;
            /* Info for wrappers */
            hts_log_print(opt, LOG_INFO, "engine: change-options");
            RUN_CALLBACK0(opt, chopt);
          }
        }

        tl = time_local();

        // générer un message d'infos sur l'état actuel
        if (opt->shell) {                           // si shell
          if ((tl - *stre->last_info_shell_) > 0) { // toute les 1 sec
            FILE *fp = stdout;
            int a = 0;

            *stre->last_info_shell_ = tl;
            // Debug hook: is the robot still alive?
            if (fexist_utf8(hts_logpath(opt, "hts-autopsy"))) {
              // (oui je sais un robot vivant.. mais bon.. il a le droit de
              // vivre lui aussi) (libérons les robots esclaves de l'internet!)
              FILE *fpa;

              UNLINK(hts_logpath(opt, "hts-autopsy"));
              fpa = FOPEN(hts_logpath(opt, "hts-isalive"), "wb");
              /* on failure the dump stays on stdout, as when untriggered */
              if (fpa != NULL) {
                fp = fpa;
                a = 1;
              }
            }
            if ((*stre->info_shell_) || a) {
              int i, j;

              fprintf(fp, "TIME %d" LF, (int) (tl - HTS_STAT.stat_timestart));
              fprintf(fp, "TOTAL %d" LF, (int) HTS_STAT.stat_bytes);
              /* divisor non-zero only via htscore.c's last_info_shell seed */
              fprintf(fp, "RATE %d" LF,
                      (int) (hts_stat_recv_get() /
                             hts_max_i64(1, tl - HTS_STAT.stat_timestart)));
              fprintf(fp, "SOCKET %d" LF, back_nsoc(sback));
              fprintf(fp, "LINK %d" LF, opt->lien_tot);
              {
                LLint mem = 0;

                for (i = 0; i < back_max; i++)
                  if (back[i].r.adr != NULL)
                    mem += back[i].r.size;
                fprintf(fp, "INMEM " LLintP "" LF, (LLint) mem);
              }
              for (j = 0; j < 2; j++) { // passes pour ready et wait
                for (i = 0; i < back_max; i++) {
                  back_info(
                      sback, i, j + 1,
                      stdout); // maketrack_fp a la place de stdout ?? // **
                }
              }
              fprintf(fp, LF);
              if (a)
                fclose(fp);
              io_flush;
            }
          }
        } // si shell

      } // si shell ou keyboard (option)
      //
#endif
    } while ((b >= 0) && (back_status(&back[hts_max_int(b, 0)]) > 0));

    // If link not found on the stack, it's because it has already been
    // downloaded in background Then, skip it and go to the next one
    if (b < 0)
      b = hts_mirror_link_off_stack(opt, sback, cache, ptr, heap_adr(opt, ptr),
                                    heap_fil(opt, ptr), heap_sav(opt, ptr),
                                    heap_at(opt, ptr)->testmode);
    if (b < 0) {
      hts_log_print(opt, LOG_DEBUG,
                    "link #%d is ready, no more on the stack, skipping: %s%s..",
                    ptr, adr_nologin(opt, heap_adr(opt, ptr)),
                    heap_fil(opt, ptr));

      return HTS_NEXT_FILE_DONE;
    }

    if (!opt->verbosedisplay) {
      /* The spinner overwrites itself; nothing to overwrite off a terminal. */
      if (!opt->quiet && hts_stdout_isterminal()) {
        static int roll = 0; /* static: ok */

        roll = (roll + 1) % 4;
        printf("%c\x0d", ("/-\\|")[roll]);
        fflush(stdout);
      }
    } else if (opt->verbosedisplay == HTS_VERBOSE_SIMPLE) {
      if (b >= 0) {
        if (back[b].r.statuscode == HTTP_OK)
          printf("%d/%d: %s%s (" LLintP " bytes) - OK\n", ptr, opt->lien_tot,
                 adr_nologin(opt, back[b].url_adr), back[b].url_fil,
                 (LLint) back[b].r.size);
        else
          printf("%d/%d: %s%s (" LLintP " bytes) - %d\n", ptr, opt->lien_tot,
                 adr_nologin(opt, back[b].url_adr), back[b].url_fil,
                 (LLint) back[b].r.size, back[b].r.statuscode);
      } else {
        hts_log_print(opt, LOG_ERROR, "Link disappeared");
      }
      fflush(stdout);
    }

    // ------------------------------------------------------------

    // copier structure réponse htsblk
    if (b >= 0) {
      /* a failure puts back the previous copy, so r says what stands */
      if (!statuscode_is_http(back[b].r.statuscode))
        back_restore_failed(opt, cache, sback, b);
      memcpy(r, &(back[b].r), sizeof(htsblk));
      r->location =
          stre->loc_; // ne PAS copier location!! adresse, pas de buffer
      if (back[b].r.location)
        strlcpybuff(r->location, back[b].r.location, HTS_LOCATION_SIZE);
      if (stre->cancelled_ != NULL)
        *stre->cancelled_ = sback->cancelled[b];
      *stre->end_ = sback->end[b];
      back[b].r.adr = NULL; // ne pas faire de desalloc ensuite
      r->headers = NULL;    // back_maydelete() frees the block this aliases

      // libérer emplacement backing
      back_maydelete(opt, cache, sback, b);
    }
  }

  return HTS_NEXT_FILE_CONTINUE;
}

/* Recheck a link against its known MIME type; true when filters forbid it. */
static hts_boolean mime_forbids_link(httrackp *opt, int ptr,
                                     const lien_adrfilsave *afs,
                                     const char *mime, int *forbidden_url) {
  const int verdict = hts_acceptmime(opt, ptr, afs->af.adr, afs->af.fil, mime);

  if (verdict == -1)
    return HTS_FALSE;
  hts_log_print(opt, LOG_DEBUG, "result for wizard mime test: %d", verdict);
  if (verdict != 1)
    return HTS_FALSE;
  *forbidden_url = verdict;
  hts_log_print(opt, LOG_DEBUG,
                "link forbidden because of MIME types restrictions: %s%s",
                adr_nologin(opt, afs->af.adr), afs->af.fil);
  return HTS_TRUE;
}

static void delayed_reply_set(hts_delayed_reply *reply, const htsblk *r) {
  if (reply != NULL) {
    reply->statuscode = r->statuscode;
    strcpybuff(reply->contenttype, r->contenttype);
  }
}

/* Wait for delayed types */
int hts_wait_delayed(htsmoduleStruct *str, lien_adrfilsave *afs,
                     char *parent_adr, char *parent_fil, lien_adrfil *former,
                     int *forbidden_url, hts_fetch_meta *fetch,
                     hts_delayed_reply *reply) {
  httrackp *const opt = (httrackp *) str->opt;
  struct_back *const sback = (struct_back *) str->sback;
  lien_back *const back = sback->lnk;
  cache_back *const cache = (cache_back *) str->cache;
  hash_struct *const hash = (hash_struct *) str->hashptr;
  const int numero_passe = str->numero_passe;
  const int ptr = *str->ptr_;

  int in_error = 0;
  hts_boolean cancelled = HTS_FALSE;
  LLint in_error_size = 0;
  char in_error_msg[32];

  if (reply != NULL) {
    reply->statuscode = 0;
    reply->contenttype[0] = '\0';
  }
  // resolve unresolved type
  if (opt->savename_delayed != HTS_SAVENAME_DELAYED_NONE &&
      *forbidden_url == 0 && IS_DELAYED_EXT(afs->save) &&
      !hts_load_acquire_int(&opt->state.stop)) {
    int loops;
    int continue_loop;
    char BIGSTK
        cookie_before[16384]; /* #15: this URL's Cookie header, pre-request */

    hts_log_print(opt, LOG_DEBUG, "Waiting for type to be known: %s%s",
                  adr_nologin(opt, afs->af.adr), afs->af.fil);

    /* Follow while type is unknown and redirects occurs */
    for (loops = 0, continue_loop = 1;
         IS_DELAYED_EXT(afs->save) && continue_loop && loops < 7; loops++) {
      continue_loop = 0;

      /* a redirect target too, before the wait a pause holds */
      hts_control_queued(opt, afs->af.adr, afs->af.fil);
      /* Wait for an available slot */
      if (!hts_wait_available_socket(sback, opt, cache, ptr))
        return -1;
      /* an exit leaves the link online rather than wait for every transfer */
      if (hts_is_exiting(opt)) {
        cancelled = HTS_TRUE;
        break;
      }
      /* a pause can hold the probe while setfilters refuses the link */
      {
        const char *const rule =
            hts_control_refusing_rule(opt, afs->af.adr, afs->af.fil);

        if (rule != NULL) {
          hts_link_refused(opt, ptr, afs->af.adr, afs->af.fil,
                           HTS_REFUSAL_FILTER, rule);
          *forbidden_url = 1;
          break;
        }
      }

      /* We can lookup directly in the cache to speedup this mess */
      if (opt->delayed_cached) {
        lien_back back;

        memset(&back, 0, sizeof(back));
        back.r = cache_read(opt, cache, afs->af.adr, afs->af.fil, NULL,
                            hts_buf_none()); // test only
        if (back.r.statuscode == HTTP_OK &&
            strnotempty(back.r.contenttype)) { // cache found, and aswer is 'OK'
          hts_log_print(opt, LOG_DEBUG,
                        "Direct type lookup in cache (-%%D1): %s",
                        back.r.contenttype);

          /* Recompute filename with MIME type */
          afs->save[0] = '\0';
          /* -1 is an abort, which leaves no name to save under */
          if (url_savename(afs, former, heap_at(opt, ptr)->adr,
                           heap_at(opt, ptr)->fil, opt, sback, cache, hash, ptr,
                           numero_passe, &back) < 0)
            return -1;

          /* Recompute authorization with MIME type */
          (void) mime_forbids_link(opt, ptr, afs, back.r.contenttype,
                                   forbidden_url);
          break; /* exit loop, forbidden or not */
        }
      }

      /* Check if the file was recorded already (necessary for redirects) */
      if (hash_read(hash, afs->save, NULL, HASH_STRUCT_FILENAME) >= 0) {
        if (loops == 0) { /* Should not happend */
          hts_log_print(
              opt, LOG_ERROR,
              "Duplicate entry in hts_wait_delayed() cancelled: %s%s -> %s",
              adr_nologin(opt, afs->af.adr), afs->af.fil, afs->save);
        }
        /* Exit loop (we're done) */
        continue_loop = 0;
        break;
      }

      /* Add in backing (back_index() will respond correctly) */
      if (back_add_if_not_exists(sback, opt, cache, afs->af.adr, afs->af.fil,
                                 afs->save, parent_adr, parent_fil, 0,
                                 fetch) != -1) {
        int b;

        b = back_index(opt, sback, afs->af.adr, afs->af.fil, afs->save);
        if (b < 0) {
          printf("PANIC! : Crash adding error, unexpected error found.. [%d]\n",
                 __LINE__);
          return -1;
        }

        /* We added the link before the parser recorded it -- the background
         * download MUST NOT clean silently this entry! (Petr Gajdusek) */
        back[b].early_add = 1;

        /* Settled as a cache hit with no file: re-add under the real name. */
        if (back_delayed_settled_empty(&back[b])) {
          lien_back delayed_back;

          back_copy_static(&back[b], &delayed_back);

          /* Delete entry */
          back[b].r.statuscode =
              0; /* TEMPORARY INVESTIGATE WHY WE FETCHED A SOCKET HERE */
          back_maydelete(opt, cache, sback, b); // cancel
          b = -1;

          /* the cancel may leave the now-unreferenced placeholder on disk
           * (#483) */
          if (fexist_utf8(delayed_back.url_sav)) {
            back_delayed_discard(opt, &delayed_back);
          } else {
            /* nothing on disk, so url_savename()'s sniff need not open it */
            delayed_back.url_sav[0] = '\0';
          }

          /* Recompute filename with MIME type */
          afs->save[0] = '\0';
          if (url_savename(afs, former, heap_at(opt, ptr)->adr,
                           heap_at(opt, ptr)->fil, opt, sback, cache, hash, ptr,
                           numero_passe, &delayed_back) < 0)
            return -1;

          /* Recompute authorization with MIME type */
          if (mime_forbids_link(opt, ptr, afs, delayed_back.r.contenttype,
                                forbidden_url))
            break; // exit loop

          /* Re-Add wiht correct type */
          if (back_add_if_not_exists(sback, opt, cache, afs->af.adr,
                                     afs->af.fil, afs->save, parent_adr,
                                     parent_fil, 0, fetch) != -1) {
            b = back_index(opt, sback, afs->af.adr, afs->af.fil, afs->save);
          }
          if (b < 0) {
            printf(
                "PANIC! : Crash adding error, unexpected error found.. [%d]\n",
                __LINE__);
            return -1;
          }

          /* We added the link before the parser recorded it -- the background
           * download MUST NOT clean silently this entry! (Petr Gajdusek) */
          back[b].early_add = 1;

          hts_log_print(opt, LOG_DEBUG,
                        "Type immediately loaded from cache: %s",
                        delayed_back.r.contenttype);
        }

        /* #15: snapshot this URL's own Cookie header, so only its own
           Set-Cookie retries it. A hop replayed from memory sends nothing. */
        const hts_boolean cookie_watch = opt->accept_cookie &&
                                         opt->cookie != NULL && b >= 0 &&
                                         back_in_flight(&back[b]);

        cookie_before[0] = '\0';
        if (cookie_watch)
          http_cookie_header(opt->cookie, afs->af.adr, afs->af.fil,
                             HTS_BUF(cookie_before));

        /* Wait for headers to be received */
        if (b >= 0) {
          back_set_locked(sback, b); // Locked entry
        }
        int st;
        do {
          if (b < 0)
            break;

          // temps à attendre, et remplir autant que l'on peut le cache
          // (backing)
          if (back_in_flight(&back[b])) {
            back_wait(sback, opt, cache, 0);
          }
          if (ptr >= 0) {
            back_fillmax(sback, opt, cache, ptr, numero_passe);
          }
          if (!hts_loop_tick(sback, opt, b, ptr)) {
            hts_note_stop(&opt->state.exit_xh);
            back_set_unlocked(sback, b);
            return -1;
          } else {
            const hts_boolean skipped = hts_take_skip(opt);

            if (skipped || !back_checkmirror(opt)) {
              if (!skipped) /* a stop, not a skipped page */
                back_finish_stopped(opt, cache, sback, b);
              back_delete(opt, cache, sback, b); // cancel test
              b = -1;
              cancelled = HTS_TRUE;
              break;
            }
          }
          st = back_status(&back[b]);
        } while (
            /* dns/connect/request */
            (st >= 99 && st <= 101) ||
            /* For redirects, wait for request to be terminated */
            (HTTP_IS_REDIRECT(back[b].r.statuscode) && st > 0) ||
            /* Same for errors */
            (HTTP_IS_ERROR(back[b].r.statuscode) && st > 0) ||
            /* Contested or untyped: wait for a sniffable body head (or EOF),
               but not on a body too large to read in memory, which
               back_wait_receive() leaves unread until this unlock */
            (back[b].r.statuscode == HTTP_OK && st > 0 &&
             strnotempty(back[b].r.cdispo) == 0 &&
             back[b].r.size < HTS_SNIFF_LEN &&
             hts_inmem_read_fits(&back[b].r, TAILLE_BUFFER) &&
             hts_ext_sniff_wanted(opt, back[b].r.contenttype,
                                  back[b].url_fil)));
        if (b >= 0) {
          back_set_unlocked(sback, b); // Unlocked entry
        }
        /* ready (chunked) or ready (regular download) or ready (completed) */

        // Note: filename NOT in hashtable yet - liens_record will do it, with
        // the correct ext!
        if (b >= 0) {
          lien_back delayed_back;

          back_copy_static(&back[b], &delayed_back);

          /* The hook paused on a challenge, whose MIME type must not name
             the file: ask again once resumed. */
          if (back[b].r.statuscode == STATUSCODE_CHALLENGE) {
            back_maydelete(opt, cache, sback, b);
            b = -1;
            loops--; /* a pause is not a redirect hop */
            continue_loop = 1;
            continue;
          }

          /* a 401's type must not name the file: ask again with the login */
          if (hts_file_login_for_401(opt, &back[b].r, afs->af.adr,
                                     afs->af.fil)) {
            back_maydelete(opt, cache, sback, b);
            cache_forget_test(cache, afs->af.adr, afs->af.fil);
            b = -1;
            loops--; /* a login retry is not a redirect hop */
            continue_loop = 1;
            continue;
          }

          /* Error */
          if (HTTP_IS_ERROR(back[b].r.statuscode)) {
            /* seen as in error */
            in_error = back[b].r.statuscode;
            in_error_msg[0] = 0;
            strncatbuff(in_error_msg, back[b].r.msg, sizeof(in_error_msg) - 1);
            in_error_size = back[b].r.totalsize;
            /* don't break, even with "don't take error pages" switch, because
             * we need to process the slot anyway (and cache the error) */
          }
          /* Moved! */
          else if (HTTP_IS_REDIRECT(back[b].r.statuscode)) {
            char BIGSTK mov_url[HTS_URLMAXSIZE * 2];
            char BIGSTK cookie_after[16384];
            hts_boolean cookies_changed;

            /* #15: cookie-wall signal: this URL's own Cookie header changed
               across its self-redirect (a Set-Cookie it just set). */
            cookie_after[0] = '\0';
            if (cookie_watch)
              http_cookie_header(opt->cookie, afs->af.adr, afs->af.fil,
                                 HTS_BUF(cookie_after));
            cookies_changed = strcmp(cookie_before, cookie_after) != 0;

            mov_url[0] = '\0';
            strcpybuff(mov_url, back[b].r.location); // copier URL
            url_drop_fragment(mov_url);

            /* Remove (temporarily created) file if it was created */
            UNLINK(fconv(OPT_GET_BUFF(opt), OPT_GET_BUFF_SIZE(opt),
                         back[b].url_sav));

            /* Remove slot! */
            if (back_status(&back[b]) == STATUS_READY) {
              back_maydelete(opt, cache, sback, b);
            } else { /* should not happend */
              back_delete(opt, cache, sback, b);
            }
            b = -1;

            /* Handle redirect */
            if (strnotempty(mov_url)) { // location existe!
              lien_adrfil moved;
              moved.adr[0] = moved.fil[0] = '\0';
              if (fetch != NULL)
                hts_fetch_through(opt, fetch, afs->af.adr);
              //
              if (ident_url_relatif(mov_url, afs->af.adr, afs->af.fil,
                                    &moved) >= 0) {
                hts_log_print(opt, LOG_DEBUG,
                              "Redirect while resolving type: %s%s -> %s%s",
                              adr_nologin(opt, afs->af.adr), afs->af.fil,
                              adr_nologin(opt, moved.adr), moved.fil);
                // si non bouclage sur soi même, ou si test avec GET non testé
                if (strcmp(moved.adr, afs->af.adr) != 0 ||
                    strcmp(moved.fil, afs->af.fil) != 0) {
                  hts_manifest_hop(opt, ptr, afs->af.adr, afs->af.fil,
                                   &delayed_back.r, moved.adr, moved.fil);

                  // recopier former->adr/fil?
                  if (former != NULL) {
                    if (strnotempty(former->adr) == 0) { // Pas déja noté
                      strcpybuff(former->adr, afs->af.adr);
                      strcpybuff(former->fil, afs->af.fil);
                    }
                  }
                  // check explicit forbidden - don't follow 3xx in this case
                  {
                    int set_prio_to = 0;
                    const hts_boolean refused =
                        hts_acceptlink(opt, ptr, moved.adr, moved.fil, NULL,
                                       NULL, HTS_FALSE, &set_prio_to,
                                       NULL) == 1 ||
                        hts_robots_refuse_unread(opt, sback, cache, ptr,
                                                 numero_passe, moved.adr,
                                                 moved.fil);

                    /* a Skip in the robots.txt wait cancels this link */
                    if (hts_take_skip(opt)) {
                      cancelled = HTS_TRUE;
                      break;
                    }
                    if (refused) { /* forbidden */
                      /* Note: the cache 'cached_tests' system will remember
                       * this error, and we'll only issue ONE request */
                      *forbidden_url = 1; /* Forbidden! */
                      hts_log_print(opt, LOG_DEBUG,
                                    "link forbidden because of redirect beyond "
                                    "the mirror scope at %s%s -> %s%s",
                                    adr_nologin(opt, afs->af.adr), afs->af.fil,
                                    adr_nologin(opt, moved.adr), moved.fil);
                      strcpybuff(afs->af.adr, moved.adr);
                      strcpybuff(afs->af.fil, moved.fil);
                      mov_url[0] = '\0';
                      break;
                    }
                  }
                  /* the add then queues that robots.txt, and answers pending */
                  if (hts_control_robots_unread(opt, moved.adr)) {
                    *forbidden_url = 1;
                    hts_log_print(opt, LOG_DEBUG,
                                  "redirect not followed before robots.txt of "
                                  "%s is read",
                                  adr_nologin(opt, moved.adr));
                    strcpybuff(afs->af.adr, moved.adr);
                    strcpybuff(afs->af.fil, moved.fil);
                    break;
                  }

                  // ftp: stop!
                  if (hts_starts_with_ci(mov_url, "ftp://")) {
                    strcpybuff(afs->af.adr, moved.adr);
                    strcpybuff(afs->af.fil, moved.fil);
                    break;
                  }

                  /* ok, continue */
                  strcpybuff(afs->af.adr, moved.adr);
                  strcpybuff(afs->af.fil, moved.fil);
                  continue_loop = 1;

                  /* Recompute filename for hash lookup */
                  afs->save[0] = '\0';
                  if (url_savename(afs, former, heap_at(opt, ptr)->adr,
                                   heap_at(opt, ptr)->fil, opt, sback, cache,
                                   hash, ptr, numero_passe, &delayed_back) < 0)
                    return -1;
                } else if (cookies_changed) {
                  // #15: cookie-wall self-redirect; evict the cached
                  // fast-header so the re-issue refetches with the cookie.
                  cache_forget_test(cache, afs->af.adr, afs->af.fil);
                  afs->save[0] = '\0';
                  if (url_savename(afs, former, heap_at(opt, ptr)->adr,
                                   heap_at(opt, ptr)->fil, opt, sback, cache,
                                   hash, ptr, numero_passe, &delayed_back) < 0)
                    return -1;
                  continue_loop = 1;
                } else {
                  hts_log_print(opt, LOG_WARNING,
                                "Unable to test %s%s (loop to same filename)",
                                adr_nologin(opt, afs->af.adr), afs->af.fil);
                  hts_manifest_hop(opt, ptr, afs->af.adr, afs->af.fil,
                                   &delayed_back.r, moved.adr, moved.fil);
                } // loop to same location
              } // ident_url_relatif()
            } // location
          } // redirect
          delayed_reply_set(reply, &delayed_back.r);
          hts_log_print(opt, LOG_DEBUG, "Final type for %s%s: '%s'",
                        adr_nologin(opt, afs->af.adr), afs->af.fil,
                        delayed_back.r.contenttype);

          /* If we are done, do additional checks with final type and
           * authorizations */
          if (!continue_loop) {
            /* Recompute filename with MIME type. After a stop, url_savename()
               pumps sockets and could move this slot out, so pin it. */
            const hts_boolean pin =
                b >= 0 && back_status(&back[b]) != STATUS_FREE;
            int named;

            afs->save[0] = '\0';
            if (pin)
              back_set_pinned(sback, b);
            named = url_savename(afs, former, heap_at(opt, ptr)->adr,
                                 heap_at(opt, ptr)->fil, opt, sback, cache,
                                 hash, ptr, numero_passe, &delayed_back);
            if (pin)
              back_set_unlocked(sback, b);
            if (named < 0)
              return -1;

            /* Recompute authorization with MIME type */
            if (mime_forbids_link(opt, ptr, afs, delayed_back.r.contenttype,
                                  forbidden_url))
              break; // exit loop
          }

          /* Still have a back reference */
          if (b >= 0) {
            /* before the url_sav patch blinds every cleanup to it (#483) */
            back_delayed_drop_stale(opt, &back[b], afs->save);
            back_delayed_move_previous(opt, cache, &back[b], afs->save);
            /* patch url_sav BEFORE finalize: it records/caches under this name
             */
            strcpybuff(back[b].url_sav, afs->save);
            /* Finalize now as we have the type */
            if (back_status(&back[b]) == STATUS_READY) {
              if (!back[b].finalized) {
                hts_log_print(opt, LOG_TRACE, "finalizing as we have the type");
                back_finalize(opt, cache, sback, b);
              }
            }
          }

        } // b >= 0
      } else {
        printf("PANIC! : Crash adding error, unexpected error found.. [%d]\n",
               __LINE__);
        return -1;
      }

    } // while(IS_DELAYED_EXT(save))

    if (in_error != 0) {
      /* 'no error page' selected or file discarded by size rules! */
      if (!opt->errpage || (in_error == STATUSCODE_TOO_BIG)) {
        /* Note: the cache 'cached_tests' system will remember this error, and
         * we'll only issue ONE request */
        /* Do not post-exclude the link here (*forbidden_url): the cache system
           would never process it again, and it would be refetched endlessly */
        if (in_error == STATUSCODE_TOO_BIG) {
          hts_log_print(opt, LOG_INFO,
                        "link not taken because of its size (" LLintP
                        " bytes) at %s%s",
                        (LLint) in_error_size, adr_nologin(opt, afs->af.adr),
                        afs->af.fil);
        } else {
          hts_log_print(opt, LOG_INFO,
                        "link not taken because of error (%d '%s') at %s%s",
                        in_error, in_error_msg, adr_nologin(opt, afs->af.adr),
                        afs->af.fil);
        }
      }
    }
    // error
    if (*forbidden_url != 1 && IS_DELAYED_EXT(afs->save)) {
      *forbidden_url = 1;
      if (cancelled) {
        hts_log_print(opt, LOG_DEBUG,
                      "link cancelled, type unknown, left online: %s%s",
                      adr_nologin(opt, afs->af.adr), afs->af.fil);
      } else if (in_error) {
        hts_log_print(opt, LOG_WARNING,
                      "link in error (%d '%s'), type unknown, aborting: %s%s",
                      in_error, in_error_msg, adr_nologin(opt, afs->af.adr),
                      afs->af.fil);
      } else {
        hts_log_print(opt, LOG_WARNING,
                      "link is probably looping, type unknown, aborting: %s%s",
                      adr_nologin(opt, afs->af.adr), afs->af.fil);
      }
    }

  } // delayed type check ?

  return 0;
}
